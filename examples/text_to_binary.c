#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
    QwirContext *context = NULL;
    QwirSnapshot *text_snapshot = NULL;
    QwirSnapshot *binary_snapshot = NULL;
    static const char source[] = "qwir 0.1;\nmodule main { }\n";
    uint8_t *bytes = NULL;
    size_t bytes_size = 0;
    char *formatted = NULL;
    size_t formatted_size = 0;
    QwirStatus status;

    status = qwir_context_create(NULL, &context);
    if (status == QWIR_OK) {
        status = qwir_text_decode(context, source, strlen(source), &text_snapshot);
    }
    if (status == QWIR_OK) {
        status = qwir_binary_encode(context, text_snapshot, &bytes, &bytes_size);
    }
    if (status == QWIR_OK) {
        status = qwir_binary_decode(context, bytes, bytes_size, &binary_snapshot);
    }
    if (status == QWIR_OK) {
        status = qwir_text_encode(context, binary_snapshot, &formatted, &formatted_size);
    }
    if (status != QWIR_OK) {
        const QwirDiagnostic *diagnostic = qwir_context_diagnostic(context);
        fprintf(stderr, "text_to_binary failed: %s (%s)\n", qwir_status_name(status),
                diagnostic != NULL && diagnostic->message != NULL ? diagnostic->message : "");
        qwir_binary_free(context, bytes);
        qwir_text_free(context, formatted);
        qwir_snapshot_release(text_snapshot);
        qwir_snapshot_release(binary_snapshot);
        qwir_context_release(context);
        return 1;
    }
    printf("text_to_binary: qwb_bytes=%zu text_bytes=%zu objects=%u\n", bytes_size,
           formatted_size, qwir_snapshot_object_count(binary_snapshot));
    qwir_binary_free(context, bytes);
    qwir_text_free(context, formatted);
    qwir_snapshot_release(text_snapshot);
    qwir_snapshot_release(binary_snapshot);
    qwir_context_release(context);
    return 0;
}
