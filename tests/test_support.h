#ifndef QUIREWISE_IR_TEST_SUPPORT_H
#define QUIREWISE_IR_TEST_SUPPORT_H

#include "quirewise/ir/ir.h"

#include <stdio.h>
#include <string.h>

#if defined(_MSC_VER)
typedef __declspec(align(16)) struct {
    unsigned char bytes[16];
} QwIrTestMaxAlign;
#else
typedef max_align_t QwIrTestMaxAlign;
#endif

#define CHECK(condition)                                                           \
    do {                                                                           \
        if (!(condition)) {                                                        \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,       \
                    #condition);                                                   \
            return 1;                                                              \
        }                                                                          \
    } while (0)

#define CHECK_STATUS(expression, expected)                                         \
    do {                                                                           \
        QwirStatus qw_test_status_ = (expression);                                 \
        if (qw_test_status_ != (expected)) {                                       \
            fprintf(stderr, "%s:%d: expected status %s (%d), got %s (%d): %s\n",   \
                    __FILE__, __LINE__, qwir_status_name(expected), (int)(expected), \
                    qwir_status_name(qw_test_status_), (int)qw_test_status_,       \
                    #expression);                                                  \
            return 1;                                                              \
        }                                                                          \
    } while (0)

#define CHECK_OK(expression) CHECK_STATUS((expression), QWIR_OK)

typedef struct QwDomain {
    QwirTypeId page;
    QwirTypeId image;
    QwirTypeId drawing;
    QwirRelationId contains;
    QwirRelationId links;
} QwDomain;

static inline QwirStatus qw_define_domain(QwirContext *context, QwDomain *domain)
{
    static const QwirPropertyDecl image_properties[] = {
        { "data", (QwirTypeId)QWIR_TYPE_BYTES, QWIR_PROPERTY_REQUIRED }
    };
    QwirPropertyDecl page_properties[4];
    QwirPropertyDecl drawing_properties[2];
    QwirTypeDecl declaration;
    QwirRelationDecl relation;
    QwirStatus status;

    memset(domain, 0, sizeof(*domain));
    page_properties[0].name = "width";
    page_properties[0].type = (QwirTypeId)QWIR_TYPE_LENGTH;
    page_properties[0].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[1].name = "height";
    page_properties[1].type = (QwirTypeId)QWIR_TYPE_LENGTH;
    page_properties[1].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[2].name = "title";
    page_properties[2].type = (QwirTypeId)QWIR_TYPE_STRING;
    page_properties[2].flags = 0;
    declaration.struct_size = (uint32_t)sizeof(declaration);
    declaration.abi_version = QWIR_ABI_VERSION;
    declaration.namespace_name = "org.quirewise.test";
    declaration.name = "Image";
    declaration.version = 1;
    declaration.kind = QWIR_TYPE_KIND_RESOURCE;
    declaration.properties = image_properties;
    declaration.property_count = 1;
    status = qwir_context_define_type(context, &declaration, &domain->image);
    if (status != QWIR_OK) {
        return status;
    }

    page_properties[3].name = "background";
    page_properties[3].type = domain->image;
    page_properties[3].flags = 0;
    declaration.name = "Page";
    declaration.kind = QWIR_TYPE_KIND_OBJECT;
    declaration.properties = page_properties;
    declaration.property_count = 4;
    status = qwir_context_define_type(context, &declaration, &domain->page);
    if (status != QWIR_OK) {
        return status;
    }

    drawing_properties[0].name = "image";
    drawing_properties[0].type = domain->image;
    drawing_properties[0].flags = 0;
    drawing_properties[1].name = "label";
    drawing_properties[1].type = (QwirTypeId)QWIR_TYPE_STRING;
    drawing_properties[1].flags = 0;
    declaration.name = "Drawing";
    declaration.kind = QWIR_TYPE_KIND_OBJECT;
    declaration.properties = drawing_properties;
    declaration.property_count = 2;
    status = qwir_context_define_type(context, &declaration, &domain->drawing);
    if (status != QWIR_OK) {
        return status;
    }

    memset(&relation, 0, sizeof(relation));
    relation.struct_size = (uint32_t)sizeof(relation);
    relation.abi_version = QWIR_ABI_VERSION;
    relation.name = "contains";
    relation.source_type = domain->page;
    relation.target_type = domain->drawing;
    relation.flags = QWIR_RELATION_ACYCLIC;
    status = qwir_context_define_relation(context, &relation, &domain->contains);
    if (status != QWIR_OK) {
        return status;
    }
    relation.name = "links";
    relation.target_type = domain->page;
    relation.flags = 0;
    return qwir_context_define_relation(context, &relation, &domain->links);
}

static inline QwirStatus qw_set_page(QwirTransaction *transaction, QwDomain domain,
                                     QwirObjectId page, double width, double height,
                                     const char *title)
{
    QwirStatus status;
    {
        QwirValue value = qwir_value_length(width);
        status = qwir_txn_set_property(transaction, page, "width", &value);
        if (status != QWIR_OK) {
            return status;
        }
    }
    {
        QwirValue value = qwir_value_length(height);
        status = qwir_txn_set_property(transaction, page, "height", &value);
        if (status != QWIR_OK) {
            return status;
        }
    }
    (void)domain;
    if (title != NULL) {
        QwirValue value = qwir_value_string(title, strlen(title));
        return qwir_txn_set_property(transaction, page, "title", &value);
    }
    return QWIR_OK;
}

static inline QwirStatus qw_add_page(QwirTransaction *transaction, QwDomain domain,
                                     const char *module, const char *symbol, double width,
                                     double height, const char *title, QwirObjectId *out_page)
{
    QwirStatus status;
    status = qwir_txn_add_object(transaction, domain.page, module, symbol, out_page);
    if (status != QWIR_OK) {
        return status;
    }
    return qw_set_page(transaction, domain, *out_page, width, height, title);
}

static inline QwirStatus qw_set_image_data(QwirTransaction *transaction, QwDomain domain,
                                           QwirObjectId image, QwirBlockId block, uint64_t size)
{
    QwirValue value = qwir_value_block_ref((QwirTypeId)QWIR_TYPE_BYTES, block, 0, size);
    (void)domain;
    return qwir_txn_set_property(transaction, image, "data", &value);
}

#endif /* QUIREWISE_IR_TEST_SUPPORT_H */
