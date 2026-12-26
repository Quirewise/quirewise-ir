#include "quirewise/ir/paged.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

/* Independent bit-at-a-time check against a well-known CRC-32 vector. */
static uint32_t ref_crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    size_t i;
    int b;
    for (i = 0u; i < n; i++) {
        c ^= p[i];
        for (b = 0; b < 8; b++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(c & 1u));
    }
    return ~c;
}

typedef struct MemoryReader {
    const uint8_t *data;
    size_t size;
    uint64_t reads;
    uint64_t bytes;
} MemoryReader;

static int memory_read(void *user, uint64_t offset, void *destination,
                       size_t size, size_t *out_read) {
    MemoryReader *reader = (MemoryReader *)user;
    size_t n;
    if (offset > reader->size) {
        *out_read = 0u;
        return -1;
    }
    n = reader->size - (size_t)offset;
    if (n > size) n = size;
    if (n > 0u) memcpy(destination, reader->data + (size_t)offset, n);
    reader->reads++;
    reader->bytes += n;
    *out_read = n;
    return n == size ? 0 : -1;
}

static int memory_size(void *user, uint64_t *out_size) {
    *out_size = ((MemoryReader *)user)->size;
    return 0;
}

static QwirPagedReader make_reader(MemoryReader *m, const uint8_t *data,
                                   size_t size) {
    QwirPagedReader r;
    memset(m, 0, sizeof(*m));
    m->data = data;
    m->size = size;
    r.user_data = m;
    r.read_at = memory_read;
    r.size = memory_size;
    return r;
}

