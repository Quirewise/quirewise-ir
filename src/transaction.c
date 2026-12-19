#include "ir_internal.h"

#include <string.h>

static void qwir_transaction_destroy(QwirContext *context, QwirTransaction *transaction)
{
    qwir__state_clear(context, &transaction->state);
    context->writer_active = 0;
    qwir__free(context, transaction);
}

static QwirStatus qwir_operation_append(QwirTransaction *transaction, QwirValueId id,
                                        const char *module, const char *name,
                                        QwirTypeId result_type, int advance_next)
{
    QwirContext *context = transaction->context;
    QwirState *state = &transaction->state;
    QwirOperationRecord *operation;
    char *module_copy = NULL;
    char *name_copy = NULL;
    QwirStatus status;
    size_t module_size;
    size_t name_size;

    if (id == 0 || id == UINT64_MAX ||
        (state->operation_count != 0 &&
         id <= state->operations[state->operation_count - 1].id)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "operation ids must be strictly increasing and non-zero");
    }
    if (!qwir__type_valid(context, result_type)) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH, "operation result names an unknown type");
    }
    module_size = module != NULL ? strlen(module) : 0;
    name_size = name != NULL ? strlen(name) : 0;
    if (!qwir__ident_dots(module, module_size, 1, 0)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid operation module name");
    }
    if (!qwir__ident_dots(name, name_size, 2, 0)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "operation name must be a qualified dialect.operation identifier");
    }
    status = qwir__reserve_array(context, (void **)&state->operations, &state->operation_capacity,
                                 state->operation_count + 1, sizeof(QwirOperationRecord));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding operation");
    }
    module_copy = qwir__strndup(context, module, module_size, &status);
    if (module_copy == NULL) {
        return qwir__diag(context, status, "allocation failed while adding operation");
    }
    name_copy = qwir__strndup(context, name, name_size, &status);
    if (name_copy == NULL) {
        qwir__free(context, module_copy);
        return qwir__diag(context, status, "allocation failed while adding operation");
    }
    operation = &state->operations[state->operation_count];
    memset(operation, 0, sizeof(*operation));
    operation->id = id;
    operation->result_type = result_type;
    operation->module = module_copy;
    operation->name = name_copy;
    state->operation_count++;
    if (advance_next) {
        state->next_value_id++;
    }
    return QWIR_OK;
}

static QwirStatus qwir_object_append(QwirTransaction *transaction, QwirObjectId id,
                                     QwirTypeId type, const char *module, const char *symbol,
                                     int advance_next)
{
    QwirContext *context = transaction->context;
    QwirState *state = &transaction->state;
    QwirObjectRecord *object;
    char *module_copy = NULL;
    char *symbol_copy = NULL;
    QwirStatus status;
    size_t module_size;
    uint32_t index;

    if (id == 0 || id == UINT64_MAX ||
        (state->object_count != 0 && id <= state->objects[state->object_count - 1].id)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "object ids must be strictly increasing and non-zero");
    }
    if (qwir__type_record(context, type) == NULL) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                          "objects must use a registered custom type");
    }
    module_size = module != NULL ? strlen(module) : 0;
    if (!qwir__ident_dots(module, module_size, 1, 0)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid object module name");
    }
    if (symbol != NULL && !qwir__ident_dots(symbol, strlen(symbol), 1, 1)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid object symbol");
    }
    if (symbol != NULL) {
        for (index = 0; index < state->object_count; index++) {
            const QwirObjectRecord *existing = &state->objects[index];
            if (existing->symbol != NULL && strcmp(existing->module, module) == 0 &&
                strcmp(existing->symbol, symbol) == 0) {
                return qwir__diag(context, QWIR_E_DUPLICATE,
                                  "symbol @%s is already used in module %s", symbol, module);
            }
        }
    }
    status = qwir__reserve_array(context, (void **)&state->objects, &state->object_capacity,
                                 state->object_count + 1, sizeof(QwirObjectRecord));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding object");
    }
    module_copy = qwir__strndup(context, module, module_size, &status);
    if (module_copy == NULL) {
        return qwir__diag(context, status, "allocation failed while adding object");
    }
    if (symbol != NULL) {
        symbol_copy = qwir__strdup(context, symbol, &status);
        if (symbol_copy == NULL) {
            qwir__free(context, module_copy);
            return qwir__diag(context, status, "allocation failed while adding object");
        }
    }
    object = &state->objects[state->object_count];
    memset(object, 0, sizeof(*object));
    object->id = id;
    object->type = type;
    object->module = module_copy;
    object->symbol = symbol_copy;
    state->object_count++;
    if (advance_next) {
        state->next_object_id++;
    }
    return QWIR_OK;
}

