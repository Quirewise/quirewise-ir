# Changelog

## 0.1.0

### MSVC C11 alignment

- MSVC C11 builds use an aligned header type for IR context/test storage.

### On-demand paged package

- Added optional `quirewise/ir/paged.h` QWP 1.0 on-demand container: header +
  CRC-protected index, independently checksummed page/resource payloads,
  typed resource deduplication, bounded LRU page/resource caches, detailed
  I/O/load/cache stats, copy-on-write page replacement and deterministic save
  with raw-copy accounting. Existing QWIR/QWB behavior is unchanged.

### Initial library

Initial local prototype of the standalone Quirewise IR repository.

### Added

- Independent CMake project with `Quirewise::Ir`, static/shared selection,
  installation, `QuirewiseIrConfig.cmake`, C11 and C++ consumers, and optional
  text/binary codecs.
- Context creation with ABI/struct-size checks, default or caller-supplied
  allocator callbacks, memory limit, allocation statistics, deterministic
  nth-allocation failure injection, and structured diagnostics.
- Context-local custom type and relation registries, built-in scalar values,
  units and explicit DPI conversion, typed property schemas, required
  properties, and typed object/operation/block references.
- Root snapshots, immutable reference-counted committed snapshots, single
  writer transactions, object graph edges with optional acyclic relation
  checks, operation values and typed dependencies, validation, atomic commit,
  and abort.
- Stable object, operation-value, and block identifiers; deletion never
  reuses a committed object id; append-only operation and block storage in
  this prototype.
- Chunked block growth with a contiguous borrowed read view, copy-on-write on
  the first append while a parent snapshot lives, and `NEW`/`SHARED`/`COPIED`
  block origin records.
- QWIR 0.1 text decoder and canonical writer (modules, imports/exports,
  blocks, typed literals, units, comments, operations, edges).
- QWB 0.1 binary encoder/decoder with explicit little-endian fields, version
  and capability checks, chunk directory validation, opaque optional-chunk
  preservation, and block-range validation.
- Test suite: core graphs, transactions, cycle and dangling failures, memory
  limits, custom allocators, allocation-failure sweeps across core and both
  codecs, text/binary/interchange round trips, malformed binary inputs, and an
  installed-package consumer in C and C++.
- English API and format documentation with prototype limits and an explicit
  compatibility matrix.

### Notes

- Text syntax and the binary wire format are experimental and not frozen.
- `0.x` is a prototype line; no long-term ABI/API compatibility is promised
  before 1.0. Public ABI version is 1 within this release line.
- Apache-2.0 License added in `LICENSE`; package release and publication governance
  remain separate reviewed steps.
