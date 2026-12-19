/*
 * Quirewise IR - public C11 API (prototype, ABI 1, release 0.1.0).
 *
 * The only required public entry point is this header. Optional text and
 * binary codecs have their own headers and are compiled in by CMake options.
 * All handles are context-local and are never pointers supplied by callers.
 */
#ifndef QUIREWISE_IR_IR_H
#define QUIREWISE_IR_IR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(QUIREWISE_IR_SHARED)
#    if defined(QUIREWISE_IR_EXPORTS)
#      define QWIR_API __declspec(dllexport)
#    else
#      define QWIR_API __declspec(dllimport)
#    endif
#  else
#    define QWIR_API
#  endif
#elif defined(__GNUC__) && defined(QUIREWISE_IR_SHARED)
#  define QWIR_API __attribute__((visibility("default")))
#else
#  define QWIR_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define QWIR_VERSION_MAJOR 0
#define QWIR_VERSION_MINOR 1
#define QWIR_VERSION_PATCH 0
#define QWIR_VERSION_STRING "0.1.0"
#define QWIR_ABI_VERSION 1u

#define QWIR_OBJECT_ID_NONE UINT64_C(0)
#define QWIR_VALUE_ID_NONE UINT64_C(0)
#define QWIR_BLOCK_ID_NONE UINT64_C(0)
#define QWIR_RELATION_ID_NONE 0u
#define QWIR_TYPE_ID_NONE 0u

typedef uint32_t QwirTypeId;
typedef uint64_t QwirObjectId;
typedef uint64_t QwirValueId;
typedef uint64_t QwirBlockId;
typedef uint32_t QwirRelationId;

QWIR_API unsigned int qwir_version_number(void);
QWIR_API const char *qwir_version_string(void);

/* Stable status codes. New codes may be appended; existing values never move. */
typedef enum QwirStatus {
    QWIR_OK = 0,
    QWIR_E_INVALID_ARGUMENT = 1,
    QWIR_E_VERSION = 2,
    QWIR_E_NOMEM = 3,
    QWIR_E_BUDGET = 4,
    QWIR_E_STATE = 5,
    QWIR_E_NOT_FOUND = 6,
    QWIR_E_DUPLICATE = 7,
    QWIR_E_TYPE_MISMATCH = 8,
    QWIR_E_DANGLING = 9,
    QWIR_E_CYCLE = 10,
    QWIR_E_SYNTAX = 11,
    QWIR_E_OVERFLOW = 12,
    QWIR_E_UNSUPPORTED = 13,
    QWIR_E_TRUNCATED = 14,
    QWIR_E_CORRUPT = 15,
    QWIR_E_LIMIT = 16,
    QWIR_E_INVALID_UTF8 = 17
} QwirStatus;

QWIR_API const char *qwir_status_name(QwirStatus status);

/* ------------------------------------------------------------------------- */
/* Contexts, allocators and structured diagnostics                           */
/* ------------------------------------------------------------------------- */

typedef void *(*QwirAllocFn)(void *user_data, size_t size);
typedef void (*QwirFreeFn)(void *user_data, void *pointer);

typedef struct QwirContextOptions {
    uint32_t struct_size;        /* sizeof(QwirContextOptions) or larger */
    uint32_t abi_version;        /* QWIR_ABI_VERSION */
    QwirAllocFn alloc_fn;        /* NULL together with free_fn selects malloc/free */
    QwirFreeFn free_fn;
    void *allocator_user_data;   /* passed unchanged to both callbacks */
    uint64_t memory_limit;       /* 0 = unlimited; excludes the fixed context header */
} QwirContextOptions;

#define QWIR_CONTEXT_OPTIONS_INIT \
    { (uint32_t)sizeof(QwirContextOptions), (uint32_t)QWIR_ABI_VERSION, NULL, NULL, NULL, UINT64_C(0) }

typedef struct QwirDiagnostic {
    QwirStatus code;
    uint64_t offset;             /* byte offset in a text/binary input, else 0 */
    uint32_t line;               /* 1-based text line, else 0 */
    uint32_t column;             /* 1-based text column in bytes, else 0 */
    QwirObjectId object;         /* related object id, or QWIR_OBJECT_ID_NONE */
    QwirValueId value;           /* related operation value id, or QWIR_VALUE_ID_NONE */
    const char *message;         /* borrowed from the context; never free */
} QwirDiagnostic;

typedef struct QwirMemoryStats {
    uint64_t outstanding_bytes;  /* live bytes from managed allocations */
    uint64_t peak_bytes;         /* highest outstanding_bytes observed */
    uint64_t memory_limit;       /* configured limit, 0 means unlimited */
    uint64_t allocation_requests;
    uint64_t allocation_failures;
    uint64_t free_requests;
    uint64_t live_allocations;
} QwirMemoryStats;

