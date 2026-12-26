#include "test_support.h"

#include "quirewise/ir/binary.h"
#include "quirewise/ir/text.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct IoTracking {
    size_t live_blocks;
    size_t live_bytes;
    size_t calls;
    size_t frees;
} IoTracking;

typedef union IoHeader {
    struct {
        size_t size;
    } fields;
    QwIrTestMaxAlign alignment;
} IoHeader;

static void *io_alloc(void *user_data, size_t size)
{
    IoTracking *tracking = (IoTracking *)user_data;
    IoHeader *header;
    if (size == 0 || size > SIZE_MAX - sizeof(IoHeader)) {
        return NULL;
    }
    header = (IoHeader *)malloc(sizeof(IoHeader) + size);
    if (header == NULL) {
        return NULL;
    }
    header->fields.size = size;
    tracking->live_blocks++;
    tracking->live_bytes += size;
    tracking->calls++;
    return (void *)(header + 1);
}

static void io_free(void *user_data, void *pointer)
{
    IoTracking *tracking = (IoTracking *)user_data;
    IoHeader *header = ((IoHeader *)pointer) - 1;
    tracking->live_blocks--;
    tracking->live_bytes -= header->fields.size;
    tracking->frees++;
    free(header);
}

static int stats_match(QwirContext *context, const QwirMemoryStats *baseline)
{
    QwirMemoryStats now;
    if (qwir_context_memory(context, &now) != QWIR_OK) {
        return 0;
    }
    return now.outstanding_bytes == baseline->outstanding_bytes &&
           now.live_allocations == baseline->live_allocations;
}

static const char io_text_sample[] =
    "qwir 0.1;\n"
    "block $pixels : bytes = hex \"01020304\";\n"
    "block $picture : org.quirewise.test:Image@1 = hex \"a1b2c3\";\n"
    "module org.example.shared {\n"
    "  export @image;\n"
    "  @image : org.quirewise.test:Image@1 { data = $pixels[0, 4]; }\n"
    "}\n"
    "module org.example.doc {\n"
    "  import common = \"org.example.shared\";\n"
    "  export @page, @drawing;\n"
    "  %gray : org.quirewise.test:Image@1 = image.grayscale(common:@image, amount = 0.5);\n"
    "  @page : org.quirewise.test:Page@1 {\n"
    "    width = 200pt; height = 25.4mm; title = \"Hello\";\n"
    "    background = $picture[0, 3]; link contains -> @drawing;\n"
    "  }\n"
    "  @drawing : org.quirewise.test:Drawing@1 { image = %gray; label = \"ghost\"; }\n"
    "}\n";

