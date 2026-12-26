#include "test_support.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct TrackingAllocator {
    size_t live_blocks;
    size_t live_bytes;
    size_t calls;
    size_t frees;
} TrackingAllocator;

typedef union TrackingHeader {
    struct {
        size_t size;
    } fields;
    QwIrTestMaxAlign alignment;
} TrackingHeader;

static void *tracking_alloc(void *user_data, size_t size)
{
    TrackingAllocator *tracking = (TrackingAllocator *)user_data;
    TrackingHeader *header;

    if (size == 0 || size > SIZE_MAX - sizeof(TrackingHeader)) {
        return NULL;
    }
    header = (TrackingHeader *)malloc(sizeof(TrackingHeader) + size);
    if (header == NULL) {
        return NULL;
    }
    header->fields.size = size;
    tracking->live_blocks++;
    tracking->live_bytes += size;
    tracking->calls++;
    return (void *)(header + 1);
}

static void tracking_free(void *user_data, void *pointer)
{
    TrackingAllocator *tracking = (TrackingAllocator *)user_data;
    TrackingHeader *header = ((TrackingHeader *)pointer) - 1;

    tracking->live_blocks--;
    tracking->live_bytes -= header->fields.size;
    tracking->frees++;
    free(header);
}

static QwirContextOptions tracking_options(TrackingAllocator *tracking, uint64_t limit)
{
    QwirContextOptions options = QWIR_CONTEXT_OPTIONS_INIT;
    options.alloc_fn = tracking_alloc;
    options.free_fn = tracking_free;
    options.allocator_user_data = tracking;
    options.memory_limit = limit;
    return options;
}

static QwirStatus memory_workload(QwirContext *context, QwDomain domain,
                                  const QwirSnapshot *base, QwirObjectId base_image,
                                  QwirSnapshot **out_snapshot)
{
    QwirTransaction *transaction = NULL;
    QwirObjectId page = 0;
    QwirObjectId drawing = 0;
    QwirObjectId image = 0;
    QwirBlockId block = 0;
    QwirValueId operation = 0;
    QwirStatus status;
    const uint8_t pixels[] = { 1, 2, 3, 5, 8, 13 };

    if (out_snapshot != NULL) {
        *out_snapshot = NULL;
    }
    status = qwir_txn_begin(context, base, &transaction);
    if (status != QWIR_OK) {
        return status;
    }
    status = qw_add_page(transaction, domain, "main", "workload-page", 50.0, 60.0,
                         "workload title", &page);
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    status = qwir_txn_add_object(transaction, domain.drawing, "main", "workload-drawing",
                                 &drawing);
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    status = qwir_txn_add_object(transaction, domain.image, "main", "workload-image", &image);
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    status = qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block);
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    status = qwir_txn_block_append(transaction, block, pixels, sizeof(pixels));
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    status = qw_set_image_data(transaction, domain, image, block, sizeof(pixels));
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    {
        QwirValue reference = qwir_value_object_ref(domain.image, base_image);
        status = qwir_txn_set_property(transaction, drawing, "image", &reference);
        if (status != QWIR_OK) {
            goto abort_transaction;
        }
        status = qwir_txn_link(transaction, domain.contains, page, drawing);
        if (status != QWIR_OK) {
            goto abort_transaction;
        }
    }
    status = qwir_txn_add_operation(transaction, "main", "image.blur", domain.image, &operation);
    if (status != QWIR_OK) {
        goto abort_transaction;
    }
    {
        QwirValue reference = qwir_value_object_ref(domain.image, base_image);
        QwirValue radius = qwir_value_int(2);
        QwirValue result = qwir_value_value_ref(domain.image, operation);
        status = qwir_txn_operation_add_input(transaction, operation, &reference);
        if (status != QWIR_OK) {
            goto abort_transaction;
        }
        status = qwir_txn_operation_set_parameter(transaction, operation, "radius", &radius);
        if (status != QWIR_OK) {
            goto abort_transaction;
        }
        status = qwir_txn_set_property(transaction, drawing, "image", &result);
        if (status != QWIR_OK) {
            goto abort_transaction;
        }
    }
    /* commit consumes the transaction on every return path */
    status = qwir_txn_commit(transaction, out_snapshot);
    return status;

abort_transaction:
    qwir_txn_release(transaction);
    return status;
}

