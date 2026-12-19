#include "quirewise/ir/ir.h"

#include <cstdio>
#include <cstring>

int main()
{
    QwirContext *context = nullptr;
    QwirSnapshot *root = nullptr;
    QwirSnapshot *snapshot = nullptr;
    QwirTransaction *transaction = nullptr;
    QwirTypeDecl type_decl;
    QwirTypeId page_type = QWIR_TYPE_ID_NONE;
    QwirPropertyDecl properties[2];
    QwirObjectId page = QWIR_OBJECT_ID_NONE;
    QwirContextOptions options = QWIR_CONTEXT_OPTIONS_INIT;

    if (qwir_version_number() != 0x000100u) {
        return 1;
    }
    if (qwir_context_create(&options, &context) != QWIR_OK) {
        return 2;
    }
    properties[0] = QwirPropertyDecl{ "width", static_cast<QwirTypeId>(QWIR_TYPE_LENGTH),
                                      QWIR_PROPERTY_REQUIRED };
    properties[1] = QwirPropertyDecl{ "label", static_cast<QwirTypeId>(QWIR_TYPE_STRING), 0 };
    std::memset(&type_decl, 0, sizeof(type_decl));
    type_decl.struct_size = static_cast<uint32_t>(sizeof(type_decl));
    type_decl.abi_version = QWIR_ABI_VERSION;
    type_decl.namespace_name = "org.quirewise.cpp";
    type_decl.name = "Page";
    type_decl.version = 1;
    type_decl.kind = QWIR_TYPE_KIND_OBJECT;
    type_decl.properties = properties;
    type_decl.property_count = 2;
    if (qwir_context_define_type(context, &type_decl, &page_type) != QWIR_OK) {
        return 3;
    }
    if (qwir_snapshot_create(context, &root) != QWIR_OK) {
        return 4;
    }
    if (qwir_txn_begin(context, root, &transaction) != QWIR_OK) {
        return 5;
    }
    if (qwir_txn_add_object(transaction, page_type, "main", "page", &page) != QWIR_OK) {
        return 6;
    }
    QwirValue width = qwir_value_length(200.0);
    const char *label_text = "C++ \xE5\x85\xA5\xE5\x8F\xA3";
    QwirValue label = qwir_value_string(label_text, std::strlen(label_text));
    if (qwir_txn_set_property(transaction, page, "width", &width) != QWIR_OK ||
        qwir_txn_set_property(transaction, page, "label", &label) != QWIR_OK) {
        return 7;
    }
    if (qwir_txn_commit(transaction, &snapshot) != QWIR_OK) {
        return 8;
    }
    if (qwir_snapshot_revision(snapshot) != 2 || qwir_snapshot_object_count(snapshot) != 1) {
        return 9;
    }
    if (qwir_validate(context, snapshot) != QWIR_OK) {
        return 10;
    }
    std::printf("quirewise_ir_cpp_test: ok\n");
    qwir_snapshot_release(snapshot);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}
