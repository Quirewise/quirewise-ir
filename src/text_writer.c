#include "ir_internal.h"
#include "quirewise/ir/text.h"

#include <stdio.h>
#include <string.h>

typedef struct TextBuffer {
    QwirContext *context;
    char *data;
    size_t size;
    size_t capacity;
} TextBuffer;

typedef struct TextWriterModule {
    const char *name;
} TextWriterModule;

typedef struct TextWriter {
    QwirContext *context;
    const QwirSnapshot *snapshot;
    TextBuffer buffer;
    TextWriterModule *modules;
    uint32_t module_count;
    uint32_t module_capacity;
} TextWriter;

static QwirStatus text_buffer_reserve(TextBuffer *buffer, size_t extra)
{
    size_t needed;
    size_t new_capacity;
    char *replacement;
    QwirStatus status;

    if (extra > SIZE_MAX - buffer->size - 1) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "encoded text size exceeds addressable memory");
    }
    needed = buffer->size + extra + 1;
    if (needed <= buffer->capacity) {
        return QWIR_OK;
    }
    new_capacity = buffer->capacity != 0 ? buffer->capacity : 256u;
    while (new_capacity < needed) {
        if (new_capacity > SIZE_MAX / 2) {
            new_capacity = needed;
            break;
        }
        new_capacity *= 2;
    }
    if (new_capacity < needed) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "encoded text size exceeds addressable memory");
    }
    replacement = (char *)qwir__realloc(buffer->context, buffer->data, buffer->capacity,
                                        new_capacity, &status);
    if (replacement == NULL) {
        return qwir__diag(buffer->context, status,
                          "allocation failed while building encoded text");
    }
    buffer->data = replacement;
    buffer->capacity = new_capacity;
    return QWIR_OK;
}

static QwirStatus text_buffer_append(TextBuffer *buffer, const char *data, size_t size)
{
    QwirStatus status;
    if (size == 0) {
        return QWIR_OK;
    }
    status = text_buffer_reserve(buffer, size);
    if (status != QWIR_OK) {
        return status;
    }
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return QWIR_OK;
}

static QwirStatus text_buffer_text(TextBuffer *buffer, const char *text)
{
    return text_buffer_append(buffer, text, strlen(text));
}

static QwirStatus text_buffer_format(TextBuffer *buffer, const char *format, ...)
{
    char small[128];
    char *large = NULL;
    va_list arguments;
    va_list copy;
    int needed;
    QwirStatus status;

    va_start(arguments, format);
    va_copy(copy, arguments);
    needed = vsnprintf(small, sizeof(small), format, arguments);
    va_end(arguments);
    if (needed < 0) {
        va_end(copy);
        return qwir__diag(buffer->context, QWIR_E_INVALID_ARGUMENT,
                          "text formatting failed");
    }
    if ((size_t)needed < sizeof(small)) {
        va_end(copy);
        return text_buffer_append(buffer, small, (size_t)needed);
    }
    large = (char *)qwir__alloc(buffer->context, (size_t)needed + 1, &status);
    if (large == NULL) {
        va_end(copy);
        return qwir__diag(buffer->context, status,
                          "allocation failed while building encoded text");
    }
    (void)vsnprintf(large, (size_t)needed + 1, format, copy);
    va_end(copy);
    status = text_buffer_append(buffer, large, (size_t)needed);
    qwir__free(buffer->context, large);
    return status;
}

static uint32_t text_writer_module_index(const TextWriter *writer, const char *name)
{
    uint32_t index;
    for (index = 0; index < writer->module_count; index++) {
        if (strcmp(writer->modules[index].name, name) == 0) {
            return index;
        }
    }
    return UINT32_MAX;
}

static QwirStatus text_writer_add_module(TextWriter *writer, const char *name)
{
    QwirStatus status;
    uint32_t index;
    if (text_writer_module_index(writer, name) != UINT32_MAX) {
        return QWIR_OK;
    }
    status = qwir__reserve_array(writer->context, (void **)&writer->modules,
                                 &writer->module_capacity, writer->module_count + 1,
                                 sizeof(TextWriterModule));
    if (status != QWIR_OK) {
        return qwir__diag(writer->context, status,
                          "allocation failed while listing text modules");
    }
    index = writer->module_count;
    writer->modules[index].name = name;
    writer->module_count++;
    return QWIR_OK;
}

