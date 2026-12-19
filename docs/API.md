# Quirewise IR 0.1 public API contract

This document describes the C11 contract in `include/quirewise/ir/ir.h` and
the optional `text.h` and `binary.h` headers. The implementation is a
prototype (`0.1.0`, ABI `1`); it is not yet a 1.0 compatibility commitment.

## Entry points and versioning

- The required entry point is `#include "quirewise/ir/ir.h"`. Every public
  header is directly usable from C++ (`extern "C"` declarations).
- `QWIR_VERSION_STRING` is `"0.1.0"`; `qwir_version_number()` returns
  `0x000100` for this release and `qwir_version_string()` returns the same
  string. `QWIR_ABI_VERSION` is `1` and versions the public structures and
  calling conventions, independently of the text and binary wire versions.
- `qwir_status_name` never returns NULL for an unknown enum value (it returns
  `"unknown"`), but callers should only rely on defined statuses.
- Public function names begin with `qwir_`. Public types begin with `Qwir`.
  Opaque handles are not addresses supplied by callers and must not be
  inspected or copied. Shared builds export only declared `qwir_*` functions
  (plus any platform-required imports); internal helpers are hidden.

## Statuses and diagnostics

`QwirStatus` values are:

| Value | Meaning |
|---|---|
| `QWIR_OK` | Success |
| `QWIR_E_INVALID_ARGUMENT` | Null/invalid argument, bad identifier, non-finite number, bad range argument |
| `QWIR_E_VERSION` | ABI/header/options version or unsupported text version |
| `QWIR_E_NOMEM` | Allocator returned null or allocation failure was injected |
| `QWIR_E_BUDGET` | Context memory limit would be exceeded |
| `QWIR_E_STATE` | Disallowed state, e.g. a second active writer or duplicate begin |
| `QWIR_E_NOT_FOUND` | Missing object/property/relation/block/value, out-of-range index, or missing required property |
| `QWIR_E_DUPLICATE` | Duplicate type, relation, symbol, property, parameter, or edge |
| `QWIR_E_TYPE_MISMATCH` | Unknown/wrong type, wrong value kind for a scalar, failed endpoint type, or unknown dialect type |
| `QWIR_E_DANGLING` | Missing target or out-of-range block reference found by validation/setter |
| `QWIR_E_CYCLE` | Self-dependent operation, operation dependency cycle, acyclic relation cycle, or cyclic text module imports |
| `QWIR_E_SYNTAX` | Text grammar/lexer error |
| `QWIR_E_OVERFLOW` | Size/count/id/encoding overflow |
| `QWIR_E_UNSUPPORTED` | Unknown required binary capability/chunk, unregistered binary dialect type/relation, or text writer capability limit |
| `QWIR_E_TRUNCATED` | Binary input shorter than its header/directory/declared size |
| `QWIR_E_CORRUPT` | Bad magic/marker/layout/range/trailing bytes in binary input |
| `QWIR_E_LIMIT` | Identifier or text literal exceeds the prototype bound |
| `QWIR_E_INVALID_UTF8` | A string value or text string literal is not valid UTF-8 |

Context functions do not return a diagnostic object. Instead the context keeps
the **last failure** in a `QwirDiagnostic`:
`qwir_context_diagnostic(context)` returns a borrowed pointer; its `message`
points into the context and is valid until the next diagnostic-producing call
or context release. `code`, `offset`, `line`, `column`, `object`, and `value`
are structured fields. A successful call does not promise to clear an older
failure. Snapshot accessors generally return a status without changing the
context diagnostic. `qwir_validate` does set it on failure, including the
related object/value when available. Do not free the diagnostic message.

`QWIR_E_*` enum values are stable in this ABI line (new codes may be appended
in a later ABI version). `qwir_unit_convert` has no context and reports only a
status.

## Context, allocator, budget and statistics

`qwir_context_create(options, &context)`:

- `options == NULL` selects the defaults (`malloc`/`free`, no limit).
- A non-NULL `QwirContextOptions` is version checked: `struct_size` must be at
  least `sizeof(QwirContextOptions)` and `abi_version` must equal
  `QWIR_ABI_VERSION`; otherwise `QWIR_E_VERSION` is returned before any
  allocation. A zeroed options block is therefore rejected. Use
  `QWIR_CONTEXT_OPTIONS_INIT`.
