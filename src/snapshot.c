#include "ir_internal.h"

#include <string.h>

static bool qwir_state_id_search(const void *records, uint32_t count, size_t stride,
                                 size_t id_offset, uint64_t wanted, uint32_t *out_index)
{
    uint32_t low = 0;
    uint32_t high = count;
    const unsigned char *bytes = (const unsigned char *)records;

    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        uint64_t candidate;
        memcpy(&candidate, bytes + (size_t)middle * stride + id_offset, sizeof(candidate));
        if (candidate < wanted) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (out_index != NULL) {
        *out_index = low;
    }
    if (low < count) {
        uint64_t candidate;
        memcpy(&candidate, bytes + (size_t)low * stride + id_offset, sizeof(candidate));
        if (candidate == wanted) {
            return true;
        }
    }
    return false;
}

const QwirObjectRecord *qwir__object_find(const QwirState *state, QwirObjectId object,
                                          uint32_t *out_index)
{
    uint32_t index;
    if (state == NULL ||
        !qwir_state_id_search(state->objects, state->object_count, sizeof(QwirObjectRecord),
                              offsetof(QwirObjectRecord, id), object, &index)) {
        return NULL;
    }
    if (out_index != NULL) {
        *out_index = index;
    }
    return &state->objects[index];
}

QwirObjectRecord *qwir__object_find_mut(QwirState *state, QwirObjectId object, uint32_t *out_index)
{
    return (QwirObjectRecord *)qwir__object_find(state, object, out_index);
}

const QwirOperationRecord *qwir__operation_find(const QwirState *state, QwirValueId value,
                                                uint32_t *out_index)
{
    uint32_t index;
    if (state == NULL ||
        !qwir_state_id_search(state->operations, state->operation_count,
                              sizeof(QwirOperationRecord), offsetof(QwirOperationRecord, id),
                              value, &index)) {
        return NULL;
    }
    if (out_index != NULL) {
        *out_index = index;
    }
    return &state->operations[index];
}

QwirOperationRecord *qwir__operation_find_mut(QwirState *state, QwirValueId value,
                                              uint32_t *out_index)
{
    return (QwirOperationRecord *)qwir__operation_find(state, value, out_index);
}

const QwirBlockSlot *qwir__block_slot_find(const QwirState *state, QwirBlockId block,
                                           uint32_t *out_index)
{
    uint32_t low = 0;
    uint32_t high;
    if (state == NULL) {
        return NULL;
    }
    high = state->block_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (state->blocks[middle].block->id < block) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (out_index != NULL) {
        *out_index = low;
    }
    if (low < state->block_count && state->blocks[low].block->id == block) {
        return &state->blocks[low];
    }
    return NULL;
}

QwirBlockSlot *qwir__block_slot_find_mut(QwirState *state, QwirBlockId block, uint32_t *out_index)
{
    return (QwirBlockSlot *)qwir__block_slot_find(state, block, out_index);
}

QwirPropertySlot *qwir__property_slot_find(QwirObjectRecord *object, const char *key,
                                            uint32_t *out_index)
{
    uint32_t index;
    if (object == NULL || key == NULL) {
        return NULL;
    }
    for (index = 0; index < object->property_count; index++) {
        if (strcmp(object->properties[index].key, key) == 0) {
            if (out_index != NULL) {
                *out_index = index;
            }
            return &object->properties[index];
        }
    }
    if (out_index != NULL) {
        *out_index = object->property_count;
    }
    return NULL;
}

const QwirPropertySlot *qwir__property_slot_find_const(const QwirObjectRecord *object,
                                                       const char *key, uint32_t *out_index)
{
    return qwir__property_slot_find((QwirObjectRecord *)object, key, out_index);
}