static QwirStatus text_writer_collect_modules(TextWriter *writer)
{
    uint32_t index;
    QwirStatus status;
    for (index = 0; index < writer->snapshot->state.object_count; index++) {
        status = text_writer_add_module(writer, writer->snapshot->state.objects[index].module);
        if (status != QWIR_OK) {
            return status;
        }
    }
    for (index = 0; index < writer->snapshot->state.operation_count; index++) {
        status = text_writer_add_module(writer,
                                        writer->snapshot->state.operations[index].module);
        if (status != QWIR_OK) {
            return status;
        }
    }
    return QWIR_OK;
}

static bool text_writer_value_obj_depends(const TextWriter *writer, const QwirValue *value,
                                           const char *target_module)
{
    const QwirObjectRecord *target;
    if (value->kind != QWIR_VALUE_OBJECT_REF) {
        return false;
    }
    target = qwir__object_find(&writer->snapshot->state, value->as.object, NULL);
    return target != NULL && strcmp(target->module, target_module) == 0;
}

static bool text_writer_module_depends_on(const TextWriter *writer, uint32_t source_index,
                                           uint32_t target_index)
{
    const QwirState *state = &writer->snapshot->state;
    const char *source = writer->modules[source_index].name;
    const char *target = writer->modules[target_index].name;
    uint32_t index;
    uint32_t inner;

    if (source_index == target_index) {
        return false;
    }
    for (index = 0; index < state->object_count; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, source) != 0) {
            continue;
        }
        for (inner = 0; inner < object->property_count; inner++) {
            if (text_writer_value_obj_depends(writer, &object->properties[inner].value, target)) {
                return true;
            }
        }
    }
    for (index = 0; index < state->edge_count; index++) {
        const QwirEdgeRecord *edge = &state->edges[index];
        const QwirObjectRecord *edge_source = qwir__object_find(state, edge->source, NULL);
        const QwirObjectRecord *edge_target = qwir__object_find(state, edge->target, NULL);
        if (edge_source != NULL && edge_target != NULL &&
            strcmp(edge_source->module, source) == 0 &&
            strcmp(edge_target->module, target) == 0) {
            return true;
        }
    }
    for (index = 0; index < state->operation_count; index++) {
        const QwirOperationRecord *operation = &state->operations[index];
        if (strcmp(operation->module, source) != 0) {
            continue;
        }
        for (inner = 0; inner < operation->input_count; inner++) {
            if (text_writer_value_obj_depends(writer, &operation->inputs[inner], target)) {
                return true;
            }
        }
        for (inner = 0; inner < operation->parameter_count; inner++) {
            if (text_writer_value_obj_depends(writer, &operation->parameters[inner].value,
                                              target)) {
                return true;
            }
        }
    }
    return false;
}

static QwirStatus text_writer_order_modules(TextWriter *writer, uint32_t **out_order)
{
    uint32_t count = writer->module_count;
    uint32_t *storage;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t *order = NULL;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t index;
    uint32_t other;
    QwirStatus status;

    *out_order = NULL;
    if (count == 0) {
        return QWIR_OK;
    }
    storage = (uint32_t *)qwir__alloc_zero(writer->context, (size_t)count * 2 * sizeof(uint32_t),
                                           &status);
    if (storage == NULL) {
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering text modules");
    }
    indegree = storage;
    queue = storage + count;
    for (index = 0; index < count; index++) {
        for (other = 0; other < count; other++) {
            if (text_writer_module_depends_on(writer, index, other)) {
                indegree[index]++;
            }
        }
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t current = queue[queue_begin++];
        for (index = 0; index < count; index++) {
            if (index != current && indegree[index] != 0 &&
                text_writer_module_depends_on(writer, index, current)) {
                indegree[index]--;
                if (indegree[index] == 0) {
                    queue[queue_end++] = index;
                }
            }
        }
    }
    if (queue_end != count) {
        qwir__free(writer->context, storage);
        return qwir__diag(writer->context, QWIR_E_CYCLE,
                          "text prototype v0.1 cannot encode cyclic cross-module imports");
    }
    order = (uint32_t *)qwir__alloc(writer->context, (size_t)count * sizeof(uint32_t), &status);
    if (order == NULL) {
        qwir__free(writer->context, storage);
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering text modules");
    }
    memcpy(order, queue, (size_t)count * sizeof(uint32_t));
    qwir__free(writer->context, storage);
    *out_order = order;
    return QWIR_OK;
}