- `alloc_fn` and `free_fn` must both be non-NULL or both be NULL. If supplied,
  every context allocation, including the context header, uses the callbacks
  with `allocator_user_data`; the pair must be compatible with C's
  `malloc`/`free` lifetime rules.
- `memory_limit == 0` means unlimited. The fixed context header is allocated
  before the context exists and is **not** charged against the limit or the
  managed statistics. All subsequent managed allocations are charged. The
  header must be freed by `qwir_context_release`.

`qwir_context_release` frees registry metadata and the context header. The
caller must release every snapshot/transaction and every buffer allocated by a
codec before releasing the context. A snapshot does not keep the context
alive.

`qwir_context_memory` returns a consistent-enough snapshot of counters:
`outstanding_bytes` and `live_allocations` cover all managed allocations,
including registry tables, type/relation names, type schemas, snapshots,
transactions, and encoded buffers. The diagnostic message buffer lives inside
the fixed context header, which is uncharged and excluded from the statistics.
`peak_bytes`, `allocation_requests`, `allocation_failures`, `free_requests`,
and `memory_limit` are cumulative/configured values. After releasing
snapshots, transactions and codec buffers, managed counts return to the
post-registration baseline rather than necessarily to zero: type and relation
registry allocations remain charged until `qwir_context_release`. If no types
or relations were defined, that baseline is zero.

`qwir_context_inject_allocation_failure(context, nth)` arms injection for the
next managed allocation request sequence: the nth subsequent managed
allocation attempt fails with `QWIR_E_NOMEM`. `nth == 0` cancels injection.
Each attempt consumes at most one ordinal; an injected failure is counted in
`allocation_failures`. Codecs, transactions, validation scratch space, and
snapshot creation all use this path. The allocator callback is never called
for an injected failure.

## Units and values

`qwir_unit_convert(from, to, value, dpi, out)`:

- Lengths are canonically **points**. `mm` converts to/from points using
  `72 / 25.4`; `pt` is identity. Pixels stay in pixels. Angles are degrees;
  durations are milliseconds.
- Converting between pixels and physical lengths (pt or mm) requires finite
  `dpi > 0`; missing/non-positive/non-finite DPI returns
  `QWIR_E_INVALID_ARGUMENT`. No implicit conversion happens anywhere else.
- Cross-dimension conversions (e.g. degrees to milliseconds) return
  `QWIR_E_TYPE_MISMATCH`. Unknown units, non-finite values, and null output
  pointers return `QWIR_E_INVALID_ARGUMENT`; non-finite results return
  `QWIR_E_OVERFLOW`. Same-unit conversion accepts `dpi == 0` when both units
  are equal.

Built-in type ids are fixed at 1..9:
`QWIR_TYPE_BOOL`, `INT`, `FLOAT`, `STRING`, `BYTES`, `LENGTH`, `PIXELS`,
`ANGLE`, `DURATION`. `qwir_unit_convert` returns `QWIR_E_TYPE_MISMATCH` for
incompatible dimensions; it does not overwrite `*out` on failure.

`QwirValue` contains a `type`, a `kind`, and a union:

| Kind | Union member | Payload |
|---|---|---|
| `QWIR_VALUE_BOOL` | `as.boolean` | `bool` |
| `QWIR_VALUE_INT` | `as.integer` | `int64_t` |
| `QWIR_VALUE_FLOAT` | `as.number` | finite `double` |
| `QWIR_VALUE_LENGTH` | `as.number` | finite points |
| `QWIR_VALUE_PIXELS` | `as.number` | finite pixels |
| `QWIR_VALUE_ANGLE` | `as.number` | finite degrees |
| `QWIR_VALUE_DURATION` | `as.number` | finite milliseconds |
| `QWIR_VALUE_STRING` | `as.string.{data,size}` | UTF-8 bytes |
| `QWIR_VALUE_BYTES` | `as.bytes.{data,size}` | arbitrary bytes |
| `QWIR_VALUE_OBJECT_REF` | `as.object` | target object id; `type` is its type |
| `QWIR_VALUE_VALUE_REF` | `as.value` | producing operation id; `type` is its result type |
| `QWIR_VALUE_BLOCK_REF` | `as.block.{block,offset,length}` | range in a block; `type` is the block's type |