int main(void)
{
    IoTracking tracking;
    QwirContextOptions options = QWIR_CONTEXT_OPTIONS_INIT;
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *sample = NULL;
    QwirSnapshot *decoded = NULL;
    uint8_t *bytes = NULL;
    size_t bytes_size = 0;
    char *text = NULL;
    size_t text_size = 0;
    QwirMemoryStats before;
    QwirMemoryStats after;
    uint64_t allocations;
    uint64_t index;
    QwirStatus status;

    memset(&tracking, 0, sizeof(tracking));
    options.alloc_fn = io_alloc;
    options.free_fn = io_free;
    options.allocator_user_data = &tracking;
    CHECK_OK(qwir_context_create(&options, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_text_decode(context, io_text_sample, strlen(io_text_sample), &sample));
    CHECK_OK(qwir_validate(context, sample));
    CHECK(qwir_snapshot_object_count(sample) == 3);

    /* ---- text decode failure sweep ---- */
    CHECK_OK(qwir_context_memory(context, &before));
    decoded = (QwirSnapshot *)1;
    CHECK_OK(qwir_text_decode(context, io_text_sample, strlen(io_text_sample), &decoded));
    CHECK_OK(qwir_context_memory(context, &after));
    allocations = after.allocation_requests - before.allocation_requests;
    CHECK(allocations > 0 && allocations < 5000);
    CHECK(decoded != NULL);
    qwir_snapshot_release(decoded);
    decoded = NULL;
    CHECK(stats_match(context, &before));
    for (index = 1; index <= allocations; index++) {
        CHECK_OK(qwir_context_inject_allocation_failure(context, index));
        decoded = (QwirSnapshot *)1;
        status = qwir_text_decode(context, io_text_sample, strlen(io_text_sample), &decoded);
        if (status != QWIR_E_NOMEM || decoded != NULL) {
            fprintf(stderr, "text decode injection %llu/%llu: status=%s out=%p (%s)\n",
                    (unsigned long long)index, (unsigned long long)allocations,
                    qwir_status_name(status), (void *)decoded,
                    qwir_context_diagnostic(context)->message);
            return 1;
        }
        CHECK(stats_match(context, &before));
        CHECK_OK(qwir_validate(context, sample));
        qwir_context_inject_allocation_failure(context, 0);
    }
    CHECK_OK(qwir_context_inject_allocation_failure(context, allocations + 1));
    CHECK_OK(qwir_text_decode(context, io_text_sample, strlen(io_text_sample), &decoded));
    qwir_context_inject_allocation_failure(context, 0);
    CHECK(decoded != NULL);
    CHECK_OK(qwir_validate(context, decoded));
    CHECK(qwir_snapshot_object_count(decoded) == 3);
    qwir_snapshot_release(decoded);
    decoded = NULL;
    CHECK(stats_match(context, &before));

    /* Create the canonical binary and text fixtures once. */
    CHECK_OK(qwir_binary_encode(context, sample, &bytes, &bytes_size));
    CHECK_OK(qwir_text_encode(context, sample, &text, &text_size));
    CHECK_OK(qwir_validate(context, sample));

    /* ---- binary encode failure sweep ---- */
    CHECK_OK(qwir_context_memory(context, &before));
    {
        uint8_t *probe = NULL;
        size_t probe_size = 0;
        CHECK_OK(qwir_binary_encode(context, sample, &probe, &probe_size));
        CHECK_OK(qwir_context_memory(context, &after));
        allocations = after.allocation_requests - before.allocation_requests;
        qwir_binary_free(context, probe);
    }
    CHECK(allocations > 0 && allocations < 5000);
    CHECK(stats_match(context, &before));
    for (index = 1; index <= allocations; index++) {
        uint8_t *out = (uint8_t *)1;
        size_t out_size = 99;
        CHECK_OK(qwir_context_inject_allocation_failure(context, index));
        status = qwir_binary_encode(context, sample, &out, &out_size);
        if (status != QWIR_E_NOMEM || out != NULL || out_size != 0) {
            fprintf(stderr, "binary encode injection %llu/%llu: status=%s out=%p size=%zu (%s)\n",
                    (unsigned long long)index, (unsigned long long)allocations,
                    qwir_status_name(status), (void *)out, out_size,
                    qwir_context_diagnostic(context)->message);
            return 1;
        }
        CHECK(stats_match(context, &before));
        CHECK_OK(qwir_validate(context, sample));
        qwir_context_inject_allocation_failure(context, 0);
    }
    CHECK_OK(qwir_context_inject_allocation_failure(context, allocations + 1));
    {
        uint8_t *probe = NULL;
        size_t probe_size = 0;
        CHECK_OK(qwir_binary_encode(context, sample, &probe, &probe_size));
        qwir_context_inject_allocation_failure(context, 0);
        CHECK(probe != NULL && probe_size == bytes_size &&
              memcmp(probe, bytes, bytes_size) == 0);
        qwir_binary_free(context, probe);
    }
    CHECK(stats_match(context, &before));

    /* ---- text encode failure sweep ---- */
    CHECK_OK(qwir_context_memory(context, &before));
    {
        char *probe = NULL;
        size_t probe_size = 0;
        CHECK_OK(qwir_text_encode(context, sample, &probe, &probe_size));
        CHECK_OK(qwir_context_memory(context, &after));
        allocations = after.allocation_requests - before.allocation_requests;
        qwir_text_free(context, probe);
    }
    CHECK(allocations > 0 && allocations < 5000);
    CHECK(stats_match(context, &before));
    for (index = 1; index <= allocations; index++) {
        char *out = (char *)1;
        size_t out_size = 99;
        CHECK_OK(qwir_context_inject_allocation_failure(context, index));
        status = qwir_text_encode(context, sample, &out, &out_size);
        if (status != QWIR_E_NOMEM || out != NULL || out_size != 0) {
            fprintf(stderr, "text encode injection %llu/%llu: status=%s out=%p size=%zu (%s)\n",
                    (unsigned long long)index, (unsigned long long)allocations,
                    qwir_status_name(status), (void *)out, out_size,
                    qwir_context_diagnostic(context)->message);
            return 1;
        }
        CHECK(stats_match(context, &before));
        CHECK_OK(qwir_validate(context, sample));
        qwir_context_inject_allocation_failure(context, 0);
    }
    CHECK_OK(qwir_context_inject_allocation_failure(context, allocations + 1));
    {
        char *probe = NULL;
        size_t probe_size = 0;
        CHECK_OK(qwir_text_encode(context, sample, &probe, &probe_size));
        qwir_context_inject_allocation_failure(context, 0);
        CHECK(probe != NULL && probe_size == text_size &&
              memcmp(probe, text, text_size) == 0);
        qwir_text_free(context, probe);
    }
    CHECK(stats_match(context, &before));

    /* ---- binary decode failure sweep ---- */
    CHECK_OK(qwir_context_memory(context, &before));
    decoded = (QwirSnapshot *)1;
    CHECK_OK(qwir_binary_decode(context, bytes, bytes_size, &decoded));
    CHECK_OK(qwir_context_memory(context, &after));
    allocations = after.allocation_requests - before.allocation_requests;
    CHECK(allocations > 0 && allocations < 5000);
    CHECK(decoded != NULL);
    qwir_snapshot_release(decoded);
    decoded = NULL;
    CHECK(stats_match(context, &before));
    for (index = 1; index <= allocations; index++) {
        CHECK_OK(qwir_context_inject_allocation_failure(context, index));
        decoded = (QwirSnapshot *)1;
        status = qwir_binary_decode(context, bytes, bytes_size, &decoded);
        if (status != QWIR_E_NOMEM || decoded != NULL) {
            fprintf(stderr, "binary decode injection %llu/%llu: status=%s out=%p (%s)\n",
                    (unsigned long long)index, (unsigned long long)allocations,
                    qwir_status_name(status), (void *)decoded,
                    qwir_context_diagnostic(context)->message);
            return 1;
        }
        CHECK(stats_match(context, &before));
        CHECK_OK(qwir_validate(context, sample));
        qwir_context_inject_allocation_failure(context, 0);
    }
    CHECK_OK(qwir_context_inject_allocation_failure(context, allocations + 1));
    CHECK_OK(qwir_binary_decode(context, bytes, bytes_size, &decoded));
    qwir_context_inject_allocation_failure(context, 0);
    CHECK(decoded != NULL);
    CHECK_OK(qwir_validate(context, decoded));
    CHECK(qwir_snapshot_object_count(decoded) == 3);
    qwir_snapshot_release(decoded);
    decoded = NULL;
    CHECK(stats_match(context, &before));

    qwir_binary_free(context, bytes);
    qwir_text_free(context, text);
    qwir_snapshot_release(sample);
    qwir_context_release(context);
    CHECK(tracking.live_blocks == 0);
    CHECK(tracking.live_bytes == 0);
    CHECK(tracking.calls == tracking.frees);
    printf("quirewise_ir_io_memory_test: ok\n");
    return 0;
}