static QwirStatus build_sample(QwirContext *ctx, uint8_t **out,
                               size_t *out_size) {
    static const uint8_t img_a[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static const uint8_t img_b[4] = {9, 8, 7, 6};
    static const uint8_t page0[16] = "PAGE-ONE-000000";
    static const uint8_t page1[12] = "PAGE-TWO-00";
    static const uint8_t page2[8] = {'P', 'A', 'G', 'E', '-', '3', '-', '0'};
    static const uint32_t deps0[2] = {1u, 2u};
    static const uint32_t deps1[1] = {1u};
    /* A real two-element invalid dependency list (duplicate id). Passing a
     * one-element array with count=2 would itself read out of bounds in C;
     * the library trusts that the caller supplies resource_count entries. */
    static const uint32_t bad_deps[2] = {1u, 1u};
    QwirPagedBuilder *b = NULL;
    uint32_t idx = 9u;
    uint32_t id = 9u;
    QwirPagedBuilderStats st;
    QwirStatus s = qwir_paged_builder_create(ctx, &b);
    if (s != QWIR_OK) return s;
    s = qwir_paged_builder_add_resource(b, 1u, img_a, sizeof(img_a), &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 0u && id == 1u);
    s = qwir_paged_builder_add_resource(b, 1u, img_a, sizeof(img_a), &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 0u && id == 1u);
    s = qwir_paged_builder_add_resource(b, 1u, img_b, sizeof(img_b), &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 1u && id == 2u);
    /* Same bytes in a different typed resource are not duplicates. */
    s = qwir_paged_builder_add_resource(b, 2u, img_a, sizeof(img_a), &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 2u && id == 3u);
    s = qwir_paged_builder_add_page(b, page0, sizeof(page0), deps0, 2u, &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 0u && id == 1u);
    s = qwir_paged_builder_add_page(b, page1, sizeof(page1), deps1, 1u, &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 1u && id == 2u);
    s = qwir_paged_builder_add_page(b, page2, sizeof(page2), NULL, 0u, &idx, &id);
    if (s != QWIR_OK) return s;
    CHECK(idx == 2u && id == 3u);
    CHECK(qwir_paged_builder_add_page(b, page0, sizeof(page0), bad_deps, 2u, NULL, NULL) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_builder_add_page(b, page0, sizeof(page0), NULL, 1u, NULL, NULL) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_builder_add_resource(b, 0u, img_b, 4u, NULL, NULL) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_builder_stats(b, &st) == QWIR_OK);
    CHECK(st.pages == 3u && st.resources == 3u && st.duplicate_resources == 1u);
    CHECK(st.resource_references == 3u && st.page_bytes == 36u && st.resource_bytes == 20u);
    s = qwir_paged_builder_encode(b, out, out_size);
    CHECK(s == QWIR_OK);
    CHECK(qwir_paged_builder_stats(b, &st) == QWIR_OK);
    CHECK(st.total_bytes == *out_size && *out_size > 304u);
    {
        uint8_t *again = NULL;
        size_t again_size = 0u;
        CHECK(qwir_paged_builder_encode(b, &again, &again_size) == QWIR_OK);
        CHECK(again_size == *out_size && memcmp(again, *out, again_size) == 0);
        qwir_paged_buffer_free(ctx, again);
    }
    qwir_paged_builder_destroy(b);
    return s;
}

static void test_read_cache_and_corruption(void) {
    QwirContext *ctx = NULL;
    uint8_t *encoded = NULL;
    size_t size = 0u;
    MemoryReader mem;
    QwirPagedReader reader;
    QwirPagedDocument *doc = NULL;
    QwirPagedStats st;
    QwirPagedBuilderStats bs;
    QwirPagedBuilder *tmpb = NULL;
    const uint8_t *data = NULL;
    size_t data_size = 0u;
    uint32_t type = 0u;
    uint32_t np = 0u;
    uint32_t nr = 0u;
    uint64_t rev = 0u;
    uint64_t total = 0u;
    QwirStatus s;
    QwirMemoryStats ms;

    CHECK(qwir_context_create(NULL, &ctx) == QWIR_OK);
    CHECK(qwir_paged_abi_version() == 1u);
    s = build_sample(ctx, &encoded, &size);
    CHECK(s == QWIR_OK && encoded != NULL && size > 0u);
    {
        uint32_t stored, index_size, computed;
        CHECK(ref_crc32((const uint8_t *)"123456789", 9u) == 0xcbf43926u);
        index_size = (uint32_t)encoded[48] | ((uint32_t)encoded[49] << 8) |
                     ((uint32_t)encoded[50] << 16) | ((uint32_t)encoded[51] << 24);
        stored = (uint32_t)encoded[56] | ((uint32_t)encoded[57] << 8) |
                 ((uint32_t)encoded[58] << 16) | ((uint32_t)encoded[59] << 24);
        computed = ref_crc32(encoded + 64u, index_size);
        CHECK(stored == computed);
    }
    CHECK(qwir_paged_builder_create(ctx, &tmpb) == QWIR_OK);
    CHECK(qwir_paged_builder_stats(tmpb, &bs) == QWIR_OK);
    qwir_paged_builder_destroy(tmpb);
    CHECK(qwir_paged_builder_add_resource(NULL, 1u, "x", 1u, NULL, NULL) == QWIR_E_INVALID_ARGUMENT);

    reader = make_reader(&mem, encoded, size);
    {
        QwirStatus os = qwir_paged_open(ctx, &reader, &doc);
        if (os != QWIR_OK) {
            const QwirDiagnostic *d = qwir_context_diagnostic(ctx);
            fprintf(stderr, "open failed: %s (%s)\n", qwir_status_name(os),
                    d != NULL && d->message != NULL ? d->message : "");
        }
        CHECK(os == QWIR_OK && doc != NULL);
    }
    CHECK(qwir_paged_document_info(doc, &np, &nr, &rev, &total) == QWIR_OK);
    CHECK(np == 3u && nr == 3u && rev == 1u && total == (uint64_t)size);
    CHECK(qwir_paged_page_count(doc) == 3u && qwir_paged_resource_count(doc) == 3u);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.bytes_read == 64u + 3u * 48u + 3u * 40u + 12u);
    CHECK(st.pages_loaded == 0u && st.resources_loaded == 0u);
    CHECK(mem.bytes == st.bytes_read && mem.reads == 2u);

    {
        QwirPagedPageInfo pi;
        QwirPagedResourceInfo ri;
        uint32_t dep = 0u;
        CHECK(qwir_paged_page_info(doc, 0u, &pi) == QWIR_OK);
        CHECK(pi.page_id == 1u && pi.page_revision == 1u && pi.data_size == 16u && pi.resource_count == 2u);
        CHECK(qwir_paged_page_info(doc, 1u, &pi) == QWIR_OK);
        CHECK(pi.page_id == 2u && pi.data_size == 12u && pi.resource_count == 1u);
        CHECK(qwir_paged_page_info(doc, 2u, &pi) == QWIR_OK);
        CHECK(pi.page_id == 3u && pi.data_size == 8u && pi.resource_count == 0u);
        CHECK(qwir_paged_page_resource_id(doc, 0u, 0u, &dep) == QWIR_OK && dep == 1u);
        CHECK(qwir_paged_page_resource_id(doc, 0u, 1u, &dep) == QWIR_OK && dep == 2u);
        CHECK(qwir_paged_page_resource_id(doc, 2u, 0u, &dep) == QWIR_E_NOT_FOUND);
        CHECK(qwir_paged_resource_info(doc, 0u, &ri) == QWIR_OK);
        CHECK(ri.resource_id == 1u && ri.resource_type == 1u && ri.reference_count == 2u && ri.data_size == 8u);
        CHECK(qwir_paged_resource_info(doc, 2u, &ri) == QWIR_OK);
        CHECK(ri.resource_id == 3u && ri.resource_type == 2u && ri.reference_count == 0u);
    }

    /* Bounded LRU page cache. */
    CHECK(qwir_paged_set_cache_limits(doc, 20u, 12u, 1u, 1u) == QWIR_OK);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(data_size == 16u && memcmp(data, "PAGE-ONE-000000", 16u) == 0);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.pages_loaded == 1u && st.page_bytes_loaded == 16u && st.cache_page_entries == 1u && st.cache_page_bytes == 16u);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_hits == 1u && st.pages_loaded == 1u && st.page_bytes_loaded == 16u);
    CHECK(qwir_paged_load_page(doc, 1u, &data, &data_size) == QWIR_OK);
    CHECK(data_size == 12u && memcmp(data, "PAGE-TWO-00", 12u) == 0);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_evictions == 1u && st.cache_page_entries == 1u && st.cache_page_bytes == 12u);
    CHECK(qwir_paged_load_page(doc, 2u, &data, &data_size) == QWIR_OK);
    CHECK(data_size == 8u && memcmp(data, "PAGE-3-0", 8u) == 0);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_evictions == 2u && st.cache_page_entries == 1u && st.cache_page_bytes == 8u);

    /* Shared resource hit and resource cache eviction. */
    CHECK(qwir_paged_load_resource(doc, 0u, &data, &data_size, &type) == QWIR_OK);
    CHECK(type == 1u && data_size == 8u && data[0] == 1u && data[7] == 8u);
    CHECK(qwir_paged_load_resource(doc, 0u, &data, &data_size, &type) == QWIR_OK);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.resources_loaded == 1u && st.cache_resource_entries == 1u && st.cache_hits == 2u);
    CHECK(qwir_paged_load_resource(doc, 1u, &data, &data_size, &type) == QWIR_OK);
    CHECK(data_size == 4u && data[0] == 9u);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.resources_loaded == 2u && st.resource_bytes_loaded == 12u && st.cache_evictions == 3u);

    /* Oversized payload bypasses the cache and is reread on every call. */
    qwir_paged_clear_cache(doc);
    CHECK(qwir_paged_set_cache_limits(doc, 8u, 4u, 8u, 8u) == QWIR_OK);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_page_entries == 0u && st.pages_loaded == 4u);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.pages_loaded == 5u && st.cache_page_entries == 0u);
    CHECK(qwir_paged_set_cache_limits(doc, 0u, 0u, 0u, 0u) == QWIR_OK);
    CHECK(qwir_paged_load_resource(doc, 0u, &data, &data_size, &type) == QWIR_OK);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_resource_entries == 0u && st.resources_loaded == 3u);

    qwir_paged_close(doc);
    doc = NULL;

    /* Fresh open, no edits: save is the raw source bytes. */
    reader = make_reader(&mem, encoded, size);
    CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
    {
        uint8_t *saved = NULL;
        size_t saved_size = 0u;
        qwir_paged_stats_reset(doc);
        CHECK(qwir_paged_save(doc, &saved, &saved_size) == QWIR_OK);
        CHECK(saved_size == size && memcmp(saved, encoded, size) == 0);
        CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
        CHECK(st.pages_copied_on_save == 3u && st.resources_written_on_save == 3u &&
              st.bytes_written == (uint64_t)size && st.pages_reencoded == 0u);
        qwir_paged_buffer_free(ctx, saved);
    }
    qwir_paged_close(doc);
    doc = NULL;

    /* Corrupt payload is detected on load; index corruption on open. */
    {
        uint8_t *bad = (uint8_t *)malloc(size);
        size_t pos;
        CHECK(bad != NULL);
        memcpy(bad, encoded, size);
        for (pos = 0u; pos + 16u <= size; pos++) {
            if (memcmp(bad + pos, "PAGE-ONE-000000", 16u) == 0) break;
        }
        CHECK(pos + 16u <= size);
        bad[pos] ^= 0x40u;
        reader = make_reader(&mem, bad, size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
        CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_E_CORRUPT);
        CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
        CHECK(st.cache_page_entries == 0u);
        qwir_paged_close(doc);
        doc = NULL;
        free(bad);
    }
    {
        uint8_t *bad = (uint8_t *)malloc(size);
        CHECK(bad != NULL);
        memcpy(bad, encoded, size);
        bad[150] ^= 1u;
        reader = make_reader(&mem, bad, size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_E_CORRUPT && doc == NULL);
        free(bad);
    }
    {
        uint8_t *shortbuf = (uint8_t *)malloc(size - 1u);
        CHECK(shortbuf != NULL);
        memcpy(shortbuf, encoded, size - 1u);
        reader = make_reader(&mem, shortbuf, size - 1u);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_E_TRUNCATED && doc == NULL);
        free(shortbuf);
    }
    {
        uint8_t *bad = (uint8_t *)malloc(size);
        CHECK(bad != NULL);
        memcpy(bad, encoded, size);
        bad[0] = 'X';
        reader = make_reader(&mem, bad, size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_E_CORRUPT);
        memcpy(bad, encoded, size);
        bad[8] = 2u;
        reader = make_reader(&mem, bad, size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_E_VERSION);
        memcpy(bad, encoded, size);
        bad[16] = 3u;
        reader = make_reader(&mem, bad, size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_E_UNSUPPORTED);
        free(bad);
    }
    qwir_paged_buffer_free(ctx, encoded);
    CHECK(qwir_context_memory(ctx, &ms) == QWIR_OK);
    CHECK(ms.outstanding_bytes == 0u && ms.live_allocations == 0u);
    qwir_context_release(ctx);
}

