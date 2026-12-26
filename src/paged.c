/*
 * QWP 1.0 on-demand paged package. See include/quirewise/ir/paged.h and
 * docs/PAGED.md. All managed memory goes through the owning QwirContext.
 */
#include "quirewise/ir/paged.h"

#include "ir_internal.h"

#include <stdlib.h>
#include <string.h>

#define QWP_DEFAULT_CACHE_BYTES (UINT64_C(8) * 1024u * 1024u)
#define QWP_DEFAULT_CACHE_ENTRIES 64u
#define QWP_MAX_COUNT 1000000u
#define QWP_MAX_TOTAL (UINT64_C(1) << 30)
#define QWP_MAGIC "QWPAGE01"
#define QWP_HEADER_FLAGS 0u

typedef struct QwpPage {
    uint32_t id;
    uint32_t revision;
    uint64_t data_offset;
    uint64_t data_size;
    uint32_t data_crc;
    uint64_t deps_offset;
    uint32_t dep_count;
    uint32_t *deps;
    uint8_t *owned;
    size_t owned_size;
    uint32_t owned_crc;
} QwpPage;

typedef struct QwpResource {
    uint32_t id;
    uint32_t type;
    uint64_t data_offset;
    uint64_t data_size;
    uint32_t data_crc;
    uint32_t ref_count;
    uint8_t *owned;
    size_t owned_size;
    uint32_t owned_crc;
} QwpResource;

typedef struct QwpCacheSlot {
    uint8_t *data;
    size_t size;
    uint64_t stamp;
    uint32_t index;
    int valid;
} QwpCacheSlot;

struct QwirPagedDocument {
    QwirContext *context;
    QwirPagedReader reader;
    uint64_t source_size;
    uint64_t total_size;
    uint64_t revision;
    uint32_t page_count;
    uint32_t resource_count;
    uint32_t resource_capacity;
    QwpPage *pages;
    QwpResource *resources;
    QwpCacheSlot *page_cache;
    QwpCacheSlot *resource_cache;
    uint64_t page_limit;
    uint64_t resource_limit;
    uint32_t page_entry_limit;
    uint32_t resource_entry_limit;
    uint64_t page_cache_bytes;
    uint64_t resource_cache_bytes;
    uint64_t page_cache_entries;
    uint64_t resource_cache_entries;
    uint8_t *page_scratch;
    size_t page_scratch_size;
    uint8_t *resource_scratch;
    size_t resource_scratch_size;
    uint64_t clock;
    int dirty;
    QwirPagedStats stats;
};

typedef struct QwpPendingResource {
    uint32_t type;
    uint8_t *data;
    size_t size;
    uint32_t crc;
    uint64_t hash;
} QwpPendingResource;

typedef struct QwpPendingPage {
    uint8_t *data;
    size_t size;
    uint32_t crc;
    uint32_t *deps;
    uint32_t dep_count;
} QwpPendingPage;

struct QwirPagedBuilder {
    QwirContext *context;
    QwpPendingResource *resources;
    uint32_t resource_count;
    uint32_t resource_capacity;
    QwpPendingPage *pages;
    uint32_t page_count;
    uint32_t page_capacity;
    uint32_t duplicate_resources;
    uint64_t last_total_bytes;
};

static uint16_t qwp_get16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t qwp_get32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t qwp_get64le(const uint8_t *p) {
    return (uint64_t)qwp_get32le(p) |
           ((uint64_t)qwp_get32le(p + 4) << 32);
}

static void qwp_put16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static void qwp_put32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void qwp_put64le(uint8_t *p, uint64_t v) {
    qwp_put32le(p, (uint32_t)(v & 0xffffffffu));
    qwp_put32le(p + 4, (uint32_t)(v >> 32));
}

static uint32_t qwp_crc32(const uint8_t *data, size_t size) {
    uint32_t crc = 0xffffffffu;
    size_t i;
    /* Reflected IEEE CRC-32, two nibbles per byte. The 16-entry table is
     * immutable, dependency-free and ~4x fewer loop iterations than the
     * original bit-at-a-time prototype on the index/payload hot paths. */
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    for (i = 0u; i < size; i++) {
        crc = (crc >> 4) ^ nibble[(crc ^ data[i]) & 0x0fu];
        crc = (crc >> 4) ^ nibble[(crc ^ (data[i] >> 4)) & 0x0fu];
    }
    return ~crc;
}

