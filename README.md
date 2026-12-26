# Quirewise IR

Quirewise IR is a standalone C11 prototype for the shared object and operation
graph of the Quirewise document stack. It is deliberately small enough to
inspect: a typed object graph, immutable operation values, chunked contiguous
blocks with copy-on-write sharing, immutable snapshots, single-writer atomic
transactions, and optional text and binary codecs. It has **no dependency** on
Quirewise Types, Core, PDF, the CLI, or any codec package.

**Status:** local prototype `0.1.0`, public ABI version `1`, QWIR text syntax
`0.1`, QWB binary major/minor `0.1`. The interfaces are implemented and tested,
but this is not a 1.0 stability promise and the wire formats are not frozen.
The repository is licensed under the Apache-2.0 License (see `LICENSE`); remote
publication and package releases remain separate reviewed governance steps.

## Quick start

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /some/empty/prefix
```

On Windows with MinGW, `-G Ninja` also works from PowerShell. A static library
is the default; pass `-DQUIREWISE_IR_BUILD_SHARED=ON` for a shared library.
Consumers of the installed package use:

```cmake
find_package(QuirewiseIr CONFIG REQUIRED)
target_link_libraries(my_tool PRIVATE Quirewise::Ir)
```

```c
#include "quirewise/ir/ir.h"

