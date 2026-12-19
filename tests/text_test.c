#include "test_support.h"

#include "quirewise/ir/text.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char qw_sample_text[] =
    "qwir 0.1;\n"
    "// Blocks are document-level and precede modules.\n"
    "block $pixels : bytes = hex \"01020304\";\n"
    "block $picture : org.quirewise.test:Image@1 = hex \"a1 b2 c3\";\n"
    "/* Two modules with an explicit import/export. */\n"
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
    "    title = \"Hello \xE4\xB8\x96\xE7\x95\x8C\\nline2\";\n"
    "    background = $picture[0, 3];\n"
    "    link contains -> @drawing;\n"
    "  }\n"
    "  @drawing : org.quirewise.test:Drawing@1 {\n"
    "    image = %gray;\n"
    "    label = \"ghost\";\n"
    "  }\n"
    "}\n";

static int expect_text_failure(QwirContext *context, const char *label, const char *source,
                               QwirStatus expected)
{
    QwirSnapshot *snapshot = (QwirSnapshot *)1;
    QwirStatus status = qwir_text_decode(context, source, strlen(source), &snapshot);
    if (status != expected || snapshot != NULL) {
        fprintf(stderr, "text failure case '%s': expected %s, got %s (%s)\n", label,
                qwir_status_name(expected), qwir_status_name(status),
                qwir_context_diagnostic(context)->message);
        return 1;
    }
    if (qwir_context_diagnostic(context)->message == NULL ||
        qwir_context_diagnostic(context)->message[0] == '\0') {
        fprintf(stderr, "text failure case '%s': diagnostic message is empty\n", label);
        return 1;
    }
    return 0;
}

