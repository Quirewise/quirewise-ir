#include "test_support.h"

#include "quirewise/ir/binary.h"

#include <stdlib.h>
#include <string.h>

static uint16_t get_u16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | (uint16_t)((uint16_t)data[1] << 8));
}

static uint32_t get_u32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint64_t get_u64(const uint8_t *data)
{
    return (uint64_t)get_u32(data) | ((uint64_t)get_u32(data + 4) << 32);
}

static void put_u16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
}

static void put_u32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)(value & 0xffu);
    data[1] = (uint8_t)((value >> 8) & 0xffu);
    data[2] = (uint8_t)((value >> 16) & 0xffu);
    data[3] = (uint8_t)((value >> 24) & 0xffu);
}

static void put_u64(uint8_t *data, uint64_t value)
{
    put_u32(data, (uint32_t)(value & UINT64_C(0xffffffff)));
    put_u32(data + 4, (uint32_t)(value >> 32));
}

static int append_chunk(const uint8_t *original, size_t original_size, uint32_t type,
                        uint32_t flags, uint64_t id, const void *payload, size_t payload_size,
                        uint8_t **out_data, size_t *out_size)
{
    uint16_t header_size = get_u16(original + 12);
    uint32_t count = get_u32(original + 32);
    uint64_t total = get_u64(original + 24);
    size_t old_data_start;
    size_t new_size;
    uint8_t *data;
    uint32_t index;

    if (total != original_size) {
        return 1;
    }
    old_data_start = (size_t)header_size + (size_t)count * 32u;
    new_size = original_size + 32u + payload_size;
    data = (uint8_t *)calloc(1, new_size);
    if (data == NULL) {
        return 1;
    }
    memcpy(data, original, header_size);
    put_u64(data + 24, (uint64_t)new_size);
    put_u32(data + 32, count + 1);
    for (index = 0; index < count; index++) {
        size_t entry = (size_t)header_size + (size_t)index * 32u;
        uint64_t offset;
        memcpy(data + entry, original + entry, 32);
        offset = get_u64(data + entry + 8) + 32u;
        put_u64(data + entry + 8, offset);
    }
    {
        size_t entry = (size_t)header_size + (size_t)count * 32u;
        put_u32(data + entry, type);
        put_u32(data + entry + 4, flags);
        put_u64(data + entry + 8, (uint64_t)original_size + 32u);
        put_u64(data + entry + 16, (uint64_t)payload_size);
        put_u64(data + entry + 24, id);
    }
    memcpy(data + old_data_start + 32u, original + old_data_start,
           original_size - old_data_start);
    if (payload_size != 0) {
        memcpy(data + new_size - payload_size, payload, payload_size);
    }
    *out_data = data;
    *out_size = new_size;
    return 0;
}

static int find_chunk(const uint8_t *data, size_t size, uint32_t wanted_type, uint32_t wanted_flags,
                      uint64_t wanted_id, const uint8_t **out_payload, size_t *out_length)
{
    uint16_t header_size;
    uint32_t count;
    uint32_t index;
    if (size < 40) {
        return 0;
    }
    header_size = get_u16(data + 12);
    count = get_u32(data + 32);
    for (index = 0; index < count; index++) {
        size_t entry = (size_t)header_size + (size_t)index * 32u;
        if ((size_t)header_size + (size_t)count * 32u > size) {
            return 0;
        }
        if (get_u32(data + entry) == wanted_type && get_u32(data + entry + 4) == wanted_flags &&
            get_u64(data + entry + 24) == wanted_id) {
            uint64_t offset = get_u64(data + entry + 8);
            uint64_t length = get_u64(data + entry + 16);
            if (offset > size || length > size - offset) {
                return 0;
            }
            *out_payload = data + offset;
            *out_length = (size_t)length;
            return 1;
        }
    }
    return 0;
}

static int expect_binary_failure(QwirContext *context, const uint8_t *data, size_t size,
                                 QwirStatus expected, const char *label)
{
    QwirSnapshot *snapshot = (QwirSnapshot *)1;
    QwirStatus status = qwir_binary_decode(context, data, size, &snapshot);
    if (status != expected || snapshot != NULL) {
        fprintf(stderr, "binary failure '%s': expected %s, got %s (%s)\n", label,
                qwir_status_name(expected), qwir_status_name(status),
                qwir_context_diagnostic(context)->message);
        return 1;
    }
    if (qwir_context_diagnostic(context)->message == NULL ||
        qwir_context_diagnostic(context)->message[0] == '\0') {
        fprintf(stderr, "binary failure '%s': diagnostic message is empty\n", label);
        return 1;
    }
    return 0;
}

