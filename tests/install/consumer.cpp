#include "quirewise/ir/ir.h"

#ifdef QWIR_INSTALLED_TEXT
#include "quirewise/ir/text.h"
#endif
#ifdef QWIR_INSTALLED_BINARY
#include "quirewise/ir/binary.h"
#endif

#include <cstdio>
#include <cstring>

int main()
{
    QwirContext *context = nullptr;
    QwirSnapshot *root = nullptr;
    QwirSnapshot *decoded = nullptr;
    static const char empty_document[] = "qwir 0.1;\n";

    if (qwir_version_number() != 0x000100u ||
        std::strcmp(qwir_version_string(), QWIR_VERSION_STRING) != 0) {
        return 1;
    }
    if (qwir_context_create(nullptr, &context) != QWIR_OK ||
        qwir_snapshot_create(context, &root) != QWIR_OK ||
        qwir_snapshot_revision(root) != 1) {
        return 2;
    }
#ifdef QWIR_INSTALLED_TEXT
    if (qwir_text_decode(context, empty_document, std::strlen(empty_document), &decoded) != QWIR_OK ||
        qwir_validate(context, decoded) != QWIR_OK) {
        return 3;
    }
    qwir_snapshot_release(decoded);
    decoded = nullptr;
#endif
#ifdef QWIR_INSTALLED_BINARY
    {
        uint8_t *bytes = nullptr;
        size_t bytes_size = 0;
        if (qwir_binary_encode(context, root, &bytes, &bytes_size) != QWIR_OK ||
            bytes == nullptr || bytes_size == 0 ||
            qwir_binary_decode(context, bytes, bytes_size, &decoded) != QWIR_OK ||
            qwir_validate(context, decoded) != QWIR_OK) {
            return 4;
        }
        qwir_snapshot_release(decoded);
        decoded = nullptr;
        qwir_binary_free(context, bytes);
    }
#endif
    std::printf("consumer-cpp: ok ir %s\n", qwir_version_string());
    qwir_snapshot_release(root);
    qwir_context_release(context);
    return 0;
}