QwirStatus qwir_txn_begin(QwirContext *context, const QwirSnapshot *base,
                          QwirTransaction **out_txn)
{
    QwirTransaction *transaction;
    QwirStatus status;
    uint32_t index;

    if (out_txn != NULL) {
        *out_txn = NULL;
    }
    if (context == NULL || base == NULL || out_txn == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to txn_begin");
    }
    if (base->context != context) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "base snapshot belongs to a different context");
    }
    if (context->writer_active) {
        return qwir__diag(context, QWIR_E_STATE, "a transaction is already active in this context");
    }
    if (base->state.revision == UINT64_MAX) {
        return qwir__diag(context, QWIR_E_OVERFLOW, "snapshot revision counter exhausted");
    }
    transaction = (QwirTransaction *)qwir__alloc_zero(context, sizeof(QwirTransaction), &status);
    if (transaction == NULL) {
        return qwir__diag(context, status, "allocation failed while beginning transaction");
    }
    transaction->context = context;
    status = qwir__state_clone(context, &transaction->state, &base->state);
    if (status != QWIR_OK) {
        qwir__free(context, transaction);
        return qwir__diag(context, status, "allocation failed while cloning snapshot state");
    }
    transaction->state.revision = base->state.revision + 1;
    for (index = 0; index < transaction->state.block_count; index++) {
        transaction->state.blocks[index].origin = QWIR_BLOCK_ORIGIN_INHERITED;
    }
    context->writer_active = 1;
    *out_txn = transaction;
    return QWIR_OK;
}

QwirStatus qwir_txn_commit(QwirTransaction *transaction, QwirSnapshot **out_snapshot)
{
    QwirContext *context;
    QwirSnapshot *snapshot = NULL;
    QwirStatus status;
    uint32_t index;

    if (transaction == NULL || out_snapshot == NULL) {
        if (transaction != NULL) {
            return qwir__diag(transaction->context, QWIR_E_INVALID_ARGUMENT,
                              "null output argument to txn_commit");
        }
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_snapshot = NULL;
    context = transaction->context;
    transaction->state.defer_references = false;
    status = qwir__validate_state(context, &transaction->state);
    if (status != QWIR_OK) {
        qwir_transaction_destroy(context, transaction);
        return status;
    }
    snapshot = (QwirSnapshot *)qwir__alloc_zero(context, sizeof(QwirSnapshot), &status);
    if (snapshot == NULL) {
        qwir_transaction_destroy(context, transaction);
        return qwir__diag(context, status, "allocation failed while committing snapshot");
    }
    for (index = 0; index < transaction->state.block_count; index++) {
        QwirBlockSlot *slot = &transaction->state.blocks[index];
        if (slot->origin == QWIR_BLOCK_ORIGIN_INHERITED) {
            slot->origin = (uint8_t)QWIR_BLOCK_ORIGIN_SHARED;
        }
    }
    atomic_init(&snapshot->references, 1u);
    snapshot->context = context;
    snapshot->state = transaction->state;
    memset(&transaction->state, 0, sizeof(transaction->state));
    context->writer_active = 0;
    qwir__free(context, transaction);
    *out_snapshot = snapshot;
    return QWIR_OK;
}

void qwir_txn_release(QwirTransaction *transaction)
{
    if (transaction == NULL) {
        return;
    }
    qwir_transaction_destroy(transaction->context, transaction);
}

QwirStatus qwir_txn_add_object(QwirTransaction *transaction, QwirTypeId type, const char *module,
                               const char *symbol, QwirObjectId *out_object)
{
    QwirStatus status;
    QwirObjectId id;

    if (out_object != NULL) {
        *out_object = QWIR_OBJECT_ID_NONE;
    }
    if (transaction == NULL || out_object == NULL) {
        return transaction != NULL
                   ? qwir__diag(transaction->context, QWIR_E_INVALID_ARGUMENT,
                                "null argument to txn_add_object")
                   : QWIR_E_INVALID_ARGUMENT;
    }
    if (transaction->state.next_object_id == UINT64_MAX) {
        return qwir__diag(transaction->context, QWIR_E_OVERFLOW, "object id space exhausted");
    }
    id = transaction->state.next_object_id;
    status = qwir_object_append(transaction, id, type, module, symbol, 1);
    if (status == QWIR_OK) {
        *out_object = id;
    }
    return status;
}

QwirStatus qwir_txn_delete_object(QwirTransaction *transaction, QwirObjectId object_id)
{
    QwirContext *context;
    QwirObjectRecord *object;
    uint32_t index;
    uint32_t property;
    uint32_t read_index;
    uint32_t write_index;
    uint32_t count;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    object = qwir__object_find_mut(&transaction->state, object_id, &index);
    if (object == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "object %llu does not exist",
                          (unsigned long long)object_id);
    }
    for (property = 0; property < object->property_count; property++) {
        qwir__free(context, object->properties[property].key);
        qwir__value_clear(context, &object->properties[property].value);
    }
    qwir__free(context, object->properties);
    qwir__free(context, object->module);
    qwir__free(context, object->symbol);
    count = transaction->state.object_count;
    if (index + 1 < count) {
        memmove(&transaction->state.objects[index], &transaction->state.objects[index + 1],
                (size_t)(count - index - 1) * sizeof(QwirObjectRecord));
    }
    memset(&transaction->state.objects[count - 1], 0, sizeof(QwirObjectRecord));
    transaction->state.object_count--;

    write_index = 0;
    for (read_index = 0; read_index < transaction->state.edge_count; read_index++) {
        const QwirEdgeRecord *edge = &transaction->state.edges[read_index];
        if (edge->source == object_id) {
            continue;
        }
        if (write_index != read_index) {
            transaction->state.edges[write_index] = transaction->state.edges[read_index];
        }
        write_index++;
    }
    if (write_index < transaction->state.edge_count) {
        memset(&transaction->state.edges[write_index], 0,
               (size_t)(transaction->state.edge_count - write_index) * sizeof(QwirEdgeRecord));
    }
    transaction->state.edge_count = write_index;
    return QWIR_OK;
}

