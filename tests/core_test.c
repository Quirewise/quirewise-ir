#include "test_support.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void *test_dummy_alloc(void *user_data, size_t size)
{
    (void)user_data;
    (void)size;
    return NULL;
}

static int test_versions_options_and_diagnostics(void)
{
    QwirContextOptions options = QWIR_CONTEXT_OPTIONS_INIT;
    QwirContextOptions zero;
    QwirContext *context = NULL;
    QwirMemoryStats stats;

    CHECK(qwir_version_number() == 0x000100u);
    CHECK(strcmp(qwir_version_string(), "0.1.0") == 0);
    CHECK(strcmp(qwir_status_name(QWIR_E_CYCLE), "cycle") == 0);
    CHECK(strcmp(qwir_status_name((QwirStatus)9999), "unknown") == 0);

    memset(&zero, 0, sizeof(zero));
    CHECK_STATUS(qwir_context_create(&zero, &context), QWIR_E_VERSION);
    CHECK(context == NULL);
    options.abi_version = 99;
    CHECK_STATUS(qwir_context_create(&options, &context), QWIR_E_VERSION);
    options = (QwirContextOptions)QWIR_CONTEXT_OPTIONS_INIT;
    options.alloc_fn = test_dummy_alloc; /* non-null without free_fn */
    CHECK_STATUS(qwir_context_create(&options, &context), QWIR_E_INVALID_ARGUMENT);
    options = (QwirContextOptions)QWIR_CONTEXT_OPTIONS_INIT;
    options.struct_size = 0;
    CHECK_STATUS(qwir_context_create(&options, &context), QWIR_E_VERSION);
    CHECK_STATUS(qwir_context_create(NULL, NULL), QWIR_E_INVALID_ARGUMENT);
    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK(qwir_context_diagnostic(context) != NULL);
    CHECK_OK(qwir_context_memory(context, &stats));
    CHECK(stats.outstanding_bytes == 0);
    CHECK(stats.live_allocations == 0);
    CHECK(stats.peak_bytes == 0);
    CHECK(stats.allocation_requests == 0);
    CHECK_STATUS(qwir_context_memory(NULL, &stats), QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_context_inject_allocation_failure(NULL, 1), QWIR_E_INVALID_ARGUMENT);
    qwir_context_release(context);
    qwir_context_release(NULL);
    return 0;
}

static int test_units_and_values(void)
{
    double result = -1.0;
    QwirValue value;

    CHECK_OK(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PT, 600.0, 300.0, &result));
    CHECK(fabs(result - 144.0) < 1e-9);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PT, 600.0, 150.0, &result));
    CHECK(fabs(result - 288.0) < 1e-9);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PT, 600.0, 0.0, &result),
                 QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PT, 600.0, -1.0, &result),
                 QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PT, 600.0, NAN, &result),
                 QWIR_E_INVALID_ARGUMENT);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_PX, 600.0, 0.0, &result));
    CHECK(result == 600.0);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_MM, QWIR_UNIT_PT, 25.4, 0.0, &result));
    CHECK(fabs(result - 72.0) < 1e-9);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_PT, QWIR_UNIT_MM, 72.0, 0.0, &result));
    CHECK(fabs(result - 25.4) < 1e-9);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_MM, QWIR_UNIT_PX, 25.4, 96.0, &result));
    CHECK(fabs(result - 96.0) < 1e-9);
    CHECK_OK(qwir_unit_convert(QWIR_UNIT_PX, QWIR_UNIT_MM, 96.0, 96.0, &result));
    CHECK(fabs(result - 25.4) < 1e-9);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_DEG, QWIR_UNIT_MS, 1.0, 0.0, &result),
                 QWIR_E_TYPE_MISMATCH);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_PT, QWIR_UNIT_DEG, 1.0, 0.0, &result),
                 QWIR_E_TYPE_MISMATCH);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_UNKNOWN, QWIR_UNIT_PT, 1.0, 0.0, &result),
                 QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_unit_convert(QWIR_UNIT_PT, QWIR_UNIT_PT, 1.0, 0.0, NULL),
                 QWIR_E_INVALID_ARGUMENT);

    value = qwir_value_bool(true);
    CHECK(value.type == QWIR_TYPE_BOOL && value.kind == QWIR_VALUE_BOOL && value.as.boolean);
    value = qwir_value_int(-42);
    CHECK(value.type == QWIR_TYPE_INT && value.kind == QWIR_VALUE_INT && value.as.integer == -42);
    value = qwir_value_float(1.5);
    CHECK(value.type == QWIR_TYPE_FLOAT && value.as.number == 1.5);
    value = qwir_value_length(12.0);
    CHECK(value.type == QWIR_TYPE_LENGTH && value.kind == QWIR_VALUE_LENGTH);
    value = qwir_value_pixels(96.0);
    CHECK(value.type == QWIR_TYPE_PIXELS && value.kind == QWIR_VALUE_PIXELS);
    value = qwir_value_angle(90.0);
    CHECK(value.type == QWIR_TYPE_ANGLE && value.kind == QWIR_VALUE_ANGLE);
    value = qwir_value_duration(250.0);
    CHECK(value.type == QWIR_TYPE_DURATION && value.kind == QWIR_VALUE_DURATION);
    value = qwir_value_string("abc", 3);
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == 3);
    value = qwir_value_bytes((const uint8_t *)"\x01\x02", 2);
    CHECK(value.kind == QWIR_VALUE_BYTES && value.as.bytes.size == 2);
    return 0;
}