static uint64_t qwp_hash(const uint8_t *data, size_t size) {
    uint64_t hash = UINT64_C(1469598103934665603);
    size_t i;
    for (i = 0u; i < size; i++) {
        hash ^= data[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static QwirStatus qwp_alloc(QwirContext *ctx, size_t size, int zero,
                            void **out) {
    QwirStatus status = QWIR_OK;
    void *p;
    *out = NULL;
    if (size == 0u) {
        return QWIR_OK;
    }
    p = zero ? qwir__alloc_zero(ctx, size, &status)
             : qwir__alloc(ctx, size, &status);
    if (p == NULL) {
        return status == QWIR_OK ? QWIR_E_NOMEM : status;
    }
    *out = p;
    return QWIR_OK;
}

static int qwp_align8_ok(uint64_t value, uint64_t *out) {
    if (value > UINT64_MAX - 7u) {
        return 0;
    }
    *out = (value + 7u) & ~(uint64_t)7u;
    return 1;
}

uint32_t qwir_paged_abi_version(void) {
    return QWIR_PAGED_ABI_VERSION;
}

static void qwp_cache_drop_entry(QwirContext *ctx, QwpCacheSlot *slot,
                                 uint64_t *bytes, uint64_t *entries,
                                 uint64_t *evictions) {
    if (slot->valid) {
        if (slot->data != NULL) {
            qwir__free(ctx, slot->data);
        }
        *bytes -= (uint64_t)slot->size;
        (*entries)--;
        (*evictions)++;
        memset(slot, 0, sizeof(*slot));
    }
}

static void qwp_trim_kind(QwirPagedDocument *doc, int page_kind) {
    QwpCacheSlot *slots = page_kind ? doc->page_cache : doc->resource_cache;
    uint32_t capacity = page_kind ? doc->page_count : doc->resource_capacity;
    uint64_t *bytes = page_kind ? &doc->page_cache_bytes : &doc->resource_cache_bytes;
    uint64_t *entries = page_kind ? &doc->page_cache_entries : &doc->resource_cache_entries;
    uint64_t limit = page_kind ? doc->page_limit : doc->resource_limit;
    uint32_t count_limit = page_kind ? doc->page_entry_limit : doc->resource_entry_limit;
    while (*entries > 0u && (*bytes > limit || *entries > (uint64_t)count_limit)) {
        uint32_t i;
        uint32_t best = UINT32_MAX;
        uint64_t stamp = UINT64_MAX;
        for (i = 0u; i < capacity; i++) {
            if (slots[i].valid && slots[i].stamp < stamp) {
                stamp = slots[i].stamp;
                best = i;
            }
        }
        if (best == UINT32_MAX) {
            break;
        }
        qwp_cache_drop_entry(doc->context, &slots[best], bytes, entries,
                             &doc->stats.cache_evictions);
    }
}

static QwirStatus qwp_reserve_resources(QwirContext *ctx,
                                        QwpPendingResource **items,
                                        uint32_t *capacity,
                                        uint32_t need) {
    uint32_t next;
    if (need <= *capacity) {
        return QWIR_OK;
    }
    next = *capacity == 0u ? 4u : *capacity;
    while (next < need) {
        if (next > UINT32_MAX / 2u) {
            return QWIR_E_OVERFLOW;
        }
        next *= 2u;
    }
    {
        size_t old_size = (size_t)(*capacity) * sizeof(**items);
        size_t new_size = (size_t)next * sizeof(**items);
        void *grown = NULL;
        QwirStatus status = QWIR_E_NOMEM;
        if (new_size / sizeof(**items) != (size_t)next) {
            return QWIR_E_OVERFLOW;
        }
        grown = qwir__realloc(ctx, *items, old_size, new_size, &status);
        if (grown == NULL) {
            return status == QWIR_OK ? QWIR_E_NOMEM : status;
        }
        memset((uint8_t *)grown + old_size, 0, new_size - old_size);
        *items = grown;
        *capacity = next;
    }
    return QWIR_OK;
}

static QwirStatus qwp_reserve_pages(QwirContext *ctx, QwpPendingPage **items,
                                    uint32_t *capacity, uint32_t need) {
    uint32_t next;
    if (need <= *capacity) {
        return QWIR_OK;
    }
    next = *capacity == 0u ? 4u : *capacity;
    while (next < need) {
        if (next > UINT32_MAX / 2u) {
            return QWIR_E_OVERFLOW;
        }
        next *= 2u;
    }
    {
        size_t old_size = (size_t)(*capacity) * sizeof(**items);
        size_t new_size = (size_t)next * sizeof(**items);
        void *grown = NULL;
        QwirStatus status = QWIR_E_NOMEM;
        grown = qwir__realloc(ctx, *items, old_size, new_size, &status);
        if (grown == NULL) {
            return status == QWIR_OK ? QWIR_E_NOMEM : status;
        }
        memset((uint8_t *)grown + old_size, 0, new_size - old_size);
        *items = grown;
        *capacity = next;
    }
    return QWIR_OK;
}

static int qwp_resource_id_exists(const QwirPagedDocument *doc,
                                  uint32_t resource_id,
                                  uint32_t *out_index) {
    uint32_t lo = 0u;
    uint32_t hi = doc->resource_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint32_t id = doc->resources[mid].id;
        if (id == resource_id) {
            if (out_index != NULL) {
                *out_index = mid;
            }
            return 1;
        }
        if (id < resource_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return 0;
}

static QwirStatus qwp_recompute_refs(QwirPagedDocument *doc) {
    uint32_t i;
    for (i = 0u; i < doc->resource_count; i++) {
        doc->resources[i].ref_count = 0u;
    }
    for (i = 0u; i < doc->page_count; i++) {
        QwpPage *page = &doc->pages[i];
        uint32_t j;
        for (j = 0u; j < page->dep_count; j++) {
            uint32_t idx = 0u;
            if (!qwp_resource_id_exists(doc, page->deps[j], &idx)) {
                return qwir__diag(doc->context, QWIR_E_CORRUPT,
                                  "paged page references missing resource");
            }
            doc->resources[idx].ref_count++;
        }
    }
    return QWIR_OK;
}

QwirStatus qwir_paged_open(QwirContext *context,
                           const QwirPagedReader *reader,
                           QwirPagedDocument **out_doc) {
    uint8_t header[QWIR_PAGED_HEADER_SIZE];
    uint64_t reported_size = 0u;
    uint64_t total_size;
    uint64_t index_offset;
    uint64_t index_size;
    uint64_t entries_size;
    uint64_t dep_bytes;
    uint64_t data_start;
    uint32_t page_count;
    uint32_t resource_count;
    uint32_t index_crc;
    uint8_t *index_raw = NULL;
    QwirPagedDocument *doc = NULL;
    QwirStatus status = QWIR_OK;
    size_t got = 0u;
    uint32_t i;
    uint64_t dep_cursor;

    if (context == NULL || reader == NULL || reader->read_at == NULL ||
        reader->size == NULL || out_doc == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_doc = NULL;
    if (reader->size(reader->user_data, &reported_size) != 0) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "paged reader size callback failed");
    }
    if (reader->read_at(reader->user_data, 0u, header, sizeof(header), &got) != 0 ||
        got != sizeof(header)) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "paged header is truncated");
    }
    if (memcmp(header, QWP_MAGIC, 8u) != 0) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "bad paged package magic");
    }
    if (qwp_get16(header + 8u) != QWIR_PAGED_FORMAT_MAJOR) {
        return qwir__diag(context, QWIR_E_VERSION,
                          "unsupported paged package major version");
    }
    if (qwp_get16(header + 10u) != QWIR_PAGED_FORMAT_MINOR ||
        qwp_get16(header + 12u) != QWIR_PAGED_HEADER_SIZE ||
        qwp_get16(header + 14u) != QWP_HEADER_FLAGS) {
        return qwir__diag(context, QWIR_E_UNSUPPORTED,
                          "unsupported paged package header flags/minor");
    }
    if (qwp_get32le(header + 16u) != QWIR_PAGED_REQUIRED_BASE) {
        return qwir__diag(context, QWIR_E_UNSUPPORTED,
                          "unsupported paged package required capabilities");
    }
    if (qwp_get32le(header + 20u) != 0u) {
        return qwir__diag(context, QWIR_E_UNSUPPORTED,
                          "unsupported optional paged capability");
    }
    total_size = qwp_get64le(header + 24u);
    page_count = qwp_get32le(header + 32u);
    resource_count = qwp_get32le(header + 36u);
    index_offset = qwp_get64le(header + 40u);
    index_size = qwp_get64le(header + 48u);
    index_crc = qwp_get32le(header + 56u);
    if (total_size < QWIR_PAGED_HEADER_SIZE || total_size > QWP_MAX_TOTAL) {
        return qwir__diag(context, total_size > QWP_MAX_TOTAL ? QWIR_E_LIMIT : QWIR_E_CORRUPT,
                          "invalid paged total size");
    }
    if (reported_size < total_size) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "paged source is shorter than total_size");
    }
    if (reported_size != total_size) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "paged source has trailing bytes");
    }
    if (index_offset != QWIR_PAGED_HEADER_SIZE ||
        index_size > total_size - index_offset) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "invalid paged index range");
    }
    if (page_count > QWP_MAX_COUNT || resource_count > QWP_MAX_COUNT) {
        return qwir__diag(context, QWIR_E_LIMIT,
                          "paged page/resource count exceeds limit");
    }
    entries_size = (uint64_t)page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                   (uint64_t)resource_count * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
    if (entries_size > index_size) {
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "paged index is shorter than entry tables");
    }
    dep_bytes = index_size - entries_size;
    if ((dep_bytes % 4u) != 0u) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "paged dependency table is misaligned");
    }
    if (!qwp_align8_ok(index_offset + index_size, &data_start) ||
        data_start > total_size) {
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "invalid paged payload start");
    }
    status = qwp_alloc(context, (size_t)index_size, 0, (void **)&index_raw);
    if (status != QWIR_OK) {
        return status;
    }
    if (index_size > 0u &&
        (reader->read_at(reader->user_data, index_offset, index_raw,
                         (size_t)index_size, &got) != 0 ||
         got != (size_t)index_size)) {
        qwir__free(context, index_raw);
        return qwir__diag(context, QWIR_E_TRUNCATED,
                          "paged index is truncated");
    }
    if (qwp_crc32(index_raw, (size_t)index_size) != index_crc) {
        qwir__free(context, index_raw);
        return qwir__diag(context, QWIR_E_CORRUPT,
                          "paged index CRC mismatch");
    }
    status = qwp_alloc(context, sizeof(*doc), 1, (void **)&doc);
    if (status != QWIR_OK) {
        qwir__free(context, index_raw);
        return status;
    }
    doc->context = context;
    doc->reader = *reader;
    doc->source_size = total_size;
    doc->total_size = total_size;
    doc->revision = qwp_get32le(header + 60u);
    if (doc->revision == 0u) {
        status = qwir__diag(context, QWIR_E_CORRUPT,
                            "paged document revision is zero");
        goto fail;
    }
    doc->page_count = page_count;
    doc->resource_count = resource_count;
    doc->resource_capacity = resource_count;
    doc->stats.bytes_read = QWIR_PAGED_HEADER_SIZE + index_size;
    doc->page_limit = QWP_DEFAULT_CACHE_BYTES;
    doc->resource_limit = QWP_DEFAULT_CACHE_BYTES;
    doc->page_entry_limit = QWP_DEFAULT_CACHE_ENTRIES;
    doc->resource_entry_limit = QWP_DEFAULT_CACHE_ENTRIES;
    if (page_count > 0u) {
        status = qwp_alloc(context, (size_t)page_count * sizeof(*doc->pages), 1,
                           (void **)&doc->pages);
        if (status != QWIR_OK) {
            goto fail;
        }
        status = qwp_alloc(context, (size_t)page_count * sizeof(*doc->page_cache), 1,
                           (void **)&doc->page_cache);
        if (status != QWIR_OK) {
            goto fail;
        }
    }
    if (resource_count > 0u) {
        status = qwp_alloc(context, (size_t)resource_count * sizeof(*doc->resources), 1,
                           (void **)&doc->resources);
        if (status != QWIR_OK) {
            goto fail;
        }
        status = qwp_alloc(context, (size_t)resource_count * sizeof(*doc->resource_cache), 1,
                           (void **)&doc->resource_cache);
        if (status != QWIR_OK) {
            goto fail;
        }
    }
    dep_cursor = 0u;
    for (i = 0u; i < resource_count; i++) {
        const uint8_t *e = index_raw + (size_t)page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                           (size_t)i * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
        QwpResource *res = &doc->resources[i];
        res->id = qwp_get32le(e);
        res->type = qwp_get32le(e + 4u);
        res->data_offset = qwp_get64le(e + 16u);
        res->data_size = qwp_get64le(e + 24u);
        res->data_crc = qwp_get32le(e + 32u);
        if (res->id == 0u || (i > 0u && res->id <= doc->resources[i - 1u].id) ||
            res->type == 0u || qwp_get32le(e + 8u) != 0u ||
            qwp_get32le(e + 12u) != 0u || qwp_get32le(e + 36u) != 0u ||
            res->data_offset < data_start || res->data_offset > total_size ||
            res->data_size > total_size - res->data_offset) {
            status = qwir__diag(context, QWIR_E_CORRUPT,
                                "invalid paged resource entry");
            goto fail;
        }
    }
    for (i = 0u; i < page_count; i++) {
        const uint8_t *e = index_raw + (size_t)i * QWIR_PAGED_PAGE_ENTRY_SIZE;
        QwpPage *page = &doc->pages[i];
        page->id = qwp_get32le(e);
        page->revision = qwp_get32le(e + 4u);
        page->dep_count = qwp_get32le(e + 12u);
        page->data_offset = qwp_get64le(e + 16u);
        page->data_size = qwp_get64le(e + 24u);
        page->data_crc = qwp_get32le(e + 32u);
        page->deps_offset = qwp_get64le(e + 40u);
        if (page->id == 0u || (i > 0u && page->id <= doc->pages[i - 1u].id) ||
            page->revision == 0u || qwp_get32le(e + 8u) != 0u ||
            qwp_get32le(e + 36u) != 0u ||
            page->data_offset < data_start || page->data_offset > total_size ||
            page->data_size > total_size - page->data_offset ||
            page->deps_offset < index_offset + entries_size ||
            page->deps_offset > index_offset + index_size ||
            ((page->deps_offset - (index_offset + entries_size)) % 4u) != 0u ||
            dep_cursor + page->dep_count > dep_bytes / 4u) {
            status = qwir__diag(context, QWIR_E_CORRUPT,
                                "invalid paged page entry");
            goto fail;
        }
        if (page->deps_offset != index_offset + entries_size + dep_cursor * 4u) {
            status = qwir__diag(context, QWIR_E_CORRUPT,
                                "paged dependency range is out of order");
            goto fail;
        }
        if (page->dep_count > 0u) {
            uint32_t j;
            status = qwp_alloc(context, (size_t)page->dep_count * sizeof(uint32_t), 0,
                               (void **)&page->deps);
            if (status != QWIR_OK) {
                goto fail;
            }
            for (j = 0u; j < page->dep_count; j++) {
                page->deps[j] = qwp_get32le(index_raw +
                                            (size_t)(page->deps_offset - index_offset) +
                                            (size_t)j * 4u);
                if (j > 0u && page->deps[j] <= page->deps[j - 1u]) {
                    status = qwir__diag(context, QWIR_E_CORRUPT,
                                        "paged dependencies are not ascending unique");
                    goto fail;
                }
            }
        }
        dep_cursor += page->dep_count;
    }
    if (dep_cursor * 4u != dep_bytes) {
        status = qwir__diag(context, QWIR_E_CORRUPT,
                            "paged dependency bytes do not match page counts");
        goto fail;
    }
    status = qwp_recompute_refs(doc);
    if (status != QWIR_OK) {
        goto fail;
    }
    qwir__free(context, index_raw);
    *out_doc = doc;
    return QWIR_OK;