QwirStatus qwir_txn_set_property(QwirTransaction *transaction, QwirObjectId object_id,
                                 const char *key, const QwirValue *value)
{
    QwirContext *context;
    QwirObjectRecord *object;
    const QwirTypeRecord *type;
    const QwirPropertyRecord *declaration;
    QwirPropertySlot *slot;
    QwirValue copy;
    char *key_copy;
    QwirStatus status;
    uint32_t index;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (key == NULL || value == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "null property key or value in txn_set_property");
    }
    object = qwir__object_find_mut(&transaction->state, object_id, NULL);
    if (object == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "object %llu does not exist",
                          (unsigned long long)object_id);
    }
    type = qwir__type_record(context, object->type);
    if (type == NULL || !qwir__ident_dots(key, strlen(key), 1, 1)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid property name");
    }
    declaration = qwir__property_decl(type, key);
    if (declaration == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND,
                          "type %s:%s@%u does not declare property '%s'", type->namespace_name,
                          type->name, type->version, key);
    }
    status = qwir__check_value(context, &transaction->state, value, object_id,
                               QWIR_VALUE_ID_NONE);
    if (status != QWIR_OK) {
        return status;
    }
    if (value->type != declaration->type) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                          "property '%s' expects type %u but value has type %u", key,
                          declaration->type, value->type);
    }
    slot = qwir__property_slot_find(object, key, &index);
    if (slot != NULL) {
        status = qwir__value_copy(context, &copy, value);
        if (status != QWIR_OK) {
            return qwir__diag(context, status, "allocation failed while setting property '%s'",
                              key);
        }
        qwir__value_clear(context, &slot->value);
        slot->value = copy;
        return QWIR_OK;
    }
    status = qwir__reserve_array(context, (void **)&object->properties,
                                 &object->property_capacity, object->property_count + 1,
                                 sizeof(QwirPropertySlot));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while setting property '%s'", key);
    }
    key_copy = qwir__strdup(context, key, &status);
    if (key_copy == NULL) {
        return qwir__diag(context, status, "allocation failed while setting property '%s'", key);
    }
    status = qwir__value_copy(context, &copy, value);
    if (status != QWIR_OK) {
        qwir__free(context, key_copy);
        return qwir__diag(context, status, "allocation failed while setting property '%s'", key);
    }
    slot = &object->properties[object->property_count];
    slot->key = key_copy;
    slot->value = copy;
    object->property_count++;
    return QWIR_OK;
}