static QwirStatus text_writer_append_char(TextBuffer *buffer, char character)
{
    return text_buffer_append(buffer, &character, 1);
}

static const char *text_writer_object_symbol(const TextWriter *writer,
                                             const QwirObjectRecord *object, char *buffer,
                                             size_t capacity)
{
    char base[48];
    size_t base_length;
    size_t prefix;

    if (object->symbol != NULL) {
        return object->symbol;
    }
    if (snprintf(base, sizeof(base), "_o%llu", (unsigned long long)object->id) < 0) {
        return NULL;
    }
    base_length = strlen(base);
    for (prefix = 0; prefix + base_length < capacity; prefix++) {
        uint32_t index;
        bool collision = false;
        if (prefix + base_length >= capacity) {
            return NULL;
        }
        if (prefix != 0) {
            memset(buffer, '_', prefix);
        }
        memcpy(buffer + prefix, base, base_length + 1);
        for (index = 0; index < writer->snapshot->state.object_count; index++) {
            const QwirObjectRecord *other = &writer->snapshot->state.objects[index];
            if (other->symbol != NULL && strcmp(other->module, object->module) == 0 &&
                strcmp(other->symbol, buffer) == 0) {
                collision = true;
                break;
            }
        }
        if (!collision) {
            return buffer;
        }
    }
    return NULL;
}

static QwirStatus text_writer_write_type(TextWriter *writer, QwirTypeId type)
{
    const char *builtin = qwir__builtin_name(type);
    const QwirTypeRecord *record;
    if (builtin != NULL) {
        return text_buffer_text(&writer->buffer, builtin);
    }
    record = qwir__type_record(writer->context, type);
    if (record == NULL) {
        return qwir__diag(writer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode an unknown type id %u", type);
    }
    return text_buffer_format(&writer->buffer, "%s:%s@%u", record->namespace_name, record->name,
                              record->version);
}

static QwirStatus text_writer_write_object_ref(TextWriter *writer, uint32_t current_module,
                                               const QwirObjectRecord *target)
{
    char symbol_buffer[256];
    const char *symbol = text_writer_object_symbol(writer, target, symbol_buffer,
                                                    sizeof(symbol_buffer));
    uint32_t target_module;
    QwirStatus status;

    if (symbol == NULL) {
        return qwir__diag(writer->context, QWIR_E_LIMIT,
                          "cannot generate a unique text symbol for object %llu",
                          (unsigned long long)target->id);
    }
    target_module = text_writer_module_index(writer, target->module);
    if (target_module == UINT32_MAX) {
        return qwir__diag(writer->context, QWIR_E_NOT_FOUND,
                          "object module is missing from the text writer");
    }
    if (target_module == current_module) {
        status = text_writer_append_char(&writer->buffer, '@');
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
        return status;
    }
    status = text_buffer_format(&writer->buffer, "m%u:@", target_module + 1);
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, symbol);
    }
    return status;
}

static QwirStatus text_writer_append_float(TextWriter *writer, double value,
                                           const char *suffix, bool force_float_syntax)
{
    char number[64];
    int length;

    if (!qwir__finite(value)) {
        return qwir__diag(writer->context, QWIR_E_INVALID_ARGUMENT,
                          "non-finite numeric value cannot be encoded as text");
    }
    length = snprintf(number, sizeof(number), "%.17g", value);
    if (length < 0 || (size_t)length >= sizeof(number)) {
        return qwir__diag(writer->context, QWIR_E_OVERFLOW, "numeric formatting overflow");
    }
    if (force_float_syntax && strpbrk(number, ".eE") == NULL) {
        if ((size_t)length + 2 >= sizeof(number)) {
            return qwir__diag(writer->context, QWIR_E_OVERFLOW, "numeric formatting overflow");
        }
        number[length++] = '.';
        number[length++] = '0';
        number[length] = '\0';
    }
    if (text_buffer_append(&writer->buffer, number, (size_t)length) != QWIR_OK) {
        return writer->context->diagnostic.code;
    }
    return text_buffer_text(&writer->buffer, suffix);
}

