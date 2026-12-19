#include "ir_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static QwirStatus qwir_fail(QwirContext *context, QwirStatus status, QwirObjectId object,
                            QwirValueId value, const char *format, ...)
{
    if (context == NULL) {
        return status;
    }
    context->diagnostic.code = status;
    context->diagnostic.offset = 0;
    context->diagnostic.line = 0;
    context->diagnostic.column = 0;
    context->diagnostic.object = object;
    context->diagnostic.value = value;
    context->diagnostic.message = context->diagnostic_message;
    context->diagnostic_message[0] = '\0';
    if (format != NULL) {
        va_list arguments;
        va_start(arguments, format);
        (void)vsnprintf(context->diagnostic_message, sizeof(context->diagnostic_message),
                         format, arguments);
        va_end(arguments);
        context->diagnostic_message[sizeof(context->diagnostic_message) - 1] = '\0';
    }
    return status;
}

static QwirStatus qwir_scalar_type_mismatch(QwirContext *context, QwirObjectId object,
                                            QwirValueId value, const char *message)
{
    return qwir_fail(context, QWIR_E_TYPE_MISMATCH, object, value, "%s", message);
}

static bool qwir_valid_scalar_kind(QwirValueKind kind, QwirTypeId type)
{
    return ((kind == QWIR_VALUE_BOOL && type == (QwirTypeId)QWIR_TYPE_BOOL) ||
            (kind == QWIR_VALUE_INT && type == (QwirTypeId)QWIR_TYPE_INT) ||
            (kind == QWIR_VALUE_FLOAT && type == (QwirTypeId)QWIR_TYPE_FLOAT) ||
            (kind == QWIR_VALUE_STRING && type == (QwirTypeId)QWIR_TYPE_STRING) ||
            (kind == QWIR_VALUE_BYTES && type == (QwirTypeId)QWIR_TYPE_BYTES) ||
            (kind == QWIR_VALUE_LENGTH && type == (QwirTypeId)QWIR_TYPE_LENGTH) ||
            (kind == QWIR_VALUE_PIXELS && type == (QwirTypeId)QWIR_TYPE_PIXELS) ||
            (kind == QWIR_VALUE_ANGLE && type == (QwirTypeId)QWIR_TYPE_ANGLE) ||
            (kind == QWIR_VALUE_DURATION && type == (QwirTypeId)QWIR_TYPE_DURATION));
}

