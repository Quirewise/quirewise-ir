#include "test_support.h"

#include <stdint.h>
#include <string.h>

static int setup(QwirContext **context, QwDomain *domain, QwirSnapshot **root)
{
    CHECK_OK(qwir_context_create(NULL, context));
    CHECK_OK(qw_define_domain(*context, domain));
    CHECK_OK(qwir_snapshot_create(*context, root));
    return 0;
}

static int test_single_writer_and_failed_commit(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *base = NULL;
    QwirSnapshot *failed_output = (QwirSnapshot *)1;
    QwirTransaction *transaction = NULL;
    QwirTransaction *second = (QwirTransaction *)1;
    QwirObjectId page = 0;
    QwirObjectId unfinished = 0;

    CHECK(setup(&context, &domain, &root) == 0);
    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_STATUS(qwir_txn_begin(context, root, &second), QWIR_E_STATE);
    CHECK(second == NULL);
    CHECK_STATUS(qwir_txn_commit(transaction, NULL), QWIR_E_INVALID_ARGUMENT);
    CHECK_STATUS(qwir_txn_begin(context, root, &second), QWIR_E_STATE);
    CHECK_OK(qw_add_page(transaction, domain, "main", "page", 200.0, 120.0, "base", &page));
    CHECK_OK(qwir_txn_commit(transaction, &base));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(base) == 2);
    CHECK(qwir_snapshot_object_count(base) == 1);

    /* Edits stay private until commit. */
    CHECK_OK(qwir_txn_begin(context, base, &transaction));
    CHECK_OK(qwir_txn_add_object(transaction, domain.page, "main", "unfinished", &unfinished));
    CHECK(qwir_snapshot_object_count(base) == 1);
    {
        QwirObjectInfo hidden;
        CHECK_STATUS(qwir_snapshot_object(base, unfinished, &hidden), QWIR_E_NOT_FOUND);
    }
    CHECK_STATUS(qwir_txn_commit(transaction, &failed_output), QWIR_E_NOT_FOUND);
    /* The page above intentionally lacks required width/height: commit failed. */
    CHECK(failed_output == NULL);
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_NOT_FOUND);
    CHECK(qwir_snapshot_revision(base) == 2);
    CHECK(qwir_snapshot_object_count(base) == 1);
    CHECK_OK(qwir_validate(context, base));

    /* A failed commit consumes its transaction and releases the writer slot. */
    CHECK_OK(qwir_txn_begin(context, base, &transaction));
    qwir_txn_release(transaction);
    CHECK_OK(qwir_txn_begin(context, base, &transaction));
    {
        QwirSnapshot *empty_commit = NULL;
        CHECK_OK(qwir_txn_commit(transaction, &empty_commit));
        CHECK(empty_commit != NULL);
        CHECK(qwir_snapshot_revision(empty_commit) == 3);
        CHECK(qwir_snapshot_object_count(empty_commit) == 1);
        CHECK_OK(qwir_validate(context, empty_commit));
        qwir_snapshot_release(empty_commit);
    }

    qwir_snapshot_release(base);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}