static QwirStatus text_writer_write_string(TextWriter *writer, const char *data, size_t size)
{
    static const char hex[] = "0123456789abcdef";
    size_t index;
    QwirStatus status;

    status = text_writer_append_char(&writer->buffer, '"');
    for (index = 0; index < size && status == QWIR_OK; index++) {
        unsigned char character = (unsigned char)data[index];
        if (character == '"' || character == '\\') {
            char pair[2];
            pair[0] = '\\';
            pair[1] = (char)character;
            status = text_buffer_append(&writer->buffer, pair, 2);
        } else if (character == '\n') {
            status = text_buffer_text(&writer->buffer, "\\n");
        } else if (character == '\r') {
            status = text_buffer_text(&writer->buffer, "\\r");
        } else if (character == '\t') {
            status = text_buffer_text(&writer->buffer, "\\t");
        } else if (character < 0x20u || character == 0x7fu) {
            char escape[4] = { '\\', 'x', hex[(character >> 4) & 15u], hex[character & 15u] };
            status = text_buffer_append(&writer->buffer, escape, sizeof(escape));
        } else {
            status = text_writer_append_char(&writer->buffer, (char)character);
        }
    }
    if (status == QWIR_OK) {
        status = text_writer_append_char(&writer->buffer, '"');
    }
    return status;
}

static QwirStatus text_writer_write_hex_bytes(TextWriter *writer, const uint8_t *data,
                                              size_t size)
{
    static const char hex[] = "0123456789abcdef";
    size_t index;
    QwirStatus status = text_buffer_text(&writer->buffer, "hex \"");
    for (index = 0; index < size && status == QWIR_OK; index++) {
        char pair[2] = { hex[(data[index] >> 4) & 15u], hex[data[index] & 15u] };
        status = text_buffer_append(&writer->buffer, pair, 2);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, "\"");
    }
    return status;
}

static QwirStatus text_writer_write_value(TextWriter *writer, uint32_t current_module,
                                          const QwirValue *value)
{
    const QwirState *state = &writer->snapshot->state;
    char number[64];
    int length;

    switch (value->kind) {
    case QWIR_VALUE_BOOL:
        return text_buffer_text(&writer->buffer, value->as.boolean ? "true" : "false");
    case QWIR_VALUE_INT:
        length = snprintf(number, sizeof(number), "%lld", (long long)value->as.integer);
        if (length < 0 || (size_t)length >= sizeof(number)) {
            return qwir__diag(writer->context, QWIR_E_OVERFLOW, "integer formatting overflow");
        }
        return text_buffer_append(&writer->buffer, number, (size_t)length);
    case QWIR_VALUE_FLOAT:
        return text_writer_append_float(writer, value->as.number, "", true);
    case QWIR_VALUE_LENGTH:
        return text_writer_append_float(writer, value->as.number, "pt", false);
    case QWIR_VALUE_PIXELS:
        return text_writer_append_float(writer, value->as.number, "px", false);
    case QWIR_VALUE_ANGLE:
        return text_writer_append_float(writer, value->as.number, "deg", false);
    case QWIR_VALUE_DURATION:
        return text_writer_append_float(writer, value->as.number, "ms", false);
    case QWIR_VALUE_STRING:
        return text_writer_write_string(writer, value->as.string.data, value->as.string.size);
    case QWIR_VALUE_BYTES:
        return text_writer_write_hex_bytes(writer, value->as.bytes.data, value->as.bytes.size);
    case QWIR_VALUE_OBJECT_REF: {
        const QwirObjectRecord *target = qwir__object_find(state, value->as.object, NULL);
        if (target == NULL) {
            return qwir__diag(writer->context, QWIR_E_DANGLING,
                              "text encoder cannot resolve object reference %llu",
                              (unsigned long long)value->as.object);
        }
        return text_writer_write_object_ref(writer, current_module, target);
    }
    case QWIR_VALUE_VALUE_REF: {
        const QwirOperationRecord *operation = qwir__operation_find(state, value->as.value, NULL);
        uint32_t operation_module;
        if (operation == NULL) {
            return qwir__diag(writer->context, QWIR_E_DANGLING,
                              "text encoder cannot resolve operation value %llu",
                              (unsigned long long)value->as.value);
        }
        operation_module = text_writer_module_index(writer, operation->module);
        if (operation_module == UINT32_MAX || operation_module != current_module) {
            return qwir__diag(writer->context, QWIR_E_UNSUPPORTED,
                              "text prototype v0.1 cannot encode cross-module value references; "
                              "operation %llu belongs to another module",
                              (unsigned long long)operation->id);
        }
        return text_buffer_format(&writer->buffer, "%%v%llu",
                                  (unsigned long long)value->as.value);
    }
    case QWIR_VALUE_BLOCK_REF:
        return text_buffer_format(&writer->buffer, "$b%llu[%llu,%llu]",
                                  (unsigned long long)value->as.block.block,
                                  (unsigned long long)value->as.block.offset,
                                  (unsigned long long)value->as.block.length);
    default:
        return qwir__diag(writer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode value with unknown kind %u",
                          (unsigned int)value->kind);
    }
}