QwirStatus qwir__check_value(QwirContext *context, const QwirState *state,
                             const QwirValue *value, QwirObjectId owner_object,
                             QwirValueId owner_value)
{
    if (!qwir__type_valid(context, value->type)) {
        return qwir_fail(context, QWIR_E_TYPE_MISMATCH, owner_object, owner_value,
                         "value names an unknown type %u", value->type);
    }
    switch (value->kind) {
    case QWIR_VALUE_BOOL:
    case QWIR_VALUE_INT:
    case QWIR_VALUE_FLOAT:
    case QWIR_VALUE_STRING:
    case QWIR_VALUE_BYTES:
    case QWIR_VALUE_LENGTH:
    case QWIR_VALUE_PIXELS:
    case QWIR_VALUE_ANGLE:
    case QWIR_VALUE_DURATION:
        if (!qwir_valid_scalar_kind(value->kind, value->type)) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "scalar value kind does not match its type");
        }
        if (value->kind == QWIR_VALUE_FLOAT || value->kind == QWIR_VALUE_LENGTH ||
            value->kind == QWIR_VALUE_PIXELS || value->kind == QWIR_VALUE_ANGLE ||
            value->kind == QWIR_VALUE_DURATION) {
            if (!qwir__finite(value->as.number)) {
                return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, owner_object, owner_value,
                                 "numeric value must be finite");
            }
        } else if (value->kind == QWIR_VALUE_STRING) {
            if (value->as.string.size != 0 && value->as.string.data == NULL) {
                return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, owner_object, owner_value,
                                 "string value has a null data pointer");
            }
            if (!qwir__utf8_valid((const uint8_t *)value->as.string.data,
                                  value->as.string.size)) {
                return qwir_fail(context, QWIR_E_INVALID_UTF8, owner_object, owner_value,
                                 "string value is not valid UTF-8");
            }
        } else if (value->kind == QWIR_VALUE_BYTES &&
                   value->as.bytes.size != 0 && value->as.bytes.data == NULL) {
            return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, owner_object, owner_value,
                             "bytes value has a null data pointer");
        }
        return QWIR_OK;
    case QWIR_VALUE_OBJECT_REF: {
        const QwirObjectRecord *target;
        if (qwir__builtin_name(value->type) != NULL) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "an object reference needs a custom type");
        }
        if (state->defer_references) {
            return QWIR_OK;
        }
        target = qwir__object_find(state, value->as.object, NULL);
        if (target == NULL) {
            return qwir_fail(context, QWIR_E_DANGLING, owner_object, owner_value,
                             "reference to missing object %llu",
                             (unsigned long long)value->as.object);
        }
        if (target->type != value->type) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "object reference type does not match its target");
        }
        return QWIR_OK;
    }
    case QWIR_VALUE_VALUE_REF: {
        const QwirOperationRecord *target;
        if (state->defer_references) {
            return QWIR_OK;
        }
        target = qwir__operation_find(state, value->as.value, NULL);
        if (target == NULL) {
            return qwir_fail(context, QWIR_E_DANGLING, owner_object, owner_value,
                             "reference to missing operation value %llu",
                             (unsigned long long)value->as.value);
        }
        if (target->result_type != value->type) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "operation value reference type mismatch");
        }
        return QWIR_OK;
    }
    case QWIR_VALUE_BLOCK_REF: {
        const QwirBlockSlot *slot;
        if (!qwir__type_is_block_capable(context, value->type)) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "this type cannot be carried by a block");
        }
        if (state->defer_references) {
            return QWIR_OK;
        }
        slot = qwir__block_slot_find(state, value->as.block.block, NULL);
        if (slot == NULL) {
            return qwir_fail(context, QWIR_E_DANGLING, owner_object, owner_value,
                             "reference to missing block %llu",
                             (unsigned long long)value->as.block.block);
        }
        if (slot->block->type != value->type) {
            return qwir_scalar_type_mismatch(context, owner_object, owner_value,
                                             "block reference type does not match its block");
        }
        if (value->as.block.offset > (uint64_t)slot->block->size ||
            value->as.block.length > (uint64_t)slot->block->size - value->as.block.offset) {
            return qwir_fail(context, QWIR_E_DANGLING, owner_object, owner_value,
                             "block range [%llu, +%llu) is outside block of %zu bytes",
                             (unsigned long long)value->as.block.offset,
                             (unsigned long long)value->as.block.length, slot->block->size);
        }
        return QWIR_OK;
    }
    default:
        return qwir_fail(context, QWIR_E_TYPE_MISMATCH, owner_object, owner_value,
                         "unknown value kind %u", (unsigned int)value->kind);
    }
}

static bool qwir_scalar_decl_kind(QwirValueKind kind, QwirTypeId type)
{
    return qwir_valid_scalar_kind(kind, type);
}

static QwirStatus qwir_validate_property_type(QwirContext *context, const QwirValue *value,
                                              QwirTypeId declared, QwirObjectId object,
                                              QwirValueId owner_value)
{
    if (value->type != declared) {
        return qwir_scalar_type_mismatch(context, object, owner_value,
                                         "property value type does not match its declaration");
    }
    if (declared == (QwirTypeId)QWIR_TYPE_BYTES && value->kind == QWIR_VALUE_BLOCK_REF) {
        return QWIR_OK;
    }
    if (qwir__builtin_name(declared) != NULL && !qwir_scalar_decl_kind(value->kind, declared)) {
        return qwir_scalar_type_mismatch(context, object, owner_value,
                                         "property kind does not match its scalar type");
    }
    return QWIR_OK;
}

