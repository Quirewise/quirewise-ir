#ifndef QUIREWISE_IR_INTERNAL_H
#define QUIREWISE_IR_INTERNAL_H

#include "quirewise/ir/ir.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>

#if defined(_MSC_VER)
typedef __declspec(align(16)) struct {
    unsigned char bytes[16];
} QwIrMaxAlign;
#else
typedef max_align_t QwIrMaxAlign;
#endif

#define QWIR_DIAG_CAPACITY 256u
#define QWIR_FIRST_CUSTOM_TYPE 0x00010000u
#define QWIR_BLOCK_ORIGIN_INHERITED 0u

typedef struct QwirPropertyRecord {
    char *name;
    QwirTypeId type;
    uint32_t flags;
} QwirPropertyRecord;

typedef struct QwirTypeRecord {
    QwirTypeId id;
    QwirTypeKind kind;
    char *namespace_name;
    char *name;
    uint32_t version;
    QwirPropertyRecord *properties;
    uint32_t property_count;
} QwirTypeRecord;

typedef struct QwirRelationRecord {
    QwirRelationId id;
    char *name;
    QwirTypeId source_type;
    QwirTypeId target_type;
    uint32_t flags;
} QwirRelationRecord;

struct QwirContext {
    QwirAllocFn alloc_fn;
    QwirFreeFn free_fn;
    void *allocator_user_data;
    uint64_t memory_limit;
    _Atomic uint64_t outstanding_bytes;
    _Atomic uint64_t peak_bytes;
    _Atomic uint64_t live_allocations;
    _Atomic uint64_t allocation_requests;
    _Atomic uint64_t allocation_failures;
    _Atomic uint64_t free_requests;
    uint64_t fail_at;
    QwirDiagnostic diagnostic;
    char diagnostic_message[QWIR_DIAG_CAPACITY];
    QwirTypeRecord *types;
    uint32_t type_count;
    uint32_t type_capacity;
    uint32_t next_type_id;
    QwirRelationRecord *relations;
    uint32_t relation_count;
    uint32_t relation_capacity;
    uint32_t next_relation_id;
    int writer_active;
};

typedef struct QwirPropertySlot {
    char *key;
    QwirValue value;             /* owned payload for STRING and BYTES */
} QwirPropertySlot;

typedef struct QwirObjectRecord {
    QwirObjectId id;
    QwirTypeId type;
    char *module;
    char *symbol;                /* may be NULL */
    QwirPropertySlot *properties;
    uint32_t property_count;
    uint32_t property_capacity;
} QwirObjectRecord;

typedef struct QwirEdgeRecord {
    QwirRelationId relation;
    QwirObjectId source;
    QwirObjectId target;
} QwirEdgeRecord;

typedef struct QwirParameterSlot {
    char *key;
    QwirValue value;
} QwirParameterSlot;

typedef struct QwirOperationRecord {
    QwirValueId id;
    QwirTypeId result_type;
    char *module;
    char *name;
    QwirValue *inputs;
    uint32_t input_count;
    uint32_t input_capacity;
    QwirParameterSlot *parameters;
    uint32_t parameter_count;
    uint32_t parameter_capacity;
} QwirOperationRecord;

typedef struct QwirBlock {
    _Atomic uint32_t references;
    QwirBlockId id;
    QwirTypeId type;
    uint8_t *data;
    size_t size;
    size_t capacity;
} QwirBlock;

typedef struct QwirBlockSlot {
    QwirBlock *block;
    uint8_t origin;              /* public origin or INTERNAL_INHERITED */
} QwirBlockSlot;

typedef struct QwirOpaqueChunk {
    uint32_t type;
    uint32_t flags;
    uint64_t id;
    uint8_t *data;
    size_t size;
} QwirOpaqueChunk;

typedef struct QwirState {
    uint64_t revision;
    uint64_t next_object_id;
    uint64_t next_block_id;
    uint64_t next_value_id;
    bool defer_references;       /* decoder staging only; never committed */
    QwirObjectRecord *objects;
    uint32_t object_count;
    uint32_t object_capacity;
    QwirEdgeRecord *edges;
    uint32_t edge_count;
    uint32_t edge_capacity;
    QwirOperationRecord *operations;
    uint32_t operation_count;
    uint32_t operation_capacity;
    QwirBlockSlot *blocks;
    uint32_t block_count;
    uint32_t block_capacity;
    QwirOpaqueChunk *extras;
    uint32_t extra_count;
    uint32_t extra_capacity;
} QwirState;

struct QwirSnapshot {
    _Atomic uint32_t references;
    QwirContext *context;
    QwirState state;
};

struct QwirTransaction {
    QwirContext *context;
    QwirState state;             /* draft; becomes the next snapshot on success */
};

/* --- memory and diagnostics --------------------------------------------- */
void *qwir__alloc(QwirContext *context, size_t size, QwirStatus *out_status);
void *qwir__alloc_zero(QwirContext *context, size_t size, QwirStatus *out_status);
void *qwir__realloc(QwirContext *context, void *pointer, size_t old_size, size_t new_size,
                    QwirStatus *out_status);