The `qwir_value_*` constructors are pure and do not allocate or validate.
They copy pointer/size fields only. A setter copies string and bytes payloads
into the transaction; after the setter returns, the caller's input pointer need
not remain valid. Snapshot getters return a shallow `QwirValue` whose string or
bytes pointer is borrowed from the snapshot and valid until that snapshot is
released. `size == 0` allows a null data pointer. Strings must be valid UTF-8
and numeric values must be finite when validated or committed.

Scalar kinds must match their built-in type. `OBJECT_REF` requires a custom
type and a target object of that exact type. `VALUE_REF` requires an existing
operation whose result type equals `value.type`. `BLOCK_REF` requires a block
whose type equals `value.type`, a type that is `bytes` or a custom
`QWIR_TYPE_KIND_RESOURCE`, and an in-bounds `offset`/`length` range.

## Host-declared types and relations

`qwir_context_define_type(context, &decl, &type)` copies the namespace, name,
and property table into the context. The declaration is structure-version
checked (`struct_size >= sizeof(QwirTypeDecl)`, exact `abi_version`). Names:

- `namespace_name`: one or more ASCII identifier segments separated by `.`
  (`A-Z a-z _`, then `A-Z a-z 0-9 _ -`); at most 255 bytes.
- `name`: one ASCII identifier; at most 255 bytes.
- `version`: 1..`UINT32_MAX`.
- `kind`: `QWIR_TYPE_KIND_OBJECT` or `QWIR_TYPE_KIND_RESOURCE`.
- Each property has a valid single identifier name, a valid type (built-in or
  already declared custom type), and optional `QWIR_PROPERTY_REQUIRED`.
  Property names are unique within the declaration. A property table is
  required when `property_count` is non-zero.

The persistent type key is `namespace:Name@version`. Numeric type ids are
context-local, assigned in registration order (built-ins are 1..9), and are
never written to the wire as type identity. Duplicate keys return
`QWIR_E_DUPLICATE`. A type declaration may reference an earlier custom type or
any built-in. Objects must use a registered custom type; relation endpoints
must use a registered custom type of kind `OBJECT` (not `RESOURCE`). Built-in
values can still be in properties and operation values. Types cannot be
removed before context release.

`qwir_context_define_relation(context, &decl, &relation)` registers a unique
dotted relation name and typed endpoints (`source_type`, `target_type`, both
declared custom object types). `QWIR_RELATION_ACYCLIC` asks commit/validate to
reject cycles for edges of that relation; other relations allow directed
cycles. Relation ids are context-local; relation names are persisted on both
codecs. Duplicate names return `QWIR_E_DUPLICATE`, bad endpoint types
`QWIR_E_TYPE_MISMATCH`.

## Snapshots

`qwir_snapshot_create` creates an empty root snapshot at revision `1`, with
no objects, edges, operations, or blocks. `qwir_snapshot_retain` adds one
reference; `qwir_snapshot_release` releases one and frees the snapshot when the
count reaches zero. A committed snapshot starts with one reference.
All snapshot state is immutable after publication.

Queries are pure, take no context, do not allocate, and do not set the
diagnostic. `INVALID_ARGUMENT` means a null handle/output; `NOT_FOUND` means a
missing id or index. Counts are `uint32_t`; ids are `uint64_t`.

- `qwir_snapshot_revision` / `object_count` / `edge_count` /
  `operation_count` / `block_count`.
- Object queries: `qwir_snapshot_object_at` (index in ascending object id
  order), `qwir_snapshot_object`, `qwir_snapshot_find_object(module, symbol)`
  (returns `NOT_FOUND` for an anonymous/missing symbol), `qwir_snapshot_property_at`,
  `qwir_snapshot_get_property`.
- Edge query: `qwir_snapshot_edge_at` in transaction insertion order.
- Operation queries: `qwir_snapshot_operation_at` (ascending value id
  order), `qwir_snapshot_operation`, `qwir_snapshot_operation_input`,
  `qwir_snapshot_operation_parameter`.
- Block queries: `qwir_snapshot_block_at` (ascending block id order),
  `qwir_snapshot_block`, `qwir_snapshot_block_data`. The `QwirBytes` view is a
  contiguous borrowed pointer and length valid while the snapshot lives. An
  empty block may have a null data pointer with size zero.

