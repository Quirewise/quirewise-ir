# On-demand paged package (QWP 1.0)

`quirewise/ir/paged.h` is an optional IR component (`QUIREWISE_IR_BUILD_PAGED`,
default ON). It adds a random-access, checksummed page/resource container
without changing the existing QWIR text or QWB binary codecs.

## Wire format

All integers are little-endian. A file is exactly `total_size` bytes.

### Header (64 bytes)

| Offset | Size | Field |
|---:|---:|---|
| 0 | 8 | magic `QWPAGE01` |
| 8 | 2 | major = 1 |
| 10 | 2 | minor = 0 |
| 12 | 2 | header_size = 64 |
| 14 | 2 | flags = 0 |
| 16 | 4 | required capabilities = `0x1` (BASE) |
| 20 | 4 | optional capabilities = 0 |
| 24 | 8 | total_size (<= 1 GiB in this prototype) |
| 32 | 4 | page_count (<= 1,000,000) |
| 36 | 4 | resource_count (<= 1,000,000) |
| 40 | 8 | index_offset = 64 |
| 48 | 8 | index_size |
| 56 | 4 | IEEE CRC-32 of the complete index bytes |
| 60 | 4 | document revision, starts at 1 |

Opening reads only the header (64 bytes) and index. Index CRC or structural
failure rejects the package before any payload is touched.

### Index

Immediately after the header: `page_count` page entries (48 bytes each),
`resource_count` resource entries (40 bytes each), then page dependency ids
(`u32` each). `index_size = pages*48 + resources*40 + total_dependencies*4`.

Page entry:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | page id (positive, strictly increasing) |
| 4 | 4 | page revision (>=1; COW replace increments) |
| 8 | 4 | flags = 0 |
| 12 | 4 | dependency count |
| 16 | 8 | payload offset |
| 24 | 8 | payload size |
| 32 | 4 | payload IEEE CRC-32 |
| 36 | 4 | reserved = 0 |
| 40 | 8 | absolute offset of this page's dependency ids |

Resource entry:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | resource id (positive, strictly increasing) |
| 4 | 4 | caller-defined nonzero type |
| 8 | 4 | flags = 0 |
| 12 | 4 | reserved = 0 |
| 16 | 8 | payload offset |
| 24 | 8 | payload size |
| 32 | 4 | payload IEEE CRC-32 |
| 36 | 4 | reserved = 0 |

Dependency ids for each page are stored in page order, ascending and unique;
they must exist in the resource table. Each dependency occurrence increments
the resource's runtime reference count. Payloads start at the 8-byte-aligned
end of the index. Page/resource payloads are opaque to this layer; the PDF
adapter (or another dialect) owns their schema. Resource contents are shared
by identity and stored once regardless of how many pages/placements reference
the resource id.

## Read, cache and integrity

`qwir_paged_open` takes a caller-owned `QwirPagedReader` (`read_at` and `size`).
The document never reads payloads during open. `qwir_paged_load_page` and
`qwir_paged_load_resource` check the range, call `read_at` only for that
payload, verify its CRC before exposing it, and return a borrowed pointer.

The default cache is 8 MiB / 64 entries for each kind. Limits are set with
`qwir_paged_set_cache_limits`; zero disables that cache. Eviction is
least-recently-used based on load access stamps. A payload larger than its
byte budget bypasses the cache in a per-kind scratch buffer and is re-read on
the next call. `qwir_paged_clear_cache` releases all cached/scratch payloads.

`qwir_paged_stats` reports actual reader bytes, verified page/resource bytes,
loads, hits/misses/evictions, current cache occupancy/entries, writes and COW
counters. `bytes_read` counts only what the library requested through the
reader; OS page-cache effects are outside this contract. Returned payload
pointers are invalidated by eviction, clear, close, replacing that page, or a
later load of either kind; callers copy data they need to keep.

CRC mismatch while loading a payload returns `QWIR_E_CORRUPT` and does not
cache the bad bytes. Header/range/index/dependency errors use `QWIR_E_CORRUPT`,
`QWIR_E_TRUNCATED`, `QWIR_E_VERSION`, `QWIR_E_UNSUPPORTED` or `QWIR_E_LIMIT`.
All failures set the context diagnostic message.

## Builder and all-or-nothing state

`qwir_paged_builder_add_resource` copies the bytes and deduplicates identical
`(type, bytes)` pairs, returning the existing index/id. `add_page` copies the
page bytes and ascending unique resource-id dependencies. `builder_encode`
writes a deterministic revision-1 package: header, index, dependency ids then
resource and page payloads in table order. Every allocation uses the owning
`QwirContext` allocator and memory statistics.

## Copy-on-write editing and save

`qwir_paged_replace_page(doc, page_index, data, size, resource_ids, count)`
validates and copies the new payload/dependencies, increments only that
page's revision, updates runtime reference counts, invalidates only that
page's cache slot, and marks the document dirty. Other pages and their cache
slots are untouched.

`qwir_paged_add_resource` deduplicates typed bytes against existing resources
(including newly added ones). A unique payload appends with `max_id+1` and is
copied; resources are never implicitly reclaimed during a session, so shared
originals remain available to unaffected pages.

`qwir_paged_save`:

- no edits: copies the exact source bytes into a context buffer;
- dirty document: emits header/index/dependencies deterministically with
  `revision+1`, copies clean page/resource raw bytes from the reader without
  decoding or re-encoding them, and copies only dirty pages from edited bytes.
  Stats report `pages_reencoded`, `pages_copied_on_save`,
  `resources_written_on_save` and `bytes_written`. Saving again emits identical
  bytes and leaves the document open/dirty.

Reads/writes are not transactional with an external filesystem; callers write
the returned buffer atomically. A saved package reopens with the incremented
document revision and per-page revisions. The returned buffer is released
with `qwir_paged_buffer_free`.

## Prototype limits

- ABI 1 / QWP 1.0 is an experimental 0.x interface; no 1.0 compatibility
  promise. Counts above one million, files above 1 GiB and unknown required
  capabilities are rejected. No compression, encryption, incremental
  append-only writes or concurrency inside one document.
- Document cache/stats are single-threaded. Independent documents may share a
  thread-safe reader. Readers supply absolute random access; file/mmap I/O is
  the caller's responsibility.