QwirContext *context = NULL;
QwirSnapshot *root = NULL;
if (qwir_context_create(NULL, &context) != QWIR_OK ||
    qwir_snapshot_create(context, &root) != QWIR_OK) {
    return 1;
}
/* Define dialect types and relations, then edit inside a transaction. */
qwir_snapshot_release(root);
qwir_context_release(context);
```

See [examples/quickstart.c](examples/quickstart.c) for a complete typed page,
shared block, operation value, and copy-on-write edit. See
[examples/text_to_binary.c](examples/text_to_binary.c) for the two codecs.

## Build options

| Option | Default | Effect |
|---|---|---|
| `QUIREWISE_IR_BUILD_SHARED` | `OFF` | Build `quirewise_ir` as a shared library |
| `QUIREWISE_IR_BUILD_TEXT` | `ON` | Compile and install the QWIR text codec prototype |
| `QUIREWISE_IR_BUILD_BINARY` | `ON` | Compile and install the QWB binary codec prototype |
| `QUIREWISE_IR_BUILD_EXAMPLES` | `OFF` | Build example programs |
| `QUIREWISE_IR_WARNINGS_AS_ERRORS` | `OFF` | Turn on strict compile warnings as errors |
| `BUILD_TESTING` | from CTest | Build and run the test suite and install-consumer test |

The library target is always `Quirewise::Ir`. The optional codecs are compiled
into that target and expose their own headers:
`quirewise/ir/text.h` and `quirewise/ir/binary.h`. A build with either option
off simply does not install the corresponding header or symbols.

## What is in the model

- **Types and relations are declared by the host context.** A type is
  identified persistently by `namespace:Name@version` and has an ordered,
  required or optional property schema. The built-in scalar types are
  `bool`, `int`, `float`, `string`, `bytes`, `length` (points), `pixels`,
  `angle` (degrees), and `duration` (milliseconds). Professional types are
  supplied by the caller; the core does not know PDF, images, pages, or fonts.
- **Objects have stable ids, a custom type, a module, an optional symbol,**
  typed properties, and outgoing typed edges. Object and operation values can
  refer to objects, operation results, and contiguous byte ranges of blocks.
- **Operations are pure append-only nodes** with a qualified name, a result
  type, ordered inputs, and named parameters. Each operation has one immutable
  value id. Self-dependencies and dependency cycles are rejected at commit.
- **Blocks are typed byte payloads** built incrementally through `append`.
  A block has a stable id across revisions. Appending in a new transaction
  copies the block on first write if a parent snapshot still holds it; untouched
  blocks are shared by pointer. The public read view is a contiguous pointer
  and length valid while the snapshot is alive.
- **Snapshots are immutable and reference counted.** A transaction clones
  metadata into a private draft and is the only writer in its context. Commit
  validates the complete draft, creates one new snapshot, and either publishes
  all changes or publishes nothing. Releasing a snapshot does not affect other
  snapshots.
- **Memory is context-owned.** Every managed allocation goes through either
  the supplied `alloc_fn`/`free_fn` pair or `malloc`/`free`, is counted against
  a context memory limit and statistics, and can be failed deterministically by
  allocation ordinal for fault testing. No mutable global state exists.
- **The text codec is human-readable and the binary codec is wire-explicit.**
  QWB writes fixed-width little-endian fields, never a C structure image. Its
  chunk directory records type, offset/length range, id, and flags. Unknown
  optional chunks are preserved on binary re-encode; truncation, bad offsets,
  unknown required chunks, and unsupported required capabilities are rejected.

## Ownership and threading at a glance

`qwir_context_create` returns a context that the caller releases with
`qwir_context_release`. The context must stay alive while any snapshot,
transaction, value view, diagnostic pointer, encoded buffer, or type/relation
descriptor from it is in use. `qwir_snapshot_retain` and
`qwir_snapshot_release` manage snapshot references; a root snapshot and each
successful commit start with one reference. `qwir_txn_commit` always consumes
its transaction (except the null-output argument error); `qwir_txn_release`
aborts an uncommitted transaction and must not be called after commit.

Contexts, registries, transactions, diagnostics, and codec entry points are
not safe for concurrent calls on one shared context. Immutable snapshot
getters are reentrant and can be used from multiple threads if the caller keeps
the snapshot (and context) alive; snapshot reference counts and block
reference counts are atomic. The last snapshot release may run `free_fn` on
the releasing thread. See [docs/API.md](docs/API.md) for the full contracts.

## Codecs

- [QWIR text, version 0.1](docs/TEXT.md): namespaced modules, explicit
  `import`/`export`, blocks, typed literals and units, operations, comments,
  local forward object references, and a canonical writer.
- [QWB binary, version 0.1](docs/BINARY.md): header, capability bits, chunk
  directory, type/value encodings, graph payload, block chunks, and opaque
  optional chunk preservation.
- [QWP paged package, version 1.0](docs/PAGED.md): optional on-demand
  page/resource container with a header+index open path, per-payload CRC,
  bounded LRU caches, copy-on-write page replacement and deterministic save.

Both decoders require custom types and relations to be registered on the
context before decoding; unknown professional dialects are not silently
preserved in this prototype. Text has global blocks and module-local `%`
values; binary preserves numeric ids and revision metadata, while text
reassigns local ids on reload. These and other prototype limits are stated in
the codec documents.

## Verification

The CTest suite covers strict C11 compilation, types and relations, object and
operation graph validation, single-writer transactions, copy-on-write block
sharing, stable ids, failed commits, allocation failure at every managed
allocation point, text/binary/interchange round trips, malformed binary input,
`tests/vectors/minimal.qwir`/`.qwb` frozen-vector parity, and a real
`find_package` consumer of an installed prefix in C and C++.

The original verified matrix is x86-64 Windows (MinGW-w64 GCC 15.2, Ninja) and
x86-64 Linux (GCC 13.3, WSL2 Ubuntu 24.04), static and shared, with Linux
ASan/UBSan debug tests. This release adds MSVC 19.51 x64 (10/10 IR
tests; 91 exports) and Clang-18 Linux full-static coverage. macOS, 32-bit,
big-endian, and non-x86 architectures are not verified. Details and exact
commands are in [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

## Documentation index

| Document | Contents |
|---|---|
| [docs/API.md](docs/API.md) | Public C11 API, memory, lifetime, threading, validation, versioning |
| [docs/TEXT.md](docs/TEXT.md) | QWIR text 0.1 grammar, resolution rules, writer rules, limitations |
| [docs/BINARY.md](docs/BINARY.md) | QWB binary 0.1 byte layout, capabilities, validation, preservation |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Verified matrix, install consumers, exports, unverified areas |
| [CHANGELOG.md](CHANGELOG.md) | Prototype changes |

## Licence

Apache-2.0 License (see [LICENSE](LICENSE)); Copyright (c) 2026 Quirewise contributors.
The prototype has no Quirewise dependencies of its own and does not grant
rights to other repositories' assets or third-party components.
