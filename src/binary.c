#include "ir_internal.h"

#include "quirewise/ir/binary.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(double) == sizeof(uint64_t),
               "the QWB prototype requires an IEEE-754 64-bit double");

/* ========================================================================== */
/* QWB 0.1 binary codec: explicit little-endian fields, no struct dumping.     */
/* ========================================================================== */

#define BIN_MAGIC_SIZE 8u
#define BIN_HEADER_SIZE 40u
#define BIN_DIRECTORY_ENTRY_SIZE 32u
#define BIN_CHUNK_GRAPH 1u
#define BIN_CHUNK_BLOCK 2u
#define BIN_CHUNK_FLAG_REQUIRED 1u
#define BIN_CAP_BASE 0x00000001u
#define BIN_CAP_BLOCKS 0x00000002u
#define BIN_SUPPORTED_CAPS (BIN_CAP_BASE | BIN_CAP_BLOCKS)

static const uint8_t bin_magic[BIN_MAGIC_SIZE] = { 'Q', 'W', 'I', 'R', 'B', 'I', 'N', 0 };

typedef struct BinBuffer {
    QwirContext *context;
    uint8_t *data;
    size_t size;
    size_t capacity;
} BinBuffer;

typedef struct BinReader {
    QwirContext *context;
    const uint8_t *data;
    size_t size;
    size_t position;
    uint64_t absolute_base;
    QwirStatus status;
} BinReader;

typedef struct BinChunkEntry {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t length;
    uint64_t id;
} BinChunkEntry;

static uint16_t bin_load_u16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | (uint16_t)((uint16_t)data[1] << 8));
}

static uint32_t bin_load_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint64_t bin_load_u64(const uint8_t *data)
{
    return (uint64_t)bin_load_u32(data) | ((uint64_t)bin_load_u32(data + 4) << 32);
}

static void bin_store_u16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
}

static void bin_store_u32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
    data[2] = (uint8_t)((value >> 16) & 0xffu);
    data[3] = (uint8_t)((value >> 24) & 0xffu);
}

static void bin_store_u64(uint8_t *data, uint64_t value)
{
    bin_store_u32(data, (uint32_t)(value & UINT64_C(0xffffffff)));
    bin_store_u32(data + 4, (uint32_t)(value >> 32));
}

static QwirStatus bin_buffer_reserve(BinBuffer *buffer, size_t extra)
{
    size_t needed;
    size_t new_capacity;
    uint8_t *replacement;
    QwirStatus status;

    if (extra > SIZE_MAX - buffer->size) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "encoded binary size exceeds addressable memory");
    }
    needed = buffer->size + extra;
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
                          "encoded binary size exceeds addressable memory");
    }
    replacement = (uint8_t *)qwir__realloc(buffer->context, buffer->data, buffer->capacity,
                                           new_capacity, &status);
    if (replacement == NULL) {
        return qwir__diag(buffer->context, status,
                          "allocation failed while building binary output");
    }
    buffer->data = replacement;
    buffer->capacity = new_capacity;
    return QWIR_OK;
}

static QwirStatus bin_buffer_append(BinBuffer *buffer, const void *data, size_t size)
{
    QwirStatus status;
    if (size == 0) {
        return QWIR_OK;
    }
    status = bin_buffer_reserve(buffer, size);
    if (status != QWIR_OK) {
        return status;
    }
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return QWIR_OK;
}

static QwirStatus bin_buffer_u8(BinBuffer *buffer, uint8_t value)
{
    return bin_buffer_append(buffer, &value, 1);
}

static QwirStatus bin_buffer_u16(BinBuffer *buffer, uint16_t value)
{
    uint8_t bytes[2];
    bin_store_u16(bytes, value);
    return bin_buffer_append(buffer, bytes, sizeof(bytes));
}

static QwirStatus bin_buffer_u32(BinBuffer *buffer, uint32_t value)
{
    uint8_t bytes[4];
    bin_store_u32(bytes, value);
    return bin_buffer_append(buffer, bytes, sizeof(bytes));
}

static QwirStatus bin_buffer_u64(BinBuffer *buffer, uint64_t value)
{
    uint8_t bytes[8];
    bin_store_u64(bytes, value);
    return bin_buffer_append(buffer, bytes, sizeof(bytes));
}

static QwirStatus bin_buffer_i64(BinBuffer *buffer, int64_t value)
{
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    return bin_buffer_u64(buffer, bits);
}

static QwirStatus bin_buffer_f64(BinBuffer *buffer, double value)
{
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    return bin_buffer_u64(buffer, bits);
}

static QwirStatus bin_buffer_string(BinBuffer *buffer, const char *text, size_t length)
{
    QwirStatus status;
    if (length > UINT32_MAX) {
        return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                          "string is too long for the binary prototype");
    }
    status = bin_buffer_u32(buffer, (uint32_t)length);
    if (status != QWIR_OK) {
        return status;
    }
    return bin_buffer_append(buffer, text, length);
}

static QwirStatus bin_buffer_cstring(BinBuffer *buffer, const char *text)
{
    return bin_buffer_string(buffer, text, strlen(text));
}

static bool bin_error(BinReader *reader, QwirStatus status, const char *format, ...)
{
    char message[QWIR_DIAG_CAPACITY];
    va_list arguments;
    message[0] = '\0';
    if (format != NULL) {
        va_start(arguments, format);
        (void)vsnprintf(message, sizeof(message), format, arguments);
        va_end(arguments);
        message[sizeof(message) - 1] = '\0';
    }
    reader->status = status;
    (void)qwir__diag_ex(reader->context, status, reader->absolute_base + reader->position, 0, 0,
                        QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE, "%s", message);
    return false;
}

