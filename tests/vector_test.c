#include "test_support.h"

#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <string.h>

#include "vectors/minimal_qwb.inc"

/* This mirrors tests/vectors/minimal.qwir and pins the wire fixture together
   with tests/vectors/minimal.qwb. Change the text, vector and .inc together
   only with a deliberate protocol decision. */
static const char vector_text[] =
    "qwir 0.1;\n"
    "block $bytes1 : bytes = hex \"00ff10\";\n"
    "module org.quirewise.vector {\n"
    "  export @item;\n"
    "  %itemcopy : org.quirewise.vector:Item@1 = vector.copy(@item);\n"
    "  @item : org.quirewise.vector:Item@1 {\n"
    "    width = 10pt;\n"
    "    payload = $bytes1[0, 3];\n"
    "    raw = hex \"00ff\";\n"
    "    note = \"v\";\n"
    "    count = 2;\n"
    "    enabled = true;\n"
    "    ratio = 0.5;\n"
    "    pixels = 96px;\n"
    "    angle = 90deg;\n"
    "    duration = 250ms;\n"
    "  }\n"
    "}\n";

static QwirStatus define_vector_type(QwirContext *context, QwirTypeId *out_type)
{
    static const char *const names[10] = {
        "width", "payload", "raw", "note", "count", "enabled", "ratio", "pixels",
        "angle", "duration"
    };
    static const QwirTypeId types[10] = {
        QWIR_TYPE_LENGTH, QWIR_TYPE_BYTES, QWIR_TYPE_BYTES, QWIR_TYPE_STRING, QWIR_TYPE_INT,
        QWIR_TYPE_BOOL, QWIR_TYPE_FLOAT, QWIR_TYPE_PIXELS, QWIR_TYPE_ANGLE, QWIR_TYPE_DURATION
    };
    QwirPropertyDecl properties[10];
    QwirTypeDecl declaration;
    uint32_t index;
    for (index = 0; index < 10; index++) {
        properties[index].name = names[index];
        properties[index].type = types[index];
        properties[index].flags = index == 0 ? QWIR_PROPERTY_REQUIRED : 0;
    }
    memset(&declaration, 0, sizeof(declaration));
    declaration.struct_size = (uint32_t)sizeof(declaration);
    declaration.abi_version = QWIR_ABI_VERSION;
    declaration.namespace_name = "org.quirewise.vector";
    declaration.name = "Item";
    declaration.version = 1;
    declaration.kind = QWIR_TYPE_KIND_OBJECT;
    declaration.properties = properties;
    declaration.property_count = 10;
    return qwir_context_define_type(context, &declaration, out_type);
}

static int check_vector_snapshot(QwirContext *context, QwirTypeId item_type,
                                 const QwirSnapshot *snapshot)
{
    QwirObjectId item = QWIR_OBJECT_ID_NONE;
    QwirOperationInfo operation_info;
    QwirBytes bytes;
    QwirValue value;
    QwirValue argument;
    CHECK_OK(qwir_validate(context, snapshot));
    CHECK(qwir_snapshot_revision(snapshot) == 1);
    CHECK(qwir_snapshot_object_count(snapshot) == 1);
    CHECK(qwir_snapshot_block_count(snapshot) == 1);
    CHECK(qwir_snapshot_operation_count(snapshot) == 1);
    CHECK(qwir_snapshot_edge_count(snapshot) == 0);
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.quirewise.vector", "item", &item));
    CHECK(item == 1);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "width", &value));
    CHECK(value.type == QWIR_TYPE_LENGTH && value.as.number == 10.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "payload", &value));
    CHECK(value.type == QWIR_TYPE_BYTES && value.kind == QWIR_VALUE_BLOCK_REF &&
          value.as.block.block == 1 && value.as.block.offset == 0 &&
          value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "raw", &value));
    CHECK(value.type == QWIR_TYPE_BYTES && value.kind == QWIR_VALUE_BYTES &&
          value.as.bytes.size == 2 && value.as.bytes.data[0] == 0x00 &&
          value.as.bytes.data[1] == 0xff);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "note", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == 1 &&
          value.as.string.data[0] == 'v');
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "count", &value));
    CHECK(value.kind == QWIR_VALUE_INT && value.as.integer == 2);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "enabled", &value));
    CHECK(value.kind == QWIR_VALUE_BOOL && value.as.boolean);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "ratio", &value));
    CHECK(value.kind == QWIR_VALUE_FLOAT && value.as.number == 0.5);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "pixels", &value));
    CHECK(value.kind == QWIR_VALUE_PIXELS && value.as.number == 96.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "angle", &value));
    CHECK(value.kind == QWIR_VALUE_ANGLE && value.as.number == 90.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, item, "duration", &value));
    CHECK(value.kind == QWIR_VALUE_DURATION && value.as.number == 250.0);
    CHECK_OK(qwir_snapshot_block_data(snapshot, 1, &bytes));
    CHECK(bytes.size == 3 && memcmp(bytes.data, "\x00\xff\x10", 3) == 0);
    CHECK_OK(qwir_snapshot_operation(snapshot, 1, &operation_info));
    CHECK(strcmp(operation_info.module, "org.quirewise.vector") == 0);
    CHECK(strcmp(operation_info.name, "vector.copy") == 0);
    CHECK(operation_info.result_type == item_type);
    CHECK(operation_info.input_count == 1 && operation_info.parameter_count == 0);
    CHECK_OK(qwir_snapshot_operation_input(snapshot, 1, 0, &argument));
    CHECK(argument.kind == QWIR_VALUE_OBJECT_REF && argument.as.object == 1);
    return 0;
}

