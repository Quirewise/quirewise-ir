/*
 * Quirewise IR - optional on-demand paged package (QWP, version 1.0).
 *
 * QWP stores an immutable page table, a deduplicated shared-resource table,
 * and independently checksummed opaque page/resource payload chunks. Opening
 * reads only the 64-byte header and index. Page/resource bytes are read on
 * demand through a caller-supplied random-access reader and cached under
 * explicit byte budgets. The page payload schema belongs to the dialect that
 * builds the package; this layer guarantees integrity, indexing, resource
 * identity, locality and copy-on-write accounting.
 *
 * Prototype status: ABI 1, QWP 1.0, not a frozen 1.0 compatibility promise.
 * All allocations use the owning QwirContext allocator and count toward its
 * memory limit/statistics. A document, builder or cache is single-threaded;
 * separate documents may share a thread-safe reader. Pointers returned by
 * load_page/load_resource are borrowed and valid until the next load/clear/
 * mutation/save of that document as stated below. Builder and document
 * contexts must stay alive until the object/buffer is released.
 */
#ifndef QUIREWISE_IR_PAGED_H
#define QUIREWISE_IR_PAGED_H

#include "quirewise/ir/ir.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QWIR_PAGED_FORMAT_MAJOR 1u
#define QWIR_PAGED_FORMAT_MINOR 0u
#define QWIR_PAGED_ABI_VERSION 1u
#define QWIR_PAGED_HEADER_SIZE 64u
#define QWIR_PAGED_PAGE_ENTRY_SIZE 48u
#define QWIR_PAGED_RESOURCE_ENTRY_SIZE 40u
#define QWIR_PAGED_REQUIRED_BASE 0x00000001u

typedef struct QwirPagedReader {
    void *user_data;
    /* Copies exactly size bytes at absolute offset; sets *out_read to the
     * number copied (equal to size on success); returns 0 on success. */
    int (*read_at)(void *user_data, uint64_t offset, void *destination,
                   size_t size, size_t *out_read);
    /* Returns 0 and writes the authoritative total byte size of the source. */
    int (*size)(void *user_data, uint64_t *out_size);
} QwirPagedReader;

typedef struct QwirPagedDocument QwirPagedDocument;
typedef struct QwirPagedBuilder QwirPagedBuilder;

typedef struct QwirPagedPageInfo {
    uint32_t page_id;          /* stable positive id, strictly increasing */
    uint32_t page_revision;    /* starts at 1; COW replace increments by one */
    uint64_t data_size;        /* opaque dialect payload bytes */
    uint32_t data_crc32;       /* IEEE CRC-32 of payload */
    uint32_t resource_count;   /* dependencies, ids in ascending order */
} QwirPagedPageInfo;

typedef struct QwirPagedResourceInfo {
    uint32_t resource_id;      /* stable positive id, strictly increasing */
    uint32_t resource_type;    /* caller-defined nonzero type */
    uint64_t data_size;
    uint32_t data_crc32;
    uint32_t reference_count;  /* current page dependencies referencing it */
} QwirPagedResourceInfo;

typedef struct QwirPagedStats {
    uint64_t bytes_read;              /* payload/meta requested from reader */
    uint64_t bytes_written;           /* encoded/saved output bytes */
    uint64_t page_bytes_loaded;       /* page payload bytes read+CRC-verified */
    uint64_t resource_bytes_loaded;   /* resource payload bytes read+verified */
    uint64_t pages_loaded;            /* cache misses + bypass loads */
    uint64_t resources_loaded;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t cache_evictions;
    uint64_t cache_page_bytes;        /* current page cache occupancy */
    uint64_t cache_resource_bytes;    /* current resource cache occupancy */
    uint64_t cache_page_entries;
    uint64_t cache_resource_entries;
    uint64_t pages_reencoded;         /* dirty pages written by save */
    uint64_t pages_copied_on_save;    /* clean raw pages copied by save */
    uint64_t resources_written_on_save;
    uint64_t resources_added;         /* add_resource calls that appended */
    uint64_t pages_replaced;          /* successful replace_page calls */
    uint64_t bytes_copied;            /* managed memcpy into edit buffers */
} QwirPagedStats;

typedef struct QwirPagedBuilderStats {
    uint32_t pages;
    uint32_t resources;               /* unique resources after dedup */
    uint32_t duplicate_resources;     /* add_resource calls returning prior id */
    uint32_t resource_references;
    uint64_t page_bytes;              /* sum of unique page payload sizes */
    uint64_t resource_bytes;          /* sum of unique resource payload sizes */
    uint64_t total_bytes;             /* complete encoded package size */
} QwirPagedBuilderStats;

QWIR_API uint32_t qwir_paged_abi_version(void);

/* ------------------------------------------------------------------------- */
/* Read-only / copy-on-write document                                        */
/* ------------------------------------------------------------------------- */

/*
 * Opens a QWP reader. Only header and index are read. On failure *out_doc is
 * NULL and the context diagnostic describes the failure. Defaults: 8 MiB and
 * 64 entries for page cache, 8 MiB and 64 entries for resource cache.
 */
QWIR_API QwirStatus qwir_paged_open(QwirContext *context,
                                    const QwirPagedReader *reader,
                                    QwirPagedDocument **out_doc);
QWIR_API void qwir_paged_close(QwirPagedDocument *document);

/* Sets cache budgets/count limits; 0 disables caching for that kind. Reducing
 * a limit evicts least-recently-used entries immediately. Changing limits does
 * not change cumulative statistics except cache_evictions for evictions. */
QWIR_API QwirStatus qwir_paged_set_cache_limits(QwirPagedDocument *document,
                                                uint64_t page_bytes,
                                                uint64_t resource_bytes,
                                                uint32_t max_pages,
                                                uint32_t max_resources);
