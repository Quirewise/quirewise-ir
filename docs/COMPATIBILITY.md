# Compatibility, verification and known limits

This is the 0.1 prototype verification record and compatibility statement.
It describes what was actually built and exercised, not a guarantee for
untested platforms.

Final8 addendum (2026-12-26): MSVC 19.51 x64 C11 and Clang-18 Linux
full-static builds were exercised; IR passed 10/10 tests and 91 exports on
MSVC. The matrix below remains the original 0.1 record; macOS, 32-bit,
big-endian and non-x86 remain unverified.

## Verified native matrix

| Host | Compiler / tools | Configuration | Result |
|---|---|---|---|
| Windows x86-64 | MinGW-w64 GCC 15.2.0, CMake 3.29.2, Ninja 1.12.0 | Static, `Debug`, warnings as errors, both codecs | 10/10 CTest passed, including installed C/C++ consumers |
| Windows x86-64 | MinGW-w64 GCC 15.2.0, CMake 3.29.2, Ninja 1.12.0 | Static, `Release`, warnings as errors, both codecs and examples | 10/10 CTest passed, including installed C/C++ consumers |
| Windows x86-64 | MinGW-w64 GCC 15.2.0, CMake 3.29.2, Ninja 1.12.0 | Shared, `Release`, warnings as errors, both codecs | 10/10 CTest passed, including installed C/C++ consumers |
| Linux x86-64 (WSL2 Ubuntu 24.04) | GCC/G++ 13.3.0, CMake 3.28.3, GNU Make 4.3 | Static, `Release`, warnings as errors, both codecs | 10/10 CTest passed, including installed C/C++ consumers |
| Linux x86-64 (WSL2 Ubuntu 24.04) | GCC/G++ 13.3.0, CMake 3.28.3, GNU Make 4.3 | Shared, `Release`, warnings as errors, both codecs | 10/10 CTest passed, including installed C/C++ consumers |
| Linux x86-64 (WSL2 Ubuntu 24.04) | GCC/G++ 13.3.0 with `-fsanitize=address,undefined` | Static, `Debug`, warnings as errors, both codecs | 9/9 C unit/integration tests passed; install consumer excluded from this run with `ctest -E` |

The Linux sanitizer run used `ASAN_OPTIONS=detect_leaks=1` and
`UBSAN_OPTIONS=halt_on_error=1`, and invoked
`ctest --test-dir .build/linux-asan --output-on-failure -E quirewise_ir_install_consumer`.
No ASan, LeakSanitizer, or UBSan report was produced. The install consumer
remains registered in the sanitizer build, but it is intentionally run only in
the non-sanitized static and shared builds: external consumers do not inherit
the parent build's sanitizer link flags.

The regular tests run from both an isolated build directory and the installed
package consumer. Tests include:

- core types, value kinds, units/DPI, property schemas, relations, object and
  operation graph accessors, validation errors, and failed-commit immutability;
- single-writer state, rejected second writers, abort, empty commit,
  copy-on-write block sharing, block origin records, stable ids, deletion and
  old-snapshot readability;
- deterministic allocation-failure injection at **every** managed allocation
  request of a full edit/commit workload, text decode, binary encode, text
  encode, and binary decode; each failed case must return all managed
  allocations to its baseline and leave the base snapshot valid;
- QWIR text success/failure cases, canonical re-encode equality, QWB binary
  success/malformed cases, optional opaque chunk preservation, and
  text→binary→text semantic/byte round trips;
- the frozen `tests/vectors/minimal.qwir`/`minimal.qwb` pair: the vector test
  decodes text and binary, checks every scalar value kind (including a bare
  bytes value), a bytes-typed block reference, a block and an operation, and
  compares exact 586-byte QWB output in both directions;
- an out-of-tree installed CMake package with one C11 and one C++11 consumer
  using only `find_package(QuirewiseIr CONFIG REQUIRED)` and
  `Quirewise::Ir`.

