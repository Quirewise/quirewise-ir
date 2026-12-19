#include "quirewise/ir/ir.h"

#ifdef QWIR_INSTALLED_TEXT
#include "quirewise/ir/text.h"
#endif
#ifdef QWIR_INSTALLED_BINARY
#include "quirewise/ir/binary.h"
#endif

#include <stdio.h>
#include <string.h>

int main(void)
{
    QwirContext *context = NULL;
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirSnapshot *decoded = NULL;
    QwirTransaction *transaction = NULL;
    QwirTypeDecl declaration;
    QwirPropertyDecl property;
    QwirTypeId page_type = QWIR_TYPE_ID_NONE;
    QwirObjectId page = QWIR_OBJECT_ID_NONE;
    QwirValue width;

    if (qwir_version_number() != 0x000100u ||
        strcmp(qwir_version_string(), QWIR_VERSION_STRING) != 0) {
        return 1;
    }
    if (qwir_context_create(NULL, &context) != QWIR_OK) {
        return 2;
    }
    memset(&declaration, 0, sizeof(declaration));
    property.name = "width";
    property.type = QWIR_TYPE_LENGTH;
    property.flags = QWIR_PROPERTY_REQUIRED;
    declaration.struct_size = (uint32_t)sizeof(declaration);
    declaration.abi_version = QWIR_ABI_VERSION;
    declaration.namespace_name = "org.quirewise.installed";
    declaration.name = "Page";
    declaration.version = 1;
    declaration.kind = QWIR_TYPE_KIND_OBJECT;
    declaration.properties = &property;
    declaration.property_count = 1;
    if (qwir_context_define_type(context, &declaration, &page_type) != QWIR_OK ||
        qwir_snapshot_create(context, &root) != QWIR_OK ||
        qwir_txn_begin(context, root, &transaction) != QWIR_OK ||
        qwir_txn_add_object(transaction, page_type, "consumer", "page", &page) != QWIR_OK) {
        return 3;
    }
    width = qwir_value_length(10.0);
    if (qwir_txn_set_property(transaction, page, "width", &width) != QWIR_OK ||
        qwir_txn_commit(transaction, &snapshot) != QWIR_OK ||
        qwir_validate(context, snapshot) != QWIR_OK ||
        qwir_snapshot_object_count(snapshot) != 1 ||
        qwir_snapshot_revision(snapshot) != 2) {
        return 4;
    }
    transaction = NULL;

#ifdef QWIR_INSTALLED_TEXT
    {
        char *text = NULL;
        size_t text_size = 0;
        static const char empty_document[] = "qwir 0.1;\n";
        if (qwir_text_decode(context, empty_document, strlen(empty_document), &decoded) != QWIR_OK ||
            qwir_validate(context, decoded) != QWIR_OK ||
            qwir_snapshot_object_count(decoded) != 0) {
            return 5;
        }
        qwir_snapshot_release(decoded);
        decoded = NULL;
        if (qwir_text_encode(context, snapshot, &text, &text_size) != QWIR_OK ||
            text == NULL || text_size == 0 || strncmp(text, "qwir 0.1;", 9) != 0) {
            return 6;
        }
        qwir_text_free(context, text);
    }
#endif

#ifdef QWIR_INSTALLED_BINARY
    {
        uint8_t *bytes = NULL;
        size_t bytes_size = 0;
        if (qwir_binary_encode(context, snapshot, &bytes, &bytes_size) != QWIR_OK ||
            bytes == NULL || bytes_size == 0 ||
            qwir_binary_decode(context, bytes, bytes_size, &decoded) != QWIR_OK ||
            qwir_validate(context, decoded) != QWIR_OK ||
            qwir_snapshot_object_count(decoded) != 1) {
            return 7;
        }
        qwir_snapshot_release(decoded);
        decoded = NULL;
        qwir_binary_free(context, bytes);
    }
#endif

    printf("consumer-c: ok ir %s revision %llu objects %u\n", qwir_version_string(),
           (unsigned long long)qwir_snapshot_revision(snapshot),
           qwir_snapshot_object_count(snapshot));
    qwir_snapshot_release(snapshot);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}