int main(void)
{
    QwirContext *context = NULL;
    QwirContext *blank_context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirSnapshot *roundtrip = NULL;
    QwirSnapshot *optional_result = NULL;
    QwirSnapshot *optcap_result = NULL;
    QwirTransaction *transaction = NULL;
    QwirObjectId image = 0;
    QwirObjectId page = 0;
    QwirObjectId drawing = 0;
    QwirObjectId found = 0;
    QwirBlockId block = 0;
    QwirBlockId picture_block = 0;
    QwirValueId op_gray = 0;
    QwirValueId op_copy = 0;
    QwirValue value;
    QwirObjectInfo info;
    QwirOperationInfo op_info;
    QwirBlockInfo block_info;
    QwirBytes bytes;
    QwirEdge edge;
    uint8_t *encoded = NULL;
    uint8_t *encoded_again = NULL;
    size_t encoded_size = 0;
    size_t encoded_again_size = 0;
    uint8_t *corrupt = NULL;
    uint8_t *extended = NULL;
    size_t extended_size = 0;
    const uint8_t magic[8] = { 'Q', 'W', 'I', 'R', 'B', 'I', 'N', 0 };
    const char title_text[] = "Hi\0\xE4\xB8\x96\xE7\x95\x8C";
    const size_t title_size = sizeof(title_text) - 1;
    const uint8_t extra_payload[] = { 0xde, 0xad, 0xbe, 0xef, 0x00 };
    int failures = 0;

    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_context_create(NULL, &blank_context));
    CHECK_OK(qwir_snapshot_create(context, &root));
    CHECK_OK(qwir_txn_begin(context, root, &transaction));

    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "org.example.shared", "image", &image));
    CHECK_OK(qwir_txn_block_create(transaction, QWIR_TYPE_BYTES, &block));
    CHECK_OK(qwir_txn_block_append(transaction, block, "\x01\x02\x03\x04", 4));
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 4));

    CHECK_OK(qwir_txn_add_object(transaction, domain.page, "org.example.doc", "page", &page));
    {
        QwirValue width = qwir_value_length(200.0);
        QwirValue height = qwir_value_length(72.0);
        QwirValue title = qwir_value_string(title_text, title_size);
        QwirValue ref;
        CHECK_OK(qwir_txn_set_property(transaction, page, "width", &width));
        CHECK_OK(qwir_txn_set_property(transaction, page, "height", &height));
        CHECK_OK(qwir_txn_set_property(transaction, page, "title", &title));
        CHECK_OK(qwir_txn_block_create(transaction, domain.image, &picture_block));
        CHECK_OK(qwir_txn_block_append(transaction, picture_block, "\xa1\xb2\xc3", 3));
        ref = qwir_value_block_ref(domain.image, picture_block, 0, 3);
        CHECK_OK(qwir_txn_set_property(transaction, page, "background", &ref));
    }

    CHECK_OK(qwir_txn_add_object(transaction, domain.drawing, "org.example.doc", "drawing",
                                 &drawing));
    CHECK_OK(qwir_txn_add_operation(transaction, "org.example.doc", "image.grayscale",
                                    domain.image, &op_gray));
    {
        QwirValue input = qwir_value_object_ref(domain.image, image);
        QwirValue amount = qwir_value_float(0.5);
        QwirValue label = qwir_value_string("ghost", 5);
        CHECK_OK(qwir_txn_operation_add_input(transaction, op_gray, &input));
        CHECK_OK(qwir_txn_operation_set_parameter(transaction, op_gray, "amount", &amount));
        CHECK_OK(qwir_txn_add_operation(transaction, "org.example.doc", "image.copy",
                                        domain.image, &op_copy));
        input = qwir_value_value_ref(domain.image, op_gray);
        CHECK_OK(qwir_txn_operation_add_input(transaction, op_copy, &input));
        input = qwir_value_value_ref(domain.image, op_copy);
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "image", &input));
        CHECK_OK(qwir_txn_set_property(transaction, drawing, "label", &label));
    }
    CHECK_OK(qwir_txn_link(transaction, domain.contains, page, drawing));
    CHECK_OK(qwir_txn_commit(transaction, &snapshot));
    transaction = NULL;
    CHECK_OK(qwir_validate(context, snapshot));
    CHECK(qwir_snapshot_revision(snapshot) == 2);
    CHECK(qwir_snapshot_object_count(snapshot) == 3);
    CHECK(qwir_snapshot_block_count(snapshot) == 2);
    CHECK(qwir_snapshot_operation_count(snapshot) == 2);
    CHECK(qwir_snapshot_edge_count(snapshot) == 1);

    CHECK_OK(qwir_binary_encode(context, snapshot, &encoded, &encoded_size));
    CHECK(encoded != NULL && encoded_size >= QWIR_BINARY_HEADER_SIZE);
    CHECK(memcmp(encoded, magic, 8) == 0);
    CHECK(get_u16(encoded + 8) == 0 && get_u16(encoded + 10) == 1);
    CHECK(get_u16(encoded + 12) == 40 && get_u16(encoded + 14) == 0);
    CHECK(get_u32(encoded + 16) == (QWIR_BINARY_CAP_BASE | QWIR_BINARY_CAP_BLOCKS));
    CHECK(get_u32(encoded + 20) == 0);
    CHECK(get_u64(encoded + 24) == (uint64_t)encoded_size);
    CHECK(get_u32(encoded + 32) == 3);
    CHECK(get_u32(encoded + 36) == 0);
    {
        size_t directory_start = 40;
        size_t data_start = 40 + 3 * 32;
        CHECK(get_u32(encoded + directory_start) == QWIR_BINARY_CHUNK_GRAPH);
        CHECK(get_u32(encoded + directory_start + 4) == QWIR_BINARY_CHUNK_FLAG_REQUIRED);
        CHECK(get_u64(encoded + directory_start + 8) == (uint64_t)data_start);
        CHECK(get_u64(encoded + directory_start + 24) == 0);
        CHECK(get_u32(encoded + directory_start + 32) == QWIR_BINARY_CHUNK_BLOCK);
        CHECK(get_u64(encoded + directory_start + 32 + 24) == block);
        CHECK(get_u32(encoded + directory_start + 64) == QWIR_BINARY_CHUNK_BLOCK);
        CHECK(get_u64(encoded + directory_start + 64 + 24) == picture_block);
        CHECK(get_u64(encoded + directory_start + 64 + 8) +
                  get_u64(encoded + directory_start + 64 + 16) ==
              (uint64_t)encoded_size);
    }
    CHECK_OK(qwir_binary_encode(context, snapshot, &encoded_again, &encoded_again_size));
    CHECK(encoded_again_size == encoded_size &&
          memcmp(encoded_again, encoded, encoded_size) == 0);
    qwir_binary_free(context, encoded_again);
    encoded_again = NULL;

    {
        QwirStatus decode_status = qwir_binary_decode(context, encoded, encoded_size, &roundtrip);
        if (decode_status != QWIR_OK) {
            fprintf(stderr, "binary decode failed: %s (object=%llu value=%llu): %s\n",
                    qwir_status_name(decode_status),
                    (unsigned long long)qwir_context_diagnostic(context)->object,
                    (unsigned long long)qwir_context_diagnostic(context)->value,
                    qwir_context_diagnostic(context)->message);
            return 1;
        }
    }
    CHECK_OK(qwir_validate(context, roundtrip));
    CHECK(qwir_snapshot_revision(roundtrip) == 2);
    CHECK(qwir_snapshot_object_count(roundtrip) == 3);
    CHECK(qwir_snapshot_block_count(roundtrip) == 2);
    CHECK(qwir_snapshot_operation_count(roundtrip) == 2);
    CHECK(qwir_snapshot_edge_count(roundtrip) == 1);
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.shared", "image", &found));
    CHECK(found == image);
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.doc", "page", &found));
    CHECK(found == page);
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.doc", "drawing", &found));
    CHECK(found == drawing);
    CHECK_OK(qwir_snapshot_object(roundtrip, image, &info));
    CHECK(info.type == domain.image && strcmp(info.module, "org.example.shared") == 0);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, image, "data", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == QWIR_TYPE_BYTES);
    CHECK(value.as.block.block == block && value.as.block.length == 4);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, page, "width", &value));
    CHECK(value.as.number == 200.0 && value.type == QWIR_TYPE_LENGTH);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, page, "title", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == title_size);
    CHECK(memcmp(value.as.string.data, title_text, title_size) == 0);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, page, "background", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == domain.image &&
          value.as.block.block == picture_block && value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, drawing, "image", &value));
    CHECK(value.kind == QWIR_VALUE_VALUE_REF && value.as.value == op_copy);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, drawing, "label", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == 5);
    CHECK(memcmp(value.as.string.data, "ghost", 5) == 0);
    CHECK_OK(qwir_snapshot_operation(roundtrip, op_gray, &op_info));
    CHECK(strcmp(op_info.name, "image.grayscale") == 0 && op_info.result_type == domain.image);
    CHECK(op_info.input_count == 1 && op_info.parameter_count == 1);
    CHECK_OK(qwir_snapshot_operation_input(roundtrip, op_gray, 0, &value));
    CHECK(value.kind == QWIR_VALUE_OBJECT_REF && value.as.object == image);
    {
        const char *key = NULL;
        CHECK_OK(qwir_snapshot_operation_parameter(roundtrip, op_gray, 0, &key, &value));
        CHECK(strcmp(key, "amount") == 0 && value.kind == QWIR_VALUE_FLOAT &&
              value.as.number == 0.5);
    }
    CHECK_OK(qwir_snapshot_operation_input(roundtrip, op_copy, 0, &value));
    CHECK(value.kind == QWIR_VALUE_VALUE_REF && value.as.value == op_gray);
    CHECK_OK(qwir_snapshot_block(roundtrip, block, &block_info));
    CHECK(block_info.type == QWIR_TYPE_BYTES && block_info.size == 4 &&
          block_info.origin == QWIR_BLOCK_ORIGIN_NEW);
    CHECK_OK(qwir_snapshot_block_data(roundtrip, picture_block, &bytes));
    CHECK(bytes.size == 3 && memcmp(bytes.data, "\xa1\xb2\xc3", 3) == 0);
    CHECK_OK(qwir_snapshot_edge_at(roundtrip, 0, &edge));
    CHECK(edge.relation == domain.contains && edge.source == page && edge.target == drawing);

    CHECK_OK(qwir_binary_encode(context, roundtrip, &encoded_again, &encoded_again_size));
    CHECK(encoded_again_size == encoded_size &&
          memcmp(encoded_again, encoded, encoded_size) == 0);
    qwir_binary_free(context, encoded_again);
    encoded_again = NULL;

    /* A context without the dialect types or relations rejects a typed file. */
    CHECK_STATUS(qwir_binary_decode(blank_context, encoded, encoded_size, &optional_result),
                 QWIR_E_UNSUPPORTED);
    CHECK(optional_result == NULL);

    /* Header and file-boundary failures. */
    failures += expect_binary_failure(context, encoded, encoded_size - 1, QWIR_E_TRUNCATED,
                                      "truncated file");
    failures += expect_binary_failure(context, encoded, 12, QWIR_E_TRUNCATED,
                                      "truncated header");
    corrupt = (uint8_t *)malloc(encoded_size);
    CHECK(corrupt != NULL);
    memcpy(corrupt, encoded, encoded_size);
    corrupt[0] ^= 0xffu;
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "bad magic");

    memcpy(corrupt, encoded, encoded_size);
    put_u16(corrupt + 8, 1);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_VERSION,
                                      "unsupported major");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 16, 0);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_UNSUPPORTED,
                                      "base capability missing");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 16, get_u32(corrupt + 16) | 0x40000000u);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_UNSUPPORTED,
                                      "unknown required capability");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 16, QWIR_BINARY_CAP_BASE);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "blocks present without BLOCKS capability");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 20, 0x80000000u);
    CHECK_OK(qwir_binary_decode(context, corrupt, encoded_size, &optcap_result));
    CHECK_OK(qwir_validate(context, optcap_result));
    qwir_snapshot_release(optcap_result);
    optcap_result = NULL;

    memcpy(corrupt, encoded, encoded_size);
    put_u16(corrupt + 14, 1);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_UNSUPPORTED,
                                      "unknown header flags");

    memcpy(corrupt, encoded, encoded_size);
    put_u64(corrupt + 40 + 8, (uint64_t)encoded_size + 8u);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "chunk offset out of range");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 40, 0x7777u);
    put_u32(corrupt + 40 + 4, 0);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "missing graph chunk");

    memcpy(corrupt, encoded, encoded_size);
    put_u32(corrupt + 40 + 32, QWIR_BINARY_CHUNK_GRAPH);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "duplicate graph chunk");

    memcpy(corrupt, encoded, encoded_size);
    put_u64(corrupt + 40 + 24, 1);
    failures += expect_binary_failure(context, corrupt, encoded_size, QWIR_E_CORRUPT,
                                      "nonzero graph chunk id");

    {
        uint8_t *with_trailing = (uint8_t *)malloc(encoded_size + 1);
        CHECK(with_trailing != NULL);
        memcpy(with_trailing, encoded, encoded_size);
        with_trailing[encoded_size] = 0;
        failures += expect_binary_failure(context, with_trailing, encoded_size + 1,
                                          QWIR_E_CORRUPT, "trailing byte");
        free(with_trailing);
    }
    free(corrupt);
    corrupt = NULL;

    /* Unknown optional chunks are skipped and preserved byte-for-byte. */
    CHECK(append_chunk(encoded, encoded_size, 0x7777u, 0, UINT64_C(0x123456789abc), extra_payload,
                       sizeof(extra_payload), &extended, &extended_size) == 0);
    CHECK_OK(qwir_binary_decode(context, extended, extended_size, &optional_result));
    CHECK_OK(qwir_validate(context, optional_result));
    CHECK(qwir_snapshot_object_count(optional_result) == 3);
    CHECK(qwir_snapshot_block_count(optional_result) == 2);
    CHECK(qwir_snapshot_operation_count(optional_result) == 2);
    CHECK_OK(qwir_binary_encode(context, optional_result, &encoded_again, &encoded_again_size));
    CHECK(encoded_again_size == extended_size &&
          memcmp(encoded_again, extended, extended_size) == 0);
    {
        const uint8_t *payload = NULL;
        size_t payload_length = 0;
        CHECK(find_chunk(encoded_again, encoded_again_size, 0x7777u, 0, UINT64_C(0x123456789abc),
                         &payload, &payload_length));
        CHECK(payload_length == sizeof(extra_payload) &&
              memcmp(payload, extra_payload, sizeof(extra_payload)) == 0);
    }
    qwir_binary_free(context, encoded_again);
    encoded_again = NULL;
    qwir_snapshot_release(optional_result);
    optional_result = NULL;
    free(extended);
    extended = NULL;

    /* Unknown required chunks, unknown required flags, and unknown optional
       flags are rejected. */
    CHECK(append_chunk(encoded, encoded_size, 0x7777u, QWIR_BINARY_CHUNK_FLAG_REQUIRED, 1,
                       extra_payload, sizeof(extra_payload), &extended, &extended_size) == 0);
    failures += expect_binary_failure(context, extended, extended_size, QWIR_E_UNSUPPORTED,
                                      "unknown required chunk");
    free(extended);
    extended = NULL;
    CHECK(append_chunk(encoded, encoded_size, 0x7777u, 0, 1, NULL, 0, &extended,
                       &extended_size) == 0);
    {
        /* Set an unknown flag bit on the appended optional chunk. */
        uint16_t header_size = get_u16(extended + 12);
        uint32_t count = get_u32(extended + 32);
        size_t entry = (size_t)header_size + (size_t)(count - 1) * 32u;
        put_u32(extended + entry + 4, 2);
        failures += expect_binary_failure(context, extended, extended_size, QWIR_E_UNSUPPORTED,
                                          "unknown chunk flags");
        free(extended);
        extended = NULL;
    }

    /* A structurally valid file with an optional graph (block) payload patch:
       zero-length optional chunks are accepted and preserved too. */
    CHECK(append_chunk(encoded, encoded_size, 0x7778u, 0, 7, NULL, 0, &extended,
                       &extended_size) == 0);
    CHECK_OK(qwir_binary_decode(context, extended, extended_size, &optional_result));
    CHECK(qwir_snapshot_object_count(optional_result) == 3);
    CHECK_OK(qwir_binary_encode(context, optional_result, &encoded_again, &encoded_again_size));
    CHECK(encoded_again_size == extended_size &&
          memcmp(encoded_again, extended, extended_size) == 0);
    qwir_binary_free(context, encoded_again);
    encoded_again = NULL;
    qwir_snapshot_release(optional_result);
    optional_result = NULL;
    free(extended);
    extended = NULL;
    qwir_binary_free(context, encoded);
    encoded = NULL;
    qwir_snapshot_release(roundtrip);
    qwir_snapshot_release(snapshot);
    qwir_snapshot_release(root);
    qwir_context_release(blank_context);
    qwir_context_release(context);
    if (failures != 0) {
        fprintf(stderr, "quirewise_ir_binary_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("quirewise_ir_binary_test: ok\n");
    return 0;
}