Both optional-codec combinations were also built and tested on Windows in
static `Release`: text-only and binary-only each passed 6/6 tests, including
their installed consumer. The install prefix correctly omits the disabled
codec header/symbols.

## Verification commands

The representative Windows commands (run from the repository root in
PowerShell) were:

```powershell
cmake -S . -B .build/release-static -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DQUIREWISE_IR_BUILD_EXAMPLES=ON -DQUIREWISE_IR_WARNINGS_AS_ERRORS=ON
cmake --build .build/release-static
ctest --test-dir .build/release-static --output-on-failure

cmake -S . -B .build/shared -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DQUIREWISE_IR_BUILD_SHARED=ON -DQUIREWISE_IR_WARNINGS_AS_ERRORS=ON
cmake --build .build/shared
ctest --test-dir .build/shared --output-on-failure
```

The Linux verification (WSL2, from the same mount) was:

```sh
cmake -S . -B .build/linux-static -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_IR_WARNINGS_AS_ERRORS=ON
cmake --build .build/linux-static -j 4
ctest --test-dir .build/linux-static --output-on-failure

cmake -S . -B .build/linux-shared -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_IR_BUILD_SHARED=ON -DQUIREWISE_IR_WARNINGS_AS_ERRORS=ON
cmake --build .build/linux-shared -j 4
ctest --test-dir .build/linux-shared --output-on-failure

cmake -S . -B .build/linux-asan -DCMAKE_BUILD_TYPE=Debug \
  -DQUIREWISE_IR_WARNINGS_AS_ERRORS=ON \
  -DCMAKE_C_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build .build/linux-asan -j 4
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir .build/linux-asan --output-on-failure \
    -E quirewise_ir_install_consumer
```

Optional-codec runs use the same static configure line with
`-DQUIREWISE_IR_BUILD_TEXT=OFF -DQUIREWISE_IR_BUILD_BINARY=ON` or the inverse,
then `cmake --build` and `ctest`; each passes 6/6 tests including the install
consumer. The export checks were `nm -D --defined-only`/`readelf -d` on
`libquirewise_ir.so` and `objdump -p`/`nm` on the Windows DLL and static
archive.

## Isolated package and linkage evidence

The CTest `quirewise_ir_install_consumer` test installs the current build into
`<build>/install-consumer/prefix`, removes any previous prefix first, checks
for the core/optional headers and CMake config, rejects legacy
`quirewise_types`/`core`/`pdf` library filenames in the prefix, configures the
external C/C++ project under `tests/install`, builds it with the same
compiler, and runs both consumers. It also checks their exact output:
`consumer-c: ok ir 0.1.0 revision 2 objects 1` and
`consumer-cpp: ok ir 0.1.0`.

Observed symbol and dependency checks:

- **Windows shared:** the DLL export table contains 65 names, all public
  `qwir_*` functions (core + both codecs). Its imported DLLs are only
  `KERNEL32.dll` and `msvcrt.dll`; no Quirewise Types/Core/PDF library is
  linked. `nm -u` on the static archive found no undefined `qw_*` or
  `quirewise*` symbols.
- **Linux shared:** `nm -D --defined-only` lists 65 exported names and every
  one is `qwir_*`; `readelf -d` shows only `libc.so.6` in `NEEDED`. No old
  Quirewise library appears.
- **CMake export:** only `Quirewise::Ir` is exported. The optional codecs are
  compiled into that target and gated by `QUIREWISE_IR_BUILD_TEXT` and
  `QUIREWISE_IR_BUILD_BINARY`; the install prefix contains `text.h` /
  `binary.h` only when the corresponding option is on.
- **Header/language boundary:** public headers compile as C11 and C++11 with
  no dependency on a C++ runtime in the library. C consumers and C++ consumers
  are separate build targets in the install test.

## Prototype scope and unverified areas

The following are intentionally outside the verified scope of this first
implementation:

- **Platforms/toolchains:** MSVC, Clang, macOS, 32-bit x86/ARM, big-endian
  hosts, and non-x86-64 architectures are not verified. The codec uses
  explicit byte operations and avoids host-layout writes, and QWB requires
  IEEE-754 binary64, but the matrix above is the complete tested claim.