fail:
    qwir_paged_close(doc);
    qwir__free(context, index_raw);
    return status;
}

void qwir_paged_close(QwirPagedDocument *document) {
    QwirContext *ctx;
    uint32_t i;
    if (document == NULL) {
        return;
    }
    ctx = document->context;
    for (i = 0u; i < document->page_count; i++) {
        if (document->page_cache != NULL) {
            qwp_cache_drop_entry(ctx, &document->page_cache[i],
                                 &document->page_cache_bytes,
                                 &document->page_cache_entries,
                                 &document->stats.cache_evictions);
        }
        if (document->pages != NULL) {
            qwir__free(ctx, document->pages[i].deps);
            qwir__free(ctx, document->pages[i].owned);
        }
    }
    for (i = 0u; i < document->resource_count; i++) {
        if (document->resource_cache != NULL) {
            qwp_cache_drop_entry(ctx, &document->resource_cache[i],
                                 &document->resource_cache_bytes,
                                 &document->resource_cache_entries,
                                 &document->stats.cache_evictions);
        }
        if (document->resources != NULL) {
            qwir__free(ctx, document->resources[i].owned);
        }
    }
    qwir__free(ctx, document->page_scratch);
    qwir__free(ctx, document->resource_scratch);
    qwir__free(ctx, document->pages);
    qwir__free(ctx, document->resources);
    qwir__free(ctx, document->page_cache);
    qwir__free(ctx, document->resource_cache);
    qwir__free(ctx, document);
}