static void test_copy_on_write_and_incremental_save(void) {
    QwirContext *ctx = NULL;
    uint8_t *encoded = NULL;
    size_t size = 0u;
    MemoryReader mem;
    QwirPagedReader reader;
    QwirPagedDocument *doc = NULL;
    QwirPagedStats st;
    QwirPagedPageInfo pi;
    QwirPagedResourceInfo ri;
    static const uint8_t edited[18] = {
        'P', 'A', 'G', 'E', '-', 'O', 'N', 'E', '-', 'E',
        'D', 'I', 'T', 'E', 'D', '-', '-', '-'
    };
    static const uint8_t gray[8] = {7, 7, 7, 7, 7, 7, 7, 7};
    static const uint32_t new_deps[2] = {1u, 4u};
    const uint8_t *data = NULL;
    size_t data_size = 0u;
    uint32_t idx = 0u;
    uint32_t id = 0u;
    uint8_t *saved = NULL;
    size_t saved_size = 0u;
    uint8_t *saved2 = NULL;
    size_t saved2_size = 0u;

    CHECK(qwir_context_create(NULL, &ctx) == QWIR_OK);
    CHECK(build_sample(ctx, &encoded, &size) == QWIR_OK);
    reader = make_reader(&mem, encoded, size);
    CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(qwir_paged_load_page(doc, 1u, &data, &data_size) == QWIR_OK);
    CHECK(qwir_paged_load_page(doc, 2u, &data, &data_size) == QWIR_OK);

    /* New resource id 4; duplicate of new is deduped; old type-1 img_a deduped. */
    CHECK(qwir_paged_add_resource(doc, 1u, gray, sizeof(gray), &idx, &id) == QWIR_OK);
    CHECK(idx == 3u && id == 4u);
    CHECK(qwir_paged_add_resource(doc, 1u, gray, sizeof(gray), &idx, &id) == QWIR_OK);
    CHECK(idx == 3u && id == 4u);
    CHECK(qwir_paged_find_resource(doc, 1u, (const uint8_t[]){1,2,3,4,5,6,7,8}, 8u, &idx, &id) == QWIR_OK);
    CHECK(idx == 0u && id == 1u);
    CHECK(qwir_paged_find_resource(doc, 1u, (const uint8_t[]){1,2}, 2u, &idx, &id) == QWIR_E_NOT_FOUND);

    /* Invalid dependency lists leave the page unchanged. */
    CHECK(qwir_paged_replace_page(doc, 0u, edited, sizeof(edited), (const uint32_t[]){4u, 1u}, 2u) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_replace_page(doc, 0u, edited, sizeof(edited), (const uint32_t[]){99u}, 1u) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_replace_page(doc, 0u, edited, sizeof(edited), (const uint32_t[]){1u, 1u}, 2u) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_paged_page_info(doc, 0u, &pi) == QWIR_OK && pi.page_revision == 1u);

    /* Replace only page 0; page 1/2 caches and revisions stay. */
    CHECK(qwir_paged_replace_page(doc, 0u, edited, sizeof(edited), new_deps, 2u) == QWIR_OK);
    CHECK(qwir_paged_page_info(doc, 0u, &pi) == QWIR_OK);
    CHECK(pi.page_revision == 2u && pi.data_size == sizeof(edited) && pi.resource_count == 2u);
    CHECK(qwir_paged_page_resource_id(doc, 0u, 1u, &id) == QWIR_OK && id == 4u);
    CHECK(qwir_paged_page_info(doc, 1u, &pi) == QWIR_OK && pi.page_revision == 1u);
    CHECK(qwir_paged_page_info(doc, 2u, &pi) == QWIR_OK && pi.page_revision == 1u);
    CHECK(qwir_paged_resource_info(doc, 0u, &ri) == QWIR_OK && ri.reference_count == 2u);
    CHECK(qwir_paged_resource_info(doc, 1u, &ri) == QWIR_OK && ri.reference_count == 0u);
    CHECK(qwir_paged_resource_info(doc, 3u, &ri) == QWIR_OK && ri.reference_count == 1u && ri.resource_id == 4u);
    CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
    CHECK(data_size == sizeof(edited) && memcmp(data, edited, sizeof(edited)) == 0);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.pages_replaced == 1u && st.resources_added == 1u);
    CHECK(st.cache_page_entries == 2u && st.cache_evictions == 1u);
    CHECK(qwir_paged_load_page(doc, 1u, &data, &data_size) == QWIR_OK && data_size == 12u);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.cache_hits == 3u && st.pages_loaded == 4u);

    qwir_paged_stats_reset(doc);
    CHECK(qwir_paged_save(doc, &saved, &saved_size) == QWIR_OK && saved != NULL && saved_size > size);
    CHECK(qwir_paged_stats(doc, &st) == QWIR_OK);
    CHECK(st.pages_reencoded == 1u && st.pages_copied_on_save == 2u);
    CHECK(st.resources_written_on_save == 4u && st.bytes_written == (uint64_t)saved_size);
    CHECK(qwir_paged_save(doc, &saved2, &saved2_size) == QWIR_OK);
    CHECK(saved2_size == saved_size && memcmp(saved2, saved, saved_size) == 0);
    qwir_paged_buffer_free(ctx, saved2);
    qwir_paged_close(doc);
    doc = NULL;

    /* Reopen the saved package: revisions, deps, payloads and refcounts. */
    {
        uint64_t rev = 0u;
        uint32_t np = 0u;
        uint32_t nr = 0u;
        uint64_t total = 0u;
        reader = make_reader(&mem, saved, saved_size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
        CHECK(qwir_paged_document_info(doc, &np, &nr, &rev, &total) == QWIR_OK);
        CHECK(np == 3u && nr == 4u && rev == 2u && total == (uint64_t)saved_size);
        CHECK(qwir_paged_page_info(doc, 0u, &pi) == QWIR_OK && pi.page_revision == 2u && pi.data_size == sizeof(edited));
        CHECK(qwir_paged_page_info(doc, 1u, &pi) == QWIR_OK && pi.page_revision == 1u && pi.data_size == 12u);
        CHECK(qwir_paged_page_info(doc, 2u, &pi) == QWIR_OK && pi.page_revision == 1u && pi.data_size == 8u);
        CHECK(qwir_paged_resource_info(doc, 0u, &ri) == QWIR_OK && ri.reference_count == 2u);
        CHECK(qwir_paged_resource_info(doc, 1u, &ri) == QWIR_OK && ri.reference_count == 0u);
        CHECK(qwir_paged_resource_info(doc, 3u, &ri) == QWIR_OK && ri.reference_count == 1u && ri.resource_id == 4u);
        CHECK(qwir_paged_load_page(doc, 0u, &data, &data_size) == QWIR_OK);
        CHECK(data_size == sizeof(edited) && memcmp(data, edited, sizeof(edited)) == 0);
        CHECK(qwir_paged_load_page(doc, 1u, &data, &data_size) == QWIR_OK);
        CHECK(data_size == 12u && memcmp(data, "PAGE-TWO-00", 12u) == 0);
        CHECK(qwir_paged_load_resource(doc, 3u, &data, &data_size, &id) == QWIR_OK);
        CHECK(id == 1u && data_size == 8u && data[0] == 7u && data[7] == 7u);
        qwir_paged_close(doc);
        doc = NULL;
    }

    /* Copy-on-write second edit increments document revision to 3. */
    reader = make_reader(&mem, saved, saved_size);
    CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
    CHECK(qwir_paged_replace_page(doc, 2u, "THREE!!", 7u, NULL, 0u) == QWIR_OK);
    {
        uint8_t *saved3 = NULL;
        size_t saved3_size = 0u;
        uint64_t rev = 0u;
        CHECK(qwir_paged_save(doc, &saved3, &saved3_size) == QWIR_OK);
        qwir_paged_close(doc);
        doc = NULL;
        reader = make_reader(&mem, saved3, saved3_size);
        CHECK(qwir_paged_open(ctx, &reader, &doc) == QWIR_OK);
        CHECK(qwir_paged_document_info(doc, NULL, NULL, &rev, NULL) == QWIR_OK && rev == 3u);
        CHECK(qwir_paged_page_info(doc, 2u, &pi) == QWIR_OK && pi.page_revision == 2u && pi.data_size == 7u);
        qwir_paged_close(doc);
        doc = NULL;
        qwir_paged_buffer_free(ctx, saved3);
    }
    qwir_paged_buffer_free(ctx, saved);
    qwir_paged_buffer_free(ctx, encoded);
    qwir_context_release(ctx);
}

int main(void) {
    test_read_cache_and_corruption();
    test_copy_on_write_and_incremental_save();
    if (failures != 0) {
        fprintf(stderr, "paged_test: %d failures out of %d checks\n", failures, checks);
        return 1;
    }
    printf("paged_test: %d checks passed\n", checks);
    return 0;
}
