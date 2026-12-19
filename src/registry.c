#include "ir_internal.h"

#include <string.h>

#define QWIR_MAX_NAME_BYTES 255u

static bool qwir_identifier_slice(const char *text, size_t begin, size_t end)
{
    size_t index;
    unsigned char character;

    if (begin >= end || text == NULL) {
        return false;
    }
    character = (unsigned char)text[begin];
    if (!((character >= 'A' && character <= 'Z') ||
          (character >= 'a' && character <= 'z') || character == '_')) {
        return false;
    }
    for (index = begin + 1; index < end; index++) {
        character = (unsigned char)text[index];
        if (!((character >= 'A' && character <= 'Z') ||
              (character >= 'a' && character <= 'z') ||
              (character >= '0' && character <= '9') ||
              character == '_' || character == '-')) {
            return false;
        }
    }
    return true;
}

bool qwir__ident_dots(const char *text, size_t size, uint32_t minimum_parts,
                      uint32_t maximum_parts)
{
    size_t start = 0;
    size_t index;
    uint32_t parts = 0;

    if (text == NULL || size == 0 || size > QWIR_MAX_NAME_BYTES) {
        return false;
    }
    for (index = 0; index <= size; index++) {
        if (index == size || text[index] == '.') {
            if (!qwir_identifier_slice(text, start, index)) {
                return false;
            }
            parts++;
            start = index + 1;
        }
    }
    return parts >= minimum_parts && (maximum_parts == 0 || parts <= maximum_parts);
}