static bool bin_read_raw(BinReader *reader, size_t length, const uint8_t **out_data)
{
    if (length > reader->size - reader->position) {
        return bin_error(reader, QWIR_E_TRUNCATED, "unexpected end of binary input");
    }
    *out_data = reader->data + reader->position;
    reader->position += length;
    return true;
}

static bool bin_read_u8(BinReader *reader, uint8_t *out_value)
{
    const uint8_t *raw = NULL;
    if (!bin_read_raw(reader, 1, &raw)) {
        return false;
    }
    *out_value = raw[0];
    return true;
}

static bool bin_read_u32(BinReader *reader, uint32_t *out_value)
{
    const uint8_t *raw = NULL;
    if (!bin_read_raw(reader, 4, &raw)) {
        return false;
    }
    *out_value = bin_load_u32(raw);
    return true;
}

static bool bin_read_u64(BinReader *reader, uint64_t *out_value)
{
    const uint8_t *raw = NULL;
    if (!bin_read_raw(reader, 8, &raw)) {
        return false;
    }
    *out_value = bin_load_u64(raw);
    return true;
}

static bool bin_read_i64(BinReader *reader, int64_t *out_value)
{
    uint64_t bits = 0;
    if (!bin_read_u64(reader, &bits)) {
        return false;
    }
    memcpy(out_value, &bits, sizeof(bits));
    return true;
}

static bool bin_read_f64(BinReader *reader, double *out_value)
{
    uint64_t bits = 0;
    if (!bin_read_u64(reader, &bits)) {
        return false;
    }
    memcpy(out_value, &bits, sizeof(bits));
    return true;
}

static bool bin_read_string(BinReader *reader, const uint8_t **out_data, uint32_t *out_length)
{
    uint32_t length = 0;
    if (!bin_read_u32(reader, &length)) {
        return false;
    }
    if (!bin_read_raw(reader, (size_t)length, out_data)) {
        return false;
    }
    *out_length = length;
    return true;
}

static QwirStatus bin_wrap_transaction_error(BinReader *reader, QwirStatus status)
{
    QwirObjectId object = reader->context->diagnostic.object;
    QwirValueId value = reader->context->diagnostic.value;
    char message[QWIR_DIAG_CAPACITY];
    message[0] = '\0';
    if (reader->context->diagnostic.message != NULL) {
        (void)snprintf(message, sizeof(message), "%s", reader->context->diagnostic.message);
    }
    reader->status = status;
    (void)qwir__diag_ex(reader->context, status, reader->absolute_base + reader->position, 0, 0,
                        object, value, "%s", message);
    return status;
}