static int test_custom_allocator_lifecycle(void)
{
    TrackingAllocator tracking;
    QwirContextOptions options;
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirTransaction *transaction = NULL;
    QwirMemoryStats stats;
    QwirMemoryStats idle;
    QwirObjectId page = 0;
    QwirObjectId image = 0;
    QwirBlockId block = 0;

    memset(&tracking, 0, sizeof(tracking));
    options = tracking_options(&tracking, 0);
    CHECK_OK(qwir_context_create(&options, &context));
    CHECK(tracking.live_blocks == 1 && tracking.live_bytes > 0);
    CHECK_OK(qwir_context_memory(context, &stats));
    CHECK(stats.outstanding_bytes == 0 && stats.live_allocations == 0);
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_context_memory(context, &idle));
    CHECK_OK(qwir_snapshot_create(context, &root));
    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_OK(qw_add_page(transaction, domain, "main", "alloc-page", 100.0, 50.0, "alloc", &page));
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "alloc-image", &image));
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &block));
    CHECK_OK(qwir_txn_block_append(transaction, block, "\x01\x02", 2));
    CHECK_OK(qw_set_image_data(transaction, domain, image, block, 2));
    CHECK_OK(qwir_txn_commit(transaction, &snapshot));
    transaction = NULL;
    CHECK_OK(qwir_validate(context, snapshot));
    qwir_snapshot_release(root);
    root = NULL;
    qwir_snapshot_release(snapshot);
    snapshot = NULL;

    CHECK_OK(qwir_context_memory(context, &stats));
    CHECK(idle.outstanding_bytes > 0 && idle.live_allocations > 0);
    CHECK(stats.outstanding_bytes == idle.outstanding_bytes);
    CHECK(stats.live_allocations == idle.live_allocations);
    CHECK(stats.peak_bytes > 0);
    CHECK(stats.allocation_requests > 0);
    CHECK(stats.allocation_failures == 0);
    CHECK(stats.free_requests > 0);
    CHECK(stats.allocation_requests - stats.free_requests == idle.live_allocations);

    qwir_context_release(context);
    CHECK(tracking.live_blocks == 0);
    CHECK(tracking.live_bytes == 0);
    CHECK(tracking.calls == tracking.frees);
    CHECK(tracking.calls > 0);
    return 0;
}

static int test_memory_limit(void)
{
    TrackingAllocator tracking;
    QwirContextOptions options;
    QwirContext *context = NULL;
    QwirSnapshot *snapshot = (QwirSnapshot *)1;
    QwirMemoryStats stats;
    QwirStatus status;

    memset(&tracking, 0, sizeof(tracking));
    options = tracking_options(&tracking, 64);
    CHECK_OK(qwir_context_create(&options, &context));
    status = qwir_snapshot_create(context, &snapshot);
    CHECK(status == QWIR_E_BUDGET);
    CHECK(snapshot == NULL);
    CHECK(qwir_context_diagnostic(context)->code == QWIR_E_BUDGET);
    CHECK_OK(qwir_context_memory(context, &stats));
    CHECK(stats.allocation_failures == 1);
    CHECK(stats.allocation_requests == 1);
    CHECK(stats.free_requests == 0);
    CHECK(stats.outstanding_bytes == 0 && stats.live_allocations == 0);
    qwir_context_release(context);
    CHECK(tracking.live_blocks == 0 && tracking.live_bytes == 0);
    return 0;
}