bool qwir__utf8_valid(const uint8_t *data, size_t size)
{
    size_t index = 0;

    while (index < size) {
        uint8_t first = data[index];
        if (first < 0x80u) {
            index++;
            continue;
        }
        if (first >= 0xC2u && first <= 0xDFu) {
            if (index + 1 >= size || (data[index + 1] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 2;
        } else if (first == 0xE0u) {
            if (index + 2 >= size || data[index + 1] < 0xA0u || data[index + 1] > 0xBFu ||
                (data[index + 2] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 3;
        } else if ((first >= 0xE1u && first <= 0xECu) ||
                   (first >= 0xEEu && first <= 0xEFu)) {
            if (index + 2 >= size || (data[index + 1] & 0xC0u) != 0x80u ||
                (data[index + 2] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 3;
        } else if (first == 0xEDu) {
            if (index + 2 >= size || data[index + 1] < 0x80u || data[index + 1] > 0x9Fu ||
                (data[index + 2] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 3;
        } else if (first == 0xF0u) {
            if (index + 3 >= size || data[index + 1] < 0x90u || data[index + 1] > 0xBFu ||
                (data[index + 2] & 0xC0u) != 0x80u ||
                (data[index + 3] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 4;
        } else if (first >= 0xF1u && first <= 0xF3u) {
            if (index + 3 >= size || (data[index + 1] & 0xC0u) != 0x80u ||
                (data[index + 2] & 0xC0u) != 0x80u ||
                (data[index + 3] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 4;
        } else if (first == 0xF4u) {
            if (index + 3 >= size || data[index + 1] < 0x80u || data[index + 1] > 0x8Fu ||
                (data[index + 2] & 0xC0u) != 0x80u ||
                (data[index + 3] & 0xC0u) != 0x80u) {
                return false;
            }
            index += 4;
        } else {
            return false;
        }
    }
    return true;
}

static const char *const qwir_builtin_names[] = {
    NULL,
    "bool",
    "int",
    "float",
    "string",
    "bytes",
    "length",
    "pixels",
    "angle",
    "duration"
};

int qwir__builtin_from_name(const char *text, size_t size)
{
    unsigned int index;

    if (text == NULL) {
        return 0;
    }
    for (index = 1; index <= (unsigned int)QWIR_TYPE_DURATION; index++) {
        const char *name = qwir_builtin_names[index];
        if (strlen(name) == size && memcmp(name, text, size) == 0) {
            return (int)index;
        }
    }
    return 0;
}

const char *qwir__builtin_name(QwirTypeId type)
{
    if (type < (QwirTypeId)QWIR_TYPE_BOOL || type > (QwirTypeId)QWIR_TYPE_DURATION) {
        return NULL;
    }
    return qwir_builtin_names[type];
}

const QwirTypeRecord *qwir__type_record(const QwirContext *context, QwirTypeId type)
{
    uint32_t low = 0;
    uint32_t high;

    if (context == NULL || type < QWIR_FIRST_CUSTOM_TYPE || context->type_count == 0) {
        return NULL;
    }
    high = context->type_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (context->types[middle].id < type) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low < context->type_count && context->types[low].id == type) {
        return &context->types[low];
    }
    return NULL;
}

bool qwir__type_valid(const QwirContext *context, QwirTypeId type)
{
    if (type >= (QwirTypeId)QWIR_TYPE_BOOL && type <= (QwirTypeId)QWIR_TYPE_DURATION) {
        return true;
    }
    return qwir__type_record(context, type) != NULL;
}

const QwirTypeRecord *qwir__type_by_key(const QwirContext *context, const char *namespace_name,
                                        size_t namespace_size, const char *name, size_t name_size,
                                        uint32_t version)
{
    uint32_t index;

    if (context == NULL || namespace_name == NULL || name == NULL) {
        return NULL;
    }
    for (index = 0; index < context->type_count; index++) {
        const QwirTypeRecord *type = &context->types[index];
        if (type->version == version &&
            strlen(type->namespace_name) == namespace_size &&
            strlen(type->name) == name_size &&
            memcmp(type->namespace_name, namespace_name, namespace_size) == 0 &&
            memcmp(type->name, name, name_size) == 0) {
            return type;
        }
    }
    return NULL;
}

bool qwir__type_is_object_kind(const QwirContext *context, QwirTypeId type)
{
    const QwirTypeRecord *record = qwir__type_record(context, type);
    return record != NULL && record->kind == QWIR_TYPE_KIND_OBJECT;
}

bool qwir__type_is_resource_kind(const QwirContext *context, QwirTypeId type)
{
    const QwirTypeRecord *record = qwir__type_record(context, type);
    return record != NULL && record->kind == QWIR_TYPE_KIND_RESOURCE;
}

bool qwir__type_is_block_capable(const QwirContext *context, QwirTypeId type)
{
    return type == (QwirTypeId)QWIR_TYPE_BYTES || qwir__type_is_resource_kind(context, type);
}

const QwirRelationRecord *qwir__relation_record(const QwirContext *context, QwirRelationId relation)
{
    if (context == NULL || relation == 0 || relation > context->relation_count) {
        return NULL;
    }
    return &context->relations[relation - 1];
}

const QwirPropertyRecord *qwir__property_decl(const QwirTypeRecord *type, const char *name)
{
    uint32_t index;
    if (type == NULL || name == NULL) {
        return NULL;
    }
    for (index = 0; index < type->property_count; index++) {
        if (strcmp(type->properties[index].name, name) == 0) {
            return &type->properties[index];
        }
    }
    return NULL;
}

bool qwir__property_name(const QwirContext *context, QwirTypeId object_type, const char *name,
                         const QwirPropertyRecord **out_decl)
{
    const QwirTypeRecord *type = qwir__type_record(context, object_type);
    if (type == NULL || name == NULL || !qwir__ident_dots(name, strlen(name), 1, 1)) {
        return false;
    }
    if (out_decl != NULL) {
        *out_decl = qwir__property_decl(type, name);
    }
    return true;
}

static void qwir_type_local_clear(QwirContext *context, QwirTypeRecord *type)
{
    uint32_t index;
    for (index = 0; index < type->property_count; index++) {
        qwir__free(context, type->properties[index].name);
    }
    qwir__free(context, type->properties);
    qwir__free(context, type->namespace_name);
    qwir__free(context, type->name);
    memset(type, 0, sizeof(*type));
}

QwirStatus qwir_context_define_type(QwirContext *context, const QwirTypeDecl *decl,
                                    QwirTypeId *out_type)
{
    QwirTypeRecord type;
    QwirStatus status;
    uint32_t index;
    uint32_t other;
    size_t namespace_size;
    size_t name_size;

    if (out_type != NULL) {
        *out_type = QWIR_TYPE_ID_NONE;
    }
    if (context == NULL || decl == NULL || out_type == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to define_type");
    }
    if (decl->struct_size < (uint32_t)sizeof(QwirTypeDecl) ||
        decl->abi_version != (uint32_t)QWIR_ABI_VERSION) {
        return qwir__diag(context, QWIR_E_VERSION, "type declaration has an incompatible size or ABI version");
    }
    namespace_size = decl->namespace_name != NULL ? strlen(decl->namespace_name) : 0;
    name_size = decl->name != NULL ? strlen(decl->name) : 0;
    if (!qwir__ident_dots(decl->namespace_name, namespace_size, 1, 0) ||
        !qwir__ident_dots(decl->name, name_size, 1, 1)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                          "type namespace or name is not a valid identifier");
    }
    if (decl->version == 0 ||
        (decl->kind != QWIR_TYPE_KIND_OBJECT && decl->kind != QWIR_TYPE_KIND_RESOURCE) ||
        (decl->property_count != 0 && decl->properties == NULL)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "invalid type kind, version or property table");
    }
    if (qwir__type_by_key(context, decl->namespace_name, namespace_size, decl->name, name_size,
                          decl->version) != NULL) {
        return qwir__diag(context, QWIR_E_DUPLICATE, "type %s:%s@%u is already defined",
                          decl->namespace_name, decl->name, decl->version);
    }
    for (index = 0; index < decl->property_count; index++) {
        const QwirPropertyDecl *property = &decl->properties[index];
        size_t property_size = property->name != NULL ? strlen(property->name) : 0;
        if (!qwir__ident_dots(property->name, property_size, 1, 1)) {
            return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                              "property name at index %u is not a valid identifier", index);
        }
        if (!qwir__type_valid(context, property->type)) {
            return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                              "property '%s' names an unknown type", property->name);
        }
        if ((property->flags & ~(uint32_t)QWIR_PROPERTY_REQUIRED) != 0) {
            return qwir__diag(context, QWIR_E_INVALID_ARGUMENT,
                              "property '%s' has unknown flags", property->name);
        }
        for (other = 0; other < index; other++) {
            if (strcmp(decl->properties[other].name, property->name) == 0) {
                return qwir__diag(context, QWIR_E_DUPLICATE,
                                  "property '%s' is declared twice", property->name);
            }
        }
    }
    if (context->next_type_id == UINT32_MAX) {
        return qwir__diag(context, QWIR_E_OVERFLOW, "type id space exhausted");
    }
    memset(&type, 0, sizeof(type));
    type.id = context->next_type_id;
    type.kind = decl->kind;
    type.version = decl->version;
    type.namespace_name = qwir__strndup(context, decl->namespace_name, namespace_size, &status);
    if (type.namespace_name == NULL) {
        return qwir__diag(context, status, "allocation failed while defining type");
    }
    type.name = qwir__strndup(context, decl->name, name_size, &status);
    if (type.name == NULL) {
        qwir_type_local_clear(context, &type);
        return qwir__diag(context, status, "allocation failed while defining type");
    }
    if (decl->property_count != 0) {
        type.properties = (QwirPropertyRecord *)qwir__alloc_zero(
            context, (size_t)decl->property_count * sizeof(QwirPropertyRecord), &status);
        if (type.properties == NULL) {
            qwir_type_local_clear(context, &type);
            return qwir__diag(context, status, "allocation failed while defining type");
        }
        for (index = 0; index < decl->property_count; index++) {
            QwirPropertyRecord *property = &type.properties[index];
            property->type = decl->properties[index].type;
            property->flags = decl->properties[index].flags;
            property->name = qwir__strdup(context, decl->properties[index].name, &status);
            if (property->name == NULL) {
                type.property_count = index;
                qwir_type_local_clear(context, &type);
                return qwir__diag(context, status, "allocation failed while defining type");
            }
            type.property_count = index + 1;
        }
    }
    status = qwir__reserve_array(context, (void **)&context->types, &context->type_capacity,
                                 context->type_count + 1, sizeof(QwirTypeRecord));
    if (status != QWIR_OK) {
        qwir_type_local_clear(context, &type);
        return qwir__diag(context, status, "allocation failed while registering type");
    }
    context->types[context->type_count] = type;
    context->type_count++;
    context->next_type_id++;
    *out_type = type.id;
    return QWIR_OK;
}

QwirStatus qwir_context_define_relation(QwirContext *context, const QwirRelationDecl *decl,
                                        QwirRelationId *out_relation)
{
    QwirRelationRecord relation;
    QwirStatus status;
    uint32_t index;
    char *name_copy;
    size_t name_size;

    if (out_relation != NULL) {
        *out_relation = QWIR_RELATION_ID_NONE;
    }
    if (context == NULL || decl == NULL || out_relation == NULL) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "null argument to define_relation");
    }
    if (decl->struct_size < (uint32_t)sizeof(QwirRelationDecl) ||
        decl->abi_version != (uint32_t)QWIR_ABI_VERSION) {
        return qwir__diag(context, QWIR_E_VERSION,
                          "relation declaration has an incompatible size or ABI version");
    }
    name_size = decl->name != NULL ? strlen(decl->name) : 0;
    if (!qwir__ident_dots(decl->name, name_size, 1, 0)) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "relation name is not a dotted identifier");
    }
    if (!qwir__type_is_object_kind(context, decl->source_type) ||
        !qwir__type_is_object_kind(context, decl->target_type)) {
        return qwir__diag(context, QWIR_E_TYPE_MISMATCH,
                          "relation endpoints must be declared object types");
    }
    if ((decl->flags & ~(uint32_t)QWIR_RELATION_ACYCLIC) != 0) {
        return qwir__diag(context, QWIR_E_INVALID_ARGUMENT, "relation has unknown flags");
    }
    for (index = 0; index < context->relation_count; index++) {
        if (strcmp(context->relations[index].name, decl->name) == 0) {
            return qwir__diag(context, QWIR_E_DUPLICATE, "relation '%s' is already defined",
                              decl->name);
        }
    }
    if (context->next_relation_id == 0 || context->next_relation_id == UINT32_MAX) {
        return qwir__diag(context, QWIR_E_OVERFLOW, "relation id space exhausted");
    }
    name_copy = qwir__strndup(context, decl->name, name_size, &status);
    if (name_copy == NULL) {
        return qwir__diag(context, status, "allocation failed while defining relation");
    }
    memset(&relation, 0, sizeof(relation));
    relation.id = context->next_relation_id;
    relation.name = name_copy;
    relation.source_type = decl->source_type;
    relation.target_type = decl->target_type;
    relation.flags = decl->flags;
    status = qwir__reserve_array(context, (void **)&context->relations, &context->relation_capacity,
                                 context->relation_count + 1, sizeof(QwirRelationRecord));
    if (status != QWIR_OK) {
        qwir__free(context, name_copy);
        return qwir__diag(context, status, "allocation failed while registering relation");
    }
    context->relations[context->relation_count] = relation;
    context->relation_count++;
    context->next_relation_id++;
    *out_relation = relation.id;
    return QWIR_OK;
}