int main(void)
{
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *snapshot = NULL;
    QwirSnapshot *roundtrip = NULL;
    QwirSnapshot *empty_root = NULL;
    QwirSnapshot *empty_decoded = NULL;
    char *text = NULL;
    char *text_again = NULL;
    size_t size = 0;
    size_t size_again = 0;
    QwirObjectId image = 0;
    QwirObjectId page = 0;
    QwirObjectId drawing = 0;
    QwirObjectInfo info;
    QwirOperationInfo operation_info;
    QwirValue value;
    QwirBlockInfo block_info;
    QwirBytes bytes;
    QwirEdge edge;
    const char *key = NULL;
    QwirValue argument;
    QwirValueId gray_value = QWIR_VALUE_ID_NONE;
    const char *title = "Hello \xE4\xB8\x96\xE7\x95\x8C\nline2";
    int failures = 0;

    CHECK_OK(qwir_context_create(NULL, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_text_decode(context, qw_sample_text, strlen(qw_sample_text), &snapshot));
    CHECK(snapshot != NULL);
    CHECK_OK(qwir_validate(context, snapshot));
    CHECK(qwir_snapshot_object_count(snapshot) == 3);
    CHECK(qwir_snapshot_block_count(snapshot) == 2);
    CHECK(qwir_snapshot_operation_count(snapshot) == 1);
    CHECK(qwir_snapshot_edge_count(snapshot) == 1);
    CHECK(qwir_snapshot_revision(snapshot) == 1);

    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.shared", "image", &image));
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.doc", "page", &page));
    CHECK_OK(qwir_snapshot_find_object(snapshot, "org.example.doc", "drawing", &drawing));
    CHECK_OK(qwir_snapshot_object(snapshot, page, &info));
    CHECK(info.type == domain.page && info.property_count == 4);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "width", &value));
    CHECK(value.type == QWIR_TYPE_LENGTH && value.kind == QWIR_VALUE_LENGTH);
    CHECK(value.as.number == 200.0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "height", &value));
    CHECK(fabs(value.as.number - 72.0) < 1e-9);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "title", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == strlen(title));
    CHECK(memcmp(value.as.string.data, title, value.as.string.size) == 0);
    CHECK_OK(qwir_snapshot_get_property(snapshot, page, "background", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == domain.image);
    CHECK(value.as.block.block == 2 && value.as.block.offset == 0 &&
          value.as.block.length == 3);
    CHECK_OK(qwir_snapshot_get_property(snapshot, image, "data", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.type == QWIR_TYPE_BYTES);
    CHECK(value.as.block.block == 1 && value.as.block.offset == 0 &&
          value.as.block.length == 4);
    CHECK_OK(qwir_snapshot_get_property(snapshot, drawing, "image", &value));
    CHECK(value.kind == QWIR_VALUE_VALUE_REF && value.type == domain.image);
    gray_value = value.as.value;
    CHECK_OK(qwir_snapshot_get_property(snapshot, drawing, "label", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == 5);
    CHECK(memcmp(value.as.string.data, "ghost", 5) == 0);

    CHECK_OK(qwir_snapshot_operation(snapshot, gray_value, &operation_info));
    CHECK(strcmp(operation_info.module, "org.example.doc") == 0);
    CHECK(strcmp(operation_info.name, "image.grayscale") == 0);
    CHECK(operation_info.result_type == domain.image);
    CHECK(operation_info.input_count == 1 && operation_info.parameter_count == 1);
    CHECK_OK(qwir_snapshot_operation_input(snapshot, gray_value, 0, &argument));
    CHECK(argument.kind == QWIR_VALUE_OBJECT_REF && argument.type == domain.image &&
          argument.as.object == image);
    CHECK_OK(qwir_snapshot_operation_parameter(snapshot, gray_value, 0, &key, &argument));
    CHECK(strcmp(key, "amount") == 0 && argument.kind == QWIR_VALUE_FLOAT);
    CHECK(argument.as.number == 0.5);

    CHECK_OK(qwir_snapshot_block(snapshot, 1, &block_info));
    CHECK(block_info.type == QWIR_TYPE_BYTES && block_info.size == 4 &&
          block_info.origin == QWIR_BLOCK_ORIGIN_NEW);
    CHECK_OK(qwir_snapshot_block_data(snapshot, 1, &bytes));
    CHECK(bytes.size == 4 && memcmp(bytes.data, "\x01\x02\x03\x04", 4) == 0);
    CHECK_OK(qwir_snapshot_block(snapshot, 2, &block_info));
    CHECK(block_info.type == domain.image && block_info.size == 3);
    CHECK_OK(qwir_snapshot_block_data(snapshot, 2, &bytes));
    CHECK(bytes.size == 3 && memcmp(bytes.data, "\xa1\xb2\xc3", 3) == 0);
    CHECK_OK(qwir_snapshot_edge_at(snapshot, 0, &edge));
    CHECK(edge.relation == domain.contains && edge.source == page && edge.target == drawing);

    CHECK_OK(qwir_text_encode(context, snapshot, &text, &size));
    CHECK(text != NULL && size == strlen(text));
    CHECK(strncmp(text, "qwir 0.1;\n", 10) == 0);
    CHECK(strstr(text, "module org.example.shared {") != NULL);
    CHECK(strstr(text, "module org.example.doc {") != NULL);
    CHECK(strstr(text, "import m1 = \"org.example.shared\";") != NULL);
    CHECK(strstr(text, "m1:@image") != NULL);
    CHECK(strstr(text, "$b1[0,4]") != NULL);
    CHECK(strstr(text, "$b2[0,3]") != NULL);
    CHECK(strstr(text, "%v1 : org.quirewise.test:Image@1 = image.grayscale(") != NULL);
    /* Module dependency forces the imported module to be emitted first. */
    CHECK(strstr(text, "module org.example.shared {") < strstr(text, "module org.example.doc {"));

    CHECK_OK(qwir_text_decode(context, text, size, &roundtrip));
    CHECK_OK(qwir_validate(context, roundtrip));
    CHECK(qwir_snapshot_object_count(roundtrip) == 3);
    CHECK(qwir_snapshot_block_count(roundtrip) == 2);
    CHECK(qwir_snapshot_operation_count(roundtrip) == 1);
    CHECK(qwir_snapshot_edge_count(roundtrip) == 1);
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.shared", "image", &image));
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.doc", "page", &page));
    CHECK_OK(qwir_snapshot_find_object(roundtrip, "org.example.doc", "drawing", &drawing));
    CHECK_OK(qwir_snapshot_get_property(roundtrip, page, "title", &value));
    CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == strlen(title));
    CHECK(memcmp(value.as.string.data, title, value.as.string.size) == 0);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, page, "background", &value));
    CHECK(value.kind == QWIR_VALUE_BLOCK_REF && value.as.block.block == 2);
    CHECK_OK(qwir_snapshot_get_property(roundtrip, drawing, "image", &value));
    CHECK(value.kind == QWIR_VALUE_VALUE_REF);
    CHECK_OK(qwir_snapshot_block_data(roundtrip, 1, &bytes));
    CHECK(bytes.size == 4 && memcmp(bytes.data, "\x01\x02\x03\x04", 4) == 0);

    CHECK_OK(qwir_text_encode(context, roundtrip, &text_again, &size_again));
    CHECK(size_again == size && memcmp(text, text_again, size) == 0);
    qwir_text_free(context, text_again);
    text_again = NULL;
    qwir_text_free(context, text);
    text = NULL;

    /* Canonical text for an empty snapshot and an empty decode round trip. */
    CHECK_OK(qwir_snapshot_create(context, &empty_root));
    CHECK_OK(qwir_text_encode(context, empty_root, &text, &size));
    CHECK(strcmp(text, "qwir 0.1;\n") == 0);
    CHECK_OK(qwir_text_decode(context, text, size, &empty_decoded));
    CHECK(qwir_snapshot_object_count(empty_decoded) == 0);
    CHECK(qwir_snapshot_block_count(empty_decoded) == 0);
    CHECK(qwir_snapshot_operation_count(empty_decoded) == 0);
    CHECK_OK(qwir_validate(context, empty_decoded));
    qwir_text_free(context, text);
    text = NULL;

    /* "link" is contextual: a declared property named link still round-trips. */
    {
        QwirPropertyDecl link_property;
        QwirTypeDecl holder_decl;
        QwirTypeId holder_type = QWIR_TYPE_ID_NONE;
        QwirObjectId holder_id = QWIR_OBJECT_ID_NONE;
        QwirSnapshot *holder = NULL;
        char *holder_text = NULL;
        size_t holder_text_size = 0;
        static const char holder_source[] =
            "qwir 0.1; module main { @h : org.quirewise.test:LinkHolder@1 "
            "{ link = \"ok\"; } }";
        link_property.name = "link";
        link_property.type = QWIR_TYPE_STRING;
        link_property.flags = 0;
        memset(&holder_decl, 0, sizeof(holder_decl));
        holder_decl.struct_size = (uint32_t)sizeof(holder_decl);
        holder_decl.abi_version = QWIR_ABI_VERSION;
        holder_decl.namespace_name = "org.quirewise.test";
        holder_decl.name = "LinkHolder";
        holder_decl.version = 1;
        holder_decl.kind = QWIR_TYPE_KIND_OBJECT;
        holder_decl.properties = &link_property;
        holder_decl.property_count = 1;
        CHECK_OK(qwir_context_define_type(context, &holder_decl, &holder_type));
        CHECK_OK(qwir_text_decode(context, holder_source, strlen(holder_source), &holder));
        CHECK_OK(qwir_snapshot_find_object(holder, "main", "h", &holder_id));
        CHECK_OK(qwir_snapshot_get_property(holder, holder_id, "link", &value));
        CHECK(value.kind == QWIR_VALUE_STRING && value.as.string.size == 2);
        CHECK(memcmp(value.as.string.data, "ok", 2) == 0);
        CHECK_OK(qwir_text_encode(context, holder, &holder_text, &holder_text_size));
        CHECK(strstr(holder_text, "link = \"ok\";") != NULL);
        qwir_text_free(context, holder_text);
        qwir_snapshot_release(holder);
    }
    /* A literal-looking import alias remains a valid qualified object ref. */
    {
        static const char alias_source[] =
            "qwir 0.1; module m1 { export @i; @i : org.quirewise.test:Image@1 { data = hex \"\"; } } "
            "module m2 { import true = \"m1\"; @d : org.quirewise.test:Drawing@1 { image = true:@i; } }";
        QwirSnapshot *alias_snapshot = NULL;
        CHECK_OK(qwir_text_decode(context, alias_source, strlen(alias_source), &alias_snapshot));
        CHECK_OK(qwir_validate(context, alias_snapshot));
        CHECK(qwir_snapshot_object_count(alias_snapshot) == 2);
        qwir_snapshot_release(alias_snapshot);
    }

    failures += expect_text_failure(context, "version", "qwir 0.2;\n", QWIR_E_VERSION);
    failures += expect_text_failure(context, "header",
                                    "qwir 0.1;\nmodule main {\n  ?\n}\n",
                                    QWIR_E_SYNTAX);
    CHECK(qwir_context_diagnostic(context)->line > 0);
    failures += expect_text_failure(
        context, "duplicate symbol",
        "qwir 0.1; module main { @x : org.quirewise.test:Image@1 { data = hex \"\"; } "
        "@x : org.quirewise.test:Image@1 { data = hex \"\"; } }",
        QWIR_E_DUPLICATE);
    CHECK(qwir_context_diagnostic(context)->line > 0);
    failures += expect_text_failure(
        context, "self dependency",
        "qwir 0.1; module main { %a : org.quirewise.test:Image@1 = image.blur(%a); }",
        QWIR_E_CYCLE);
    CHECK(strstr(qwir_context_diagnostic(context)->message, "itself") != NULL);
    failures += expect_text_failure(
        context, "undefined value",
        "qwir 0.1; module main { %a : org.quirewise.test:Image@1 = image.blur(%later); }",
        QWIR_E_NOT_FOUND);
    failures += expect_text_failure(
        context, "missing required property",
        "qwir 0.1; module main { @p : org.quirewise.test:Page@1 { width = 1pt; } }",
        QWIR_E_NOT_FOUND);
    failures += expect_text_failure(
        context, "block range",
        "qwir 0.1; block $b : bytes = hex \"01\"; module main { "
        "@i : org.quirewise.test:Image@1 { data = $b[1,1]; } }",
        QWIR_E_DANGLING);
    failures += expect_text_failure(
        context, "invalid UTF-8 escape",
        "qwir 0.1; module main { @p : org.quirewise.test:Page@1 { width=1pt; height=1pt; "
        "title = \"\\xff\"; } }",
        QWIR_E_INVALID_UTF8);
    failures += expect_text_failure(
        context, "missing import module",
        "qwir 0.1; module a { } module b { import m = \"nope\"; }", QWIR_E_NOT_FOUND);
    failures += expect_text_failure(
        context, "not exported",
        "qwir 0.1; module a { @x : org.quirewise.test:Image@1 { data = hex \"\"; } } "
        "module b { import m = \"a\"; @d : org.quirewise.test:Drawing@1 { image = m:@x; } }",
        QWIR_E_NOT_FOUND);
    failures += expect_text_failure(
        context, "unknown type",
        "qwir 0.1; module main { @p : nope:Page@1 { } }", QWIR_E_TYPE_MISMATCH);
    failures += expect_text_failure(
        context, "property type",
        "qwir 0.1; module main { @p : org.quirewise.test:Page@1 { width = 12; height = 1pt; } }",
        QWIR_E_TYPE_MISMATCH);
    failures += expect_text_failure(
        context, "unknown relation",
        "qwir 0.1; module main { @p : org.quirewise.test:Page@1 { width=1pt; height=1pt; "
        "link missing -> @p; } }",
        QWIR_E_NOT_FOUND);

    if (failures != 0) {
        fprintf(stderr, "quirewise_ir_text_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("quirewise_ir_text_test: ok\n");
    qwir_snapshot_release(empty_decoded);
    qwir_snapshot_release(empty_root);
    qwir_snapshot_release(roundtrip);
    qwir_snapshot_release(snapshot);
    qwir_context_release(context);
    return 0;
}