QwirStatus qwir_txn_clear_property(QwirTransaction *transaction, QwirObjectId object_id,
                                   const char *key)
{
    QwirContext *context;
    QwirObjectRecord *object;
    QwirPropertySlot *slot;
    uint32_t index;
    uint32_t tail;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (key == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null property key");
    }
    object = qwir__object_find_mut(&transaction->state, object_id, NULL);
    if (object == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "object %llu does not exist",
                          (unsigned long long)object_id);
    }
    slot = qwir__property_slot_find(object, key, &index);
    if (slot == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "property '%s' is not set", key);
    }
    qwir__free(context, slot->key);
    qwir__value_clear(context, &slot->value);
    tail = object->property_count - index - 1;
    if (tail != 0) {
        memmove(slot, slot + 1, (size_t)tail * sizeof(QwirPropertySlot));
    }
    memset(&object->properties[object->property_count - 1], 0, sizeof(QwirPropertySlot));
    object->property_count--;
    return QWIR_OK;
}

QwirStatus qwir_txn_link(QwirTransaction *transaction, QwirRelationId relation_id,
                         QwirObjectId source_id, QwirObjectId target_id)
{
    QwirContext *context;
    const QwirRelationRecord *relation;
    const QwirObjectRecord *source;
    const QwirObjectRecord *target;
    QwirStatus status;
    uint32_t index;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    relation = qwir__relation_record(context, relation_id);
    if (relation == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "relation %u is not defined", relation_id);
    }
    source = qwir__object_find(&transaction->state, source_id, NULL);
    target = qwir__object_find(&transaction->state, target_id, NULL);
    if (source == NULL || target == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "relation '%s' has a missing endpoint",
                          relation->name);
    }
    if (source->type != relation->source_type || target->type != relation->target_type) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                          "relation '%s' endpoint type mismatch", relation->name);
    }
    for (index = 0; index < transaction->state.edge_count; index++) {
        const QwirEdgeRecord *edge = &transaction->state.edges[index];
        if (edge->relation == relation_id && edge->source == source_id &&
            edge->target == target_id) {
            return qwir__diag(context, QWIR_E_DUPLICATE, "relation '%s' already links these objects",
                              relation->name);
        }
    }
    status = qwir__reserve_array(context, (void **)&transaction->state.edges,
                                 &transaction->state.edge_capacity,
                                 transaction->state.edge_count + 1, sizeof(QwirEdgeRecord));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while linking objects");
    }
    transaction->state.edges[transaction->state.edge_count].relation = relation_id;
    transaction->state.edges[transaction->state.edge_count].source = source_id;
    transaction->state.edges[transaction->state.edge_count].target = target_id;
    transaction->state.edge_count++;
    return QWIR_OK;
}

QwirStatus qwir_txn_unlink(QwirTransaction *transaction, QwirRelationId relation_id,
                           QwirObjectId source_id, QwirObjectId target_id)
{
    QwirContext *context;
    uint32_t index;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    for (index = 0; index < transaction->state.edge_count; index++) {
        QwirEdgeRecord *edge = &transaction->state.edges[index];
        if (edge->relation == relation_id && edge->source == source_id &&
            edge->target == target_id) {
            uint32_t tail = transaction->state.edge_count - index - 1;
            if (tail != 0) {
                memmove(edge, edge + 1, (size_t)tail * sizeof(QwirEdgeRecord));
            }
            memset(&transaction->state.edges[transaction->state.edge_count - 1], 0,
                   sizeof(QwirEdgeRecord));
            transaction->state.edge_count--;
            return QWIR_OK;
        }
    }
    return qwir__diag(context, QWIR_E_NOT_FOUND, "relation edge does not exist");
}

