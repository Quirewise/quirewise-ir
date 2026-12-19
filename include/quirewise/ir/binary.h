/*
 * Quirewise IR - QWB binary prototype codec (optional component).
 *
 * Fixed-width little-endian wire fields only; no C structure is written
 * directly. This is an experimental v0.1 format; see docs/BINARY.md.
 */
#ifndef QUIREWISE_IR_BINARY_H
#define QUIREWISE_IR_BINARY_H

#include "quirewise/ir/ir.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QWIR_BINARY_MAJOR 0u
#define QWIR_BINARY_MINOR 1u
#define QWIR_BINARY_HEADER_SIZE 40u
#define QWIR_BINARY_DIRECTORY_ENTRY_SIZE 32u
#define QWIR_BINARY_MAGIC_SIZE 8u

#define QWIR_BINARY_CAP_BASE 0x00000001u
#define QWIR_BINARY_CAP_BLOCKS 0x00000002u

#define QWIR_BINARY_CHUNK_GRAPH 1u
#define QWIR_BINARY_CHUNK_BLOCK 2u
#define QWIR_BINARY_CHUNK_FLAG_REQUIRED 0x00000001u

/* Decode an exact complete QWB file. Unknown optional chunks and unknown
 * optional capabilities are accepted; unknown optional chunks are retained
 * and re-emitted by qwir_binary_encode. Unknown required capabilities or
 * unknown required chunk types are rejected with QWIR_E_UNSUPPORTED. */
QWIR_API QwirStatus qwir_binary_decode(QwirContext *context, const uint8_t *data, size_t size,
                                       QwirSnapshot **out_snapshot);

/* Encode a snapshot into context-allocated bytes. Release *out_data with
 * qwir_binary_free before releasing context. On failure *out_data is NULL. */
QWIR_API QwirStatus qwir_binary_encode(QwirContext *context, const QwirSnapshot *snapshot,
                                       uint8_t **out_data, size_t *out_size);

QWIR_API void qwir_binary_free(QwirContext *context, uint8_t *data);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IR_BINARY_H */