static QwirStatus qwir_validate_acyclic_relations(QwirContext *context, const QwirState *state,
                                                  const QwirRelationRecord *relation)
{
    uint32_t total;
    uint32_t *storage = NULL;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t processed = 0;
    uint32_t index;
    uint32_t edge;
    QwirStatus status = QWIR_OK;

    if ((relation->flags & QWIR_RELATION_ACYCLIC) == 0 || state->object_count == 0) {
        return QWIR_OK;
    }
    total = state->object_count;
    if (total > UINT32_MAX / (2u * sizeof(uint32_t))) {
        return qwir_fail(context, QWIR_E_OVERFLOW, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "object count is too large for cycle validation");
    }
    storage = (uint32_t *)qwir__alloc_zero(context, (size_t)total * 2 * sizeof(uint32_t), &status);
    if (storage == NULL) {
        return qwir_fail(context, status, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "allocation failed during cycle validation");
    }
    indegree = storage;
    queue = storage + total;
    for (edge = 0; edge < state->edge_count; edge++) {
        const QwirEdgeRecord *record = &state->edges[edge];
        uint32_t target_index;
        if (record->relation != relation->id) {
            continue;
        }
        if (!qwir__object_find(state, record->target, &target_index)) {
            qwir__free(context, storage);
            return qwir_fail(context, QWIR_E_DANGLING, record->target, QWIR_VALUE_ID_NONE,
                             "acyclic relation '%s' references a missing target",
                             relation->name);
        }
        indegree[target_index]++;
    }
    for (index = 0; index < total; index++) {
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t source_index = queue[queue_begin++];
        QwirObjectId source_id = state->objects[source_index].id;
        processed++;
        for (edge = 0; edge < state->edge_count; edge++) {
            const QwirEdgeRecord *record = &state->edges[edge];
            uint32_t target_index;
            if (record->relation != relation->id || record->source != source_id) {
                continue;
            }
            if (!qwir__object_find(state, record->target, &target_index)) {
                continue;
            }
            if (indegree[target_index] > 0) {
                indegree[target_index]--;
                if (indegree[target_index] == 0) {
                    queue[queue_end++] = target_index;
                }
            }
        }
    }
    qwir__free(context, storage);
    if (processed != total) {
        return qwir_fail(context, QWIR_E_CYCLE, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "relation '%s' is declared acyclic but contains a cycle", relation->name);
    }
    return QWIR_OK;
}