void qwir__free(QwirContext *context, void *pointer);
QwirStatus qwir__reserve_array(QwirContext *context, void **data, uint32_t *capacity,
                               uint32_t need, size_t element_size);
char *qwir__strdup(QwirContext *context, const char *text, QwirStatus *out_status);
char *qwir__strndup(QwirContext *context, const char *text, size_t size, QwirStatus *out_status);

QwirStatus qwir__diag_ex(QwirContext *context, QwirStatus status, uint64_t offset, uint32_t line,
                         uint32_t column, QwirObjectId object, QwirValueId value,
                         const char *format, ...);
QwirStatus qwir__diag(QwirContext *context, QwirStatus status, const char *format, ...);
void qwir__diag_clear(QwirContext *context);
bool qwir__finite(double value);

/* --- identifiers, UTF-8, builtins, registry ------------------------------ */
bool qwir__ident_dots(const char *text, size_t size, uint32_t minimum_parts, uint32_t maximum_parts);
bool qwir__utf8_valid(const uint8_t *data, size_t size);
int qwir__builtin_from_name(const char *text, size_t size);
const char *qwir__builtin_name(QwirTypeId type);
bool qwir__type_valid(const QwirContext *context, QwirTypeId type);
const QwirTypeRecord *qwir__type_record(const QwirContext *context, QwirTypeId type);
const QwirTypeRecord *qwir__type_by_key(const QwirContext *context, const char *namespace_name,
                                        size_t namespace_size, const char *name, size_t name_size,
                                        uint32_t version);
bool qwir__type_is_object_kind(const QwirContext *context, QwirTypeId type);
bool qwir__type_is_resource_kind(const QwirContext *context, QwirTypeId type);
bool qwir__type_is_block_capable(const QwirContext *context, QwirTypeId type);
const QwirRelationRecord *qwir__relation_record(const QwirContext *context, QwirRelationId relation);
const QwirPropertyRecord *qwir__property_decl(const QwirTypeRecord *type, const char *name);
bool qwir__property_name(const QwirContext *context, QwirTypeId object_type, const char *name,
                         const QwirPropertyRecord **out_decl);

/* --- state, blocks, values ----------------------------------------------- */
void qwir__state_clear(QwirContext *context, QwirState *state);
QwirStatus qwir__state_clone(QwirContext *context, QwirState *destination,
                             const QwirState *source);
const QwirObjectRecord *qwir__object_find(const QwirState *state, QwirObjectId object,
                                          uint32_t *out_index);
QwirObjectRecord *qwir__object_find_mut(QwirState *state, QwirObjectId object, uint32_t *out_index);
const QwirOperationRecord *qwir__operation_find(const QwirState *state, QwirValueId value,
                                                uint32_t *out_index);
QwirOperationRecord *qwir__operation_find_mut(QwirState *state, QwirValueId value,
                                              uint32_t *out_index);
const QwirBlockSlot *qwir__block_slot_find(const QwirState *state, QwirBlockId block,
                                           uint32_t *out_index);
QwirBlockSlot *qwir__block_slot_find_mut(QwirState *state, QwirBlockId block, uint32_t *out_index);
QwirPropertySlot *qwir__property_slot_find(QwirObjectRecord *object, const char *key,
                                            uint32_t *out_index);
const QwirPropertySlot *qwir__property_slot_find_const(const QwirObjectRecord *object,
                                                       const char *key, uint32_t *out_index);

void qwir__block_retain(QwirBlock *block);
void qwir__block_release(QwirContext *context, QwirBlock *block);
void qwir__value_clear(QwirContext *context, QwirValue *value);
QwirStatus qwir__value_copy(QwirContext *context, QwirValue *destination, const QwirValue *source);

QwirStatus qwir__validate_state(QwirContext *context, const QwirState *state);
QwirStatus qwir__check_value(QwirContext *context, const QwirState *state, const QwirValue *value,
                             QwirObjectId owner_object, QwirValueId owner_value);

/* --- binary decoder bridge (all operate on an empty freshly begun draft) -- */
QwirStatus qwir__txn_prepare_import(QwirTransaction *transaction, uint64_t revision,
                                    uint64_t next_object_id, uint64_t next_block_id,
                                    uint64_t next_value_id);
QwirStatus qwir__txn_add_object_with_id(QwirTransaction *transaction, QwirObjectId id,
                                        QwirTypeId type, const char *module, const char *symbol);
QwirStatus qwir__txn_add_operation_with_id(QwirTransaction *transaction, QwirValueId id,
                                           const char *module, const char *name,
                                           QwirTypeId result_type);
QwirStatus qwir__txn_block_import(QwirTransaction *transaction, QwirBlockId id, QwirTypeId type,
                                  const uint8_t *data, size_t size);
QwirStatus qwir__txn_extra_add(QwirTransaction *transaction, uint32_t type, uint32_t flags,
                               uint64_t id, const uint8_t *data, size_t size);

#endif /* QUIREWISE_IR_INTERNAL_H */