QwirStatus qwir_txn_add_operation(QwirTransaction *transaction, const char *module,
                                  const char *name, QwirTypeId result_type,
                                  QwirValueId *out_value)
{
    QwirStatus status;
    QwirValueId id;

    if (out_value != NULL) {
        *out_value = QWIR_VALUE_ID_NONE;
    }
    if (transaction == NULL || out_value == NULL) {
        return transaction != NULL
                   ? qwir__diag(transaction->context, QWIR_E_INVALID_ARGUMENT,
                                "null output argument to txn_add_operation")
                   : QWIR_E_INVALID_ARGUMENT;
    }
    if (transaction->state.next_value_id == UINT64_MAX) {
        return qwir__diag(transaction->context, QWIR_E_OVERFLOW, "operation value id space exhausted");
    }
    id = transaction->state.next_value_id;
    status = qwir_operation_append(transaction, id, module, name, result_type, 1);
    if (status == QWIR_OK) {
        *out_value = id;
    }
    return status;
}

QwirStatus qwir_txn_operation_add_input(QwirTransaction *transaction, QwirValueId value_id,
                                        const QwirValue *argument)
{
    QwirContext *context;
    QwirOperationRecord *operation;
    QwirStatus status;
    QwirValue copy;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (argument == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "null input value added to operation");
    }
    operation = qwir__operation_find_mut(&transaction->state, value_id, NULL);
    if (operation == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "operation value %llu does not exist",
                          (unsigned long long)value_id);
    }
    status = qwir__check_value(context, &transaction->state, argument, QWIR_OBJECT_ID_NONE,
                               value_id);
    if (status != QWIR_OK) {
        return status;
    }
    status = qwir__reserve_array(context, (void **)&operation->inputs, &operation->input_capacity,
                                 operation->input_count + 1, sizeof(QwirValue));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding operation input");
    }
    status = qwir__value_copy(context, &copy, argument);
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding operation input");
    }
    operation->inputs[operation->input_count] = copy;
    operation->input_count++;
    return QWIR_OK;
}

QwirStatus qwir_txn_operation_set_parameter(QwirTransaction *transaction, QwirValueId value_id,
                                            const char *key, const QwirValue *argument)
{
    QwirContext *context;
    QwirOperationRecord *operation;
    QwirParameterSlot *parameter;
    QwirStatus status;
    QwirValue copy;
    char *key_copy;
    uint32_t index;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (key == NULL || argument == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "null parameter key or value for operation");
    }
    if (!qwir__ident_dots(key, strlen(key), 1, 1)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid operation parameter name");
    }
    operation = qwir__operation_find_mut(&transaction->state, value_id, NULL);
    if (operation == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "operation value %llu does not exist",
                          (unsigned long long)value_id);
    }
    status = qwir__check_value(context, &transaction->state, argument, QWIR_OBJECT_ID_NONE,
                               value_id);
    if (status != QWIR_OK) {
        return status;
    }
    for (index = 0; index < operation->parameter_count; index++) {
        if (strcmp(operation->parameters[index].key, key) == 0) {
            status = qwir__value_copy(context, &copy, argument);
            if (status != QWIR_OK) {
                return qwir__diag(context, status, "allocation failed while setting parameter");
            }
            qwir__value_clear(context, &operation->parameters[index].value);
            operation->parameters[index].value = copy;
            return QWIR_OK;
        }
    }
    status = qwir__reserve_array(context, (void **)&operation->parameters,
                                 &operation->parameter_capacity, operation->parameter_count + 1,
                                 sizeof(QwirParameterSlot));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while setting parameter");
    }
    key_copy = qwir__strdup(context, key, &status);
    if (key_copy == NULL) {
        return qwir__diag(context, status, "allocation failed while setting parameter");
    }
    status = qwir__value_copy(context, &copy, argument);
    if (status != QWIR_OK) {
        qwir__free(context, key_copy);
        return qwir__diag(context, status, "allocation failed while setting parameter");
    }
    parameter = &operation->parameters[operation->parameter_count];
    parameter->key = key_copy;
    parameter->value = copy;
    operation->parameter_count++;
    return QWIR_OK;
}

static QwirStatus qwir_block_create_owned(QwirContext *context, QwirBlockId id, QwirTypeId type,
                                          const uint8_t *data, size_t size, QwirBlock **out_block)
{
    QwirBlock *block;
    QwirStatus status;

    block = (QwirBlock *)qwir__alloc_zero(context, sizeof(QwirBlock), &status);
    if (block == NULL) {
        return status;
    }
    atomic_init(&block->references, 1u);
    block->id = id;
    block->type = type;
    block->size = size;
    block->capacity = size;
    if (size != 0) {
        block->data = (uint8_t *)qwir__alloc(context, size, &status);
        if (block->data == NULL) {
            qwir__free(context, block);
            return status;
        }
        memcpy(block->data, data, size);
    }
    *out_block = block;
    return QWIR_OK;
}