QWIR_API void qwir_paged_clear_cache(QwirPagedDocument *document);

QWIR_API QwirStatus qwir_paged_document_info(
    const QwirPagedDocument *document, uint32_t *out_page_count,
    uint32_t *out_resource_count, uint64_t *out_revision,
    uint64_t *out_total_bytes);
QWIR_API uint32_t qwir_paged_page_count(const QwirPagedDocument *document);
QWIR_API uint32_t qwir_paged_resource_count(const QwirPagedDocument *document);
QWIR_API QwirStatus qwir_paged_page_info(const QwirPagedDocument *document,
                                         uint32_t page_index,
                                         QwirPagedPageInfo *out_info);
QWIR_API QwirStatus qwir_paged_page_resource_id(
    const QwirPagedDocument *document, uint32_t page_index,
    uint32_t dependency_index, uint32_t *out_resource_id);
QWIR_API QwirStatus qwir_paged_resource_info(
    const QwirPagedDocument *document, uint32_t resource_index,
    QwirPagedResourceInfo *out_info);
QWIR_API QwirStatus qwir_paged_find_resource(
    QwirPagedDocument *document, uint32_t resource_type,
    const void *data, size_t size, uint32_t *out_resource_index,
    uint32_t *out_resource_id);

/*
 * Loads/validates one payload on demand. The returned pointer is borrowed:
 * for a cache hit it remains valid until that entry is evicted, cleared,
 * replaced or the document is closed; the next load of either kind may evict
 * it. A payload larger than its byte budget bypasses the cache and remains
 * valid only until the next load of the same kind, clear or close. Page
 * indexes are 0-based in storage order; resource indexes follow ascending
 * resource id order. CRC mismatch is QWIR_E_CORRUPT.
 */
QWIR_API QwirStatus qwir_paged_load_page(QwirPagedDocument *document,
                                         uint32_t page_index,
                                         const uint8_t **out_data,
                                         size_t *out_size);
QWIR_API QwirStatus qwir_paged_load_resource(
    QwirPagedDocument *document, uint32_t resource_index,
    const uint8_t **out_data, size_t *out_size, uint32_t *out_resource_type);

/*
 * Copy-on-write mutation. `replace_page` allocates and copies new page bytes,
 * replaces only that page's metadata/data/dependencies, increments its
 * revision, invalidates only that cached page, and never touches other pages.
 * `add_resource` deduplicates type+bytes against existing resources (returning
 * the existing index/id when identical); otherwise it appends a new resource
 * with id max_id+1 and copies the bytes. No unreferenced-resource reclamation
 * is implicit: a shared resource remains until a saved package no longer
 * references it through any page. Resource indexes remain stable in-session.
 */
QWIR_API QwirStatus qwir_paged_replace_page(QwirPagedDocument *document,
                                            uint32_t page_index,
                                            const void *data, size_t size,
                                            const uint32_t *resource_ids,
                                            size_t resource_count);
QWIR_API QwirStatus qwir_paged_add_resource(QwirPagedDocument *document,
                                            uint32_t resource_type,
                                            const void *data, size_t size,
                                            uint32_t *out_resource_index,
                                            uint32_t *out_resource_id);

/*
 * Serializes current state deterministically (revision+1 when anything is
 * dirty, else the opened revision). Unchanged pages/resources are copied as
 * raw bytes from the reader without re-encoding; dirty pages use their edited
 * bytes. The output is context-allocated and freed with qwir_paged_buffer_free
 * while the context is alive. The document remains open and dirty state is
 * not cleared, so saving repeatedly emits identical bytes.
 */
QWIR_API QwirStatus qwir_paged_save(QwirPagedDocument *document,
                                    uint8_t **out_data, size_t *out_size);
QWIR_API void qwir_paged_buffer_free(QwirContext *context, void *buffer);
QWIR_API QwirStatus qwir_paged_stats(const QwirPagedDocument *document,
                                     QwirPagedStats *out_stats);
QWIR_API void qwir_paged_stats_reset(QwirPagedDocument *document);

/* ------------------------------------------------------------------------- */
/* Deterministic builder / writer                                            */
/* ------------------------------------------------------------------------- */

QWIR_API QwirStatus qwir_paged_builder_create(QwirContext *context,
                                              QwirPagedBuilder **out_builder);
/* Frees the builder and any retained inputs. Does not free encoded buffers. */
QWIR_API void qwir_paged_builder_destroy(QwirPagedBuilder *builder);
/*
 * Adds/copies a typed resource. Identical consecutive-or-not type+bytes
 * payloads return the previously assigned index/id and increase
 * duplicate_resources; the bytes are stored once. resource_type must be > 0.
 */
QWIR_API QwirStatus qwir_paged_builder_add_resource(
    QwirPagedBuilder *builder, uint32_t resource_type, const void *data,
    size_t size, uint32_t *out_resource_index, uint32_t *out_resource_id);
/*
 * Adds/copies one page payload and its ascending unique resource-id
 * dependencies. Page ids are assigned 1,2,... in add order; page revision
 * starts at 1. `out_page_index`/`out_page_id` may be NULL.
 */
QWIR_API QwirStatus qwir_paged_builder_add_page(
    QwirPagedBuilder *builder, const void *data, size_t size,
    const uint32_t *resource_ids, size_t resource_count,
    uint32_t *out_page_index, uint32_t *out_page_id);
QWIR_API QwirStatus qwir_paged_builder_encode(QwirPagedBuilder *builder,
                                              uint8_t **out_data,
                                              size_t *out_size);
QWIR_API QwirStatus qwir_paged_builder_stats(
    const QwirPagedBuilder *builder, QwirPagedBuilderStats *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_IR_PAGED_H */