static QwirStatus text_writer_emit_operations(TextWriter *writer, uint32_t module_index)
{
    const QwirState *state = &writer->snapshot->state;
    const char *module_name = writer->modules[module_index].name;
    uint32_t count = 0;
    uint32_t *filtered = NULL;
    uint32_t *storage = NULL;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t processed = 0;
    uint32_t index;
    uint32_t inner;
    uint32_t other;
    QwirStatus status = QWIR_OK;

    for (index = 0; index < state->operation_count; index++) {
        if (strcmp(state->operations[index].module, module_name) == 0) {
            count++;
        }
    }
    if (count == 0) {
        return QWIR_OK;
    }
    filtered = (uint32_t *)qwir__alloc(writer->context, (size_t)count * sizeof(uint32_t), &status);
    if (filtered == NULL) {
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering operation values");
    }
    storage = (uint32_t *)qwir__alloc_zero(writer->context, (size_t)count * 2 * sizeof(uint32_t),
                                           &status);
    if (storage == NULL) {
        qwir__free(writer->context, filtered);
        return qwir__diag(writer->context, status,
                          "allocation failed while ordering operation values");
    }
    indegree = storage;
    queue = storage + count;
    count = 0;
    for (index = 0; index < state->operation_count; index++) {
        if (strcmp(state->operations[index].module, module_name) == 0) {
            filtered[count++] = index;
        }
    }
    for (index = 0; index < count; index++) {
        const QwirOperationRecord *operation = &state->operations[filtered[index]];
        for (inner = 0; inner < operation->input_count + operation->parameter_count; inner++) {
            const QwirValue *value = inner < operation->input_count
                                         ? &operation->inputs[inner]
                                         : &operation->parameters[inner - operation->input_count].value;
            uint32_t target_global;
            uint32_t dependency = UINT32_MAX;
            if (value->kind != QWIR_VALUE_VALUE_REF) {
                continue;
            }
            if (!qwir__operation_find(state, value->as.value, &target_global)) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "operation value %llu refers to a missing value",
                                    (unsigned long long)value->as.value);
                goto finished;
            }
            if (strcmp(state->operations[target_global].module, module_name) != 0) {
                status = qwir__diag(writer->context, QWIR_E_UNSUPPORTED,
                                    "text prototype v0.1 cannot encode cross-module value references");
                goto finished;
            }
            for (other = 0; other < count; other++) {
                if (filtered[other] == target_global) {
                    dependency = other;
                    break;
                }
            }
            if (dependency == UINT32_MAX) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "operation value dependency is missing");
                goto finished;
            }
            if (dependency == index) {
                status = qwir__diag(writer->context, QWIR_E_CYCLE,
                                    "operation %llu depends on itself",
                                    (unsigned long long)operation->id);
                goto finished;
            }
            indegree[index]++;
        }
    }
    for (index = 0; index < count; index++) {
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t current = queue[queue_begin++];
        QwirValueId current_id = state->operations[filtered[current]].id;
        processed++;
        for (index = 0; index < count; index++) {
            const QwirOperationRecord *operation;
            if (indegree[index] == 0) {
                continue;
            }
            operation = &state->operations[filtered[index]];
            for (inner = 0; inner < operation->input_count + operation->parameter_count;
                 inner++) {
                const QwirValue *value =
                    inner < operation->input_count
                        ? &operation->inputs[inner]
                        : &operation->parameters[inner - operation->input_count].value;
                if (value->kind == QWIR_VALUE_VALUE_REF && value->as.value == current_id &&
                    indegree[index] > 0) {
                    indegree[index]--;
                    if (indegree[index] == 0) {
                        queue[queue_end++] = index;
                    }
                }
            }
        }
    }
    if (processed != count) {
        status = qwir__diag(writer->context, QWIR_E_CYCLE,
                            "operation value dependency graph contains a cycle");
        goto finished;
    }
    for (index = 0; index < count; index++) {
        const QwirOperationRecord *operation = &state->operations[filtered[queue[index]]];
        bool first = true;
        status = text_buffer_format(&writer->buffer, "  %%v%llu : ",
                                    (unsigned long long)operation->id);
        if (status == QWIR_OK) {
            status = text_writer_write_type(writer, operation->result_type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_append(&writer->buffer, " = ", 3);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, operation->name);
        }
        if (status == QWIR_OK) {
            status = text_writer_append_char(&writer->buffer, '(');
        }
        for (inner = 0; inner < operation->input_count && status == QWIR_OK; inner++) {
            if (!first) {
                status = text_buffer_text(&writer->buffer, ", ");
            }
            first = false;
            if (status == QWIR_OK) {
                status = text_writer_write_value(writer, module_index, &operation->inputs[inner]);
            }
        }
        for (inner = 0; inner < operation->parameter_count && status == QWIR_OK; inner++) {
            if (!first) {
                status = text_buffer_text(&writer->buffer, ", ");
            }
            first = false;
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, operation->parameters[inner].key);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " = ", 3);
            }
            if (status == QWIR_OK) {
                status =
                    text_writer_write_value(writer, module_index, &operation->parameters[inner].value);
            }
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, ");\n");
        }
    }