typedef struct QwirContext QwirContext;

/* options may be NULL for defaults. A non-NULL options block is version checked. */
QWIR_API QwirStatus qwir_context_create(const QwirContextOptions *options, QwirContext **out_context);
QWIR_API void qwir_context_release(QwirContext *context);
QWIR_API const QwirDiagnostic *qwir_context_diagnostic(const QwirContext *context);

/* Historical note: querying the last diagnostic is context-local and is not
 * thread-safe with another call that may replace it. */
QWIR_API QwirStatus qwir_context_memory(const QwirContext *context, QwirMemoryStats *out_stats);

/* Fail exactly the nth managed allocation request from now on (1-based).
 * nth = 0 cancels injection. No effect on the fixed context header. */
QWIR_API QwirStatus qwir_context_inject_allocation_failure(QwirContext *context, uint64_t nth);

/* ------------------------------------------------------------------------- */
/* Units and immutable typed values                                          */
/* ------------------------------------------------------------------------- */

typedef enum QwirUnit {
    QWIR_UNIT_UNKNOWN = 0,
    QWIR_UNIT_PT = 1,
    QWIR_UNIT_MM = 2,
    QWIR_UNIT_PX = 3,
    QWIR_UNIT_DEG = 4,
    QWIR_UNIT_MS = 5
} QwirUnit;

/* Length is canonically points, pixels stay pixels, angle degrees, duration ms.
 * Conversion between pt/mm and px requires finite dpi > 0. */
QWIR_API QwirStatus qwir_unit_convert(QwirUnit from, QwirUnit to, double value, double dpi, double *out_value);

typedef enum QwirBuiltinType {
    QWIR_TYPE_BOOL = 1,
    QWIR_TYPE_INT = 2,
    QWIR_TYPE_FLOAT = 3,
    QWIR_TYPE_STRING = 4,
    QWIR_TYPE_BYTES = 5,
    QWIR_TYPE_LENGTH = 6,
    QWIR_TYPE_PIXELS = 7,
    QWIR_TYPE_ANGLE = 8,
    QWIR_TYPE_DURATION = 9
} QwirBuiltinType;

typedef enum QwirValueKind {
    QWIR_VALUE_NONE = 0,
    QWIR_VALUE_BOOL = 1,
    QWIR_VALUE_INT = 2,
    QWIR_VALUE_FLOAT = 3,
    QWIR_VALUE_STRING = 4,
    QWIR_VALUE_BYTES = 5,
    QWIR_VALUE_LENGTH = 6,
    QWIR_VALUE_PIXELS = 7,
    QWIR_VALUE_ANGLE = 8,
    QWIR_VALUE_DURATION = 9,
    QWIR_VALUE_OBJECT_REF = 10,
    QWIR_VALUE_VALUE_REF = 11,
    QWIR_VALUE_BLOCK_REF = 12
} QwirValueKind;

typedef struct QwirValue {
    QwirTypeId type;
    QwirValueKind kind;
    union {
        bool boolean;
        int64_t integer;
        double number;             /* float, length(pt), pixels, angle(deg), duration(ms) */
        struct {
            const char *data;
            size_t size;
        } string;
        struct {
            const uint8_t *data;
            size_t size;
        } bytes;
        QwirObjectId object;       /* OBJECT_REF */
        QwirValueId value;         /* VALUE_REF: the producing operation id */
        struct {
            QwirBlockId block;     /* BLOCK_REF */
            uint64_t offset;
            uint64_t length;
        } block;
    } as;
} QwirValue;

QWIR_API QwirValue qwir_value_bool(bool value);
QWIR_API QwirValue qwir_value_int(int64_t value);
QWIR_API QwirValue qwir_value_float(double value);
QWIR_API QwirValue qwir_value_string(const char *data, size_t size);
QWIR_API QwirValue qwir_value_bytes(const uint8_t *data, size_t size);
QWIR_API QwirValue qwir_value_length(double points);
QWIR_API QwirValue qwir_value_pixels(double pixels);
QWIR_API QwirValue qwir_value_angle(double degrees);
QWIR_API QwirValue qwir_value_duration(double milliseconds);
QWIR_API QwirValue qwir_value_object_ref(QwirTypeId type, QwirObjectId object);
QWIR_API QwirValue qwir_value_value_ref(QwirTypeId type, QwirValueId value);
QWIR_API QwirValue qwir_value_block_ref(QwirTypeId type, QwirBlockId block, uint64_t offset, uint64_t length);

/* ------------------------------------------------------------------------- */
/* Context-local type and relation declarations                              */
/* ------------------------------------------------------------------------- */