static QwirStatus bin_write_type(BinBuffer *buffer, QwirTypeId type)
{
    const char *builtin = qwir__builtin_name(type);
    const QwirTypeRecord *record;
    QwirStatus status;

    if (builtin != NULL) {
        status = bin_buffer_u8(buffer, 0);
        if (status != QWIR_OK) {
            return status;
        }
        return bin_buffer_u8(buffer, (uint8_t)type);
    }
    record = qwir__type_record(buffer->context, type);
    if (record == NULL) {
        return qwir__diag(buffer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode unknown type id %u", type);
    }
    status = bin_buffer_u8(buffer, 1);
    if (status == QWIR_OK) {
        status = bin_buffer_cstring(buffer, record->namespace_name);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_cstring(buffer, record->name);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(buffer, record->version);
    }
    return status;
}

static bool bin_read_type(BinReader *reader, QwirTypeId *out_type)
{
    uint8_t marker = 0;
    if (!bin_read_u8(reader, &marker)) {
        return false;
    }
    if (marker == 0) {
        uint8_t builtin = 0;
        if (!bin_read_u8(reader, &builtin)) {
            return false;
        }
        if (builtin < (uint8_t)QWIR_TYPE_BOOL || builtin > (uint8_t)QWIR_TYPE_DURATION) {
            return bin_error(reader, QWIR_E_CORRUPT, "unknown builtin type tag %u", builtin);
        }
        *out_type = (QwirTypeId)builtin;
        return true;
    }
    if (marker == 1) {
        const uint8_t *namespace_name = NULL;
        const uint8_t *name = NULL;
        uint32_t namespace_length = 0;
        uint32_t name_length = 0;
        uint32_t version = 0;
        const QwirTypeRecord *record;
        if (!bin_read_string(reader, &namespace_name, &namespace_length) ||
            !bin_read_string(reader, &name, &name_length) ||
            !bin_read_u32(reader, &version)) {
            return false;
        }
        record = qwir__type_by_key(reader->context, (const char *)namespace_name,
                                   (size_t)namespace_length, (const char *)name,
                                   (size_t)name_length, version);
        if (record == NULL) {
            return bin_error(reader, QWIR_E_UNSUPPORTED,
                             "binary type key is not registered on this context");
        }
        *out_type = record->id;
        return true;
    }
    return bin_error(reader, QWIR_E_CORRUPT, "invalid type key marker");
}

static QwirStatus bin_write_value(BinBuffer *buffer, const QwirValue *value)
{
    QwirStatus status;

    status = bin_write_type(buffer, value->type);
    if (status != QWIR_OK) {
        return status;
    }
    status = bin_buffer_u8(buffer, (uint8_t)value->kind);
    if (status != QWIR_OK) {
        return status;
    }
    switch (value->kind) {
    case QWIR_VALUE_BOOL:
        return bin_buffer_u8(buffer, value->as.boolean ? 1u : 0u);
    case QWIR_VALUE_INT:
        return bin_buffer_i64(buffer, value->as.integer);
    case QWIR_VALUE_FLOAT:
    case QWIR_VALUE_LENGTH:
    case QWIR_VALUE_PIXELS:
    case QWIR_VALUE_ANGLE:
    case QWIR_VALUE_DURATION:
        if (!qwir__finite(value->as.number)) {
            return qwir__diag(buffer->context, QWIR_E_INVALID_ARGUMENT,
                              "non-finite number cannot be encoded as binary");
        }
        return bin_buffer_f64(buffer, value->as.number);
    case QWIR_VALUE_STRING:
        if (value->as.string.size > UINT32_MAX) {
            return qwir__diag(buffer->context, QWIR_E_OVERFLOW,
                              "string is too long for the binary prototype");
        }
        status = bin_buffer_u32(buffer, (uint32_t)value->as.string.size);
        if (status != QWIR_OK) {
            return status;
        }
        return bin_buffer_append(buffer, value->as.string.data, value->as.string.size);
    case QWIR_VALUE_BYTES:
        status = bin_buffer_u64(buffer, (uint64_t)value->as.bytes.size);
        if (status != QWIR_OK) {
            return status;
        }
        return bin_buffer_append(buffer, value->as.bytes.data, value->as.bytes.size);
    case QWIR_VALUE_OBJECT_REF:
        return bin_buffer_u64(buffer, value->as.object);
    case QWIR_VALUE_VALUE_REF:
        return bin_buffer_u64(buffer, value->as.value);
    case QWIR_VALUE_BLOCK_REF:
        status = bin_buffer_u64(buffer, value->as.block.block);
        if (status == QWIR_OK) {
            status = bin_buffer_u64(buffer, value->as.block.offset);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u64(buffer, value->as.block.length);
        }
        return status;
    default:
        return qwir__diag(buffer->context, QWIR_E_TYPE_MISMATCH,
                          "cannot encode unknown value kind %u", (unsigned int)value->kind);
    }
}

static bool bin_read_value(BinReader *reader, QwirValue *out_value)
{
    uint8_t kind = 0;
    QwirTypeId type = 0;
    QwirStatus status;

    memset(out_value, 0, sizeof(*out_value));
    if (!bin_read_type(reader, &type) || !bin_read_u8(reader, &kind)) {
        return false;
    }
    out_value->type = type;
    out_value->kind = (QwirValueKind)kind;
    switch (kind) {
    case QWIR_VALUE_BOOL: {
        uint8_t boolean = 0;
        if (!bin_read_u8(reader, &boolean) || boolean > 1u) {
            if (reader->status == QWIR_OK) {
                (void)bin_error(reader, QWIR_E_CORRUPT, "boolean payload is not 0 or 1");
            }
            return false;
        }
        out_value->as.boolean = boolean != 0;
        return true;
    }
    case QWIR_VALUE_INT:
        return bin_read_i64(reader, &out_value->as.integer);
    case QWIR_VALUE_FLOAT:
    case QWIR_VALUE_LENGTH:
    case QWIR_VALUE_PIXELS:
    case QWIR_VALUE_ANGLE:
    case QWIR_VALUE_DURATION:
        return bin_read_f64(reader, &out_value->as.number);
    case QWIR_VALUE_STRING: {
        uint32_t length = 0;
        const uint8_t *raw = NULL;
        char *copy = NULL;
        if (!bin_read_string(reader, &raw, &length)) {
            return false;
        }
        if (length != 0) {
            copy = (char *)qwir__alloc(reader->context, (size_t)length, &status);
            if (copy == NULL) {
                reader->status = status;
                (void)qwir__diag(reader->context, status,
                                 "allocation failed while decoding binary string");
                return false;
            }
            memcpy(copy, raw, length);
        }
        out_value->as.string.data = copy;
        out_value->as.string.size = length;
        return true;
    }
    case QWIR_VALUE_BYTES: {
        uint64_t length = 0;
        const uint8_t *raw = NULL;
        uint8_t *copy = NULL;
        if (!bin_read_u64(reader, &length)) {
            return false;
        }
        if (length > (uint64_t)SIZE_MAX) {
            (void)bin_error(reader, QWIR_E_CORRUPT, "bytes value length exceeds size_t");
            return false;
        }
        if (!bin_read_raw(reader, (size_t)length, &raw)) {
            return false;
        }
        if (length != 0) {
            copy = (uint8_t *)qwir__alloc(reader->context, (size_t)length, &status);
            if (copy == NULL) {
                reader->status = status;
                (void)qwir__diag(reader->context, status,
                                 "allocation failed while decoding binary bytes");
                return false;
            }
            memcpy(copy, raw, (size_t)length);
        }
        out_value->as.bytes.data = copy;
        out_value->as.bytes.size = (size_t)length;
        return true;
    }
    case QWIR_VALUE_OBJECT_REF:
        return bin_read_u64(reader, &out_value->as.object);
    case QWIR_VALUE_VALUE_REF:
        return bin_read_u64(reader, &out_value->as.value);
    case QWIR_VALUE_BLOCK_REF: {
        uint64_t block = 0;
        uint64_t offset = 0;
        uint64_t length = 0;
        if (!bin_read_u64(reader, &block) || !bin_read_u64(reader, &offset) ||
            !bin_read_u64(reader, &length)) {
            return false;
        }
        out_value->as.block.block = block;
        out_value->as.block.offset = offset;
        out_value->as.block.length = length;
        return true;
    }
    default:
        return bin_error(reader, QWIR_E_CORRUPT, "invalid binary value kind %u",
                         (unsigned int)kind);
    }
}

typedef struct BinOutputChunk {
    uint32_t type;
    uint32_t flags;
    uint64_t id;
    BinBuffer payload;
} BinOutputChunk;

static QwirStatus bin_build_graph(QwirContext *context, const QwirState *state, BinBuffer *out)
{
    QwirStatus status;
    uint32_t index;
    uint32_t inner;

    status = bin_buffer_u64(out, state->revision);
    if (status == QWIR_OK) {
        status = bin_buffer_u64(out, state->next_object_id);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u64(out, state->next_block_id);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u64(out, state->next_value_id);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(out, state->object_count);
    }
    for (index = 0; index < state->object_count && status == QWIR_OK; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        status = bin_buffer_u64(out, object->id);
        if (status == QWIR_OK) {
            status = bin_buffer_cstring(out, object->module);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u8(out, object->symbol != NULL ? 1u : 0u);
        }
        if (status == QWIR_OK && object->symbol != NULL) {
            status = bin_buffer_cstring(out, object->symbol);
        }
        if (status == QWIR_OK) {
            status = bin_write_type(out, object->type);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u32(out, object->property_count);
        }
        for (inner = 0; inner < object->property_count && status == QWIR_OK; inner++) {
            status = bin_buffer_cstring(out, object->properties[inner].key);
            if (status == QWIR_OK) {
                status = bin_write_value(out, &object->properties[inner].value);
            }
        }
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(out, state->edge_count);
    }
    for (index = 0; index < state->edge_count && status == QWIR_OK; index++) {
        const QwirEdgeRecord *edge = &state->edges[index];
        const QwirRelationRecord *relation = qwir__relation_record(context, edge->relation);
        if (relation == NULL) {
            status = qwir__diag(context, QWIR_E_DANGLING,
                                "edge names an undefined relation id %u", edge->relation);
            break;
        }
        status = bin_buffer_cstring(out, relation->name);
        if (status == QWIR_OK) {
            status = bin_buffer_u64(out, edge->source);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u64(out, edge->target);
        }
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(out, state->operation_count);
    }
    for (index = 0; index < state->operation_count && status == QWIR_OK; index++) {
        const QwirOperationRecord *operation = &state->operations[index];
        status = bin_buffer_u64(out, operation->id);
        if (status == QWIR_OK) {
            status = bin_buffer_cstring(out, operation->module);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_cstring(out, operation->name);
        }
        if (status == QWIR_OK) {
            status = bin_write_type(out, operation->result_type);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u32(out, operation->input_count);
        }
        for (inner = 0; inner < operation->input_count && status == QWIR_OK; inner++) {
            status = bin_write_value(out, &operation->inputs[inner]);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u32(out, operation->parameter_count);
        }
        for (inner = 0; inner < operation->parameter_count && status == QWIR_OK; inner++) {
            status = bin_buffer_cstring(out, operation->parameters[inner].key);
            if (status == QWIR_OK) {
                status = bin_write_value(out, &operation->parameters[inner].value);
            }
        }
    }
    return status;
}

static QwirStatus bin_add_output_chunk(QwirContext *context, BinOutputChunk **chunks,
                                       uint32_t *count, uint32_t *capacity, uint32_t type,
                                       uint32_t flags, uint64_t id, BinBuffer *payload)
{
    QwirStatus status;
    uint32_t index;
    status = qwir__reserve_array(context, (void **)chunks, capacity, *count + 1,
                                 sizeof(BinOutputChunk));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while building binary chunks");
    }
    index = *count;
    (*chunks)[index].type = type;
    (*chunks)[index].flags = flags;
    (*chunks)[index].id = id;
    (*chunks)[index].payload = *payload;
    memset(payload, 0, sizeof(*payload));
    (*count)++;
    return QWIR_OK;
}