static int test_blocks_cow_sharing_and_identity(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *s1 = NULL;
    QwirSnapshot *s2 = NULL;
    QwirSnapshot *s3 = NULL;
    QwirSnapshot *s4 = NULL;
    QwirSnapshot *s5 = NULL;
    QwirTransaction *transaction = NULL;
    QwirObjectId page = 0;
    QwirObjectId image = 0;
    QwirObjectId drawing = 0;
    QwirObjectId late_page = 0;
    QwirObjectId replacement = 0;
    QwirBlockId block = 0;
    QwirBlockId block2 = 0;
    QwirObjectInfo info;
    QwirBlockInfo block_info;
    QwirBytes bytes;
    QwirValue value;
    const uint8_t *first_pointer;
    const uint8_t *second_pointer;
    const uint8_t *third_pointer;

    CHECK(setup(&context, &domain, &root) == 0);
    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_OK(qw_add_page(transaction, domain, "main", "page", 200.0, 120.0, "cow", &page));
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "image", &image));
    CHECK_OK(qwir_txn_add_object(transaction, domain.drawing, "main", "drawing", &drawing));
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block));
    CHECK_OK(qwir_txn_block_append(transaction, block, "abc", 3));
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 3));
    {
        QwirValue ref = qwir_value_object_ref(domain.image, image);
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "image", &ref));
    }
    CHECK_OK(qwir_txn_link(transaction, domain.contains, page, drawing));
    CHECK_OK(qwir_txn_commit(transaction, &s1));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s1) == 2);
    CHECK_OK(qwir_snapshot_block(s1, block, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_NEW && block_info.size == 3);
    CHECK_OK(qwir_snapshot_block_data(s1, block, &bytes));
    first_pointer = bytes.data;
    CHECK(bytes.size == 3 && memcmp(bytes.data, "abc", 3) == 0);

    CHECK_OK(qwir_txn_begin(context, s1, &transaction));
    CHECK_OK(qwir_txn_block_append(transaction, block, "de", 2));
    /* Mutating the draft must not leak into the live parent snapshot. */
    CHECK_OK(qwir_snapshot_block_data(s1, block, &bytes));
    CHECK(bytes.size == 3 && bytes.data == first_pointer);
    CHECK(memcmp(bytes.data, "abc", 3) == 0);
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 5));
    CHECK_OK(qwir_txn_commit(transaction, &s2));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s2) == 3);
    CHECK_OK(qwir_snapshot_block(s2, block, &block_info));
    CHECK(block_info.size == 5 && block_info.origin == QWIR_BLOCK_ORIGIN_COPIED);
    CHECK_OK(qwir_snapshot_block_data(s2, block, &bytes));
    second_pointer = bytes.data;
    CHECK(second_pointer != first_pointer);
    CHECK(bytes.size == 5 && memcmp(bytes.data, "abcde", 5) == 0);
    CHECK_OK(qwir_snapshot_block_data(s1, block, &bytes));
    CHECK(bytes.size == 3 && bytes.data == first_pointer && memcmp(bytes.data, "abc", 3) == 0);
    CHECK_OK(qwir_snapshot_block(s1, block, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_NEW && block_info.size == 3);
    CHECK_OK(qwir_snapshot_get_property(s1, image, "data", &value));
    CHECK(value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(s2, image, "data", &value));
    CHECK(value.as.block.length == 5);
    CHECK_OK(qwir_snapshot_object(s2, page, &info));
    CHECK(info.id == page && info.type == domain.page);
    CHECK_OK(qwir_snapshot_object(s2, image, &info));
    CHECK(info.id == image && info.type == domain.image);
    CHECK_OK(qwir_snapshot_object(s2, drawing, &info));
    CHECK(info.id == drawing);

    /* An untouched block is shared by pointer, not copied. */
    CHECK_OK(qwir_txn_begin(context, s2, &transaction));
    CHECK_OK(qw_add_page(transaction, domain, "main", "late", 10.0, 20.0, "late", &late_page));
    CHECK_OK(qwir_txn_commit(transaction, &s3));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s3) == 4);
    CHECK_OK(qwir_snapshot_block(s3, block, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_SHARED && block_info.size == 5);
    CHECK_OK(qwir_snapshot_block_data(s3, block, &bytes));
    third_pointer = bytes.data;
    CHECK(third_pointer == second_pointer);
    CHECK(memcmp(bytes.data, "abcde", 5) == 0);
    CHECK_OK(qwir_snapshot_block_data(s2, block, &bytes));
    CHECK(bytes.data == second_pointer);
    CHECK_OK(qwir_snapshot_block(s2, block, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_COPIED);
    CHECK_OK(qwir_validate(context, s1));
    CHECK_OK(qwir_validate(context, s2));
    CHECK_OK(qwir_validate(context, s3));

    /* Delete an unreferenced object. Its id is never reused, old snapshots keep
       resolving it, and the block store is append-only in this prototype. */
    CHECK_OK(qwir_txn_begin(context, s3, &transaction));
    CHECK_OK(qwir_txn_clear_property(transaction, drawing, "image"));
    CHECK_OK(qwir_txn_delete_object(transaction, image));
    CHECK_OK(qwir_txn_commit(transaction, &s4));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s4) == 5);
    CHECK(qwir_snapshot_object_count(s4) == 3);
    CHECK_STATUS(qwir_snapshot_object(s4, image, &info), QWIR_E_NOT_FOUND);
    CHECK_STATUS(qwir_snapshot_find_object(s4, "main", "image", &replacement), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_snapshot_object(s3, image, &info));
    CHECK_OK(qwir_snapshot_find_object(s3, "main", "image", &replacement));
    CHECK(replacement == image);
    CHECK_OK(qwir_snapshot_find_object(s1, "main", "image", &replacement));
    CHECK(replacement == image);
    CHECK_OK(qwir_snapshot_block(s4, block, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_SHARED);

    CHECK_OK(qwir_txn_begin(context, s4, &transaction));
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "image", &replacement));
    CHECK(replacement > image && replacement > late_page);
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block2));
    CHECK(block2 > block);
    CHECK_OK(qwir_txn_block_append(transaction, block2, "\x09", 1));
    CHECK_OK(qw_set_image_data(transaction, domain, replacement, block2, 1));
    CHECK_OK(qwir_txn_commit(transaction, &s5));
    transaction = NULL;
    CHECK_OK(qwir_snapshot_find_object(s5, "main", "image", &replacement));
    CHECK(replacement != image && replacement > image);
    CHECK_STATUS(qwir_snapshot_object(s4, replacement, &info), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_snapshot_object(s3, image, &info));
    CHECK_OK(qwir_snapshot_block(s5, block2, &block_info));
    CHECK(block_info.origin == QWIR_BLOCK_ORIGIN_NEW && block_info.size == 1);
    CHECK_OK(qwir_validate(context, s5));

    qwir_snapshot_release(s5);
    qwir_snapshot_release(s4);
    qwir_snapshot_release(s3);
    qwir_snapshot_release(s2);
    qwir_snapshot_release(s1);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}