static int matches_fixture(const char *path, const void *bytes, size_t size)
{
    const unsigned char *expected = (const unsigned char *)bytes;
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    size_t i = 0;
    while (i < size && fgetc(file) == expected[i]) ++i;
    int equal = i == size && fgetc(file) == EOF && !ferror(file);
    return fclose(file) == 0 && equal;
}

int main(void)
{
    QwirContext *context = NULL;
    QwirTypeId item_type = 0;
    QwirSnapshot *from_text = NULL;
    QwirSnapshot *from_wire = NULL;
    QwirSnapshot *decoded_again = NULL;
    uint8_t *encoded = NULL;
    uint8_t *encoded_again = NULL;
    size_t encoded_size = 0;
    size_t encoded_again_size = 0;
    char *text = NULL;
    char *text_again = NULL;
    size_t text_size = 0;
    size_t text_again_size = 0;

    CHECK(matches_fixture("minimal.qwir", vector_text, sizeof(vector_text) - 1));
    CHECK(matches_fixture("minimal.qwb", qw_vector_qwb, qw_vector_qwb_size));
    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK_OK(define_vector_type(context, &item_type));
    CHECK_OK(qwir_text_decode(context, vector_text, strlen(vector_text), &from_text));
    CHECK(check_vector_snapshot(context, item_type, from_text) == 0);

    CHECK_OK(qwir_binary_encode(context, from_text, &encoded, &encoded_size));
    CHECK(encoded_size == qw_vector_qwb_size);
    CHECK(encoded != NULL && memcmp(encoded, qw_vector_qwb, qw_vector_qwb_size) == 0);

    CHECK_OK(qwir_binary_decode(context, qw_vector_qwb, qw_vector_qwb_size, &from_wire));
    CHECK(check_vector_snapshot(context, item_type, from_wire) == 0);
    CHECK_OK(qwir_binary_encode(context, from_wire, &encoded_again, &encoded_again_size));
    CHECK(encoded_again_size == qw_vector_qwb_size &&
          memcmp(encoded_again, qw_vector_qwb, qw_vector_qwb_size) == 0);

    CHECK_OK(qwir_text_encode(context, from_text, &text, &text_size));
    CHECK_OK(qwir_text_encode(context, from_wire, &text_again, &text_again_size));
    CHECK(text_size == text_again_size && memcmp(text, text_again, text_size) == 0);
    CHECK_OK(qwir_text_decode(context, text_again, text_again_size, &decoded_again));
    CHECK(check_vector_snapshot(context, item_type, decoded_again) == 0);
    qwir_binary_free(context, encoded_again);
    {
        uint8_t *final_bytes = NULL;
        size_t final_size = 0;
        CHECK_OK(qwir_binary_encode(context, decoded_again, &final_bytes, &final_size));
        CHECK(final_size == qw_vector_qwb_size &&
              memcmp(final_bytes, qw_vector_qwb, qw_vector_qwb_size) == 0);
        qwir_binary_free(context, final_bytes);
    }

    qwir_text_free(context, text_again);
    qwir_text_free(context, text);
    qwir_binary_free(context, encoded);
    qwir_snapshot_release(decoded_again);
    qwir_snapshot_release(from_wire);
    qwir_snapshot_release(from_text);
    qwir_context_release(context);
    printf("quirewise_ir_vector_test: ok\n");
    return 0;
}