static int test_injected_allocation_failures_are_atomic(void)
{
    TrackingAllocator tracking;
    QwirContextOptions options;
    QwirContext *context = NULL;
    QwDomain domain;
    QwirSnapshot *root = NULL;
    QwirSnapshot *base = NULL;
    QwirTransaction *transaction = NULL;
    QwirObjectId base_image = 0;
    QwirBlockId base_block = 0;
    QwirMemoryStats before;
    QwirMemoryStats after;
    QwirMemoryStats idle;
    QwirStatus status;
    uint64_t allocations;
    uint64_t index;
    int success_seen = 0;

    memset(&tracking, 0, sizeof(tracking));
    options = tracking_options(&tracking, 0);
    CHECK_OK(qwir_context_create(&options, &context));
    CHECK_OK(qw_define_domain(context, &domain));
    CHECK_OK(qwir_snapshot_create(context, &root));
    CHECK_OK(qwir_txn_begin(context, root, &transaction));
    CHECK_OK(qwir_txn_add_object(transaction, domain.image, "main", "base-image", &base_image));
    CHECK_OK(qwir_txn_block_create(transaction, (QwirTypeId)QWIR_TYPE_BYTES, &base_block));
    CHECK_OK(qwir_txn_block_append(transaction, base_block, "base bytes", 10));
    CHECK_OK(qw_set_image_data(transaction, domain, base_image, base_block, 10));
    CHECK_OK(qwir_txn_commit(transaction, &base));
    transaction = NULL;
    CHECK_OK(qwir_validate(context, base));

    /* Baseline: count the managed allocation requests of one full edit+commit. */
    CHECK_OK(qwir_context_memory(context, &before));
    {
        QwirSnapshot *probe = NULL;
        status = memory_workload(context, domain, base, base_image, &probe);
        CHECK_OK(qwir_context_memory(context, &after));
        CHECK_OK(status);
        CHECK(probe != NULL);
        CHECK_OK(qwir_validate(context, probe));
        CHECK(qwir_snapshot_object_count(probe) == 4);
        CHECK(qwir_snapshot_operation_count(probe) == 1);
        qwir_snapshot_release(probe);
    }
    allocations = after.allocation_requests - before.allocation_requests;
    CHECK(allocations > 0 && allocations < 2000);
    CHECK(after.peak_bytes > before.peak_bytes);
    CHECK_OK(qwir_context_memory(context, &idle));
    CHECK(idle.outstanding_bytes == before.outstanding_bytes);
    CHECK(idle.live_allocations == before.live_allocations);

    for (index = 1; index <= allocations + 2; index++) {
        QwirSnapshot *candidate = (QwirSnapshot *)1;
        CHECK_OK(qwir_context_inject_allocation_failure(context, index));
        status = memory_workload(context, domain, base, base_image, &candidate);
        if (index <= allocations) {
            if (status != QWIR_E_NOMEM) {
                fprintf(stderr, "injection %llu of %llu returned %s: %s\n",
                        (unsigned long long)index, (unsigned long long)allocations,
                        qwir_status_name(status), qwir_context_diagnostic(context)->message);
                return 1;
            }
            CHECK(candidate == NULL);
            CHECK(qwir_context_diagnostic(context)->code == QWIR_E_NOMEM);
            CHECK_OK(qwir_context_memory(context, &idle));
            CHECK(idle.outstanding_bytes == before.outstanding_bytes);
            CHECK(idle.live_allocations == before.live_allocations);
            CHECK(qwir_snapshot_revision(base) == 2);
            CHECK(qwir_snapshot_object_count(base) == 1);
            CHECK(qwir_snapshot_block_count(base) == 1);
            CHECK_OK(qwir_validate(context, base));
            {
                QwirBytes bytes;
                CHECK_OK(qwir_snapshot_block_data(base, base_block, &bytes));
                CHECK(bytes.size == 10 && memcmp(bytes.data, "base bytes", 10) == 0);
            }
            /* The failed commit released the single-writer slot. */
            CHECK_OK(qwir_txn_begin(context, base, &transaction));
            qwir_txn_release(transaction);
            transaction = NULL;
        } else {
            CHECK(status == QWIR_OK);
            CHECK(candidate != NULL);
            qwir_context_inject_allocation_failure(context, 0);
            CHECK_OK(qwir_validate(context, candidate));
            CHECK(qwir_snapshot_revision(candidate) == 3);
            success_seen = 1;
            qwir_snapshot_release(candidate);
        }
        qwir_context_inject_allocation_failure(context, 0);
        CHECK_OK(qwir_context_memory(context, &idle));
        CHECK(idle.outstanding_bytes == before.outstanding_bytes);
        CHECK(idle.live_allocations == before.live_allocations);
        if (success_seen) {
            break;
        }
    }
    CHECK(success_seen);
    CHECK_OK(qwir_validate(context, base));
    qwir_snapshot_release(base);
    qwir_snapshot_release(root);
    qwir_context_release(context);
    CHECK(tracking.live_blocks == 0);
    CHECK(tracking.live_bytes == 0);
    CHECK(tracking.calls == tracking.frees);
    return 0;
}

int main(void)
{
    int failures = 0;
    failures += test_custom_allocator_lifecycle();
    failures += test_memory_limit();
    failures += test_injected_allocation_failures_are_atomic();
    if (failures == 0) {
        printf("quirewise_ir_memory_test: ok\n");
    }
    return failures == 0 ? 0 : 1;
}