static int test_dangling_cycles_and_operations(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *s1 = NULL;
    QwirSnapshot *s2 = NULL;
    QwirSnapshot *s3 = NULL;
    QwirSnapshot *s4 = NULL;
    QwirTransaction *transaction = NULL;
    QwirRelationDecl relation;
    QwirRelationId parent = QWIR_RELATION_ID_NONE;
    QwirObjectId page_a = 0;
    QwirObjectId page_b = 0;
    QwirObjectId image = 0;
    QwirObjectId drawing = 0;
    QwirBlockId block = 0;
    QwirValue fail = qwir_value_bool(false);
    QwirValueId self_value = 0;
    QwirValueId first_value = 0;
    QwirValueId second_value = 0;
    QwirValueId op_a = 0;
    QwirValueId op_b = 0;
    QwirOperationInfo operation_info;
    QwirObjectInfo object_info;
    QwirEdge edge;
    QwirBytes bytes;

    CHECK(setup(&context, &domain, &root) == 0);
    memset(&relation, 0, sizeof(relation));
    relation.struct_size = (uint32_t)sizeof(relation);
    relation.abi_version = QWIR_ABI_VERSION;
    relation.name = "page_parent";
    relation.source_type = domain.page;
    relation.target_type = domain.page;
    relation.flags = QWIR_RELATION_ACYCLIC;
    CHECK_OK(qwir_context_define_relation(context, &relation, &parent));

    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_OK(qw_add_page(transaction, domain, "main", "a", 100.0, 100.0, "A", &page_a));
    CHECK_OK(qw_add_page(transaction, domain, "main", "b", 100.0, 100.0, "B", &page_b));
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "img", &image));
    CHECK_OK(qwir_txn_add_object(transaction, domain.drawing, "main", "draw", &drawing));
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block));
    CHECK_OK(qwir_txn_block_append(transaction, block, "\x01\x02\x03", 3));
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 3));
    {
        QwirValue image_ref = qwir_value_object_ref(domain.image, image);
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "image", &image_ref));
    }
    CHECK_OK(qwir_txn_link(transaction, domain.contains, page_a, drawing));
    CHECK_OK(qwir_txn_commit(transaction, &s1));
    transaction = NULL;
    CHECK(qwir_snapshot_object_count(s1) == 4);
    CHECK(qwir_snapshot_edge_count(s1) == 1);

    /* Deleting an object still targeted by an object reference is rejected. */
    CHECK_OK(qwir_txn_begin(context, s1, &transaction));
    CHECK_OK(qwir_txn_delete_object(transaction, image));
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_DANGLING);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s1) == 2 && qwir_snapshot_object_count(s1) == 4);
    CHECK_OK(qwir_snapshot_object(s1, image, &object_info));
    CHECK_OK(qwir_validate(context, s1));
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_DANGLING);

    /* A relation declared acyclic rejects a two-node cycle. */
    CHECK_OK(qwir_txn_begin(context, s1, &transaction));
    CHECK_OK(qwir_txn_link(transaction, parent, page_a, page_b));
    CHECK_OK(qwir_txn_link(transaction, parent, page_b, page_a));
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_CYCLE);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_CYCLE);
    CHECK(qwir_snapshot_edge_count(s1) == 1);
    CHECK_OK(qwir_validate(context, s1));

    /* The same object cycle is legal for an ordinary declared relation. */
    CHECK_OK(qwir_txn_begin(context, s1, &transaction));
    CHECK_OK(qwir_txn_link(transaction, domain.links, page_a, page_b));
    CHECK_OK(qwir_txn_link(transaction, domain.links, page_b, page_a));
    CHECK_OK(qwir_txn_commit(transaction, &s2));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s2) == 3);
    CHECK(qwir_snapshot_edge_count(s2) == 3);
    CHECK_OK(qwir_snapshot_edge_at(s2, 1, &edge));
    CHECK_OK(qwir_snapshot_edge_at(s2, 2, &edge));
    CHECK_OK(qwir_validate(context, s2));

    /* A deletion that removes one side of a two-way link is rejected until the
       incoming edge is removed; outgoing edges are removed with the object. */
    CHECK_OK(qwir_txn_begin(context, s2, &transaction));
    CHECK_OK(qwir_txn_delete_object(transaction, page_a));
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_DANGLING);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s2) == 3 && qwir_snapshot_object_count(s2) == 4);
    CHECK_OK(qwir_validate(context, s2));
    CHECK_OK(qwir_txn_begin(context, s2, &transaction));
    CHECK_OK(qwir_txn_unlink(transaction, domain.links, page_b, page_a));
    CHECK_STATUS(qwir_txn_unlink(transaction, domain.links, page_b, page_a), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_txn_delete_object(transaction, page_a));
    CHECK_OK(qwir_txn_commit(transaction, &s3));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s3) == 4);
    CHECK(qwir_snapshot_edge_count(s3) == 0);
    CHECK_STATUS(qwir_snapshot_object(s3, page_a, &object_info), QWIR_E_NOT_FOUND);
    CHECK_OK(qwir_snapshot_object(s2, page_a, &object_info));
    CHECK_OK(qwir_snapshot_edge_at(s2, 0, &edge));
    CHECK_OK(qwir_validate(context, s3));

    /* Direct self-dependency is accepted by setters so it can be reported as a
       structured validation error at commit; nothing is published. */
    CHECK_OK(qwir_txn_begin(context, s3, &transaction));
    CHECK_OK(qwir_txn_add_operation(transaction, "main", "image.grayscale", domain.image,
                                    &self_value));
    {
        QwirValue self_ref = qwir_value_value_ref(domain.image, self_value);
        CHECK_OK(qwir_txn_operation_add_input(transaction, self_value, &self_ref));
    }
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_CYCLE);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_CYCLE);
    CHECK(qwir_context_diagnostic(context)->value == self_value);
    CHECK(strstr(qwir_context_diagnostic(context)->message, "itself") != NULL);
    CHECK(qwir_snapshot_revision(s3) == 4);
    CHECK(qwir_snapshot_operation_count(s3) == 0);
    CHECK_OK(qwir_validate(context, s3));

    /* A two-operation dependency cycle is also rejected. */
    CHECK_OK(qwir_txn_begin(context, s3, &transaction));
    CHECK_OK(qwir_txn_add_operation(transaction, "main", "image.forward", domain.image, &op_a));
    CHECK_OK(qwir_txn_add_operation(transaction, "main", "image.backward", domain.image, &op_b));
    {
        QwirValue ref_b = qwir_value_value_ref(domain.image, op_b);
        QwirValue ref_a = qwir_value_value_ref(domain.image, op_a);
        CHECK_OK(qwir_txn_operation_add_input(transaction, op_a, &ref_b));
        CHECK_OK(qwir_txn_operation_add_input(transaction, op_b, &ref_a));
    }
    {
        QwirSnapshot *never = (QwirSnapshot *)1;
        CHECK_STATUS(qwir_txn_commit(transaction, &never), QWIR_E_CYCLE);
        CHECK(never == NULL);
    }
    transaction = NULL;
    CHECK(qwir_snapshot_operation_count(s3) == 0);
    CHECK_OK(qwir_validate(context, s3));

    /* Valid, typed operation graph; values are immutable and shared by refs. */
    CHECK_OK(qwir_txn_begin(context, s3, &transaction));
    CHECK_OK(qwir_txn_add_operation(transaction, "main", "image.grayscale", domain.image,
                                    &first_value));
    {
        QwirValue image_ref = qwir_value_object_ref(domain.image, image);
        QwirValue amount = qwir_value_float(0.5);
        QwirValue replacement_amount = qwir_value_float(0.75);
        QwirValue intensity = qwir_value_int(3);
        CHECK_OK(qwir_txn_operation_add_input(transaction, first_value, &image_ref));
        CHECK_OK(qwir_txn_operation_add_input(transaction, first_value, &intensity));
        CHECK_OK(qwir_txn_operation_set_parameter(transaction, first_value, "amount", &amount));
        CHECK_OK(qwir_txn_operation_set_parameter(transaction, first_value, "amount",
                                                  &replacement_amount));
    }
    CHECK_OK(qwir_txn_add_operation(transaction, "main", "image.copy", domain.image,
                                    &second_value));
    {
        QwirValue ref = qwir_value_value_ref(domain.image, first_value);
        QwirValue result_ref = qwir_value_value_ref(domain.image, second_value);
        CHECK_OK(qwir_txn_operation_add_input(transaction, second_value, &ref));
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "image", &result_ref));
    }
    {
        QwirValue fail_value_type = qwir_value_float(1.5);
        CHECK_STATUS(qwir_txn_operation_set_parameter(transaction, second_value, "bad-key%",
                                                      &fail_value_type),
                     QWIR_E_INVALID_ARGUMENT);
        CHECK_STATUS(qwir_txn_add_operation(transaction, "main", "notqualified", domain.image,
                                            &op_a),
                     QWIR_E_INVALID_ARGUMENT);
        CHECK_STATUS(qwir_txn_add_operation(transaction, "bad module", "a.b", domain.image,
                                            &op_a),
                     QWIR_E_INVALID_ARGUMENT);
        (void)fail;
    }
    CHECK_OK(qwir_txn_commit(transaction, &s4));
    transaction = NULL;
    CHECK(qwir_snapshot_revision(s4) == 5);
    CHECK(qwir_snapshot_operation_count(s4) == 2);
    CHECK(first_value == 1 && second_value == 2);
    CHECK_OK(qwir_validate(context, s4));

    CHECK_OK(qwir_snapshot_operation(s4, first_value, &operation_info));
    CHECK(operation_info.id == first_value && operation_info.result_type == domain.image);
    CHECK(strcmp(operation_info.module, "main") == 0);
    CHECK(strcmp(operation_info.name, "image.grayscale") == 0);
    CHECK(operation_info.input_count == 2 && operation_info.parameter_count == 1);
    CHECK_OK(qwir_snapshot_operation_at(s4, 1, &operation_info));
    CHECK(operation_info.id == second_value);
    {
        QwirValue operand;
        const char *key = NULL;
        QwirValue parameter;
        QwirValue input;
        CHECK_OK(qwir_snapshot_operation_input(s4, first_value, 0, &operand));
        CHECK(operand.kind == QWIR_VALUE_OBJECT_REF && operand.as.object == image);
        CHECK_OK(qwir_snapshot_operation_input(s4, first_value, 1, &operand));
        CHECK(operand.kind == QWIR_VALUE_INT && operand.as.integer == 3);
        CHECK_OK(qwir_snapshot_operation_input(s4, second_value, 0, &operand));
        CHECK(operand.kind == QWIR_VALUE_VALUE_REF && operand.as.value == first_value);
        CHECK_OK(qwir_snapshot_operation_parameter(s4, first_value, 0, &key, &parameter));
        CHECK(strcmp(key, "amount") == 0 && parameter.kind == QWIR_VALUE_FLOAT);
        CHECK(parameter.as.number == 0.75);
        CHECK_STATUS(qwir_snapshot_operation_input(s4, first_value, 2, &input),
                     QWIR_E_NOT_FOUND);
        CHECK_STATUS(qwir_snapshot_operation_parameter(s4, first_value, 1, &key, &parameter),
                     QWIR_E_NOT_FOUND);
        CHECK_STATUS(qwir_snapshot_operation(s4, 99, &operation_info), QWIR_E_NOT_FOUND);
    }
    CHECK_OK(qwir_snapshot_get_property(s4, drawing, "image", &fail));
    CHECK(fail.kind == QWIR_VALUE_VALUE_REF && fail.as.value == second_value);
    CHECK_OK(qwir_snapshot_get_property(s3, drawing, "image", &fail));
    CHECK(fail.kind == QWIR_VALUE_OBJECT_REF && fail.as.object == image);
    CHECK_OK(qwir_snapshot_block_data(s1, block, &bytes));
    CHECK(bytes.size == 3);

    qwir_snapshot_release(s4);
    qwir_snapshot_release(s3);
    qwir_snapshot_release(s2);
    qwir_snapshot_release(s1);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_single_writer_and_failed_commit();
    failures += test_blocks_cow_sharing_and_identity();
    failures += test_dangling_cycles_and_operations();
    if (failures == 0) {
        printf("quirewise_ir_transaction_test: ok\n");
    }
    return failures == 0 ? 0 : 1;
}
