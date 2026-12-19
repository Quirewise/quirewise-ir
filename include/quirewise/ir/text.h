/*
 * Quirewise IR - QWIR text prototype codec (optional component).
 *
 * This is an experimental v0.1 syntax. It is not a frozen compatibility
 * promise; see docs/TEXT.md for the exact grammar and limits.
 */
#ifndef QUIREWISE_IR_TEXT_H
#define QUIREWISE_IR_TEXT_H

#include "quirewise/ir/ir.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Decode a complete UTF-8 QWIR document into a fresh snapshot. Types and
 * relations must already be declared on context. Input need not be NUL
 * terminated. On failure *out_snapshot is NULL and the context diagnostic
 * describes the first error. */
QWIR_API QwirStatus qwir_text_decode(QwirContext *context, const char *text, size_t size,
                                     QwirSnapshot **out_snapshot);

/* Encode a snapshot to a context-allocated, NUL-terminated UTF-8 document.
 * *out_size excludes the terminator. Release *out_text with qwir_text_free
 * before releasing context. On failure *out_text is NULL and *out_size is 0. */
QWIR_API QwirStatus qwir_text_encode(QwirContext *context, const QwirSnapshot *snapshot,
                                     char **out_text, size_t *out_size);

QWIR_API void qwir_text_free(QwirContext *context, char *text);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IR_TEXT_H */
