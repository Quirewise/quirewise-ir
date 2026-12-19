#include "quirewise/ir/ir.h"

#include <stdio.h>
#include <string.h>

static void fail(const char *step, QwirStatus status, const QwirContext *context)
{
    const QwirDiagnostic *diagnostic = qwir_context_diagnostic(context);
    fprintf(stderr, "%s failed: %s", step, qwir_status_name(status));
    if (diagnostic != NULL && diagnostic->message != NULL) {
        fprintf(stderr, " (%s)", diagnostic->message);
    }
    fputc('\n', stderr);
}

#define TRY(step, expression)                                \
    do {                                                     \
        QwirStatus try_status_ = (expression);               \
        if (try_status_ != QWIR_OK) {                        \
            fail((step), try_status_, context);              \
            return 1;                                        \
        }                                                    \
    } while (0)

int main(void)
{
    QwirContext *context = NULL;
    QwirSnapshot *root = NULL;
    QwirSnapshot *first = NULL;
    QwirSnapshot *second = NULL;
    QwirTransaction *transaction = NULL;
    QwirTypeDecl type;
    QwirPropertyDecl page_properties[3];
    QwirPropertyDecl image_properties[1];
    QwirPropertyDecl drawing_properties[1];
    QwirRelationDecl relation;
    QwirTypeId page_type = 0;
    QwirTypeId image_type = 0;
    QwirTypeId drawing_type = 0;
    QwirRelationId contains = 0;
    QwirObjectId page = 0;
    QwirObjectId image = 0;
    QwirObjectId drawing = 0;
    QwirBlockId block = 0;
    QwirValueId grayscale = 0;
    QwirValue value;
    QwirBlockInfo before;
    QwirBlockInfo after;
    QwirBytes old_bytes;
    QwirBytes new_bytes;
    const uint8_t original[] = { 1, 2, 3 };
    const uint8_t extra[] = { 4, 5 };

    TRY("create context", qwir_context_create(NULL, &context));
    memset(&type, 0, sizeof(type));
    type.struct_size = (uint32_t)sizeof(type);
    type.abi_version = QWIR_ABI_VERSION;
    type.namespace_name = "org.quirewise.example";
    type.version = 1;
    type.kind = QWIR_TYPE_KIND_OBJECT;

    image_properties[0].name = "data";
    image_properties[0].type = QWIR_TYPE_BYTES;
    image_properties[0].flags = QWIR_PROPERTY_REQUIRED;
    type.name = "Image";
    type.kind = QWIR_TYPE_KIND_RESOURCE;
    type.properties = image_properties;
    type.property_count = 1;
    TRY("define Image", qwir_context_define_type(context, &type, &image_type));

    page_properties[0].name = "width";
    page_properties[0].type = QWIR_TYPE_LENGTH;
    page_properties[0].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[1].name = "height";
    page_properties[1].type = QWIR_TYPE_LENGTH;
    page_properties[1].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[2].name = "title";
    page_properties[2].type = QWIR_TYPE_STRING;
    page_properties[2].flags = 0;
    type.name = "Page";
    type.kind = QWIR_TYPE_KIND_OBJECT;
    type.properties = page_properties;
    type.property_count = 3;
    TRY("define Page", qwir_context_define_type(context, &type, &page_type));

    drawing_properties[0].name = "image";
    drawing_properties[0].type = image_type;
    drawing_properties[0].flags = 0;
    type.name = "Drawing";
    type.properties = drawing_properties;
    type.property_count = 1;
    TRY("define Drawing", qwir_context_define_type(context, &type, &drawing_type));

    memset(&relation, 0, sizeof(relation));
    relation.struct_size = (uint32_t)sizeof(relation);
    relation.abi_version = QWIR_ABI_VERSION;
    relation.name = "contains";
    relation.source_type = page_type;
    relation.target_type = drawing_type;
    relation.flags = QWIR_RELATION_ACYCLIC;
    TRY("define relation", qwir_context_define_relation(context, &relation, &contains));

    TRY("root snapshot", qwir_snapshot_create(context, &root));
    TRY("begin first transaction", qwir_txn_begin(context, root, &transaction));
    TRY("add page", qwir_txn_add_object(transaction, page_type, "main", "page", &page));
    TRY("add image", qwir_txn_add_object(transaction, image_type, "main", "image", &image));
    TRY("add drawing", qwir_txn_add_object(transaction, drawing_type, "main", "drawing",
                                           &drawing));
    TRY("create block", qwir_txn_block_create(transaction, QWIR_TYPE_BYTES, &block));
    TRY("append block", qwir_txn_block_append(transaction, block, original, sizeof(original)));
    value = qwir_value_length(200.0);
    TRY("set width", qwir_txn_set_property(transaction, page, "width", &value));
    value = qwir_value_length(120.0);
    TRY("set height", qwir_txn_set_property(transaction, page, "height", &value));
    value = qwir_value_string("Quickstart", 10);
    TRY("set title", qwir_txn_set_property(transaction, page, "title", &value));
    value = qwir_value_block_ref(QWIR_TYPE_BYTES, block, 0, sizeof(original));
    TRY("set image data", qwir_txn_set_property(transaction, image, "data", &value));
    value = qwir_value_object_ref(image_type, image);
    TRY("set drawing image", qwir_txn_set_property(transaction, drawing, "image", &value));
    TRY("link page and drawing", qwir_txn_link(transaction, contains, page, drawing));
    TRY("add operation", qwir_txn_add_operation(transaction, "main", "image.grayscale",
                                                image_type, &grayscale));
    {
        QwirValue argument = qwir_value_object_ref(image_type, image);
        QwirValue amount = qwir_value_float(0.5);
        TRY("add operation input", qwir_txn_operation_add_input(transaction, grayscale, &argument));
        TRY("set operation parameter",
            qwir_txn_operation_set_parameter(transaction, grayscale, "amount", &amount));
    }
    TRY("commit first revision", qwir_txn_commit(transaction, &first));
    transaction = NULL;
    TRY("validate first revision", qwir_validate(context, first));
    TRY("block origin", qwir_snapshot_block(first, block, &before));

    /* Edit the same logical block while `first` is still alive.  The old
       snapshot keeps its pointer and 3-byte view; the new revision pays for a
       copy-on-write block with the same stable block id. */
    TRY("begin second transaction", qwir_txn_begin(context, first, &transaction));
    TRY("append to block", qwir_txn_block_append(transaction, block, extra, sizeof(extra)));
    value = qwir_value_block_ref(QWIR_TYPE_BYTES, block, 0, sizeof(original) + sizeof(extra));
    TRY("replace image data", qwir_txn_set_property(transaction, image, "data", &value));
    TRY("commit second revision", qwir_txn_commit(transaction, &second));
    transaction = NULL;
    TRY("validate second revision", qwir_validate(context, second));
    TRY("new block origin", qwir_snapshot_block(second, block, &after));
    TRY("old block bytes", qwir_snapshot_block_data(first, block, &old_bytes));
    TRY("new block bytes", qwir_snapshot_block_data(second, block, &new_bytes));
    TRY("get image data", qwir_snapshot_get_property(second, image, "data", &value));

    printf("quickstart: ir=%s revision=%llu objects=%u blocks=%u operations=%u edges=%u\n",
           qwir_version_string(), (unsigned long long)qwir_snapshot_revision(second),
           qwir_snapshot_object_count(second), qwir_snapshot_block_count(second),
           qwir_snapshot_operation_count(second), qwir_snapshot_edge_count(second));
    printf("quickstart: block=%llu origin %u -> %u, bytes %zu -> %zu, new range [%llu,%llu)\n",
           (unsigned long long)block, (unsigned int)before.origin, (unsigned int)after.origin,
           old_bytes.size, new_bytes.size, (unsigned long long)value.as.block.offset,
           (unsigned long long)value.as.block.length);

    qwir_snapshot_release(second);
    qwir_snapshot_release(first);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}