finished:
    qwir__free(writer->context, storage);
    qwir__free(writer->context, filtered);
    return status;
}

static QwirStatus text_writer_emit_module(TextWriter *writer, uint32_t module_index,
                                          const uint32_t *order)
{
    const QwirState *state = &writer->snapshot->state;
    const char *module_name = writer->modules[module_index].name;
    char symbol_buffer[256];
    const char *symbol;
    uint32_t order_index;
    uint32_t index;
    uint32_t inner;
    bool first;
    QwirStatus status;

    status = text_buffer_append(&writer->buffer, "module ", 7);
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, module_name);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, " {\n");
    }
    for (order_index = 0; order_index < writer->module_count && status == QWIR_OK; order_index++) {
        uint32_t target = order[order_index];
        if (target != module_index &&
            text_writer_module_depends_on(writer, module_index, target)) {
            status = text_buffer_format(&writer->buffer, "  import m%u = \"%s\";\n", target + 1,
                                        writer->modules[target].name);
        }
    }
    first = true;
    for (index = 0; index < state->object_count && status == QWIR_OK; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, module_name) != 0) {
            continue;
        }
        symbol = text_writer_object_symbol(writer, object, symbol_buffer, sizeof(symbol_buffer));
        if (symbol == NULL) {
            status = qwir__diag(writer->context, QWIR_E_LIMIT,
                                "cannot generate a unique text symbol for object %llu",
                                (unsigned long long)object->id);
            break;
        }
        status = text_buffer_text(&writer->buffer, first ? "  export @" : ", @");
        first = false;
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
    }
    if (status == QWIR_OK && !first) {
        status = text_buffer_text(&writer->buffer, ";\n");
    }
    if (status == QWIR_OK) {
        status = text_writer_emit_operations(writer, module_index);
    }
    for (index = 0; index < state->object_count && status == QWIR_OK; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        if (strcmp(object->module, module_name) != 0) {
            continue;
        }
        symbol = text_writer_object_symbol(writer, object, symbol_buffer, sizeof(symbol_buffer));
        if (symbol == NULL) {
            status = qwir__diag(writer->context, QWIR_E_LIMIT,
                                "cannot generate a unique text symbol for object %llu",
                                (unsigned long long)object->id);
            break;
        }
        status = text_buffer_append(&writer->buffer, "\n  @", 4);
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, symbol);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, " : ");
        }
        if (status == QWIR_OK) {
            status = text_writer_write_type(writer, object->type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, " {\n");
        }
        for (inner = 0; inner < object->property_count && status == QWIR_OK; inner++) {
            const QwirPropertySlot *property = &object->properties[inner];
            status = text_buffer_text(&writer->buffer, "    ");
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, property->key);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " = ", 3);
            }
            if (status == QWIR_OK) {
                status = text_writer_write_value(writer, module_index, &property->value);
            }
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, ";\n");
            }
        }
        for (inner = 0; inner < state->edge_count && status == QWIR_OK; inner++) {
            const QwirEdgeRecord *edge = &state->edges[inner];
            const QwirRelationRecord *relation;
            const QwirObjectRecord *target;
            if (edge->source != object->id) {
                continue;
            }
            relation = qwir__relation_record(writer->context, edge->relation);
            target = qwir__object_find(state, edge->target, NULL);
            if (relation == NULL || target == NULL) {
                status = qwir__diag(writer->context, QWIR_E_DANGLING,
                                    "cannot encode edge from object %llu",
                                    (unsigned long long)object->id);
                break;
            }
            status = text_buffer_append(&writer->buffer, "    link ", 9);
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, relation->name);
            }
            if (status == QWIR_OK) {
                status = text_buffer_append(&writer->buffer, " -> ", 4);
            }
            if (status == QWIR_OK) {
                status = text_writer_write_object_ref(writer, module_index, target);
            }
            if (status == QWIR_OK) {
                status = text_buffer_text(&writer->buffer, ";\n");
            }
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer->buffer, "  }\n");
        }
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer->buffer, "}\n");
    }
    return status;
}