static QwirStatus qwir_validate_operation_cycles(QwirContext *context, const QwirState *state)
{
    uint32_t total = state->operation_count;
    uint32_t *storage = NULL;
    uint32_t *indegree;
    uint32_t *queue;
    uint32_t queue_begin = 0;
    uint32_t queue_end = 0;
    uint32_t processed = 0;
    uint32_t index;
    uint32_t inner;
    QwirStatus status;

    if (total == 0) {
        return QWIR_OK;
    }
    if (total > UINT32_MAX / (2u * sizeof(uint32_t))) {
        return qwir_fail(context, QWIR_E_OVERFLOW, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "operation count is too large for dependency validation");
    }
    storage = (uint32_t *)qwir__alloc_zero(context, (size_t)total * 2 * sizeof(uint32_t), &status);
    if (storage == NULL) {
        return qwir_fail(context, status, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "allocation failed during operation dependency validation");
    }
    indegree = storage;
    queue = storage + total;
    for (index = 0; index < total; index++) {
        const QwirOperationRecord *operation = &state->operations[index];
        for (inner = 0; inner < operation->input_count + operation->parameter_count; inner++) {
            const QwirValue *value = inner < operation->input_count
                                         ? &operation->inputs[inner]
                                         : &operation->parameters[inner - operation->input_count].value;
            uint32_t dependency_index;
            if (value->kind != QWIR_VALUE_VALUE_REF) {
                continue;
            }
            if (value->as.value == operation->id) {
                qwir__free(context, storage);
                return qwir_fail(context, QWIR_E_CYCLE, QWIR_OBJECT_ID_NONE, operation->id,
                                 "operation value %llu depends on itself",
                                 (unsigned long long)operation->id);
            }
            if (!qwir__operation_find(state, value->as.value, &dependency_index)) {
                qwir__free(context, storage);
                return qwir_fail(context, QWIR_E_DANGLING, QWIR_OBJECT_ID_NONE, operation->id,
                                 "operation value %llu depends on missing value %llu",
                                 (unsigned long long)operation->id,
                                 (unsigned long long)value->as.value);
            }
            if (indegree[index] == UINT32_MAX) {
                qwir__free(context, storage);
                return qwir_fail(context, QWIR_E_OVERFLOW, QWIR_OBJECT_ID_NONE, operation->id,
                                 "too many operation dependencies");
            }
            indegree[index]++;
        }
    }
    for (index = 0; index < total; index++) {
        if (indegree[index] == 0) {
            queue[queue_end++] = index;
        }
    }
    while (queue_begin < queue_end) {
        uint32_t current = queue[queue_begin++];
        QwirValueId current_id = state->operations[current].id;
        processed++;
        for (index = 0; index < total; index++) {
            const QwirOperationRecord *operation = &state->operations[index];
            for (inner = 0; inner < operation->input_count + operation->parameter_count; inner++) {
                const QwirValue *value = inner < operation->input_count
                                             ? &operation->inputs[inner]
                                             : &operation->parameters[inner - operation->input_count].value;
                uint32_t dependency_index;
                if (value->kind != QWIR_VALUE_VALUE_REF || value->as.value != current_id ||
                    !qwir__operation_find(state, value->as.value, &dependency_index) ||
                    dependency_index != current) {
                    continue;
                }
                if (indegree[index] > 0) {
                    indegree[index]--;
                    if (indegree[index] == 0) {
                        queue[queue_end++] = index;
                    }
                }
            }
        }
    }
    qwir__free(context, storage);
    if (processed != total) {
        return qwir_fail(context, QWIR_E_CYCLE, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "operation value dependency graph contains a cycle");
    }
    return QWIR_OK;
}