QwirStatus qwir_binary_encode(QwirContext *context, const QwirSnapshot *snapshot,
                              uint8_t **out_data, size_t *out_size)
{
    BinOutputChunk *chunks = NULL;
    uint32_t chunk_count = 0;
    uint32_t chunk_capacity = 0;
    uint32_t index;
    BinBuffer graph;
    BinBuffer final;
    BinBuffer payload;
    QwirStatus status = QWIR_OK;
    uint64_t total;
    uint64_t offset;
    uint64_t data_start;
    uint32_t required_caps;

    if (out_data != NULL) {
        *out_data = NULL;
    }
    if (out_size != NULL) {
        *out_size = 0;
    }
    if (context == NULL || snapshot == NULL || out_data == NULL || out_size == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to binary_encode");
    }
    if (snapshot->context != context) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "snapshot belongs to a different context");
    }
    memset(&graph, 0, sizeof(graph));
    memset(&final, 0, sizeof(final));
    memset(&payload, 0, sizeof(payload));
    graph.context = context;
    final.context = context;
    payload.context = context;

    status = bin_build_graph(context, &snapshot->state, &graph);
    if (status == QWIR_OK) {
        status = bin_add_output_chunk(context, &chunks, &chunk_count, &chunk_capacity,
                                      BIN_CHUNK_GRAPH, BIN_CHUNK_FLAG_REQUIRED, 0, &graph);
    }
    if (status != QWIR_OK) {
        goto finished;
    }

    for (index = 0; index < snapshot->state.block_count && status == QWIR_OK; index++) {
        const QwirBlockSlot *slot = &snapshot->state.blocks[index];
        memset(&payload, 0, sizeof(payload));
        payload.context = context;
        status = bin_write_type(&payload, slot->block->type);
        if (status == QWIR_OK) {
            status = bin_buffer_append(&payload, slot->block->data, slot->block->size);
        }
        if (status == QWIR_OK) {
            status = bin_add_output_chunk(context, &chunks, &chunk_count, &chunk_capacity,
                                          BIN_CHUNK_BLOCK, BIN_CHUNK_FLAG_REQUIRED,
                                          slot->block->id, &payload);
        }
        if (status != QWIR_OK) {
            qwir__free(context, payload.data);
            memset(&payload, 0, sizeof(payload));
            goto finished;
        }
    }
    for (index = 0; index < snapshot->state.extra_count && status == QWIR_OK; index++) {
        const QwirOpaqueChunk *extra = &snapshot->state.extras[index];
        memset(&payload, 0, sizeof(payload));
        payload.context = context;
        status = bin_buffer_append(&payload, extra->data, extra->size);
        if (status == QWIR_OK) {
            status = bin_add_output_chunk(context, &chunks, &chunk_count, &chunk_capacity,
                                          extra->type, extra->flags, extra->id, &payload);
        }
        if (status != QWIR_OK) {
            qwir__free(context, payload.data);
            memset(&payload, 0, sizeof(payload));
            goto finished;
        }
    }
    if (chunk_count == UINT32_MAX) {
        status = qwir__diag(context, QWIR_E_OVERFLOW, "too many binary chunks");
        goto finished;
    }
    data_start = (uint64_t)BIN_HEADER_SIZE +
                 (uint64_t)chunk_count * (uint64_t)BIN_DIRECTORY_ENTRY_SIZE;
    total = data_start;
    for (index = 0; index < chunk_count; index++) {
        if (chunks[index].payload.size > UINT64_MAX - total) {
            status = qwir__diag(context, QWIR_E_OVERFLOW, "binary file size overflows");
            goto finished;
        }
        total += (uint64_t)chunks[index].payload.size;
    }
    if (total > (uint64_t)SIZE_MAX) {
        status = qwir__diag(context, QWIR_E_OVERFLOW,
                            "binary file is too large for this address space");
        goto finished;
    }
    status = bin_buffer_reserve(&final, (size_t)total);
    if (status == QWIR_OK) {
        status = bin_buffer_append(&final, bin_magic, BIN_MAGIC_SIZE);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u16(&final, (uint16_t)QWIR_BINARY_MAJOR);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u16(&final, (uint16_t)QWIR_BINARY_MINOR);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u16(&final, (uint16_t)BIN_HEADER_SIZE);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u16(&final, 0);
    }
    required_caps = BIN_CAP_BASE | (snapshot->state.block_count != 0 ? BIN_CAP_BLOCKS : 0u);
    if (status == QWIR_OK) {
        status = bin_buffer_u32(&final, required_caps);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(&final, 0);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u64(&final, total);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(&final, chunk_count);
    }
    if (status == QWIR_OK) {
        status = bin_buffer_u32(&final, 0);
    }
    offset = data_start;
    for (index = 0; index < chunk_count && status == QWIR_OK; index++) {
        status = bin_buffer_u32(&final, chunks[index].type);
        if (status == QWIR_OK) {
            status = bin_buffer_u32(&final, chunks[index].flags);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u64(&final, offset);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u64(&final, (uint64_t)chunks[index].payload.size);
        }
        if (status == QWIR_OK) {
            status = bin_buffer_u64(&final, chunks[index].id);
        }
        offset += (uint64_t)chunks[index].payload.size;
    }
    for (index = 0; index < chunk_count && status == QWIR_OK; index++) {
        status = bin_buffer_append(&final, chunks[index].payload.data,
                                   chunks[index].payload.size);
    }
    if (status == QWIR_OK && total != (uint64_t)final.size) {
        status = qwir__diag(context, QWIR_E_CORRUPT,
                            "internal binary encoder produced an inconsistent size");
    }
    if (status == QWIR_OK) {
        *out_data = final.data;
        *out_size = final.size;
        memset(&final, 0, sizeof(final));
    }