static QwirStatus qwir_block_append_slot(QwirContext *context, QwirState *state, QwirBlockId id,
                                         QwirTypeId type, const uint8_t *data, size_t size,
                                         uint8_t origin)
{
    QwirBlock *block = NULL;
    QwirStatus status;

    if (id == 0 || (state->block_count != 0 &&
                    id <= state->blocks[state->block_count - 1].block->id)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "block ids must be strictly increasing and non-zero");
    }
    if (!qwir__type_is_block_capable(context, type)) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                          "blocks require the bytes type or a registered resource type");
    }
    if (size != 0 && data == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "block payload is null");
    }
    status = qwir__reserve_array(context, (void **)&state->blocks, &state->block_capacity,
                                 state->block_count + 1, sizeof(QwirBlockSlot));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding block");
    }
    status = qwir_block_create_owned(context, id, type, data, size, &block);
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while adding block");
    }
    state->blocks[state->block_count].block = block;
    state->blocks[state->block_count].origin = origin;
    state->block_count++;
    return QWIR_OK;
}

QwirStatus qwir_txn_block_create(QwirTransaction *transaction, QwirTypeId type,
                                 QwirBlockId *out_block)
{
    QwirStatus status;
    QwirBlockId id;

    if (out_block != NULL) {
        *out_block = QWIR_BLOCK_ID_NONE;
    }
    if (transaction == NULL || out_block == NULL) {
        return transaction != NULL
                   ? qwir__diag(transaction->context, QWIR_E_INVALID_ARGUMENT,
                                "null output argument to txn_block_create")
                   : QWIR_E_INVALID_ARGUMENT;
    }
    if (transaction->state.next_block_id == UINT64_MAX) {
        return qwir__diag(transaction->context, QWIR_E_OVERFLOW, "block id space exhausted");
    }
    id = transaction->state.next_block_id;
    status = qwir_block_append_slot(transaction->context, &transaction->state, id, type, NULL, 0,
                                    (uint8_t)QWIR_BLOCK_ORIGIN_NEW);
    if (status == QWIR_OK) {
        transaction->state.next_block_id++;
        *out_block = id;
    }
    return status;
}

QwirStatus qwir_txn_block_append(QwirTransaction *transaction, QwirBlockId block_id,
                                 const void *data, size_t size)
{
    QwirContext *context;
    QwirBlockSlot *slot;
    QwirBlock *block;
    QwirBlock *copy = NULL;
    uint8_t *grown;
    size_t needed;
    size_t new_capacity;
    QwirStatus status;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (size != 0 && data == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null byte range appended to block");
    }
    slot = qwir__block_slot_find_mut(&transaction->state, block_id, NULL);
    if (slot == NULL) {
        return qwir__diag(context, QWIR_E_NOT_FOUND, "block %llu does not exist",
                          (unsigned long long)block_id);
    }
    if (size == 0) {
        return QWIR_OK;
    }
    if (slot->origin == QWIR_BLOCK_ORIGIN_INHERITED) {
        QwirBlock *old = slot->block;
        status = qwir_block_create_owned(context, old->id, old->type, old->data, old->size, &copy);
        if (status != QWIR_OK) {
            return qwir__diag(context, status, "allocation failed while copying block for write");
        }
        slot->block = copy;
        slot->origin = (uint8_t)QWIR_BLOCK_ORIGIN_COPIED;
        qwir__block_release(context, old);
    }
    block = slot->block;
    if (block->size > SIZE_MAX - size) {
        return qwir__diag(context, QWIR_E_OVERFLOW, "block size overflow");
    }
    needed = block->size + size;
    if (needed > block->capacity) {
        new_capacity = block->capacity != 0 ? block->capacity : 16u;
        while (new_capacity < needed) {
            if (new_capacity > SIZE_MAX / 2) {
                new_capacity = needed;
                break;
            }
            new_capacity *= 2;
        }
        if (new_capacity < needed) {
            return qwir__diag(context, QWIR_E_OVERFLOW, "block capacity overflow");
        }
        grown = (uint8_t *)qwir__alloc(context, new_capacity, &status);
        if (grown == NULL) {
            return qwir__diag(context, status, "allocation failed while growing block");
        }
        if (block->size != 0) {
            memcpy(grown, block->data, block->size);
        }
        qwir__free(context, block->data);
        block->data = grown;
        block->capacity = new_capacity;
    }
    memcpy(block->data + block->size, data, size);
    block->size = needed;
    return QWIR_OK;
}