`QwirObjectInfo`, `QwirOperationInfo`, and `QwirBlockInfo` contain borrowed
string pointers; they remain valid while the snapshot lives. `property_count`
on an object and input/parameter counts on an operation are current counts.
`QwirBlockInfo.origin` is relative to the parent revision that produced the
snapshot: `NEW` for objects created in that revision or loaded from binary/text,
`SHARED` for an untouched inherited block, `COPIED` for an inherited block
modified under copy-on-write.

`qwir_validate(context, snapshot)` re-runs all base checks without mutating the
snapshot: registered custom types, identifier/UTF-8/finite checks, property
types and required properties, dangling object/value/block references, edge
endpoint types, duplicate edges, declared acyclic relation cycles, operation
self/multi-node dependency cycles, block type/range, and id ordering. It may
allocate transient scratch arrays for cycle detection through the context
budget. On failure it returns the structured error and sets the context
diagnostic. A snapshot from another context returns `QWIR_E_INVALID_ARGUMENT`.

## Transactions, edit rules and atomic commit

`qwir_txn_begin(context, base, &txn)` requires a snapshot from the same
context and no other active writer in that context. It clones non-block
metadata into a private draft, increments reference counts for shared block
data, and marks inherited blocks as copy-on-write candidates. The draft
revision is `base.revision + 1` (overflow returns `QWIR_E_OVERFLOW`). The
single-writer flag is released by commit or `qwir_txn_release`; a context has
at most one active transaction.

Transactions are the only way to change a snapshot. New objects and new
operation values receive monotonically increasing ids from the draft. Within
one committed history, a deleted object id is never reused, including after a
save/reload via QWB. Ids allocated in an aborted transaction were never
published and may be reused by a later transaction. Object handles are ids,
never addresses. `qwir_txn_add_object` requires a registered custom type, a
valid module dotted identifier, an optional valid symbol, and a module-local
duplicate symbol check.

### Object and edge edits

- `qwir_txn_set_property` requires the property to be declared by the object's
  type and the value's type/kind to be valid and compatible with the
  declaration. A custom declared property accepts matching object-ref,
  value-ref, or (for resources) block-ref values; a built-in `bytes` property
  also accepts a `bytes` block-ref. Setting a property copies its payload.
  Existing property values are replaced atomically with respect to memory
  failure of the copy. Property names are validated as identifiers.
- `qwir_txn_clear_property` removes a property. Required-property absence is
  not rejected until commit/validate.
- `qwir_txn_delete_object` removes the object, its properties, and all outgoing
  edges. Incoming edges, object/value references in other objects, and
  operation inputs that target the deleted id are **not** cascaded; commit
  rejects them as dangling. Delete never removes blocks or operations.
- `qwir_txn_link` checks registered relation, existing endpoints, endpoint
  types, and duplicate edges. Cycles are checked at commit for relations
  flagged acyclic. `qwir_txn_unlink` removes one exact edge or returns
  `QWIR_E_NOT_FOUND`.
- Property and edge validation uses immediate prechecks for semantic errors
  (bad key/type/missing target/duplicate). After an allocation failure, the
  caller should normally abort the transaction; no unpublished partial state
  can become visible and commit still validates the draft.

### Operation graph edits

- `qwir_txn_add_operation(module, qualified_name, result_type, &value_id)`
  appends a pure operation node. `qualified_name` must have at least two
  dotted identifier parts (`dialect.operation`); `result_type` is any
  registered type. Operations are append-only in this prototype (no operation
  edit/delete).
- `qwir_txn_operation_add_input` appends a positional input value.
  `qwir_txn_operation_set_parameter` adds a named parameter or replaces an
  existing one with the same key. Inputs/parameters must be valid values.
- A value reference is `qwir_value_value_ref(result_type, operation_id)`.
  Having one operation consume another's result is a dependency edge. Commit
  rejects self-dependency and any dependency cycle; shared outputs are
  ordinary immutable values with one producing operation. Through the C API,
  each input/parameter is prechecked immediately: its object/value target must
  already exist and a block range must be valid. The decoders use a private
  staging flag to permit forward references while loading a complete file,
  then clear that flag before the final full commit validation.

### Blocks