QwirStatus qwir_paged_set_cache_limits(QwirPagedDocument *document,
                                       uint64_t page_bytes,
                                       uint64_t resource_bytes,
                                       uint32_t max_pages,
                                       uint32_t max_resources) {
    if (document == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    document->page_limit = page_bytes;
    document->resource_limit = resource_bytes;
    document->page_entry_limit = max_pages;
    document->resource_entry_limit = max_resources;
    qwp_trim_kind(document, 1);
    qwp_trim_kind(document, 0);
    return QWIR_OK;
}

void qwir_paged_clear_cache(QwirPagedDocument *document) {
    uint32_t i;
    if (document == NULL) {
        return;
    }
    for (i = 0u; i < document->page_count; i++) {
        qwp_cache_drop_entry(document->context, &document->page_cache[i],
                             &document->page_cache_bytes,
                             &document->page_cache_entries,
                             &document->stats.cache_evictions);
    }
    for (i = 0u; i < document->resource_count; i++) {
        qwp_cache_drop_entry(document->context, &document->resource_cache[i],
                             &document->resource_cache_bytes,
                             &document->resource_cache_entries,
                             &document->stats.cache_evictions);
    }
    qwir__free(document->context, document->page_scratch);
    qwir__free(document->context, document->resource_scratch);
    document->page_scratch = NULL;
    document->page_scratch_size = 0u;
    document->resource_scratch = NULL;
    document->resource_scratch_size = 0u;
}

QwirStatus qwir_paged_document_info(const QwirPagedDocument *document,
                                    uint32_t *out_page_count,
                                    uint32_t *out_resource_count,
                                    uint64_t *out_revision,
                                    uint64_t *out_total_bytes) {
    if (document == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    if (out_page_count != NULL) *out_page_count = document->page_count;
    if (out_resource_count != NULL) *out_resource_count = document->resource_count;
    if (out_revision != NULL) *out_revision = document->revision;
    if (out_total_bytes != NULL) *out_total_bytes = document->total_size;
    return QWIR_OK;
}

uint32_t qwir_paged_page_count(const QwirPagedDocument *document) {
    return document != NULL ? document->page_count : 0u;
}

uint32_t qwir_paged_resource_count(const QwirPagedDocument *document) {
    return document != NULL ? document->resource_count : 0u;
}

QwirStatus qwir_paged_page_info(const QwirPagedDocument *document,
                                uint32_t page_index,
                                QwirPagedPageInfo *out_info) {
    const QwpPage *page;
    if (document == NULL || out_info == NULL || page_index >= document->page_count) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    page = &document->pages[page_index];
    out_info->page_id = page->id;
    out_info->page_revision = page->revision;
    out_info->data_size = page->owned != NULL ? page->owned_size : page->data_size;
    out_info->data_crc32 = page->owned != NULL ? page->owned_crc : page->data_crc;
    out_info->resource_count = page->dep_count;
    return QWIR_OK;
}

QwirStatus qwir_paged_page_resource_id(const QwirPagedDocument *document,
                                       uint32_t page_index,
                                       uint32_t dependency_index,
                                       uint32_t *out_resource_id) {
    const QwpPage *page;
    if (document == NULL || out_resource_id == NULL ||
        page_index >= document->page_count) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    page = &document->pages[page_index];
    if (dependency_index >= page->dep_count) {
        return QWIR_E_NOT_FOUND;
    }
    *out_resource_id = page->deps[dependency_index];
    return QWIR_OK;
}

QwirStatus qwir_paged_resource_info(const QwirPagedDocument *document,
                                    uint32_t resource_index,
                                    QwirPagedResourceInfo *out_info) {
    const QwpResource *res;
    if (document == NULL || out_info == NULL ||
        resource_index >= document->resource_count) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    res = &document->resources[resource_index];
    out_info->resource_id = res->id;
    out_info->resource_type = res->type;
    out_info->data_size = res->owned != NULL ? res->owned_size : res->data_size;
    out_info->data_crc32 = res->owned != NULL ? res->owned_crc : res->data_crc;
    out_info->reference_count = res->ref_count;
    return QWIR_OK;
}

static QwirStatus qwp_read_payload(QwirPagedDocument *doc, uint64_t offset,
                                   uint8_t *buffer, size_t size) {
    size_t got = 0u;
    if (size == 0u) {
        return QWIR_OK;
    }
    if (offset > doc->source_size || (uint64_t)size > doc->source_size - offset) {
        return qwir__diag(doc->context, QWIR_E_TRUNCATED,
                          "paged payload range exceeds source");
    }
    if (doc->reader.read_at(doc->reader.user_data, offset, buffer, size, &got) != 0 ||
        got != size) {
        return qwir__diag(doc->context, QWIR_E_TRUNCATED,
                          "paged payload read was truncated");
    }
    doc->stats.bytes_read += (uint64_t)size;
    return QWIR_OK;
}

static QwirStatus qwp_cache_get(QwirPagedDocument *doc, int page_kind,
                                uint32_t index, uint8_t **out_data,
                                size_t *out_size) {
    QwpCacheSlot *slots = page_kind ? doc->page_cache : doc->resource_cache;
    uint32_t capacity = page_kind ? doc->page_count : doc->resource_capacity;
    QwpCacheSlot *slot = &slots[index];
    uint64_t *cache_bytes = page_kind ? &doc->page_cache_bytes : &doc->resource_cache_bytes;
    uint64_t *cache_entries = page_kind ? &doc->page_cache_entries : &doc->resource_cache_entries;
    uint64_t byte_limit = page_kind ? doc->page_limit : doc->resource_limit;
    uint32_t entry_limit = page_kind ? doc->page_entry_limit : doc->resource_entry_limit;
    uint8_t **scratch = page_kind ? &doc->page_scratch : &doc->resource_scratch;
    size_t *scratch_size = page_kind ? &doc->page_scratch_size : &doc->resource_scratch_size;
    const QwpPage *page = page_kind ? &doc->pages[index] : NULL;
    const QwpResource *res = !page_kind ? &doc->resources[index] : NULL;
    uint8_t *owned = page_kind ? page->owned : res->owned;
    size_t owned_size = page_kind ? page->owned_size : res->owned_size;
    uint64_t data_offset = page_kind ? page->data_offset : res->data_offset;
    uint64_t data_size = page_kind ? page->data_size : res->data_size;
    uint32_t data_crc = page_kind ? page->data_crc : res->data_crc;
    uint64_t *loaded_count = page_kind ? &doc->stats.pages_loaded : &doc->stats.resources_loaded;
    uint64_t *loaded_bytes = page_kind ? &doc->stats.page_bytes_loaded : &doc->stats.resource_bytes_loaded;

    doc->clock++;
    if (slot->valid) {
        doc->stats.cache_hits++;
        slot->stamp = doc->clock;
        *out_data = slot->data;
        *out_size = slot->size;
        return QWIR_OK;
    }
    doc->stats.cache_misses++;
    if (owned != NULL) {
        (*loaded_count)++;
        (*loaded_bytes) += (uint64_t)owned_size;
        *out_data = owned;
        *out_size = owned_size;
        return QWIR_OK;
    }
    {
        uint8_t *buffer = NULL;
        size_t size = (size_t)data_size;
        uint32_t crc = data_crc;
        QwirStatus status = qwp_alloc(doc->context, size, 0, (void **)&buffer);
        if (status != QWIR_OK) {
            return status;
        }
        status = qwp_read_payload(doc, data_offset, buffer, size);
        if (status != QWIR_OK) {
            qwir__free(doc->context, buffer);
            return status;
        }
        if (qwp_crc32(buffer, size) != crc) {
            qwir__free(doc->context, buffer);
            return qwir__diag(doc->context, QWIR_E_CORRUPT,
                              page_kind ? "paged page CRC mismatch"
                                        : "paged resource CRC mismatch");
        }
        (*loaded_count)++;
        (*loaded_bytes) += (uint64_t)size;
        if (entry_limit > 0u && byte_limit > 0u && (uint64_t)size <= byte_limit &&
            capacity > 0u) {
            while (*cache_entries >= (uint64_t)entry_limit ||
                   *cache_bytes + (uint64_t)size > byte_limit) {
                uint32_t i;
                uint32_t best = UINT32_MAX;
                uint64_t stamp = UINT64_MAX;
                for (i = 0u; i < capacity; i++) {
                    if (slots[i].valid && slots[i].stamp < stamp) {
                        stamp = slots[i].stamp;
                        best = i;
                    }
                }
                if (best == UINT32_MAX) {
                    break;
                }
                qwp_cache_drop_entry(doc->context, &slots[best], cache_bytes,
                                     cache_entries, &doc->stats.cache_evictions);
            }
            slot->data = buffer;
            slot->size = size;
            slot->index = index;
            slot->stamp = doc->clock;
            slot->valid = 1;
            *cache_bytes += (uint64_t)size;
            (*cache_entries)++;
            *out_data = buffer;
            *out_size = size;
            return QWIR_OK;
        }
        qwir__free(doc->context, *scratch);
        *scratch = buffer;
        *scratch_size = size;
        *out_data = buffer;
        *out_size = size;
        return QWIR_OK;
    }
}

QwirStatus qwir_paged_load_page(QwirPagedDocument *document,
                                uint32_t page_index, const uint8_t **out_data,
                                size_t *out_size) {
    uint8_t *data = NULL;
    size_t size = 0u;
    QwirStatus status;
    if (document == NULL || out_data == NULL || out_size == NULL ||
        page_index >= document->page_count) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    status = qwp_cache_get(document, 1, page_index, &data, &size);
    if (status != QWIR_OK) {
        return status;
    }
    *out_data = data;
    *out_size = size;
    return QWIR_OK;
}

QwirStatus qwir_paged_load_resource(QwirPagedDocument *document,
                                    uint32_t resource_index,
                                    const uint8_t **out_data,
                                    size_t *out_size,
                                    uint32_t *out_resource_type) {
    uint8_t *data = NULL;
    size_t size = 0u;
    QwirStatus status;
    if (document == NULL || out_data == NULL || out_size == NULL ||
        resource_index >= document->resource_count) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    status = qwp_cache_get(document, 0, resource_index, &data, &size);
    if (status != QWIR_OK) {
        return status;
    }
    *out_data = data;
    *out_size = size;
    if (out_resource_type != NULL) {
        *out_resource_type = document->resources[resource_index].type;
    }
    return QWIR_OK;
}

static QwirStatus qwp_check_deps(const QwirPagedDocument *doc,
                                 const uint32_t *ids, size_t count) {
    size_t i;
    if (ids == NULL && count > 0u) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    for (i = 0u; i < count; i++) {
        if (ids[i] == 0u || (i > 0u && ids[i] <= ids[i - 1u]) ||
            !qwp_resource_id_exists(doc, ids[i], NULL)) {
            return QWIR_E_INVALID_ARGUMENT;
        }
    }
    return QWIR_OK;
}

QwirStatus qwir_paged_replace_page(QwirPagedDocument *document,
                                   uint32_t page_index, const void *data,
                                   size_t size, const uint32_t *resource_ids,
                                   size_t resource_count) {
    QwpPage *page;
    uint8_t *copy = NULL;
    uint32_t *deps = NULL;
    QwirStatus status;
    if (document == NULL || page_index >= document->page_count ||
        (data == NULL && size > 0u) || resource_count > UINT32_MAX) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    status = qwp_check_deps(document, resource_ids, resource_count);
    if (status != QWIR_OK) {
        return qwir__diag(document->context, status,
                          "invalid page dependency ids");
    }
    if (size > 0u) {
        status = qwp_alloc(document->context, size, 0, (void **)&copy);
        if (status != QWIR_OK) {
            return status;
        }
        memcpy(copy, data, size);
    }
    if (resource_count > 0u) {
        status = qwp_alloc(document->context, resource_count * sizeof(uint32_t), 0,
                           (void **)&deps);
        if (status != QWIR_OK) {
            qwir__free(document->context, copy);
            return status;
        }
        memcpy(deps, resource_ids, resource_count * sizeof(uint32_t));
    }
    page = &document->pages[page_index];
    if (document->page_cache != NULL) {
        qwp_cache_drop_entry(document->context, &document->page_cache[page_index],
                             &document->page_cache_bytes,
                             &document->page_cache_entries,
                             &document->stats.cache_evictions);
    }
    qwir__free(document->context, page->owned);
    qwir__free(document->context, page->deps);
    page->owned = copy;
    page->owned_size = size;
    page->owned_crc = qwp_crc32(copy, size);
    page->deps = deps;
    page->dep_count = (uint32_t)resource_count;
    page->revision++;
    document->dirty = 1;
    document->stats.pages_replaced++;
    document->stats.bytes_copied += (uint64_t)size;
    return qwp_recompute_refs(document);
}

QwirStatus qwir_paged_find_resource(QwirPagedDocument *document,
                                    uint32_t resource_type, const void *data,
                                    size_t size, uint32_t *out_resource_index,
                                    uint32_t *out_resource_id) {
    uint32_t i;
    if (document == NULL || resource_type == 0u || (data == NULL && size > 0u)) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    for (i = 0u; i < document->resource_count; i++) {
        const QwpResource *res = &document->resources[i];
        uint8_t *bytes = NULL;
        size_t loaded_size = 0u;
        if (res->type != resource_type ||
            (res->owned != NULL ? res->owned_size : res->data_size) != (uint64_t)size) {
            continue;
        }
        {
            QwirStatus status = qwp_cache_get(document, 0, i, &bytes,
                                              &loaded_size);
            if (status != QWIR_OK) {
                return status;
            }
        }
        if (size == 0u || memcmp(bytes, data, size) == 0) {
            if (out_resource_index != NULL) *out_resource_index = i;
            if (out_resource_id != NULL) *out_resource_id = res->id;
            return QWIR_OK;
        }
    }
    return QWIR_E_NOT_FOUND;
}

static QwirStatus qwp_grow_resources(QwirPagedDocument *doc, uint32_t need) {
    uint32_t new_cap;
    QwpResource *new_resources = NULL;
    QwpCacheSlot *new_cache = NULL;
    QwirStatus status;
    size_t old_bytes;
    size_t new_bytes;
    if (need <= doc->resource_capacity) {
        return QWIR_OK;
    }
    new_cap = doc->resource_capacity == 0u ? 4u : doc->resource_capacity;
    while (new_cap < need) {
        if (new_cap > UINT32_MAX / 2u) {
            return QWIR_E_OVERFLOW;
        }
        new_cap *= 2u;
    }
    old_bytes = (size_t)doc->resource_capacity * sizeof(*doc->resources);
    new_bytes = (size_t)new_cap * sizeof(*doc->resources);
    status = qwp_alloc(doc->context, new_bytes, 1, (void **)&new_resources);
    if (status != QWIR_OK) {
        return status;
    }
    if (old_bytes > 0u) {
        memcpy(new_resources, doc->resources, old_bytes);
    }
    qwir__free(doc->context, doc->resources);
    doc->resources = new_resources;
    status = qwp_alloc(doc->context, (size_t)new_cap * sizeof(*doc->resource_cache), 1,
                       (void **)&new_cache);
    if (status != QWIR_OK) {
        return status;
    }
    if (doc->resource_cache != NULL) {
        memcpy(new_cache, doc->resource_cache,
               (size_t)doc->resource_capacity * sizeof(*doc->resource_cache));
        qwir__free(doc->context, doc->resource_cache);
    }
    doc->resource_cache = new_cache;
    doc->resource_capacity = new_cap;
    return QWIR_OK;
}

QwirStatus qwir_paged_add_resource(QwirPagedDocument *document,
                                   uint32_t resource_type, const void *data,
                                   size_t size, uint32_t *out_resource_index,
                                   uint32_t *out_resource_id) {
    uint32_t existing_index = 0u;
    uint32_t existing_id = 0u;
    QwirStatus status;
    uint8_t *copy = NULL;
    QwpResource *res;
    if (document == NULL || resource_type == 0u || (data == NULL && size > 0u)) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    status = qwir_paged_find_resource(document, resource_type, data, size,
                                      &existing_index, &existing_id);
    if (status == QWIR_OK) {
        if (out_resource_index != NULL) *out_resource_index = existing_index;
        if (out_resource_id != NULL) *out_resource_id = existing_id;
        return QWIR_OK;
    }
    if (status != QWIR_E_NOT_FOUND) {
        return status;
    }
    status = qwp_grow_resources(document, document->resource_count + 1u);
    if (status != QWIR_OK) {
        return status;
    }
    if (size > 0u) {
        status = qwp_alloc(document->context, size, 0, (void **)&copy);
        if (status != QWIR_OK) {
            return status;
        }
        memcpy(copy, data, size);
    }
    res = &document->resources[document->resource_count];
    memset(res, 0, sizeof(*res));
    res->id = document->resource_count == 0u ? 1u
                                             : document->resources[document->resource_count - 1u].id + 1u;
    res->type = resource_type;
    res->owned = copy;
    res->owned_size = size;
    res->owned_crc = qwp_crc32(copy, size);
    res->ref_count = 0u;
    if (out_resource_index != NULL) *out_resource_index = document->resource_count;
    if (out_resource_id != NULL) *out_resource_id = res->id;
    document->resource_count++;
    document->dirty = 1;
    document->stats.resources_added++;
    document->stats.bytes_copied += (uint64_t)size;
    return QWIR_OK;
}

/* Encode current document into a fresh context buffer. */
QwirStatus qwir_paged_save(QwirPagedDocument *document, uint8_t **out_data,
                           size_t *out_size) {
    uint64_t entries_size;
    uint64_t dep_total = 0u;
    uint64_t index_size;
    uint64_t data_start;
    uint64_t total;
    uint64_t cursor;
    uint32_t i;
    uint8_t *out = NULL;
    QwirStatus status;
    if (document == NULL || out_data == NULL || out_size == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_data = NULL;
    *out_size = 0u;
    if (!document->dirty) {
        size_t size = (size_t)document->total_size;
        status = qwp_alloc(document->context, size, 0, (void **)&out);
        if (status != QWIR_OK) {
            return status;
        }
        status = qwp_read_payload(document, 0u, out, size);
        if (status != QWIR_OK) {
            qwir__free(document->context, out);
            return status;
        }
        document->stats.pages_copied_on_save += document->page_count;
        document->stats.resources_written_on_save += document->resource_count;
        document->stats.bytes_written += (uint64_t)size;
        *out_data = out;
        *out_size = size;
        return QWIR_OK;
    }
    for (i = 0u; i < document->page_count; i++) {
        dep_total += document->pages[i].dep_count;
    }
    entries_size = (uint64_t)document->page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                   (uint64_t)document->resource_count * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
    if (dep_total > (QWP_MAX_TOTAL / 4u) ||
        entries_size > QWP_MAX_TOTAL - dep_total * 4u) {
        return qwir__diag(document->context, QWIR_E_LIMIT,
                          "paged new index exceeds limit");
    }
    index_size = entries_size + dep_total * 4u;
    if (!qwp_align8_ok(QWIR_PAGED_HEADER_SIZE + index_size, &data_start) ||
        data_start > QWP_MAX_TOTAL) {
        return qwir__diag(document->context, QWIR_E_LIMIT,
                          "paged new data offset exceeds limit");
    }
    total = data_start;
    for (i = 0u; i < document->resource_count; i++) {
        uint64_t size = document->resources[i].owned != NULL
                            ? (uint64_t)document->resources[i].owned_size
                            : document->resources[i].data_size;
        if (size > QWP_MAX_TOTAL - total) {
            return qwir__diag(document->context, QWIR_E_LIMIT,
                              "paged output exceeds byte limit");
        }
        total += size;
    }
    for (i = 0u; i < document->page_count; i++) {
        uint64_t size = document->pages[i].owned != NULL
                            ? (uint64_t)document->pages[i].owned_size
                            : document->pages[i].data_size;
        if (size > QWP_MAX_TOTAL - total) {
            return qwir__diag(document->context, QWIR_E_LIMIT,
                              "paged output exceeds byte limit");
        }
        total += size;
    }
    if (total > QWP_MAX_TOTAL || total > (uint64_t)SIZE_MAX) {
        return qwir__diag(document->context, QWIR_E_LIMIT,
                          "paged output exceeds byte limit");
    }
    status = qwp_alloc(document->context, (size_t)total, 1, (void **)&out);
    if (status != QWIR_OK) {
        return status;
    }
    memcpy(out, QWP_MAGIC, 8u);
    qwp_put16le(out + 8u, QWIR_PAGED_FORMAT_MAJOR);
    qwp_put16le(out + 10u, QWIR_PAGED_FORMAT_MINOR);
    qwp_put16le(out + 12u, QWIR_PAGED_HEADER_SIZE);
    qwp_put16le(out + 14u, QWP_HEADER_FLAGS);
    qwp_put32le(out + 16u, QWIR_PAGED_REQUIRED_BASE);
    qwp_put32le(out + 20u, 0u);
    qwp_put64le(out + 24u, total);
    qwp_put32le(out + 32u, document->page_count);
    qwp_put32le(out + 36u, document->resource_count);
    qwp_put64le(out + 40u, QWIR_PAGED_HEADER_SIZE);
    qwp_put64le(out + 48u, index_size);
    cursor = data_start;
    {
        uint64_t dep_cursor = 0u;
        for (i = 0u; i < document->resource_count; i++) {
            QwpResource *res = &document->resources[i];
            size_t size = res->owned != NULL ? res->owned_size : (size_t)res->data_size;
            uint8_t *entry = out + QWIR_PAGED_HEADER_SIZE +
                             (size_t)document->page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                             (size_t)i * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
            uint32_t crc = res->owned != NULL ? res->owned_crc : res->data_crc;
            qwp_put32le(entry, res->id);
            qwp_put32le(entry + 4u, res->type);
            qwp_put64le(entry + 16u, cursor);
            qwp_put64le(entry + 24u, (uint64_t)size);
            if (res->owned != NULL) {
                memcpy(out + cursor, res->owned, size);
                document->stats.bytes_copied += (uint64_t)size;
            } else {
                status = qwp_read_payload(document, res->data_offset, out + cursor, size);
                if (status != QWIR_OK) goto fail;
                if (qwp_crc32(out + cursor, size) != crc) {
                    status = qwir__diag(document->context, QWIR_E_CORRUPT,
                                        "source resource CRC mismatch during save");
                    goto fail;
                }
            }
            qwp_put32le(entry + 32u, crc);
            document->stats.resources_written_on_save++;
            cursor += (uint64_t)size;
        }
        for (i = 0u; i < document->page_count; i++) {
            QwpPage *page = &document->pages[i];
            size_t size = page->owned != NULL ? page->owned_size : (size_t)page->data_size;
            uint8_t *entry = out + QWIR_PAGED_HEADER_SIZE +
                             (size_t)i * QWIR_PAGED_PAGE_ENTRY_SIZE;
            uint64_t deps_abs = QWIR_PAGED_HEADER_SIZE + entries_size + dep_cursor * 4u;
            uint32_t crc = page->owned != NULL ? page->owned_crc : page->data_crc;
            qwp_put32le(entry, page->id);
            qwp_put32le(entry + 4u, page->revision);
            qwp_put32le(entry + 12u, page->dep_count);
            qwp_put64le(entry + 16u, cursor);
            qwp_put64le(entry + 24u, (uint64_t)size);
            qwp_put32le(entry + 32u, crc);
            qwp_put64le(entry + 40u, deps_abs);
            if (page->owned != NULL) {
                memcpy(out + cursor, page->owned, size);
                document->stats.pages_reencoded++;
                document->stats.bytes_copied += (uint64_t)size;
            } else {
                status = qwp_read_payload(document, page->data_offset, out + cursor, size);
                if (status != QWIR_OK) goto fail;
                if (qwp_crc32(out + cursor, size) != crc) {
                    status = qwir__diag(document->context, QWIR_E_CORRUPT,
                                        "source page CRC mismatch during save");
                    goto fail;
                }
                document->stats.pages_copied_on_save++;
            }
            {
                uint32_t j;
                for (j = 0u; j < page->dep_count; j++) {
                    qwp_put32le(out + (size_t)deps_abs + (size_t)j * 4u,
                                page->deps[j]);
                }
            }
            dep_cursor += page->dep_count;
            cursor += (uint64_t)size;
        }
    }
    qwp_put32le(out + 60u, (uint32_t)(document->revision + 1u));
    qwp_put32le(out + 56u, qwp_crc32(out + QWIR_PAGED_HEADER_SIZE, (size_t)index_size));
    document->stats.bytes_written += (uint64_t)total;
    *out_data = out;
    *out_size = (size_t)total;
    return QWIR_OK;

fail:
    qwir__free(document->context, out);
    return status;
}

void qwir_paged_buffer_free(QwirContext *context, void *buffer) {
    if (context != NULL && buffer != NULL) {
        qwir__free(context, buffer);
    }
}

QwirStatus qwir_paged_stats(const QwirPagedDocument *document,
                            QwirPagedStats *out_stats) {
    QwirPagedStats snapshot;
    if (document == NULL || out_stats == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    snapshot = document->stats;
    snapshot.cache_page_bytes = document->page_cache_bytes;
    snapshot.cache_resource_bytes = document->resource_cache_bytes;
    snapshot.cache_page_entries = document->page_cache_entries;
    snapshot.cache_resource_entries = document->resource_cache_entries;
    *out_stats = snapshot;
    return QWIR_OK;
}

void qwir_paged_stats_reset(QwirPagedDocument *document) {
    QwirPagedStats keep;
    if (document == NULL) {
        return;
    }
    memset(&keep, 0, sizeof(keep));
    keep.cache_page_bytes = document->stats.cache_page_bytes;
    keep.cache_resource_bytes = document->stats.cache_resource_bytes;
    keep.cache_page_entries = document->stats.cache_page_entries;
    keep.cache_resource_entries = document->stats.cache_resource_entries;
    document->stats = keep;
}

QwirStatus qwir_paged_builder_create(QwirContext *context,
                                     QwirPagedBuilder **out_builder) {
    QwirPagedBuilder *builder = NULL;
    QwirStatus status;
    if (context == NULL || out_builder == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_builder = NULL;
    status = qwp_alloc(context, sizeof(*builder), 1, (void **)&builder);
    if (status != QWIR_OK) {
        return status;
    }
    builder->context = context;
    *out_builder = builder;
    return QWIR_OK;
}

void qwir_paged_builder_destroy(QwirPagedBuilder *builder) {
    QwirContext *ctx;
    uint32_t i;
    if (builder == NULL) {
        return;
    }
    ctx = builder->context;
    for (i = 0u; i < builder->resource_count; i++) {
        qwir__free(ctx, builder->resources[i].data);
    }
    for (i = 0u; i < builder->page_count; i++) {
        qwir__free(ctx, builder->pages[i].data);
        qwir__free(ctx, builder->pages[i].deps);
    }
    qwir__free(ctx, builder->resources);
    qwir__free(ctx, builder->pages);
    qwir__free(ctx, builder);
}

QwirStatus qwir_paged_builder_add_resource(QwirPagedBuilder *builder,
                                           uint32_t resource_type,
                                           const void *data, size_t size,
                                           uint32_t *out_resource_index,
                                           uint32_t *out_resource_id) {
    QwpPendingResource *res;
    uint64_t hash;
    uint32_t i;
    QwirStatus status;
    uint8_t *copy = NULL;
    if (builder == NULL || resource_type == 0u ||
        (data == NULL && size > 0u) || size > QWP_MAX_TOTAL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    hash = qwp_hash((const uint8_t *)data, size);
    for (i = 0u; i < builder->resource_count; i++) {
        const QwpPendingResource *old = &builder->resources[i];
        if (old->type == resource_type && old->size == size &&
            old->hash == hash && (size == 0u || memcmp(old->data, data, size) == 0)) {
            builder->duplicate_resources++;
            if (out_resource_index != NULL) *out_resource_index = i;
            if (out_resource_id != NULL) *out_resource_id = i + 1u;
            return QWIR_OK;
        }
    }
    status = qwp_reserve_resources(builder->context, &builder->resources,
                                   &builder->resource_capacity,
                                   builder->resource_count + 1u);
    if (status != QWIR_OK) {
        return status;
    }
    if (size > 0u) {
        status = qwp_alloc(builder->context, size, 0, (void **)&copy);
        if (status != QWIR_OK) {
            return status;
        }
        memcpy(copy, data, size);
    }
    res = &builder->resources[builder->resource_count];
    memset(res, 0, sizeof(*res));
    res->type = resource_type;
    res->data = copy;
    res->size = size;
    res->crc = qwp_crc32(copy, size);
    res->hash = hash;
    if (out_resource_index != NULL) *out_resource_index = builder->resource_count;
    if (out_resource_id != NULL) *out_resource_id = builder->resource_count + 1u;
    builder->resource_count++;
    return QWIR_OK;
}

QwirStatus qwir_paged_builder_add_page(QwirPagedBuilder *builder,
                                       const void *data, size_t size,
                                       const uint32_t *resource_ids,
                                       size_t resource_count,
                                       uint32_t *out_page_index,
                                       uint32_t *out_page_id) {
    QwpPendingPage *page;
    uint8_t *copy = NULL;
    uint32_t *deps = NULL;
    size_t i;
    QwirStatus status;
    if (builder == NULL || (data == NULL && size > 0u) ||
        (resource_ids == NULL && resource_count > 0u) ||
        size > QWP_MAX_TOTAL || resource_count > UINT32_MAX) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    for (i = 0u; i < resource_count; i++) {
        if (resource_ids[i] == 0u || resource_ids[i] > builder->resource_count ||
            (i > 0u && resource_ids[i] <= resource_ids[i - 1u])) {
            return QWIR_E_INVALID_ARGUMENT;
        }
    }
    status = qwp_reserve_pages(builder->context, &builder->pages,
                               &builder->page_capacity, builder->page_count + 1u);
    if (status != QWIR_OK) {
        return status;
    }
    if (size > 0u) {
        status = qwp_alloc(builder->context, size, 0, (void **)&copy);
        if (status != QWIR_OK) {
            return status;
        }
        memcpy(copy, data, size);
    }
    if (resource_count > 0u) {
        status = qwp_alloc(builder->context, resource_count * sizeof(uint32_t), 0,
                           (void **)&deps);
        if (status != QWIR_OK) {
            qwir__free(builder->context, copy);
            return status;
        }
        memcpy(deps, resource_ids, resource_count * sizeof(uint32_t));
    }
    page = &builder->pages[builder->page_count];
    memset(page, 0, sizeof(*page));
    page->data = copy;
    page->size = size;
    page->crc = qwp_crc32(copy, size);
    page->deps = deps;
    page->dep_count = (uint32_t)resource_count;
    if (out_page_index != NULL) *out_page_index = builder->page_count;
    if (out_page_id != NULL) *out_page_id = builder->page_count + 1u;
    builder->page_count++;
    return QWIR_OK;
}

QwirStatus qwir_paged_builder_encode(QwirPagedBuilder *builder,
                                     uint8_t **out_data, size_t *out_size) {
    uint64_t entries_size;
    uint64_t dep_total = 0u;
    uint64_t index_size;
    uint64_t data_start;
    uint64_t total = 0u;
    uint64_t cursor;
    uint64_t dep_cursor = 0u;
    uint32_t i;
    uint8_t *out = NULL;
    QwirStatus status;
    if (builder == NULL || out_data == NULL || out_size == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    *out_data = NULL;
    *out_size = 0u;
    for (i = 0u; i < builder->page_count; i++) {
        dep_total += builder->pages[i].dep_count;
    }
    entries_size = (uint64_t)builder->page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                   (uint64_t)builder->resource_count * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
    if (entries_size > QWP_MAX_TOTAL - dep_total * 4u) {
        return qwir__diag(builder->context, QWIR_E_LIMIT,
                          "paged encoded index exceeds limit");
    }
    index_size = entries_size + dep_total * 4u;
    if (!qwp_align8_ok(QWIR_PAGED_HEADER_SIZE + index_size, &data_start) ||
        data_start > QWP_MAX_TOTAL) {
        return qwir__diag(builder->context, QWIR_E_LIMIT,
                          "paged encoded data offset exceeds limit");
    }
    total = data_start;
    for (i = 0u; i < builder->resource_count; i++) {
        if ((uint64_t)builder->resources[i].size > QWP_MAX_TOTAL - total) {
            return qwir__diag(builder->context, QWIR_E_LIMIT, "paged package too large");
        }
        total += (uint64_t)builder->resources[i].size;
    }
    for (i = 0u; i < builder->page_count; i++) {
        if ((uint64_t)builder->pages[i].size > QWP_MAX_TOTAL - total) {
            return qwir__diag(builder->context, QWIR_E_LIMIT, "paged package too large");
        }
        total += (uint64_t)builder->pages[i].size;
    }
    if (total > QWP_MAX_TOTAL || total > (uint64_t)SIZE_MAX) {
        return qwir__diag(builder->context, QWIR_E_LIMIT, "paged package too large");
    }
    status = qwp_alloc(builder->context, (size_t)total, 1, (void **)&out);
    if (status != QWIR_OK) {
        return status;
    }
    memcpy(out, QWP_MAGIC, 8u);
    qwp_put16le(out + 8u, QWIR_PAGED_FORMAT_MAJOR);
    qwp_put16le(out + 10u, QWIR_PAGED_FORMAT_MINOR);
    qwp_put16le(out + 12u, QWIR_PAGED_HEADER_SIZE);
    qwp_put16le(out + 14u, QWP_HEADER_FLAGS);
    qwp_put32le(out + 16u, QWIR_PAGED_REQUIRED_BASE);
    qwp_put64le(out + 24u, total);
    qwp_put32le(out + 32u, builder->page_count);
    qwp_put32le(out + 36u, builder->resource_count);
    qwp_put64le(out + 40u, QWIR_PAGED_HEADER_SIZE);
    qwp_put64le(out + 48u, index_size);
    cursor = data_start;
    for (i = 0u; i < builder->resource_count; i++) {
        const QwpPendingResource *res = &builder->resources[i];
        uint8_t *entry = out + QWIR_PAGED_HEADER_SIZE +
                         (size_t)builder->page_count * QWIR_PAGED_PAGE_ENTRY_SIZE +
                         (size_t)i * QWIR_PAGED_RESOURCE_ENTRY_SIZE;
        qwp_put32le(entry, i + 1u);
        qwp_put32le(entry + 4u, res->type);
        qwp_put64le(entry + 16u, cursor);
        qwp_put64le(entry + 24u, (uint64_t)res->size);
        qwp_put32le(entry + 32u, res->crc);
        if (res->size > 0u) memcpy(out + cursor, res->data, res->size);
        cursor += (uint64_t)res->size;
    }
    for (i = 0u; i < builder->page_count; i++) {
        const QwpPendingPage *page = &builder->pages[i];
        uint8_t *entry = out + QWIR_PAGED_HEADER_SIZE +
                         (size_t)i * QWIR_PAGED_PAGE_ENTRY_SIZE;
        uint64_t deps_abs = QWIR_PAGED_HEADER_SIZE + entries_size + dep_cursor * 4u;
        uint32_t j;
        qwp_put32le(entry, i + 1u);
        qwp_put32le(entry + 4u, 1u);
        qwp_put32le(entry + 12u, page->dep_count);
        qwp_put64le(entry + 16u, cursor);
        qwp_put64le(entry + 24u, (uint64_t)page->size);
        qwp_put32le(entry + 32u, page->crc);
        qwp_put64le(entry + 40u, deps_abs);
        for (j = 0u; j < page->dep_count; j++) {
            qwp_put32le(out + (size_t)deps_abs + (size_t)j * 4u, page->deps[j]);
        }
        if (page->size > 0u) memcpy(out + cursor, page->data, page->size);
        dep_cursor += page->dep_count;
        cursor += (uint64_t)page->size;
    }
    qwp_put32le(out + 60u, 1u);
    qwp_put32le(out + 56u, qwp_crc32(out + QWIR_PAGED_HEADER_SIZE, (size_t)index_size));
    builder->last_total_bytes = total;
    *out_data = out;
    *out_size = (size_t)total;
    return QWIR_OK;
}

QwirStatus qwir_paged_builder_stats(const QwirPagedBuilder *builder,
                                    QwirPagedBuilderStats *out_stats) {
    uint32_t i;
    uint64_t page_bytes = 0u;
    uint64_t resource_bytes = 0u;
    uint64_t refs = 0u;
    if (builder == NULL || out_stats == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    for (i = 0u; i < builder->page_count; i++) {
        page_bytes += (uint64_t)builder->pages[i].size;
        refs += builder->pages[i].dep_count;
    }
    for (i = 0u; i < builder->resource_count; i++) {
        resource_bytes += (uint64_t)builder->resources[i].size;
    }
    out_stats->pages = builder->page_count;
    out_stats->resources = builder->resource_count;
    out_stats->duplicate_resources = builder->duplicate_resources;
    out_stats->resource_references = (uint32_t)refs;
    out_stats->page_bytes = page_bytes;
    out_stats->resource_bytes = resource_bytes;
    out_stats->total_bytes = builder->last_total_bytes;
    return QWIR_OK;
}