typedef enum QwirTypeKind {
    QWIR_TYPE_KIND_OBJECT = 1,
    QWIR_TYPE_KIND_RESOURCE = 2
} QwirTypeKind;

enum {
    QWIR_PROPERTY_REQUIRED = 1u
};

typedef struct QwirPropertyDecl {
    const char *name;            /* ASCII identifier */
    QwirTypeId type;
    uint32_t flags;              /* QWIR_PROPERTY_REQUIRED or 0 */
} QwirPropertyDecl;

typedef struct QwirTypeDecl {
    uint32_t struct_size;        /* sizeof(QwirTypeDecl) */
    uint32_t abi_version;        /* QWIR_ABI_VERSION */
    const char *namespace_name;  /* dotted ASCII identifier */
    const char *name;            /* ASCII identifier */
    uint32_t version;            /* >= 1 */
    QwirTypeKind kind;           /* custom object or resource type */
    const QwirPropertyDecl *properties;
    uint32_t property_count;
} QwirTypeDecl;

enum {
    QWIR_RELATION_ACYCLIC = 1u
};

typedef struct QwirRelationDecl {
    uint32_t struct_size;
    uint32_t abi_version;
    const char *name;            /* dotted ASCII identifier, unique per context */
    QwirTypeId source_type;      /* registered custom type */
    QwirTypeId target_type;      /* registered custom type */
    uint32_t flags;              /* QWIR_RELATION_ACYCLIC or 0 */
} QwirRelationDecl;

QWIR_API QwirStatus qwir_context_define_type(QwirContext *context, const QwirTypeDecl *decl,
                                               QwirTypeId *out_type);
QWIR_API QwirStatus qwir_context_define_relation(QwirContext *context,
                                                  const QwirRelationDecl *decl,
                                                  QwirRelationId *out_relation);

/* ------------------------------------------------------------------------- */
/* Immutable snapshots (borrowed views stay valid while the snapshot lives)  */
/* ------------------------------------------------------------------------- */

typedef struct QwirSnapshot QwirSnapshot;

typedef enum QwirBlockOrigin {
    QWIR_BLOCK_ORIGIN_NEW = 1,       /* created in the revision that produced this snapshot */
    QWIR_BLOCK_ORIGIN_SHARED = 2,    /* identical storage to the parent revision */
    QWIR_BLOCK_ORIGIN_COPIED = 3     /* existed in parent, modified via copy-on-write */
} QwirBlockOrigin;

typedef struct QwirObjectInfo {
    QwirObjectId id;
    QwirTypeId type;
    const char *module;          /* never NULL */
    const char *symbol;          /* NULL for an anonymous object */
    uint32_t property_count;
} QwirObjectInfo;

typedef struct QwirEdge {
    QwirRelationId relation;
    QwirObjectId source;
    QwirObjectId target;
} QwirEdge;

typedef struct QwirOperationInfo {
    QwirValueId id;
    QwirTypeId result_type;
    const char *module;
    const char *name;            /* qualified dialect.operation */
    uint32_t input_count;
    uint32_t parameter_count;
} QwirOperationInfo;

typedef struct QwirBlockInfo {
    QwirBlockId id;
    QwirTypeId type;
    uint64_t size;
    QwirBlockOrigin origin;
} QwirBlockInfo;

typedef struct QwirBytes {
    const uint8_t *data;
    size_t size;
} QwirBytes;

/* A new empty root snapshot has revision 1. Snapshots are context-local. */
QWIR_API QwirStatus qwir_snapshot_create(QwirContext *context, QwirSnapshot **out_snapshot);
QWIR_API void qwir_snapshot_retain(QwirSnapshot *snapshot);
QWIR_API void qwir_snapshot_release(QwirSnapshot *snapshot);
QWIR_API uint64_t qwir_snapshot_revision(const QwirSnapshot *snapshot);
QWIR_API uint32_t qwir_snapshot_object_count(const QwirSnapshot *snapshot);
QWIR_API uint32_t qwir_snapshot_edge_count(const QwirSnapshot *snapshot);
QWIR_API uint32_t qwir_snapshot_operation_count(const QwirSnapshot *snapshot);
QWIR_API uint32_t qwir_snapshot_block_count(const QwirSnapshot *snapshot);

