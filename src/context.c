#include "ir_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QWIR_MEM_MAGIC UINT64_C(0x515749524D454D31)

typedef union QwirMemHeader {
    struct {
        size_t size;
        uint64_t magic;
    } fields;
    QwIrMaxAlign alignment;
} QwirMemHeader;

static void *qwir_default_alloc(void *user_data, size_t size)
{
    (void)user_data;
    return malloc(size);
}

static void qwir_default_free(void *user_data, void *pointer)
{
    (void)user_data;
    free(pointer);
}

unsigned int qwir_version_number(void)
{
    return ((unsigned int)QWIR_VERSION_MAJOR << 16) |
           ((unsigned int)QWIR_VERSION_MINOR << 8) |
           (unsigned int)QWIR_VERSION_PATCH;
}

const char *qwir_version_string(void)
{
    return QWIR_VERSION_STRING;
}

const char *qwir_status_name(QwirStatus status)
{
    switch (status) {
    case QWIR_OK: return "ok";
    case QWIR_E_INVALID_ARGUMENT: return "invalid_argument";
    case QWIR_E_VERSION: return "version";
    case QWIR_E_NOMEM: return "nomem";
    case QWIR_E_BUDGET: return "budget";
    case QWIR_E_STATE: return "state";
    case QWIR_E_NOT_FOUND: return "not_found";
    case QWIR_E_DUPLICATE: return "duplicate";
    case QWIR_E_TYPE_MISMATCH: return "type_mismatch";
    case QWIR_E_DANGLING: return "dangling";
    case QWIR_E_CYCLE: return "cycle";
    case QWIR_E_SYNTAX: return "syntax";
    case QWIR_E_OVERFLOW: return "overflow";
    case QWIR_E_UNSUPPORTED: return "unsupported";
    case QWIR_E_TRUNCATED: return "truncated";
    case QWIR_E_CORRUPT: return "corrupt";
    case QWIR_E_LIMIT: return "limit";
    case QWIR_E_INVALID_UTF8: return "invalid_utf8";
    default: return "unknown";
    }
}

void qwir__diag_clear(QwirContext *context)
{
    if (context == NULL) {
        return;
    }
    memset(&context->diagnostic, 0, sizeof(context->diagnostic));
    context->diagnostic.code = QWIR_OK;
    context->diagnostic.message = context->diagnostic_message;
    context->diagnostic_message[0] = '\0';
}