static int test_types_registry_and_graph(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirTypeDecl duplicate;
    QwirPropertyDecl page_properties[4];
    QwirRelationDecl relation;
    QwirRelationId bad_relation = 99;
    QwirTypeId bad_type = 99;
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirSnapshot *final_snapshot = NULL;
    QwirTransaction *transaction = NULL;
    QwirObjectId page = 0;
    QwirObjectId other_page = 0;
    QwirObjectId image = 0;
    QwirObjectId drawing = 0;
    QwirBlockId block = 0;
    QwirBlockId image_block = 0;
    QwirObjectInfo info;
    QwirValue value;
    QwirEdge edge;
    QwirBlockInfo block_info;
    QwirBytes bytes;
    const uint8_t payload[] = { 1, 2, 3, 4, 5 };
    const char *title = "Hello \xE4\xB8\x96\xE7\x95\x8C";
    const char *invalid_utf8 = "\xFF";
    QwirDiagnostic diagnostic_copy;

    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK(qwir_context_diagnostic(context)->code == QWIR_OK);

    page_properties[0].name = "width";
    page_properties[0].type = QWIR_TYPE_LENGTH;
    page_properties[0].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[1].name = "height";
    page_properties[1].type = QWIR_TYPE_LENGTH;
    page_properties[1].flags = QWIR_PROPERTY_REQUIRED;
    page_properties[2].name = "title";
    page_properties[2].type = QWIR_TYPE_STRING;
    page_properties[2].flags = 0;
    page_properties[3].name = "background";
    page_properties[3].type = domain.image;
    page_properties[3].flags = 0;
    memset(&duplicate, 0, sizeof(duplicate));
    duplicate.struct_size = (uint32_t)sizeof(duplicate);
    duplicate.abi_version = QWIR_ABI_VERSION;
    duplicate.namespace_name = "org.quirewise.test";
    duplicate.name = "Page";
    duplicate.version = 1;
    duplicate.kind = QWIR_TYPE_KIND_OBJECT;
    duplicate.properties = page_properties;
    duplicate.property_count = 4;
    CHECK_STATUS(qwir_context_define_type(context, &duplicate, &bad_type), QWIR_E_DUPLICATE);
    CHECK(bad_type == QWIR_TYPE_ID_NONE);
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_DUPLICATE);
    duplicate.struct_size = 0;
    CHECK_STATUS(qwir_context_define_type(context, &duplicate, &bad_type), QWIR_E_VERSION);
    duplicate.struct_size = (uint32_t)sizeof(duplicate);
    duplicate.version = 2;
    duplicate.abi_version = 77;
    CHECK_STATUS(qwir_context_define_type(context, &duplicate, &bad_type), QWIR_E_VERSION);
    duplicate.abi_version = QWIR_ABI_VERSION;
    duplicate.version = 2;
    duplicate.name = "Bad Name";
    CHECK_STATUS(qwir_context_define_type(context, &duplicate, &bad_type), QWIR_E_INVALID_ARGUMENT);

    memset(&relation, 0, sizeof(relation));
    relation.struct_size = (uint32_t)sizeof(relation);
    relation.abi_version = QWIR_ABI_VERSION;
    relation.name = "org.example.bad";
    relation.source_type = (QwirTypeId)QWIR_TYPE_LENGTH;
    relation.target_type = domain.drawing;
    CHECK_STATUS(qwir_context_define_relation(context, &relation, &bad_relation),
                 QWIR_E_TYPE_MISMATCH);
    CHECK(bad_relation == QWIR_RELATION_ID_NONE);
    relation.name = "contains";
    relation.source_type = domain.page;
    relation.target_type = domain.drawing;
    CHECK_STATUS(qwir_context_define_relation(context, &relation, &bad_relation),
                 QWIR_E_DUPLICATE);

    CHECK_OK(qwir_snapshot_create(context, &root));
    CHECK(qwir_snapshot_revision(root) == 1);
    CHECK(qwir_snapshot_object_count(root) == 0);
    CHECK(qwir_snapshot_edge_count(root) == 0);
    CHECK(qwir_snapshot_operation_count(root) == 0);
    CHECK(qwir_snapshot_block_count(root) == 0);
    CHECK_OK(qwir_validate(context, root));
    qwir_snapshot_retain(root);
    qwir_snapshot_release(root);
    CHECK_OK(qwir_validate(context, root));

    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_STATUS(qwir_txn_add_object(transaction, (QwirTypeId)QWIR_TYPE_LENGTH, "main", "bad",
                                     &page),
                 QWIR_E_TYPE_MISMATCH);
    CHECK(page == QWIR_OBJECT_ID_NONE);
    CHECK_OK(qw_add_page(transaction, domain, "main", "page", 200.0, 120.0, NULL, &page));
    CHECK(page == 1);
    CHECK_OK(qw_add_page(transaction, domain, "main", "other", 100.0, 50.0, NULL, &other_page));
    CHECK_STATUS(qw_add_page(transaction, domain, "main", "page", 1.0, 1.0, NULL, &image),
                 QWIR_E_DUPLICATE);
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "img", &image));
    CHECK_OK(qwir_txn_add_object(transaction, domain.drawing, "main", "draw", &drawing));
    CHECK(image == 3 && drawing == 4);

    CHECK_STATUS(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_INT, &block),
                 QWIR_E_TYPE_MISMATCH);
    CHECK(block == QWIR_BLOCK_ID_NONE);
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block));
    CHECK(block == 1);
    CHECK_OK(qwir_txn_block_append(transaction, block, payload, 2));
    CHECK_OK(qwir_txn_block_append(transaction, block, payload + 2, 3));
    CHECK_OK(qwir_txn_block_append(transaction, block, NULL, 0));
    CHECK_STATUS(qwir_txn_block_append(transaction, block, NULL, 1), QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_txn_block_append(transaction, 99, payload, 1), QWIR_E_NOT_FOUND);
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 5));
    CHECK_STATUS(qwir_txn_set_property(transaction, image, "data", &(QwirValue){ 0 }),
                 QWIR_E_TYPE_MISMATCH);
    {
        QwirValue wrong = qwir_value_block_ref((QwirTypeId)QWIR_TYPE_BYTES, block, 4, 2);
        CHECK_STATUS(qwir_txn_set_property(transaction, image, "data", &wrong), QWIR_E_DANGLING);
        wrong = qwir_value_block_ref(domain.image, block, 0, 5);
        CHECK_STATUS(qwir_txn_set_property(transaction, image, "data", &wrong),
                     QWIR_E_TYPE_MISMATCH);
    }
    CHECK_OK(qwir_txn_block_create(transaction, domain.image, &image_block));
    CHECK_OK(qwir_txn_block_append(transaction, image_block, payload, 5));
    CHECK_OK(qw_set_page(transaction, domain, page, 200.0, 120.0, title));
    {
        QwirValue bad_string = qwir_value_string(invalid_utf8, 1);
        QwirValue integer = qwir_value_int(1);
        QwirValue real = qwir_value_float(1.5);
        CHECK_STATUS(qwir_txn_set_property(transaction, page, "title", &bad_string),
                     QWIR_E_INVALID_UTF8);
        CHECK_STATUS(qwir_txn_set_property(transaction, page, "no_such_property", &integer),
                 QWIR_E_NOT_FOUND);
        CHECK_STATUS(qwir_txn_set_property(transaction, page, "title", &integer),
                 QWIR_E_TYPE_MISMATCH);
        CHECK_STATUS(qwir_txn_set_property(transaction, page, "title", &real),
                     QWIR_E_TYPE_MISMATCH);
    }
    {
        QwirValue image_ref = qwir_value_object_ref(domain.image, image);
        QwirValue wrong_ref = qwir_value_object_ref(domain.drawing, image);
        QwirValue block_ref = qwir_value_block_ref(domain.image, image_block, 2, 3);
        QwirValue bad_number = qwir_value_float(NAN);
        QwirValue finite_number = qwir_value_float(1.5);
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "image", &image_ref));
        CHECK_STATUS(qwir_txn_set_property(transaction, drawing, "image", &wrong_ref),
                     QWIR_E_TYPE_MISMATCH);
        CHECK_OK(qwir_txn_set_property(transaction, page, "background", &block_ref));
        CHECK_STATUS(qwir_txn_set_property(transaction, drawing, "label", &bad_number),
                     QWIR_E_INVALID_ARGUMENT);
        CHECK_STATUS(qwir_txn_set_property(transaction, drawing, "label", &finite_number),
                     QWIR_E_TYPE_MISMATCH);
    }
    CHECK_OK(qwir_txn_link(transaction, domain.contains, page, drawing));
    CHECK_STATUS(qwir_txn_link(transaction, domain.contains, drawing, page),
                 QWIR_E_TYPE_MISMATCH);
    CHECK_STATUS(qwir_txn_link(transaction, domain.contains, page, drawing),
                 QWIR_E_DUPLICATE);
    CHECK_STATUS(qwir_txn_link(transaction, 99, page, drawing), QWIR_E_NOT_FOUND);
    CHECK(qwir_context_diagnostic(context)->line == 0);
    diagnostic_copy = *qwir_context_diagnostic(context);
    CHECK(diagnostic_copy.code == QWIR_E_NOT_FOUND);
    CHECK(diagnostic_copy.message != NULL);

    CHECK_OK(qwir_txn_commit(transaction, &snapshot));
    transaction = NULL;
    CHECK(snapshot != NULL);
    CHECK(qwir_snapshot_revision(snapshot) == 2);
    CHECK(qwir_snapshot_object_count(snapshot) == 4);
    CHECK(qwir_snapshot_edge_count(snapshot) == 1);
    CHECK(qwir_snapshot_block_count(snapshot) == 2);
    CHECK_OK(qwir_validate(context, snapshot));

    CHECK_OK(qwir_snapshot_object(snapshot, page, &info));
    CHECK(info.id == page && info.type == domain.page);
    CHECK(strcmp(info.module, "main") == 0 && strcmp(info.symbol, "page") == 0);
    CHECK_OK(qwir_snapshot_object_at(snapshot, 0, &info));
    CHECK(info.id == page);
    CHECK_STATUS(qwir_snapshot_object_at(snapshot, 4, &info), QWIR_E_NOT_FOUND);
    CHECK_STATUS(qwir_snapshot_object(snapshot, 999, &info), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_snapshot_find_object(snapshot, "main", "page", &other_page));
    CHECK(other_page == page);
    CHECK_STATUS(qwir_snapshot_find_object(snapshot, "main", "missing", &other_page),
                 QWIR_E_NOT_FOUND);
    CHECK(other_page == QWIR_OBJECT_ID_NONE);

    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "width", &value));
    CHECK(value.type == QWIR_TYPE_LENGTH && value.kind == QWIR_VALUE_LENGTH);
    CHECK(value.as.number == 200.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "title", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == strlen(title));
    CHECK(memcmp(value.as.string.data, title, value.as.string.size) == 0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "background", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF);
    CHECK(value.type == domain.image && value.as.block.block == image_block &&
          value.as.block.offset == 2 && value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(snapshot, drawing, "image", &value));
    CHECK(value.kind == QWIR_VALUE_OBJECT_REF && value.as.object == image);
    CHECK_STATUS(qwir_snapshot_get_property(snapshot, page, "missing", &value),
                 QWIR_E_NOT_FOUND);
    {
        const char *key = NULL;
        CHECK_OK(qwir_snapshot_property_at(snapshot, page, 0, &key, &value));
        CHECK(strcmp(key, "width") == 0);
        CHECK_STATUS(qwir_snapshot_property_at(snapshot, page, 99, &key, &value),
                     QWIR_E_NOT_FOUND);
    }
    CHECK_OK(qwir_snapshot_edge_at(snapshot, 0, &edge));
    CHECK(edge.relation == domain.contains && edge.source == page && edge.target == drawing);
    CHECK_STATUS(qwir_snapshot_edge_at(snapshot, 1, &edge), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_snapshot_block(snapshot, block, &block_info));
    CHECK(block_info.id == block && block_info.type == QWIR_TYPE_BYTES);
    CHECK(block_info.size == 5 && block_info.origin == QWIR_BLOCK_ORIGIN_NEW);
    CHECK_OK(qwir_snapshot_block_data(snapshot, block, &bytes));
    CHECK(bytes.size == 5 && memcmp(bytes.data, payload, 5) == 0);
    CHECK_STATUS(qwir_snapshot_block(snapshot, 99, &block_info), QWIR_E_NOT_FOUND);
    CHECK_STATUS(qwir_validate(context, root), QWIR_OK);
    CHECK(qwir_snapshot_object_count(root) == 0);
    CHECK(qwir_snapshot_revision(root) == 1);

    /* Clearing a required property is accepted as an edit, then rejected at
       commit; failed commit consumes the transaction and publishes nothing. */
    CHECK_OK(qwir_txn_begin(context, snapshot, &transaction));
    CHECK_OK(qwir_txn_clear_property(transaction, page, "width"));
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_NOT_FOUND);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_snapshot_revision(snapshot) == 2);
    CHECK_OK(qwir_validate(context, snapshot));
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "width", &value));
    CHECK(value.as.number == 200.0);
    CHECK_OK(qwir_txn_begin(context, snapshot, &transaction));
    qwir_txn_release(transaction);
    CHECK_OK(qwir_txn_begin(context, snapshot, &transaction));
    CHECK_OK(qwir_txn_commit(transaction, &final_snapshot));
    CHECK(qwir_snapshot_revision(final_snapshot) == 3);

    qwir_snapshot_release(final_snapshot);
    qwir_snapshot_release(root);
    qwir_snapshot_release(snapshot);
    qwir_context_release(context);
    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_versions_options_and_diagnostics();
    failures += test_units_and_values();
    failures += test_types_registry_and_graph();
    if (failures == 0) {
        printf("quirewise_ir_core_test: ok\n");
    }
    return failures == 0 ? 0 : 1;
}