void qwir__value_clear(QwirContext *context, QwirValue *value)
{
    if (value == NULL) {
        return;
    }
    if (value->kind == QWIR_VALUE_STRING && value->as.string.data != NULL) {
        qwir__free(context, (void *)value->as.string.data);
    } else if (value->kind == QWIR_VALUE_BYTES && value->as.bytes.data != NULL) {
        qwir__free(context, (void *)value->as.bytes.data);
    }
    memset(value, 0, sizeof(*value));
}

QwirStatus qwir__value_copy(QwirContext *context, QwirValue *destination, const QwirValue *source)
{
    QwirStatus status;
    char *string_copy;
    uint8_t *bytes_copy;

    if (context == NULL || destination == NULL || source == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *destination = *source;
    if (source->kind == QWIR_VALUE_STRING) {
        if (source->as.string.size == 0) {
            destination->as.string.data = NULL;
            return QWIR_OK;
        }
        if (source->as.string.data == NULL) {
            destination->as.string.data = NULL;
            return QWIR_E_INVALID_ARGUMENT;
        }
        string_copy = qwir__strndup(context, source->as.string.data, source->as.string.size, &status);
        if (string_copy == NULL) {
            memset(destination, 0, sizeof(*destination));
            return status;
        }
        destination->as.string.data = string_copy;
        destination->as.string.size = source->as.string.size;
    } else if (source->kind == QWIR_VALUE_BYTES) {
        if (source->as.bytes.size == 0) {
            destination->as.bytes.data = NULL;
            return QWIR_OK;
        }
        if (source->as.bytes.data == NULL) {
            destination->as.bytes.data = NULL;
            return QWIR_E_INVALID_ARGUMENT;
        }
        bytes_copy = (uint8_t *)qwir__alloc(context, source->as.bytes.size, &status);
        if (bytes_copy == NULL) {
            memset(destination, 0, sizeof(*destination));
            return status;
        }
        memcpy(bytes_copy, source->as.bytes.data, source->as.bytes.size);
        destination->as.bytes.data = bytes_copy;
    }
    return QWIR_OK;
}

void qwir__block_retain(QwirBlock *block)
{
    if (block != NULL) {
        (void)atomic_fetch_add(&block->references, 1u);
    }
}

void qwir__block_release(QwirContext *context, QwirBlock *block)
{
    if (block == NULL) {
        return;
    }
    if (atomic_fetch_sub(&block->references, 1u) == 1u) {
        qwir__free(context, block->data);
        qwir__free(context, block);
    }
}

void qwir__state_clear(QwirContext *context, QwirState *state)
{
    uint32_t index;
    uint32_t inner;

    if (state == NULL) {
        return;
    }
    for (index = 0; index < state->object_count; index++) {
        QwirObjectRecord *object = &state->objects[index];
        for (inner = 0; inner < object->property_count; inner++) {
            qwir__free(context, object->properties[inner].key);
            qwir__value_clear(context, &object->properties[inner].value);
        }
        qwir__free(context, object->properties);
        qwir__free(context, object->module);
        qwir__free(context, object->symbol);
    }
    qwir__free(context, state->objects);

    qwir__free(context, state->edges);

    for (index = 0; index < state->operation_count; index++) {
        QwirOperationRecord *operation = &state->operations[index];
        for (inner = 0; inner < operation->input_count; inner++) {
            qwir__value_clear(context, &operation->inputs[inner]);
        }
        qwir__free(context, operation->inputs);
        for (inner = 0; inner < operation->parameter_count; inner++) {
            qwir__free(context, operation->parameters[inner].key);
            qwir__value_clear(context, &operation->parameters[inner].value);
        }
        qwir__free(context, operation->parameters);
        qwir__free(context, operation->module);
        qwir__free(context, operation->name);
    }
    qwir__free(context, state->operations);

    for (index = 0; index < state->block_count; index++) {
        qwir__block_release(context, state->blocks[index].block);
    }
    qwir__free(context, state->blocks);

    for (index = 0; index < state->extra_count; index++) {
        qwir__free(context, state->extras[index].data);
    }
    qwir__free(context, state->extras);
    memset(state, 0, sizeof(*state));
}

QwirStatus qwir__state_clone(QwirContext *context, QwirState *destination, const QwirState *source)
{
    QwirStatus status = QWIR_OK;
    uint32_t index;
    uint32_t inner;

    if (context == NULL || destination == NULL || source == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    memset(destination, 0, sizeof(*destination));
    destination->revision = source->revision;
    destination->next_object_id = source->next_object_id;
    destination->next_block_id = source->next_block_id;
    destination->next_value_id = source->next_value_id;

    if (source->object_count != 0) {
        status = qwir__reserve_array(context, (void **)&destination->objects,
                                     &destination->object_capacity, source->object_count,
                                     sizeof(QwirObjectRecord));
        if (status != QWIR_OK) {
            goto failed;
        }
    }
    for (index = 0; index < source->object_count; index++) {
        const QwirObjectRecord *from = &source->objects[index];
        QwirObjectRecord *to = &destination->objects[index];
        destination->object_count = index + 1;
        to->id = from->id;
        to->type = from->type;
        to->module = qwir__strdup(context, from->module, &status);
        if (to->module == NULL) {
            goto failed;
        }
        if (from->symbol != NULL) {
            to->symbol = qwir__strdup(context, from->symbol, &status);
            if (to->symbol == NULL) {
                goto failed;
            }
        }
        if (from->property_count != 0) {
            to->properties = (QwirPropertySlot *)qwir__alloc_zero(
                context, (size_t)from->property_count * sizeof(QwirPropertySlot), &status);
            if (to->properties == NULL) {
                goto failed;
            }
            to->property_capacity = from->property_count;
            for (inner = 0; inner < from->property_count; inner++) {
                const QwirPropertySlot *source_property = &from->properties[inner];
                QwirPropertySlot *destination_property = &to->properties[inner];
                to->property_count = inner + 1;
                destination_property->key = qwir__strdup(context, source_property->key, &status);
                if (destination_property->key == NULL) {
                    goto failed;
                }
                status = qwir__value_copy(context, &destination_property->value,
                                          &source_property->value);
                if (status != QWIR_OK) {
                    goto failed;
                }
            }
        }
    }

    if (source->edge_count != 0) {
        status = qwir__reserve_array(context, (void **)&destination->edges,
                                     &destination->edge_capacity, source->edge_count,
                                     sizeof(QwirEdgeRecord));
        if (status != QWIR_OK) {
            goto failed;
        }
        memcpy(destination->edges, source->edges,
               (size_t)source->edge_count * sizeof(QwirEdgeRecord));
        destination->edge_count = source->edge_count;
    }

    if (source->operation_count != 0) {
        status = qwir__reserve_array(context, (void **)&destination->operations,
                                     &destination->operation_capacity, source->operation_count,
                                     sizeof(QwirOperationRecord));
        if (status != QWIR_OK) {
            goto failed;
        }
    }
    for (index = 0; index < source->operation_count; index++) {
        const QwirOperationRecord *from = &source->operations[index];
        QwirOperationRecord *to = &destination->operations[index];
        destination->operation_count = index + 1;
        to->id = from->id;
        to->result_type = from->result_type;
        to->module = qwir__strdup(context, from->module, &status);
        if (to->module == NULL) {
            goto failed;
        }
        to->name = qwir__strdup(context, from->name, &status);
        if (to->name == NULL) {
            goto failed;
        }
        if (from->input_count != 0) {
            to->inputs = (QwirValue *)qwir__alloc_zero(
                context, (size_t)from->input_count * sizeof(QwirValue), &status);
            if (to->inputs == NULL) {
                goto failed;
            }
            to->input_capacity = from->input_count;
            for (inner = 0; inner < from->input_count; inner++) {
                to->input_count = inner + 1;
                status = qwir__value_copy(context, &to->inputs[inner], &from->inputs[inner]);
                if (status != QWIR_OK) {
                    goto failed;
                }
            }
        }
        if (from->parameter_count != 0) {
            to->parameters = (QwirParameterSlot *)qwir__alloc_zero(
                context, (size_t)from->parameter_count * sizeof(QwirParameterSlot), &status);
            if (to->parameters == NULL) {
                goto failed;
            }
            to->parameter_capacity = from->parameter_count;
            for (inner = 0; inner < from->parameter_count; inner++) {
                const QwirParameterSlot *source_parameter = &from->parameters[inner];
                QwirParameterSlot *destination_parameter = &to->parameters[inner];
                to->parameter_count = inner + 1;
                destination_parameter->key = qwir__strdup(context, source_parameter->key, &status);
                if (destination_parameter->key == NULL) {
                    goto failed;
                }
                status = qwir__value_copy(context, &destination_parameter->value,
                                          &source_parameter->value);
                if (status != QWIR_OK) {
                    goto failed;
                }
            }
        }
    }

    if (source->block_count != 0) {
        status = qwir__reserve_array(context, (void **)&destination->blocks,
                                     &destination->block_capacity, source->block_count,
                                     sizeof(QwirBlockSlot));
        if (status != QWIR_OK) {
            goto failed;
        }
    }
    for (index = 0; index < source->block_count; index++) {
        destination->block_count = index + 1;
        destination->blocks[index].block = source->blocks[index].block;
        destination->blocks[index].origin = source->blocks[index].origin;
        qwir__block_retain(destination->blocks[index].block);
    }

    if (source->extra_count != 0) {
        status = qwir__reserve_array(context, (void **)&destination->extras,
                                     &destination->extra_capacity, source->extra_count,
                                     sizeof(QwirOpaqueChunk));
        if (status != QWIR_OK) {
            goto failed;
        }
    }
    for (index = 0; index < source->extra_count; index++) {
        const QwirOpaqueChunk *from = &source->extras[index];
        QwirOpaqueChunk *to = &destination->extras[index];
        destination->extra_count = index + 1;
        to->type = from->type;
        to->flags = from->flags;
        to->id = from->id;
        to->size = from->size;
        if (from->size != 0) {
            to->data = (uint8_t *)qwir__alloc(context, from->size, &status);
            if (to->data == NULL) {
                goto failed;
            }
            memcpy(to->data, from->data, from->size);
        }
    }
    return QWIR_OK;

failed:
    qwir__state_clear(context, destination);
    return status;
}

QwirStatus qwir_snapshot_create(QwirContext *context, QwirSnapshot **out_snapshot)
{
    QwirSnapshot *snapshot;
    QwirStatus status;

    if (out_snapshot != NULL) {
        *out_snapshot = NULL;
    }
    if (context == NULL || out_snapshot == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to snapshot_create");
    }
    snapshot = (QwirSnapshot *)qwir__alloc_zero(context, sizeof(QwirSnapshot), &status);
    if (snapshot == NULL) {
        return qwir__diag(context, status, "allocation failed while creating root snapshot");
    }
    atomic_init(&snapshot->references, 1u);
    snapshot->context = context;
    snapshot->state.revision = 1;
    snapshot->state.next_object_id = 1;
    snapshot->state.next_block_id = 1;
    snapshot->state.next_value_id = 1;
    *out_snapshot = snapshot;
    return QWIR_OK;
}

void qwir_snapshot_retain(QwirSnapshot *snapshot)
{
    if (snapshot != NULL) {
        (void)atomic_fetch_add(&snapshot->references, 1u);
    }
}

void qwir_snapshot_release(QwirSnapshot *snapshot)
{
    if (snapshot == NULL) {
        return;
    }
    if (atomic_fetch_sub(&snapshot->references, 1u) == 1u) {
        QwirContext *context = snapshot->context;
        qwir__state_clear(context, &snapshot->state);
        qwir__free(context, snapshot);
    }
}

uint64_t qwir_snapshot_revision(const QwirSnapshot *snapshot)
{
    return snapshot != NULL ? snapshot->state.revision : 0;
}

uint32_t qwir_snapshot_object_count(const QwirSnapshot *snapshot)
{
    return snapshot != NULL ? snapshot->state.object_count : 0;
}

uint32_t qwir_snapshot_edge_count(const QwirSnapshot *snapshot)
{
    return snapshot != NULL ? snapshot->state.edge_count : 0;
}

uint32_t qwir_snapshot_operation_count(const QwirSnapshot *snapshot)
{
    return snapshot != NULL ? snapshot->state.operation_count : 0;
}

uint32_t qwir_snapshot_block_count(const QwirSnapshot *snapshot)
{
    return snapshot != NULL ? snapshot->state.block_count : 0;
}

static void qwir_object_info_fill(const QwirObjectRecord *object, QwirObjectInfo *out)
{
    out->id = object->id;
    out->type = object->type;
    out->module = object->module;
    out->symbol = object->symbol;
    out->property_count = object->property_count;
}

QwirStatus qwir_snapshot_object_at(const QwirSnapshot *snapshot, uint32_t index,
                                   QwirObjectInfo *out_info)
{
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (index >= snapshot->state.object_count) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_object_info_fill(&snapshot->state.objects[index], out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_object(const QwirSnapshot *snapshot, QwirObjectId object,
                                QwirObjectInfo *out_info)
{
    const QwirObjectRecord *record;
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    record = qwir__object_find(&snapshot->state, object, NULL);
    if (record == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_object_info_fill(record, out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_find_object(const QwirSnapshot *snapshot, const char *module,
                                     const char *symbol, QwirObjectId *out_object)
{
    uint32_t index;
    if (out_object != NULL) {
        *out_object = QWIR_OBJECT_ID_NONE;
    }
    if (snapshot == NULL || module == NULL || symbol == NULL || out_object == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    for (index = 0; index < snapshot->state.object_count; index++) {
        const QwirObjectRecord *object = &snapshot->state.objects[index];
        if (object->symbol != NULL && strcmp(object->module, module) == 0 &&
            strcmp(object->symbol, symbol) == 0) {
            *out_object = object->id;
            return QWIR_OK;
        }
    }
    return QWIR_E_NOT_FOUND;
}

QwirStatus qwir_snapshot_property_at(const QwirSnapshot *snapshot, QwirObjectId object,
                                     uint32_t index, const char **out_key, QwirValue *out_value)
{
    const QwirObjectRecord *record;
    if (snapshot == NULL || out_key == NULL || out_value == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    record = qwir__object_find(&snapshot->state, object, NULL);
    if (record == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    if (index >= record->property_count) {
        return QWIR_E_NOT_FOUND;
    }
    *out_key = record->properties[index].key;
    *out_value = record->properties[index].value;
    return QWIR_OK;
}

QwirStatus qwir_snapshot_get_property(const QwirSnapshot *snapshot, QwirObjectId object,
                                      const char *key, QwirValue *out_value)
{
    const QwirObjectRecord *record;
    const QwirPropertySlot *property;
    if (snapshot == NULL || key == NULL || out_value == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    record = qwir__object_find(&snapshot->state, object, NULL);
    if (record == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    property = qwir__property_slot_find_const(record, key, NULL);
    if (property == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    *out_value = property->value;
    return QWIR_OK;
}

QwirStatus qwir_snapshot_edge_at(const QwirSnapshot *snapshot, uint32_t index, QwirEdge *out_edge)
{
    if (snapshot == NULL || out_edge == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (index >= snapshot->state.edge_count) {
        return QWIR_E_NOT_FOUND;
    }
    out_edge->relation = snapshot->state.edges[index].relation;
    out_edge->source = snapshot->state.edges[index].source;
    out_edge->target = snapshot->state.edges[index].target;
    return QWIR_OK;
}

static void qwir_operation_info_fill(const QwirOperationRecord *operation, QwirOperationInfo *out)
{
    out->id = operation->id;
    out->result_type = operation->result_type;
    out->module = operation->module;
    out->name = operation->name;
    out->input_count = operation->input_count;
    out->parameter_count = operation->parameter_count;
}

QwirStatus qwir_snapshot_operation_at(const QwirSnapshot *snapshot, uint32_t index,
                                      QwirOperationInfo *out_info)
{
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (index >= snapshot->state.operation_count) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_operation_info_fill(&snapshot->state.operations[index], out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_operation(const QwirSnapshot *snapshot, QwirValueId value,
                                   QwirOperationInfo *out_info)
{
    const QwirOperationRecord *operation;
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    operation = qwir__operation_find(&snapshot->state, value, NULL);
    if (operation == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_operation_info_fill(operation, out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_operation_input(const QwirSnapshot *snapshot, QwirValueId value,
                                         uint32_t index, QwirValue *out_value)
{
    const QwirOperationRecord *operation;
    if (snapshot == NULL || out_value == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    operation = qwir__operation_find(&snapshot->state, value, NULL);
    if (operation == NULL || index >= operation->input_count) {
        return QWIR_E_NOT_FOUND;
    }
    *out_value = operation->inputs[index];
    return QWIR_OK;
}

QwirStatus qwir_snapshot_operation_parameter(const QwirSnapshot *snapshot, QwirValueId value,
                                             uint32_t index, const char **out_key,
                                             QwirValue *out_value)
{
    const QwirOperationRecord *operation;
    if (snapshot == NULL || out_key == NULL || out_value == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    operation = qwir__operation_find(&snapshot->state, value, NULL);
    if (operation == NULL || index >= operation->parameter_count) {
        return QWIR_E_NOT_FOUND;
    }
    *out_key = operation->parameters[index].key;
    *out_value = operation->parameters[index].value;
    return QWIR_OK;
}

static void qwir_block_info_fill(const QwirBlockSlot *slot, QwirBlockInfo *out)
{
    out->id = slot->block->id;
    out->type = slot->block->type;
    out->size = (uint64_t)slot->block->size;
    out->origin = (QwirBlockOrigin)slot->origin;
}

QwirStatus qwir_snapshot_block_at(const QwirSnapshot *snapshot, uint32_t index,
                                   QwirBlockInfo *out_info)
{
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (index >= snapshot->state.block_count) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_block_info_fill(&snapshot->state.blocks[index], out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_block(const QwirSnapshot *snapshot, QwirBlockId block,
                               QwirBlockInfo *out_info)
{
    const QwirBlockSlot *slot;
    if (snapshot == NULL || out_info == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    slot = qwir__block_slot_find(&snapshot->state, block, NULL);
    if (slot == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    qwir_block_info_fill(slot, out_info);
    return QWIR_OK;
}

QwirStatus qwir_snapshot_block_data(const QwirSnapshot *snapshot, QwirBlockId block,
                                    QwirBytes *out_bytes)
{
    const QwirBlockSlot *slot;
    if (snapshot == NULL || out_bytes == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    slot = qwir__block_slot_find(&snapshot->state, block, NULL);
    if (slot == NULL) {
        return QWIR_E_NOT_FOUND;
    }
    out_bytes->data = slot->block->data;
    out_bytes->size = slot->block->size;
    return QWIR_OK;
}

QwirStatus qwir_validate(QwirContext *context, const QwirSnapshot *snapshot)
{
    if (context == NULL || snapshot == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to validate");
    }
    if (snapshot->context != context) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "snapshot belongs to a different context");
    }
    return qwir__validate_state(context, &snapshot->state);
}