`qwir_txn_block_create(type, &block_id)` creates an empty block. Type must be
`bytes` or a registered custom `RESOURCE` type. `qwir_txn_block_append` appends
bytes to a private contiguous buffer, growing geometrically. Blocks are
append-only: this prototype has no block delete/truncate. Block ids increase
monotonically and remain stable across revisions.

On the first append to a block inherited from the base snapshot, the
transaction allocates a new block object with the same block id, copies its
current bytes, releases the draft's reference to the old block, and marks the
slot `COPIED`. Further appends modify only that private buffer. A block not
appended to keeps the same block object/data pointer as the base and is
published as `SHARED`. New blocks publish as `NEW`. A live parent snapshot's
data pointer and length never change when a child writes. A failed copy/growth
does not alter published snapshots or the parent's block data.

### Commit

`qwir_txn_commit(txn, &out_snapshot)` validates the complete draft (all checks
of `qwir_validate`, required properties, etc.) and, only if valid, allocates
and publishes one new snapshot at the draft revision. It consumes `txn` on
**both success and failure**; `*out_snapshot` is set to NULL on failure and
to the new snapshot (with one reference) on success. The caller must not call
`qwir_txn_release` afterwards. A failure publishes nothing: all pre-existing
snapshots, including the base, remain valid and unchanged; the writer slot is
released.

Passing `out_snapshot == NULL` is an argument error: the call returns
`QWIR_E_INVALID_ARGUMENT` without consuming `txn`, so the caller may correct
the argument or abort it. A null `txn` also returns invalid argument. If the
new snapshot allocation fails, commit publishes nothing and still consumes the
transaction.

There is no in-place undo/history stack API in 0.1. Keeping an older snapshot
alive is the undo mechanism at this layer: publish a new transaction based on
that old snapshot if desired. History retention, branch merges, conflict
detection, garbage collection, and multi-writer transactions are outside this
prototype.

## Codec API ownership

The optional headers are compiled only when the matching CMake options are on:

- `qwir_text_decode(context, text, size, &snapshot)` and
  `qwir_binary_decode(context, data, size, &snapshot)` create a fresh snapshot
  on success and set `*snapshot = NULL` and context diagnostics on failure.
  They require host types and relations to be registered before decoding.
  Input bytes are borrowed only for the call. Text decoding yields revision 1
  and reassigns local ids; binary decoding restores the stored revision and
  numeric ids.
- `qwir_text_encode(context, snapshot, &char_buffer, &size)` and
  `qwir_binary_encode(context, snapshot, &byte_buffer, &size)` allocate the
  result from the context allocator. The caller frees it with
  `qwir_text_free(context, buffer)` or `qwir_binary_free(context, buffer)`
  while the context is alive. On failure the output pointer is NULL and size
  is 0. These encoders do not mutate the snapshot. Their exact prototype
  limits and wire formats are in [TEXT.md](TEXT.md) and [BINARY.md](BINARY.md).

## Threading, lifetime and error-handling rules

- No mutable process-global state exists. Do not call two mutating/context
  diagnostic/codec operations concurrently on the same `QwirContext`; the
  context, registry, diagnostic buffer, and writer-active flag are not locked.
  Serialize those calls or use one context per thread/operation group.
- Committed snapshots are immutable. Read-only snapshot accessors may be
  called concurrently from multiple threads as long as the snapshot is not
  released while a reader still uses a borrowed view and the context remains
  alive. `qwir_snapshot_retain`/`release` and block retain/release use atomic
  reference counts. Do not concurrently read a context's last diagnostic.
- Borrowed objects (`QwirBytes`, value string/bytes pointers, info strings)
  remain valid only while their owning snapshot lives. A snapshot value view
  is not kept alive by copying the `QwirValue` struct alone; keep the snapshot
  or copy the bytes.
- Clean up in reverse order: abort/uncommitted transaction, codec buffers,
  snapshots (after readers are done), then context. Custom allocator callbacks
  can be invoked from `free` paths, including a final snapshot release.
- Always check status codes. Setter/library diagnostics are context-local and
  are not a substitute for the returned status. After a `QWIR_E_NOMEM` or
  `QWIR_E_BUDGET` from an edit, abort the transaction unless you have verified
  it is still in the intended state; snapshots remain valid regardless.
- This prototype does not claim bounds/leak guarantees for a caller that
  violates lifetimes or calls release twice. It does test that normal failure
  paths return all managed allocations to the baseline.
