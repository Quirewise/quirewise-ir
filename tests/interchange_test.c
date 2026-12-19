#include "test_support.h"

#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char interchange_text[] =
    "qwir 0.1;\n"
    "block $pixels : bytes = hex \"01020304\";\n"
    "block $picture : org.quirewise.test:Image@1 = hex \"a1b2c3\";\n"
    "module org.example.shared {\n"
    "  export @image;\n"
    "  @image : org.quirewise.test:Image@1 {\n"
    "    data = $pixels[0, 4];\n"
    "  }\n"
    "}\n"
    "module org.example.doc {\n"
    "  import common = \"org.example.shared\";\n"
    "  export @page, @drawing;\n"
    "  %gray : org.quirewise.test:Image@1 = image.grayscale(common:@image, amount = 0.5);\n"
    "  @page : org.quirewise.test:Page@1 {\n"
    "    width = 200pt;\n"
    "    height = 25.4mm;\n"
    "    title = \"Hello \\\\u placeholder\";\n"
    "    background = $picture[0, 3];\n"
    "    link contains -> @drawing;\n"
    "  }\n"
    "  @drawing : org.quirewise.test:Drawing@1 {\n"
    "    image = %gray;\n"
    "    label = \"ghost\";\n"
    "  }\n"
    "}\n";

static int check_semantics(QwirContext *context, QwDomain domain, const QwirSnapshot *snapshot)
{
    QwirObjectId image = 0;
    QwirObjectId page = 0;
    QwirObjectId drawing = 0;
    QwirValue value;
    QwirValue argument;
    const char *key = NULL;
    QwirOperationInfo operation_info;
    QwirBytes bytes;
    QwirEdge edge;

    CHECK_OK(qwir_validate(context, snapshot));
    CHECK(qwir_snapshot_object_count(snapshot) == 3);
    CHECK(qwir_snapshot_block_count(snapshot) == 2);
    CHECK(qwir_snapshot_operation_count(snapshot) == 1);
    CHECK(qwir_snapshot_edge_count(snapshot) == 1);
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.shared", "image", &image));
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.doc", "page", &page));
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.doc", "drawing", &drawing));
    CHECK_OK(qwir_snapshot_get_property(snapshot, image, "data", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == QWIR_TYPE_BYTES);
    CHECK(value.as.block.block == 1 && value.as.block.offset == 0 &&
          value.as.block.length == 4);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "width", &value));
    CHECK(value.kind == QWIR_VALUE_LENGTH && value.as.number == 200.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "height", &value));
    CHECK(fabs(value.as.number - 72.0) < 1e-9);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "background", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == domain.image);
    CHECK(value.as.block.block == 2 && value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(snapshot, drawing, "image", &value));
    CHECK(value.kind == QWIR_VALUE_VALUE_REF && value.type == domain.image);
    CHECK_OK(qwir_snapshot_operation(snapshot, value.as.value, &operation_info));
    CHECK(strcmp(operation_info.name, "image.grayscale") == 0);
    CHECK(operation_info.input_count == 1 && operation_info.parameter_count == 1);
    CHECK_OK(qwir_snapshot_operation_input(snapshot, value.as.value, 0, &argument));
    CHECK(argument.kind == QWIR_VALUE_OBJECT_REF && argument.as.object == image);
    CHECK_OK(qwir_snapshot_operation_parameter(snapshot, value.as.value, 0, &key, &argument));
    CHECK(strcmp(key, "amount") == 0 && argument.as.number == 0.5);
    CHECK_OK(qwir_snapshot_block_data(snapshot, 1, &bytes));
    CHECK(bytes.size == 4 && memcmp(bytes.data, "\x01\x02\x03\x04", 4) == 0);
    CHECK_OK(qwir_snapshot_block_data(snapshot, 2, &bytes));
    CHECK(bytes.size == 3 && memcmp(bytes.data, "\xa1\xb2\xc3", 3) == 0);
    CHECK_OK(qwir_snapshot_edge_at(snapshot, 0, &edge));
    CHECK(edge.relation == domain.contains && edge.source == page && edge.target == drawing);
    return 0;
}

int main(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *text_snapshot = NULL;
    QwirSnapshot *binary_snapshot = NULL;
    QwirSnapshot *text_again_snapshot = NULL;
    uint8_t *bytes = NULL;
    uint8_t *bytes_again = NULL;
    uint8_t *bytes_final = NULL;
    size_t bytes_size = 0;
    size_t bytes_again_size = 0;
    size_t bytes_final_size = 0;
    char *text = NULL;
    char *text_again = NULL;
    size_t text_size = 0;
    size_t text_again_size = 0;

    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_text_decode(context, interchange_text, strlen(interchange_text),
                              &text_snapshot));
    CHECK(check_semantics(context, domain, text_snapshot) == 0);

    CHECK_OK(qwir_binary_encode(context, text_snapshot, &bytes, &bytes_size));
    CHECK_OK(qwir_binary_decode(context, bytes, bytes_size, &binary_snapshot));
    CHECK(check_semantics(context, domain, binary_snapshot) == 0);
    CHECK_OK(qwir_binary_encode(context, binary_snapshot, &bytes_again, &bytes_again_size));
    CHECK(bytes_again_size == bytes_size && memcmp(bytes_again, bytes, bytes_size) == 0);
    qwir_binary_free(context, bytes_again);
    bytes_again = NULL;

    CHECK_OK(qwir_text_encode(context, text_snapshot, &text, &text_size));
    CHECK_OK(qwir_text_encode(context, binary_snapshot, &text_again, &text_again_size));
    CHECK(text_size == text_again_size && memcmp(text, text_again, text_size) == 0);
    qwir_text_free(context, text_again);
    text_again = NULL;

    CHECK_OK(qwir_text_decode(context, text, text_size, &text_again_snapshot));
    CHECK(check_semantics(context, domain, text_again_snapshot) == 0);
    CHECK_OK(qwir_binary_encode(context, text_again_snapshot, &bytes_final, &bytes_final_size));
    CHECK(bytes_final_size == bytes_size && memcmp(bytes_final, bytes, bytes_size) == 0);

    qwir_binary_free(context, bytes_final);
    qwir_binary_free(context, bytes);
    qwir_text_free(context, text);
    qwir_snapshot_release(text_again_snapshot);
    qwir_snapshot_release(binary_snapshot);
    qwir_snapshot_release(text_snapshot);
    qwir_context_release(context);
    printf("quirewise_ir_interchange_test: ok\n");
    return 0;
}