QwirStatus qwir__validate_state(QwirContext *context, const QwirState *state)
{
    QwirStatus status;
    uint32_t index;
    uint32_t inner;
    uint32_t other;

    if (context == NULL || state == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (state->revision == 0) {
        return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "revision must be non-zero");
    }
    if (state->next_object_id == 0 || state->next_block_id == 0 || state->next_value_id == 0) {
        return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                         "next id counters must be non-zero");
    }

    for (index = 0; index < state->object_count; index++) {
        const QwirObjectRecord *object = &state->objects[index];
        const QwirTypeRecord *type;
        if (object->id == 0 || object->id >= state->next_object_id ||
            (index != 0 && object->id <= state->objects[index - 1].id)) {
            return qwir_fail(context, QWIR_E_CORRUPT, object->id, QWIR_VALUE_ID_NONE,
                             "object ids are not strictly increasing below next_object_id");
        }
        type = qwir__type_record(context, object->type);
        if (type == NULL) {
            return qwir_fail(context, QWIR_E_TYPE_MISMATCH, object->id, QWIR_VALUE_ID_NONE,
                             "object %llu doesn't have a registered custom type",
                             (unsigned long long)object->id);
        }
        if (!qwir__ident_dots(object->module, strlen(object->module), 1, 0)) {
            return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, object->id, QWIR_VALUE_ID_NONE,
                             "object %llu has an invalid module name",
                             (unsigned long long)object->id);
        }
        if (object->symbol != NULL) {
            if (!qwir__ident_dots(object->symbol, strlen(object->symbol), 1, 1)) {
                return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, object->id, QWIR_VALUE_ID_NONE,
                                 "object %llu has an invalid symbol",
                                 (unsigned long long)object->id);
            }
            for (other = 0; other < index; other++) {
                const QwirObjectRecord *previous = &state->objects[other];
                if (previous->symbol != NULL && strcmp(previous->module, object->module) == 0 &&
                    strcmp(previous->symbol, object->symbol) == 0) {
                    return qwir_fail(context, QWIR_E_DUPLICATE, object->id, QWIR_VALUE_ID_NONE,
                                     "symbol @%s is duplicated in module %s", object->symbol,
                                     object->module);
                }
            }
        }
        for (inner = 0; inner < object->property_count; inner++) {
            const QwirPropertySlot *property = &object->properties[inner];
            const QwirPropertyRecord *declaration;
            if (!qwir__ident_dots(property->key, strlen(property->key), 1, 1)) {
                return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, object->id, QWIR_VALUE_ID_NONE,
                                 "object %llu has an invalid property name",
                                 (unsigned long long)object->id);
            }
            for (other = 0; other < inner; other++) {
                if (strcmp(object->properties[other].key, property->key) == 0) {
                    return qwir_fail(context, QWIR_E_DUPLICATE, object->id, QWIR_VALUE_ID_NONE,
                                     "object %llu has duplicate property '%s'",
                                     (unsigned long long)object->id, property->key);
                }
            }
            declaration = qwir__property_decl(type, property->key);
            if (declaration == NULL) {
                return qwir_fail(context, QWIR_E_NOT_FOUND, object->id, QWIR_VALUE_ID_NONE,
                                 "type %s:%s@%u does not declare property '%s'",
                                 type->namespace_name, type->name, type->version, property->key);
            }
            status = qwir__check_value(context, state, &property->value, object->id,
                                         QWIR_VALUE_ID_NONE);
            if (status != QWIR_OK) {
                return status;
            }
            status = qwir_validate_property_type(context, &property->value, declaration->type,
                                                 object->id, QWIR_VALUE_ID_NONE);
            if (status != QWIR_OK) {
                return status;
            }
        }
        for (inner = 0; inner < type->property_count; inner++) {
            const QwirPropertyRecord *declaration = &type->properties[inner];
            if ((declaration->flags & QWIR_PROPERTY_REQUIRED) != 0 &&
                qwir__property_slot_find_const(object, declaration->name, NULL) == NULL) {
                return qwir_fail(context, QWIR_E_NOT_FOUND, object->id, QWIR_VALUE_ID_NONE,
                                 "object %llu is missing required property '%s'",
                                 (unsigned long long)object->id, declaration->name);
            }
        }
    }

    for (index = 0; index < state->edge_count; index++) {
        const QwirEdgeRecord *edge = &state->edges[index];
        const QwirRelationRecord *relation = qwir__relation_record(context, edge->relation);
        const QwirObjectRecord *source;
        const QwirObjectRecord *target;
        if (relation == NULL) {
            return qwir_fail(context, QWIR_E_TYPE_MISMATCH, edge->source, QWIR_VALUE_ID_NONE,
                             "edge names unknown relation %u", edge->relation);
        }
        source = qwir__object_find(state, edge->source, NULL);
        target = qwir__object_find(state, edge->target, NULL);
        if (source == NULL || target == NULL) {
            return qwir_fail(context, QWIR_E_DANGLING, source == NULL ? edge->source : edge->target,
                             QWIR_VALUE_ID_NONE, "relation '%s' has a missing endpoint",
                             relation->name);
        }
        if (source->type != relation->source_type || target->type != relation->target_type) {
            return qwir_fail(context, QWIR_E_TYPE_MISMATCH, edge->source, QWIR_VALUE_ID_NONE,
                             "relation '%s' endpoint type mismatch", relation->name);
        }
        for (other = 0; other < index; other++) {
            const QwirEdgeRecord *previous = &state->edges[other];
            if (previous->relation == edge->relation && previous->source == edge->source &&
                previous->target == edge->target) {
                return qwir_fail(context, QWIR_E_DUPLICATE, edge->source, QWIR_VALUE_ID_NONE,
                                 "duplicate edge for relation '%s'", relation->name);
            }
        }
    }
    for (index = 0; index < context->relation_count; index++) {
        status = qwir_validate_acyclic_relations(context, state, &context->relations[index]);
        if (status != QWIR_OK) {
            return status;
        }
    }

    for (index = 0; index < state->operation_count; index++) {
        const QwirOperationRecord *operation = &state->operations[index];
        if (operation->id == 0 || operation->id >= state->next_value_id ||
            (index != 0 && operation->id <= state->operations[index - 1].id)) {
            return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, operation->id,
                             "operation ids are not strictly increasing below next_value_id");
        }
        if (!qwir__ident_dots(operation->module, strlen(operation->module), 1, 0) ||
            !qwir__ident_dots(operation->name, strlen(operation->name), 2, 0)) {
            return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, QWIR_OBJECT_ID_NONE, operation->id,
                             "operation has an invalid module or qualified name");
        }
        if (!qwir__type_valid(context, operation->result_type)) {
            return qwir_fail(context, QWIR_E_TYPE_MISMATCH, QWIR_OBJECT_ID_NONE, operation->id,
                             "operation result names an unknown type");
        }
        for (inner = 0; inner < operation->input_count; inner++) {
            status = qwir__check_value(context, state, &operation->inputs[inner],
                                         QWIR_OBJECT_ID_NONE, operation->id);
            if (status != QWIR_OK) {
                return status;
            }
        }
        for (inner = 0; inner < operation->parameter_count; inner++) {
            const QwirParameterSlot *parameter = &operation->parameters[inner];
            if (!qwir__ident_dots(parameter->key, strlen(parameter->key), 1, 1)) {
                return qwir_fail(context, QWIR_E_INVALID_ARGUMENT, QWIR_OBJECT_ID_NONE,
                                 operation->id, "operation parameter has an invalid name");
            }
            for (other = 0; other < inner; other++) {
                if (strcmp(operation->parameters[other].key, parameter->key) == 0) {
                    return qwir_fail(context, QWIR_E_DUPLICATE, QWIR_OBJECT_ID_NONE, operation->id,
                                     "operation parameter '%s' is duplicated", parameter->key);
                }
            }
            status = qwir__check_value(context, state, &parameter->value, QWIR_OBJECT_ID_NONE,
                                         operation->id);
            if (status != QWIR_OK) {
                return status;
            }
        }
    }
    status = qwir_validate_operation_cycles(context, state);
    if (status != QWIR_OK) {
        return status;
    }

    for (index = 0; index < state->block_count; index++) {
        const QwirBlockSlot *slot = &state->blocks[index];
        if (slot->block == NULL || slot->block->id == 0 ||
            slot->block->id >= state->next_block_id ||
            (index != 0 && slot->block->id <= state->blocks[index - 1].block->id)) {
            return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                             "block ids are not strictly increasing below next_block_id");
        }
        if (!qwir__type_is_block_capable(context, slot->block->type)) {
            return qwir_fail(context, QWIR_E_TYPE_MISMATCH, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                             "block %llu has a type that cannot be carried by a block",
                             (unsigned long long)slot->block->id);
        }
        if (slot->origin > (uint8_t)QWIR_BLOCK_ORIGIN_COPIED) {
            return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                             "block %llu has an invalid origin tag",
                             (unsigned long long)slot->block->id);
        }
        if (slot->block->size != 0 && slot->block->data == NULL) {
            return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                             "block %llu has a null payload", (unsigned long long)slot->block->id);
        }
    }
    for (index = 0; index < state->extra_count; index++) {
        const QwirOpaqueChunk *extra = &state->extras[index];
        if (extra->size != 0 && extra->data == NULL) {
            return qwir_fail(context, QWIR_E_CORRUPT, QWIR_OBJECT_ID_NONE, QWIR_VALUE_ID_NONE,
                             "opaque chunk has a null payload");
        }
    }
    return QWIR_OK;
}