QwirStatus qwir__diag_ex(QwirContext *context, QwirStatus status, uint64_t offset, uint32_t line,
                         uint32_t column, QwirObjectId object, QwirValueId value,
                         const char *format, ...)
{
    if (context == NULL) {
        return status;
    }
    context->diagnostic.code = status;
    context->diagnostic.offset = offset;
    context->diagnostic.line = line;
    context->diagnostic.column = column;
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

QwirStatus qwir__diag(QwirContext *context, QwirStatus status, const char *format, ...)
{
    if (context == NULL) {
        return status;
    }
    context->diagnostic.code = status;
    context->diagnostic.offset = 0;
    context->diagnostic.line = 0;
    context->diagnostic.column = 0;
    context->diagnostic.object = QWIR_OBJECT_ID_NONE;
    context->diagnostic.value = QWIR_VALUE_ID_NONE;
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

bool qwir__finite(double value)
{
    return value == value && value <= DBL_MAX && value >= -DBL_MAX;
}

static void qwir_account_failure(QwirContext *context)
{
    (void)atomic_fetch_add(&context->allocation_failures, UINT64_C(1));
}

void *qwir__alloc(QwirContext *context, size_t size, QwirStatus *out_status)
{
    QwirMemHeader *header;
    size_t total;
    uint64_t current;

    if (out_status != NULL) {
        *out_status = QWIR_E_INVALID_ARGUMENT;
    }
    if (context == NULL || out_status == NULL || size == 0 ||
        size > SIZE_MAX - sizeof(QwirMemHeader)) {
        if (context != NULL && out_status != NULL) {
            *out_status = QWIR_E_OVERFLOW;
        }
        return NULL;
    }
    total = sizeof(QwirMemHeader) + size;
    (void)atomic_fetch_add(&context->allocation_requests, UINT64_C(1));
    if (context->fail_at > 0) {
        context->fail_at--;
        if (context->fail_at == 0) {
            qwir_account_failure(context);
            *out_status = QWIR_E_NOMEM;
            return NULL;
        }
    }
    current = atomic_load(&context->outstanding_bytes);
    if (context->memory_limit != 0 &&
        ((uint64_t)total > context->memory_limit ||
         current > context->memory_limit - (uint64_t)total)) {
        qwir_account_failure(context);
        *out_status = QWIR_E_BUDGET;
        return NULL;
    }
    header = (QwirMemHeader *)context->alloc_fn(context->allocator_user_data, total);
    if (header == NULL) {
        qwir_account_failure(context);
        *out_status = QWIR_E_NOMEM;
        return NULL;
    }
    header->fields.size = size;
    header->fields.magic = QWIR_MEM_MAGIC;
    {
        uint64_t previous = atomic_fetch_add(&context->outstanding_bytes, (uint64_t)total);
        uint64_t now = previous + (uint64_t)total;
        uint64_t peak = atomic_load(&context->peak_bytes);
        while (now > peak &&
               !atomic_compare_exchange_weak(&context->peak_bytes, &peak, now)) {
        }
    }
    (void)atomic_fetch_add(&context->live_allocations, UINT64_C(1));
    *out_status = QWIR_OK;
    return (void *)(header + 1);
}

void *qwir__alloc_zero(QwirContext *context, size_t size, QwirStatus *out_status)
{
    void *pointer = qwir__alloc(context, size, out_status);
    if (pointer != NULL) {
        memset(pointer, 0, size);
    }
    return pointer;
}

void qwir__free(QwirContext *context, void *pointer)
{
    QwirMemHeader *header;
    uint64_t total;

    if (context == NULL || pointer == NULL) {
        return;
    }
    header = ((QwirMemHeader *)pointer) - 1;
    if (header->fields.magic != QWIR_MEM_MAGIC) {
        (void)fprintf(stderr, "quirewise-ir: invalid allocation passed to qwir__free\n");
        abort();
    }
    total = (uint64_t)sizeof(QwirMemHeader) + (uint64_t)header->fields.size;
    header->fields.magic = 0;
    (void)atomic_fetch_sub(&context->outstanding_bytes, total);
    (void)atomic_fetch_sub(&context->live_allocations, UINT64_C(1));
    (void)atomic_fetch_add(&context->free_requests, UINT64_C(1));
    context->free_fn(context->allocator_user_data, header);
}

void *qwir__realloc(QwirContext *context, void *pointer, size_t old_size, size_t new_size,
                    QwirStatus *out_status)
{
    void *replacement;

    if (out_status == NULL) {
        return NULL;
    }
    if (context == NULL) {
        *out_status = QWIR_E_INVALID_ARGUMENT;
        return NULL;
    }
    if (new_size == 0) {
        qwir__free(context, pointer);
        *out_status = QWIR_OK;
        return NULL;
    }
    if (pointer == NULL) {
        return qwir__alloc(context, new_size, out_status);
    }
    replacement = qwir__alloc(context, new_size, out_status);
    if (replacement == NULL) {
        return NULL;
    }
    memcpy(replacement, pointer, old_size < new_size ? old_size : new_size);
    qwir__free(context, pointer);
    return replacement;
}

QwirStatus qwir__reserve_array(QwirContext *context, void **data, uint32_t *capacity,
                               uint32_t need, size_t element_size)
{
    uint32_t old_capacity;
    uint32_t new_capacity;
    size_t old_bytes;
    size_t new_bytes;
    void *replacement;
    QwirStatus status;

    if (context == NULL || data == NULL || capacity == NULL || element_size == 0) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (need <= *capacity) {
        return QWIR_OK;
    }
    old_capacity = *capacity;
    new_capacity = old_capacity < 4 ? 4 : old_capacity;
    while (new_capacity < need) {
        if (new_capacity > UINT32_MAX / 2) {
            new_capacity = need;
            break;
        }
        new_capacity *= 2;
    }
    if (new_capacity < need ||
        (size_t)new_capacity > SIZE_MAX / element_size ||
        (size_t)old_capacity > SIZE_MAX / element_size) {
        return QWIR_E_OVERFLOW;
    }
    old_bytes = (size_t)old_capacity * element_size;
    new_bytes = (size_t)new_capacity * element_size;
    replacement = qwir__realloc(context, *data, old_bytes, new_bytes, &status);
    if (replacement == NULL) {
        return status;
    }
    memset((unsigned char *)replacement + old_bytes, 0, new_bytes - old_bytes);
    *data = replacement;
    *capacity = new_capacity;
    return QWIR_OK;
}

char *qwir__strndup(QwirContext *context, const char *text, size_t size, QwirStatus *out_status)
{
    char *copy;

    if (out_status != NULL) {
        *out_status = QWIR_E_INVALID_ARGUMENT;
    }
    if (context == NULL || out_status == NULL || (text == NULL && size != 0) ||
        size == SIZE_MAX) {
        return NULL;
    }
    copy = (char *)qwir__alloc(context, size + 1, out_status);
    if (copy == NULL) {
        return NULL;
    }
    if (size != 0) {
        memcpy(copy, text, size);
    }
    copy[size] = '\0';
    return copy;
}

char *qwir__strdup(QwirContext *context, const char *text, QwirStatus *out_status)
{
    if (text == NULL) {
        if (out_status != NULL) {
            *out_status = QWIR_E_INVALID_ARGUMENT;
        }
        return NULL;
    }
    return qwir__strndup(context, text, strlen(text), out_status);
}

QwirStatus qwir_context_create(const QwirContextOptions *options, QwirContext **out_context)
{
    QwirAllocFn alloc_fn = qwir_default_alloc;
    QwirFreeFn free_fn = qwir_default_free;
    void *user_data = NULL;
    uint64_t memory_limit = 0;
    QwirContext *context;

    if (out_context == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_context = NULL;
    if (options != NULL) {
        if (options->struct_size < (uint32_t)sizeof(QwirContextOptions) ||
            options->abi_version != (uint32_t)QWIR_ABI_VERSION) {
            return QWIR_E_VERSION;
        }
        if ((options->alloc_fn == NULL) != (options->free_fn == NULL)) {
            return QWIR_E_INVALID_ARGUMENT;
        }
        if (options->alloc_fn != NULL) {
            alloc_fn = options->alloc_fn;
            free_fn = options->free_fn;
            user_data = options->allocator_user_data;
        }
        memory_limit = options->memory_limit;
    }
    context = (QwirContext *)alloc_fn(user_data, sizeof(QwirContext));
    if (context == NULL) {
        return QWIR_E_NOMEM;
    }
    memset(context, 0, sizeof(*context));
    context->alloc_fn = alloc_fn;
    context->free_fn = free_fn;
    context->allocator_user_data = user_data;
    context->memory_limit = memory_limit;
    atomic_init(&context->outstanding_bytes, 0);
    atomic_init(&context->peak_bytes, 0);
    atomic_init(&context->live_allocations, 0);
    atomic_init(&context->allocation_requests, 0);
    atomic_init(&context->allocation_failures, 0);
    atomic_init(&context->free_requests, 0);
    context->next_type_id = QWIR_FIRST_CUSTOM_TYPE;
    context->next_relation_id = 1;
    qwir__diag_clear(context);
    *out_context = context;
    return QWIR_OK;
}

void qwir_context_release(QwirContext *context)
{
    QwirFreeFn free_fn;
    void *user_data;
    uint32_t index;
    uint32_t property;

    if (context == NULL) {
        return;
    }
    for (index = 0; index < context->type_count; index++) {
        QwirTypeRecord *type = &context->types[index];
        for (property = 0; property < type->property_count; property++) {
            qwir__free(context, type->properties[property].name);
        }
        qwir__free(context, type->properties);
        qwir__free(context, type->namespace_name);
        qwir__free(context, type->name);
    }
    qwir__free(context, context->types);
    for (index = 0; index < context->relation_count; index++) {
        qwir__free(context, context->relations[index].name);
    }
    qwir__free(context, context->relations);
    free_fn = context->free_fn;
    user_data = context->allocator_user_data;
    free_fn(user_data, context);
}

const QwirDiagnostic *qwir_context_diagnostic(const QwirContext *context)
{
    if (context == NULL) {
        return NULL;
    }
    return &context->diagnostic;
}

QwirStatus qwir_context_memory(const QwirContext *context, QwirMemoryStats *out_stats)
{
    if (context == NULL || out_stats == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    out_stats->outstanding_bytes = atomic_load(&context->outstanding_bytes);
    out_stats->peak_bytes = atomic_load(&context->peak_bytes);
    out_stats->memory_limit = context->memory_limit;
    out_stats->allocation_requests = atomic_load(&context->allocation_requests);
    out_stats->allocation_failures = atomic_load(&context->allocation_failures);
    out_stats->free_requests = atomic_load(&context->free_requests);
    out_stats->live_allocations = atomic_load(&context->live_allocations);
    return QWIR_OK;
}

QwirStatus qwir_context_inject_allocation_failure(QwirContext *context, uint64_t nth)
{
    if (context == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    context->fail_at = nth;
    return QWIR_OK;
}

QwirStatus qwir_unit_convert(QwirUnit from, QwirUnit to, double value, double dpi,
                             double *out_value)
{
    double result;

    if (out_value == NULL || !qwir__finite(value) ||
        from < QWIR_UNIT_PT || from > QWIR_UNIT_MS ||
        to < QWIR_UNIT_PT || to > QWIR_UNIT_MS) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (from == to) {
        *out_value = value;
        return QWIR_OK;
    }
    /* Physical lengths (pt, mm), pixels, angle and duration are distinct
     * dimensions. Only pt/mm and pt-or-mm/px can change units. */
    if ((from == QWIR_UNIT_DEG || from == QWIR_UNIT_MS) ||
        (to == QWIR_UNIT_DEG || to == QWIR_UNIT_MS)) {
        return QWIR_E_TYPE_MISMATCH;
    }
    if (from == QWIR_UNIT_PX && to == QWIR_UNIT_PT) {
        if (!qwir__finite(dpi) || dpi <= 0.0) {
            return QWIR_E_INVALID_ARGUMENT;
        }
        result = value * 72.0 / dpi;
    } else if (from == QWIR_UNIT_PX && to == QWIR_UNIT_MM) {
        if (!qwir__finite(dpi) || dpi <= 0.0) {
            return QWIR_E_INVALID_ARGUMENT;
        }
        result = value * 25.4 / dpi;
    } else if (from == QWIR_UNIT_PT && to == QWIR_UNIT_PX) {
        if (!qwir__finite(dpi) || dpi <= 0.0) {
            return QWIR_E_INVALID_ARGUMENT;
        }
        result = value * dpi / 72.0;
    } else if (from == QWIR_UNIT_MM && to == QWIR_UNIT_PX) {
        if (!qwir__finite(dpi) || dpi <= 0.0) {
            return QWIR_E_INVALID_ARGUMENT;
        }
        result = value * dpi / 25.4;
    } else if (from == QWIR_UNIT_MM && to == QWIR_UNIT_PT) {
        result = value * 72.0 / 25.4;
    } else if (from == QWIR_UNIT_PT && to == QWIR_UNIT_MM) {
        result = value * 25.4 / 72.0;
    } else {
        return QWIR_E_TYPE_MISMATCH;
    }
    if (!qwir__finite(result)) {
        return QWIR_E_OVERFLOW;
    }
    *out_value = result;
    return QWIR_OK;
}

QwirValue qwir_value_bool(bool value)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = (QwirTypeId)QWIR_TYPE_BOOL;
    result.kind = QWIR_VALUE_BOOL;
    result.as.boolean = value;
    return result;
}

QwirValue qwir_value_int(int64_t value)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = (QwirTypeId)QWIR_TYPE_INT;
    result.kind = QWIR_VALUE_INT;
    result.as.integer = value;
    return result;
}

QwirValue qwir_value_float(double value)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = (QwirTypeId)QWIR_TYPE_FLOAT;
    result.kind = QWIR_VALUE_FLOAT;
    result.as.number = value;
    return result;
}

QwirValue qwir_value_string(const char *data, size_t size)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = (QwirTypeId)QWIR_TYPE_STRING;
    result.kind = QWIR_VALUE_STRING;
    result.as.string.data = data;
    result.as.string.size = size;
    return result;
}

QwirValue qwir_value_bytes(const uint8_t *data, size_t size)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = (QwirTypeId)QWIR_TYPE_BYTES;
    result.kind = QWIR_VALUE_BYTES;
    result.as.bytes.data = data;
    result.as.bytes.size = size;
    return result;
}