QwirStatus qwir__txn_prepare_import(QwirTransaction *transaction, uint64_t revision,
                                    uint64_t next_object_id, uint64_t next_block_id,
                                    uint64_t next_value_id)
{
    QwirState *state;
    if (transaction == NULL || revision == 0 || next_object_id == 0 || next_block_id == 0 ||
        next_value_id == 0) {
        return transaction != NULL
                   ? qwir__diag(transaction->context, QWIR_E_INVALID_ARGUMENT,
                                "invalid import header values")
                   : QWIR_E_INVALID_ARGUMENT;
    }
    state = &transaction->state;
    if (state->object_count != 0 || state->edge_count != 0 || state->operation_count != 0 ||
        state->block_count != 0 || state->extra_count != 0) {
        return qwir__diag(transaction->context, QWIR_E_STATE,
                          "import preparation requires an empty root transaction");
    }
    state->revision = revision;
    state->next_object_id = next_object_id;
    state->next_block_id = next_block_id;
    state->next_value_id = next_value_id;
    return QWIR_OK;
}

QwirStatus qwir__txn_add_object_with_id(QwirTransaction *transaction, QwirObjectId id,
                                        QwirTypeId type, const char *module, const char *symbol)
{
    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (id == 0 || id >= transaction->state.next_object_id) {
        return qwir__diag(transaction->context, QWIR_E_CORRUPT,
                          "object id %llu is outside next_object_id", (unsigned long long)id);
    }
    return qwir_object_append(transaction, id, type, module, symbol, 0);
}

QwirStatus qwir__txn_add_operation_with_id(QwirTransaction *transaction, QwirValueId id,
                                           const char *module, const char *name,
                                           QwirTypeId result_type)
{
    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (id == 0 || id >= transaction->state.next_value_id) {
        return qwir__diag(transaction->context, QWIR_E_CORRUPT,
                          "operation value id %llu is outside next_value_id",
                          (unsigned long long)id);
    }
    return qwir_operation_append(transaction, id, module, name, result_type, 0);
}

QwirStatus qwir__txn_block_import(QwirTransaction *transaction, QwirBlockId id, QwirTypeId type,
                                  const uint8_t *data, size_t size)
{
    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (id == 0 || id >= transaction->state.next_block_id) {
        return qwir__diag(transaction->context, QWIR_E_CORRUPT,
                          "block id %llu is outside next_block_id", (unsigned long long)id);
    }
    return qwir_block_append_slot(transaction->context, &transaction->state, id, type, data, size,
                                  (uint8_t)QWIR_BLOCK_ORIGIN_NEW);
}

QwirStatus qwir__txn_extra_add(QwirTransaction *transaction, uint32_t type, uint32_t flags,
                               uint64_t id, const uint8_t *data, size_t size)
{
    QwirContext *context;
    QwirStatus status;
    QwirOpaqueChunk *extra;
    uint8_t *copy = NULL;

    if (transaction == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context = transaction->context;
    if (type == 0 || (size != 0 && data == NULL)) {
        return qwir__diag(context, QWIR_E_CORRUPT, "invalid opaque chunk");
    }
    status = qwir__reserve_array(context, (void **)&transaction->state.extras,
                                 &transaction->state.extra_capacity,
                                 transaction->state.extra_count + 1, sizeof(QwirOpaqueChunk));
    if (status != QWIR_OK) {
        return qwir__diag(context, status, "allocation failed while preserving opaque chunk");
    }
    if (size != 0) {
        copy = (uint8_t *)qwir__alloc(context, size, &status);
        if (copy == NULL) {
            return qwir__diag(context, status, "allocation failed while preserving opaque chunk");
        }
        memcpy(copy, data, size);
    }
    extra = &transaction->state.extras[transaction->state.extra_count];
    extra->type = type;
    extra->flags = flags;
    extra->id = id;
    extra->data = copy;
    extra->size = size;
    transaction->state.extra_count++;
    return QWIR_OK;
}