QWIR_API QwirStatus qwir_snapshot_object_at(const QwirSnapshot *snapshot, uint32_t index,
                                             QwirObjectInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_object(const QwirSnapshot *snapshot, QwirObjectId object,
                                         QwirObjectInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_find_object(const QwirSnapshot *snapshot, const char *module,
                                               const char *symbol, QwirObjectId *out_object);
QWIR_API QwirStatus qwir_snapshot_property_at(const QwirSnapshot *snapshot, QwirObjectId object,
                                               uint32_t index, const char **out_key,
                                               QwirValue *out_value);
QWIR_API QwirStatus qwir_snapshot_get_property(const QwirSnapshot *snapshot, QwirObjectId object,
                                                const char *key, QwirValue *out_value);

QWIR_API QwirStatus qwir_snapshot_edge_at(const QwirSnapshot *snapshot, uint32_t index,
                                           QwirEdge *out_edge);

QWIR_API QwirStatus qwir_snapshot_operation_at(const QwirSnapshot *snapshot, uint32_t index,
                                                QwirOperationInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_operation(const QwirSnapshot *snapshot, QwirValueId value,
                                             QwirOperationInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_operation_input(const QwirSnapshot *snapshot, QwirValueId value,
                                                   uint32_t index, QwirValue *out_value);
QWIR_API QwirStatus qwir_snapshot_operation_parameter(const QwirSnapshot *snapshot,
                                                       QwirValueId value, uint32_t index,
                                                       const char **out_key, QwirValue *out_value);

QWIR_API QwirStatus qwir_snapshot_block_at(const QwirSnapshot *snapshot, uint32_t index,
                                            QwirBlockInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_block(const QwirSnapshot *snapshot, QwirBlockId block,
                                         QwirBlockInfo *out_info);
QWIR_API QwirStatus qwir_snapshot_block_data(const QwirSnapshot *snapshot, QwirBlockId block,
                                              QwirBytes *out_bytes);

/* Re-runs all base checks, including required properties, dangling references,
 * declared acyclic relations and operation dependency cycles. Uses context
 * allocations transiently and never mutates the snapshot. */
QWIR_API QwirStatus qwir_validate(QwirContext *context, const QwirSnapshot *snapshot);

/* ------------------------------------------------------------------------- */
/* Single-writer transactions and atomic commit                              */
/* ------------------------------------------------------------------------- */

typedef struct QwirTransaction QwirTransaction;

/* At most one transaction may be active per context. */
QWIR_API QwirStatus qwir_txn_begin(QwirContext *context, const QwirSnapshot *base,
                                   QwirTransaction **out_txn);

/* Commit always consumes txn, whether it succeeds or fails. On success
 * *out_snapshot receives one reference. If out_snapshot is NULL the call is
 * rejected without consuming txn. */
QWIR_API QwirStatus qwir_txn_commit(QwirTransaction *txn, QwirSnapshot **out_snapshot);

/* Aborts an uncommitted transaction. Never call this after commit. */
QWIR_API void qwir_txn_release(QwirTransaction *txn);

QWIR_API QwirStatus qwir_txn_add_object(QwirTransaction *txn, QwirTypeId type, const char *module,
                                        const char *symbol, QwirObjectId *out_object);
QWIR_API QwirStatus qwir_txn_delete_object(QwirTransaction *txn, QwirObjectId object);
QWIR_API QwirStatus qwir_txn_set_property(QwirTransaction *txn, QwirObjectId object,
                                           const char *key, const QwirValue *value);
QWIR_API QwirStatus qwir_txn_clear_property(QwirTransaction *txn, QwirObjectId object,
                                             const char *key);
QWIR_API QwirStatus qwir_txn_link(QwirTransaction *txn, QwirRelationId relation,
                                  QwirObjectId source, QwirObjectId target);
QWIR_API QwirStatus qwir_txn_unlink(QwirTransaction *txn, QwirRelationId relation,
                                    QwirObjectId source, QwirObjectId target);

/* Values are immutable operation results. Adding an operation returns its value
 * id; inputs and named parameters may be attached afterwards. All operations
 * and value dependencies are validated at commit. */
QWIR_API QwirStatus qwir_txn_add_operation(QwirTransaction *txn, const char *module,
                                           const char *name, QwirTypeId result_type,
                                           QwirValueId *out_value);
QWIR_API QwirStatus qwir_txn_operation_add_input(QwirTransaction *txn, QwirValueId value,
                                                 const QwirValue *argument);
QWIR_API QwirStatus qwir_txn_operation_set_parameter(QwirTransaction *txn, QwirValueId value,
                                                     const char *key, const QwirValue *argument);

/* Blocks are typed byte payloads. Empty blocks are created first then appended
 * to in chunks. A block referenced by a live parent snapshot is copied on its
 * first append; its public block id remains stable. */
QWIR_API QwirStatus qwir_txn_block_create(QwirTransaction *txn, QwirTypeId type,
                                          QwirBlockId *out_block);
QWIR_API QwirStatus qwir_txn_block_append(QwirTransaction *txn, QwirBlockId block,
                                          const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IR_IR_H */