static QwirValue qwir_value_number(QwirTypeId type, QwirValueKind kind, double value)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = type;
    result.kind = kind;
    result.as.number = value;
    return result;
}

QwirValue qwir_value_length(double points)
{
    return qwir_value_number((QwirTypeId)QWIR_TYPE_LENGTH, QWIR_VALUE_LENGTH, points);
}

QwirValue qwir_value_pixels(double pixels)
{
    return qwir_value_number((QwirTypeId)QWIR_TYPE_PIXELS, QWIR_VALUE_PIXELS, pixels);
}

QwirValue qwir_value_angle(double degrees)
{
    return qwir_value_number((QwirTypeId)QWIR_TYPE_ANGLE, QWIR_VALUE_ANGLE, degrees);
}

QwirValue qwir_value_duration(double milliseconds)
{
    return qwir_value_number((QwirTypeId)QWIR_TYPE_DURATION, QWIR_VALUE_DURATION, milliseconds);
}

QwirValue qwir_value_object_ref(QwirTypeId type, QwirObjectId object)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = type;
    result.kind = QWIR_VALUE_OBJECT_REF;
    result.as.object = object;
    return result;
}

QwirValue qwir_value_value_ref(QwirTypeId type, QwirValueId value)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = type;
    result.kind = QWIR_VALUE_VALUE_REF;
    result.as.value = value;
    return result;
}

QwirValue qwir_value_block_ref(QwirTypeId type, QwirBlockId block, uint64_t offset,
                                uint64_t length)
{
    QwirValue result;
    memset(&result, 0, sizeof(result));
    result.type = type;
    result.kind = QWIR_VALUE_BLOCK_REF;
    result.as.block.block = block;
    result.as.block.offset = offset;
    result.as.block.length = length;
    return result;
}