QwirStatus qwir_text_encode(QwirContext *context, const QwirSnapshot *snapshot, char **out_text,
                            size_t *out_size)
{
    TextWriter writer;
    QwirStatus status = QWIR_OK;
    uint32_t *order = NULL;
    uint32_t index;

    if (out_text != NULL) {
        *out_text = NULL;
    }
    if (out_size != NULL) {
        *out_size = 0;
    }
    if (context == NULL || snapshot == NULL || out_text == NULL || out_size == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to text_encode");
    }
    if (snapshot->context != context) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "snapshot belongs to a different context");
    }
    memset(&writer, 0, sizeof(writer));
    writer.context = context;
    writer.snapshot = snapshot;
    writer.buffer.context = context;

    status = text_writer_collect_modules(&writer);
    if (status == QWIR_OK) {
        status = text_writer_order_modules(&writer, &order);
    }
    if (status == QWIR_OK) {
        status = text_buffer_text(&writer.buffer, "qwir 0.1;\n");
    }
    for (index = 0; index < snapshot->state.block_count && status == QWIR_OK; index++) {
        const QwirBlockSlot *slot = &snapshot->state.blocks[index];
        status = text_buffer_format(&writer.buffer, "block $b%llu : ",
                                    (unsigned long long)slot->block->id);
        if (status == QWIR_OK) {
            status = text_writer_write_type(&writer, slot->block->type);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer.buffer, " = ");
        }
        if (status == QWIR_OK) {
            status = text_writer_write_hex_bytes(&writer, slot->block->data, slot->block->size);
        }
        if (status == QWIR_OK) {
            status = text_buffer_text(&writer.buffer, ";\n");
        }
    }
    for (index = 0; index < writer.module_count && status == QWIR_OK; index++) {
        status = text_buffer_append(&writer.buffer, "\n", 1);
        if (status == QWIR_OK) {
            status = text_writer_emit_module(&writer, order[index], order);
        }
    }
    if (status == QWIR_OK) {
        status = text_buffer_reserve(&writer.buffer, 0);
    }
    if (status == QWIR_OK) {
        writer.buffer.data[writer.buffer.size] = '\0';
        *out_text = writer.buffer.data;
        *out_size = writer.buffer.size;
        writer.buffer.data = NULL;
    }
    qwir__free(context, order);
    qwir__free(context, writer.modules);
    qwir__free(context, writer.buffer.data);
    return status;
}