- **Concurrency stress:** immutable snapshots and atomic reference counts are
  designed for multi-reader use, but this suite is single-threaded. There is
  no stress test for concurrent reader threads, final release racing with
  readers, or allocator callbacks on another thread. Context calls are
  deliberately not thread-safe.
- **Scale/performance:** the prototype uses linear scans for some lookups,
  materializes metadata arrays, and reads a whole QWB file into memory. It has
  no benchmark, memory-mapped access, lazy block loading, streaming decoder,
  or memory-pressure study. The reported allocation-failure sweep is a
  correctness test, not a performance claim.
- **Concurrency features:** multi-writer transactions, conflict detection,
  branch/merge history, undo stacks, garbage collection, and block/object
  deallocation beyond whole-snapshot release are not implemented.
- **Dialect preservation:** custom types and relations must be registered on
  the context before decoding. Unknown professional types/relations are not
  preserved as opaque host payloads in this prototype. Text unknown types
  fail; binary unknown type keys/relations fail as unsupported. Dynamic
  dialect registration and a PDF/Image dialect remain follow-up work outside
  `quirewise-ir`.
- **Advanced format features:** compression, encryption, checksums, random
  access indexes, multiple graphs, query expressions, and network transport
  are not part of QWIR/QWB 0.1.
- **Check tool integration:** this repository is a standalone package and is
  not yet added to `quirewise-check`'s trusted package registry/ruleset. The
  local CMake install consumer and symbol checks above are the evidence for
  this iteration; updating the governance tool's locks and policies needs a
  separate reviewed change.

## Compatibility policy for the prototype

### C ABI

- Library version: `0.1.0`; `QWIR_ABI_VERSION = 1`.
- Public status enum values, built-in type ids 1..9, `QWIR_VERSION_*` macros,
  and sizes of public option/descriptor fields are intended to stay stable
  within this ABI line. New status values may be appended.
- Before 1.0, source/binary compatibility is not promised across releases.
  A future 1.0 ABI will start a same-major binary compatibility window; any
  breaking change before then must be explicit in the changelog and version.
- Options and declaration structs carry `struct_size` and `abi_version`.
  A zeroed version block is rejected, not interpreted as defaults; pass
  `QWIR_CONTEXT_OPTIONS_INIT` or fill both fields for descriptors.

### Text

- Reader accepts only `qwir 0.1;`. Writer always emits `0.1`.
- Syntax is experimental. Unknown versions fail with `QWIR_E_VERSION`; future
  syntax changes must be gated by a new version token and an explicit reader
  path.
- The writer's canonical formatting may change in a minor prototype without
  changing the parsed semantics; equations in tests are limited to the current
  release. No frozen text compatibility claim is made.

### Binary

- QWB major `0`, minor `1`; the writer emits this pair.
- The reader checks the major, header size/flags, required capabilities, chunk
  directory/ranges, chunk types/flags, and graph consumption. Future minor
  versions must either require a new capability bit this reader rejects or
  remain parseable under the existing rules.
- Unknown optional chunks are preserved on binary decode→encode. Unknown
  required chunks/capabilities are rejected. Unknown optional capability bits
  are accepted but not preserved by this prototype (the writer emits optional
  bits = 0).
- Wire format is not frozen; a future incompatible layout must use a new major
  and/or required capability and provide an explicit migration decision.

### Installation/product boundary

- `Quirewise::Ir` is standalone. It does not link Quirewise Types, Core, PDF,
  CLI, image codecs, or a product SDK, and none of those products are changed
  by this repository's build.
- The package has no install-time external dependencies. CMake 3.21+ and a
  C11 compiler are needed to build; C++11 is needed only for C++ tests or
  examples.
- The package is Apache-2.0-licensed (see `LICENSE`) and is registered as a
  non-baseline public package. Remote pushes and package releases use the
  reviewed Check locks and workflow; release still requires separate release
  evidence and a tag.