finished:
    qwir__free(context, graph.data);
    qwir__free(context, payload.data);
    qwir__free(context, final.data);
    for (index = 0; index < chunk_count; index++) {
        qwir__free(context, chunks[index].payload.data);
    }
    qwir__free(context, chunks);
    return status;
}

static bool bin_slice_to_cstr(BinReader *reader, const uint8_t *slice, uint32_t length,
                              char *destination, size_t capacity)
{
    if ((size_t)length >= capacity) {
        return bin_error(reader, QWIR_E_CORRUPT, "identifier is too long");
    }
    if (length != 0) {
        memcpy(destination, slice, length);
    }
    destination[length] = '\0';
    return true;
}

static const QwirRelationRecord *bin_find_relation(QwirContext *context, const uint8_t *name,
                                                   uint32_t length)
{
    uint32_t index;
    for (index = 0; index < context->relation_count; index++) {
        const QwirRelationRecord *relation = &context->relations[index];
        if (strlen(relation->name) == (size_t)length &&
            memcmp(relation->name, name, (size_t)length) == 0) {
            return relation;
        }
    }
    return NULL;
}

QwirStatus qwir_binary_decode(QwirContext *context, const uint8_t *data, size_t size,
                              QwirSnapshot **out_snapshot)
{
#define BIN_TRY_READ(call, reader_object)                                      \
    do {                                                                       \
        if (!(call)) {                                                         \
            status = (reader_object).status;                                   \
            goto cleanup;                                                      \
        }                                                                      \
    } while (0)

    QwirStatus status = QWIR_OK;
    uint16_t major;
    uint16_t header_size;
    uint16_t header_flags;
    uint32_t required_caps;
    uint32_t optional_caps;
    uint64_t total_size;
    uint32_t chunk_count;
    uint32_t reserved;
    uint64_t directory_bytes;
    uint64_t data_start;
    uint64_t previous_end;
    BinChunkEntry *chunks = NULL;
    BinReader reader;
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirTransaction *transaction = NULL;
    uint32_t index;
    uint32_t inner;
    uint64_t revision = 0;
    uint64_t next_object_id = 0;
    uint64_t next_block_id = 0;
    uint64_t next_value_id = 0;
    uint32_t count = 0;
    uint32_t graph_count = 0;
    uint32_t graph_index = 0;
    uint32_t block_chunk_count = 0;
    uint64_t last_block_id = 0;

    if (out_snapshot != NULL) {
        *out_snapshot = NULL;
    }
    if (context == NULL || data == NULL || out_snapshot == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to binary_decode");
    }
    if (size < (size_t)BIN_HEADER_SIZE) {
        return qwir__diag(context, QWIR_E_TRUNCATED, "binary header is truncated");
    }
    if (memcmp(data, bin_magic, BIN_MAGIC_SIZE) != 0) {
        return qwir__diag(context, QWIR_E_CORRUPT, "invalid binary magic");
    }
    major = bin_load_u16(data + 8);
    if (major != (uint16_t)QWIR_BINARY_MAJOR) {
        return qwir__diag(context, QWIR_E_VERSION,
                          "unsupported QWB major version %u", (unsigned int)major);
    }
    header_size = bin_load_u16(data + 12);
    header_flags = bin_load_u16(data + 14);
    required_caps = bin_load_u32(data + 16);
    optional_caps = bin_load_u32(data + 20);
    (void)optional_caps;
    total_size = bin_load_u64(data + 24);
    chunk_count = bin_load_u32(data + 32);
    reserved = bin_load_u32(data + 36);

    if (header_flags != 0) {
        return qwir__diag(context, QWIR_E_UNSUPPORTED,
                          "binary header uses unknown flags 0x%x", (unsigned int)header_flags);
    }
    if (reserved != 0) {
        return qwir__diag(context, QWIR_E_CORRUPT, "binary header reserved field is not zero");
    }
    if (total_size > (uint64_t)size) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "binary input is shorter than its declared size");
    }
    if (total_size < (uint64_t)size) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "binary input has trailing bytes after the declared file size");
    }
    if (header_size < (uint16_t)BIN_HEADER_SIZE || (uint64_t)header_size > total_size) {
        return qwir__diag(context, QWIR_E_CORRUPT, "invalid binary header size");
    }
    if ((required_caps & ~BIN_SUPPORTED_CAPS) != 0 || (required_caps & BIN_CAP_BASE) == 0) {
        return qwir__diag(context, QWIR_E_UNSUPPORTED,
                          "required binary capabilities 0x%x are not supported",
                          (unsigned int)required_caps);
    }
    directory_bytes = (uint64_t)chunk_count * (uint64_t)BIN_DIRECTORY_ENTRY_SIZE;
    if ((uint64_t)header_size > total_size ||
        directory_bytes > total_size - (uint64_t)header_size) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "binary chunk directory is truncated");
    }
    data_start = (uint64_t)header_size + directory_bytes;
    if (chunk_count != 0) {
        chunks = (BinChunkEntry *)qwir__alloc_zero(context,
                                                   (size_t)chunk_count * sizeof(BinChunkEntry),
                                                   &status);
        if (chunks == NULL) {
            return qwir__diag(context, status,
                              "allocation failed while decoding binary directory");
        }
    }
    previous_end = data_start;
    for (index = 0; index < chunk_count; index++) {
        size_t entry_offset = (size_t)header_size + (size_t)index * BIN_DIRECTORY_ENTRY_SIZE;
        BinChunkEntry *entry = &chunks[index];
        entry->type = bin_load_u32(data + entry_offset);
        entry->flags = bin_load_u32(data + entry_offset + 4);
        entry->offset = bin_load_u64(data + entry_offset + 8);
        entry->length = bin_load_u64(data + entry_offset + 16);
        entry->id = bin_load_u64(data + entry_offset + 24);

        if (entry->type == 0) {
            status = qwir__diag(context, QWIR_E_CORRUPT,
                                "binary chunk %u has reserved type zero", index);
            goto cleanup;
        }
        if ((entry->flags & ~(uint32_t)BIN_CHUNK_FLAG_REQUIRED) != 0) {
            status = qwir__diag(context, QWIR_E_UNSUPPORTED,
                                "binary chunk %u uses unknown flags 0x%x", index,
                                (unsigned int)entry->flags);
            goto cleanup;
        }
        if (entry->offset < data_start || entry->offset < previous_end ||
            entry->offset > total_size || entry->length > total_size - entry->offset) {
            status = qwir__diag(context, QWIR_E_CORRUPT,
                                "binary chunk %u has an out-of-range or overlapping payload",
                                index);
            goto cleanup;
        }
        previous_end = entry->offset + entry->length;
        if (entry->type == BIN_CHUNK_GRAPH) {
            if (entry->id != 0) {
                status = qwir__diag(context, QWIR_E_CORRUPT,
                                    "binary GRAPH chunk must have id zero");
                goto cleanup;
            }
            graph_count++;
            graph_index = index;
        } else if (entry->type == BIN_CHUNK_BLOCK) {
            block_chunk_count++;
            if ((entry->flags & BIN_CHUNK_FLAG_REQUIRED) == 0) {
                /* Known chunks are understood whether or not they are marked
                 * required; required is a forward-compatibility hint for
                 * unknown chunk types. */
            }
        } else if ((entry->flags & BIN_CHUNK_FLAG_REQUIRED) != 0) {
            status = qwir__diag(context, QWIR_E_UNSUPPORTED,
                                "binary chunk %u has unknown required type 0x%x", index,
                                (unsigned int)entry->type);
            goto cleanup;
        }
    }
    if (graph_count != 1) {
        status = qwir__diag(context, QWIR_E_CORRUPT,
                            "binary file must contain exactly one graph chunk");
        goto cleanup;
    }
    if (block_chunk_count != 0 && (required_caps & BIN_CAP_BLOCKS) == 0) {
        status = qwir__diag(context, QWIR_E_CORRUPT,
                            "binary file has block chunks without the BLOCKS capability");
        goto cleanup;
    }

    memset(&reader, 0, sizeof(reader));
    reader.context = context;
    reader.data = data + chunks[graph_index].offset;
    reader.size = (size_t)chunks[graph_index].length;
    reader.absolute_base = chunks[graph_index].offset;
    reader.status = QWIR_OK;
    BIN_TRY_READ(bin_read_u64(&reader, &revision), reader);
    BIN_TRY_READ(bin_read_u64(&reader, &next_object_id), reader);
    BIN_TRY_READ(bin_read_u64(&reader, &next_block_id), reader);
    BIN_TRY_READ(bin_read_u64(&reader, &next_value_id), reader);
    if (revision == 0 || next_object_id == 0 || next_block_id == 0 || next_value_id == 0) {
        (void)bin_error(&reader, QWIR_E_CORRUPT, "graph has zero revision or next id");
        status = reader.status;
        goto cleanup;
    }
    status = qwir_snapshot_create(context, &root);
    if (status != QWIR_OK) {
        goto cleanup;
    }
    status = qwir_txn_begin(context, root, &transaction);
    if (status != QWIR_OK) {
        goto cleanup;
    }
    status = qwir__txn_prepare_import(transaction, revision, next_object_id, next_block_id,
                                      next_value_id);
    if (status != QWIR_OK) {
        status = bin_wrap_transaction_error(&reader, status);
        goto cleanup;
    }
    transaction->state.defer_references = true;

    /* Blocks and opaque chunks are imported before graph properties are read:
       property setters validate block references immediately. */
    for (index = 0; index < chunk_count; index++) {
        BinReader chunk_reader;
        if (chunks[index].type == BIN_CHUNK_GRAPH) {
            continue;
        }
        memset(&chunk_reader, 0, sizeof(chunk_reader));
        chunk_reader.context = context;
        chunk_reader.data = data + chunks[index].offset;
        chunk_reader.size = (size_t)chunks[index].length;
        chunk_reader.absolute_base = chunks[index].offset;
        chunk_reader.status = QWIR_OK;
        if (chunks[index].type == BIN_CHUNK_BLOCK) {
            QwirTypeId block_type = 0;
            const uint8_t *block_data = NULL;
            size_t block_size;
            if (chunks[index].id == 0 || chunks[index].id <= last_block_id) {
                (void)bin_error(&chunk_reader, QWIR_E_CORRUPT,
                                "block chunks need positive strictly increasing ids");
                status = chunk_reader.status;
                goto cleanup;
            }
            if (!bin_read_type(&chunk_reader, &block_type)) {
                status = chunk_reader.status;
                goto cleanup;
            }
            block_data = chunk_reader.data + chunk_reader.position;
            block_size = chunk_reader.size - chunk_reader.position;
            status = qwir__txn_block_import(transaction, chunks[index].id, block_type, block_data,
                                            block_size);
            if (status != QWIR_OK) {
                status = bin_wrap_transaction_error(&chunk_reader, status);
                goto cleanup;
            }
            last_block_id = chunks[index].id;
        } else {
            status = qwir__txn_extra_add(transaction, chunks[index].type, chunks[index].flags,
                                         chunks[index].id, data + chunks[index].offset,
                                         (size_t)chunks[index].length);
            if (status != QWIR_OK) {
                status = bin_wrap_transaction_error(&chunk_reader, status);
                goto cleanup;
            }
        }
    }

    BIN_TRY_READ(bin_read_u32(&reader, &count), reader);
    for (index = 0; index < count; index++) {
        uint64_t object_id = 0;
        const uint8_t *module_data = NULL;
        const uint8_t *symbol_data = NULL;
        uint32_t module_length = 0;
        uint32_t symbol_length = 0;
        uint8_t has_symbol = 0;
        char module[256];
        char symbol[256];
        QwirTypeId type = 0;
        uint32_t property_count = 0;
        QwirValue value;

        BIN_TRY_READ(bin_read_u64(&reader, &object_id), reader);
        BIN_TRY_READ(bin_read_string(&reader, &module_data, &module_length), reader);
        BIN_TRY_READ(bin_read_u8(&reader, &has_symbol), reader);
        if (has_symbol > 1u) {
            (void)bin_error(&reader, QWIR_E_CORRUPT, "invalid has-symbol marker");
            status = reader.status;
            goto cleanup;
        }
        if (has_symbol != 0) {
            BIN_TRY_READ(bin_read_string(&reader, &symbol_data, &symbol_length), reader);
        }
        BIN_TRY_READ(bin_read_type(&reader, &type), reader);
        if (!bin_slice_to_cstr(&reader, module_data, module_length, module, sizeof(module)) ||
            (has_symbol != 0 &&
             !bin_slice_to_cstr(&reader, symbol_data, symbol_length, symbol, sizeof(symbol)))) {
            status = reader.status;
            goto cleanup;
        }
        status = qwir__txn_add_object_with_id(transaction, object_id, type, module,
                                              has_symbol != 0 ? symbol : NULL);
        if (status != QWIR_OK) {
            status = bin_wrap_transaction_error(&reader, status);
            goto cleanup;
        }
        BIN_TRY_READ(bin_read_u32(&reader, &property_count), reader);
        for (inner = 0; inner < property_count; inner++) {
            const uint8_t *key_data = NULL;
            uint32_t key_length = 0;
            char key[256];
            BIN_TRY_READ(bin_read_string(&reader, &key_data, &key_length), reader);
            if (!bin_slice_to_cstr(&reader, key_data, key_length, key, sizeof(key))) {
                status = reader.status;
                goto cleanup;
            }
            if (!bin_read_value(&reader, &value)) {
                status = reader.status;
                goto cleanup;
            }
            status = qwir_txn_set_property(transaction, object_id, key, &value);
            qwir__value_clear(context, &value);
            if (status != QWIR_OK) {
                status = bin_wrap_transaction_error(&reader, status);
                goto cleanup;
            }
        }
    }

    BIN_TRY_READ(bin_read_u32(&reader, &count), reader);
    for (index = 0; index < count; index++) {
        const uint8_t *relation_data = NULL;
        uint32_t relation_length = 0;
        uint64_t source = 0;
        uint64_t target = 0;
        const QwirRelationRecord *relation;
        BIN_TRY_READ(bin_read_string(&reader, &relation_data, &relation_length), reader);
        BIN_TRY_READ(bin_read_u64(&reader, &source), reader);
        BIN_TRY_READ(bin_read_u64(&reader, &target), reader);
        relation = bin_find_relation(context, relation_data, relation_length);
        if (relation == NULL) {
            (void)bin_error(&reader, QWIR_E_UNSUPPORTED,
                            "binary relation is not registered on this context");
            status = reader.status;
            goto cleanup;
        }
        status = qwir_txn_link(transaction, relation->id, source, target);
        if (status != QWIR_OK) {
            status = bin_wrap_transaction_error(&reader, status);
            goto cleanup;
        }
    }

    BIN_TRY_READ(bin_read_u32(&reader, &count), reader);
    for (index = 0; index < count; index++) {
        uint64_t operation_id = 0;
        const uint8_t *module_data = NULL;
        uint32_t module_length = 0;
        const uint8_t *name_data;
        uint32_t name_length = 0;
        char module[256];
        char name[256];
        QwirTypeId result_type = 0;
        uint32_t input_count = 0;
        uint32_t parameter_count = 0;
        const QwirOperationRecord *operation;

        BIN_TRY_READ(bin_read_u64(&reader, &operation_id), reader);
        BIN_TRY_READ(bin_read_string(&reader, &module_data, &module_length), reader);
        BIN_TRY_READ(bin_read_string(&reader, &name_data, &name_length), reader);
        BIN_TRY_READ(bin_read_type(&reader, &result_type), reader);
        if (!bin_slice_to_cstr(&reader, module_data, module_length, module, sizeof(module)) ||
            !bin_slice_to_cstr(&reader, name_data, name_length, name, sizeof(name))) {
            status = reader.status;
            goto cleanup;
        }
        status = qwir__txn_add_operation_with_id(transaction, operation_id, module, name,
                                                 result_type);
        if (status != QWIR_OK) {
            status = bin_wrap_transaction_error(&reader, status);
            goto cleanup;
        }
        BIN_TRY_READ(bin_read_u32(&reader, &input_count), reader);
        for (inner = 0; inner < input_count; inner++) {
            QwirValue argument;
            if (!bin_read_value(&reader, &argument)) {
                status = reader.status;
                goto cleanup;
            }
            status = qwir_txn_operation_add_input(transaction, operation_id, &argument);
            qwir__value_clear(context, &argument);
            if (status != QWIR_OK) {
                status = bin_wrap_transaction_error(&reader, status);
                goto cleanup;
            }
        }
        BIN_TRY_READ(bin_read_u32(&reader, &parameter_count), reader);
        operation = qwir__operation_find(&transaction->state, operation_id, NULL);
        if (operation == NULL) {
            (void)bin_error(&reader, QWIR_E_CORRUPT, "decoded operation vanished");
            status = reader.status;
            goto cleanup;
        }
        for (inner = 0; inner < parameter_count; inner++) {
            const uint8_t *key_data = NULL;
            uint32_t key_length = 0;
            char key[256];
            uint32_t existing = 0;
            QwirValue argument;
            BIN_TRY_READ(bin_read_string(&reader, &key_data, &key_length), reader);
            if (!bin_slice_to_cstr(&reader, key_data, key_length, key, sizeof(key))) {
                status = reader.status;
                goto cleanup;
            }
            for (existing = 0; existing < operation->parameter_count; existing++) {
                if (strcmp(operation->parameters[existing].key, key) == 0) {
                    (void)bin_error(&reader, QWIR_E_CORRUPT,
                                    "binary operation has a duplicate parameter");
                    status = reader.status;
                    goto cleanup;
                }
            }
            if (!bin_read_value(&reader, &argument)) {
                status = reader.status;
                goto cleanup;
            }
            status = qwir_txn_operation_set_parameter(transaction, operation_id, key, &argument);
            qwir__value_clear(context, &argument);
            if (status != QWIR_OK) {
                status = bin_wrap_transaction_error(&reader, status);
                goto cleanup;
            }
        }
    }
    if (reader.position != reader.size) {
        (void)bin_error(&reader, QWIR_E_CORRUPT, "graph chunk has trailing bytes");
        status = reader.status;
        goto cleanup;
    }

    {
        QwirTransaction *committing = transaction;
        transaction = NULL;
        status = qwir_txn_commit(committing, &snapshot);
    }
    if (status != QWIR_OK) {
        goto cleanup;
    }
    *out_snapshot = snapshot;
    snapshot = NULL;

cleanup:
    if (transaction != NULL) {
        qwir_txn_release(transaction);
    }
    qwir_snapshot_release(root);
    qwir_snapshot_release(snapshot);
    qwir__free(context, chunks);
    return status;
#undef BIN_TRY_READ
}

void qwir_binary_free(QwirContext *context, uint8_t *data)
{
    if (context != NULL) {
        qwir__free(context, data);
    }
}
