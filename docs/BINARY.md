# QWB binary wire format prototype, version 0.1

QWB is the optional binary codec in `quirewise/ir/binary.h`. It is an
experimental protocol (`major = 0`, `minor = 1`), independent of C structure
layout. Every multi-byte integer in this document is **little-endian** and is
written byte-by-byte. The decoder never casts whole structures onto input
bytes. IEEE-754 binary64 is used for QWB floating-point values (a compile-time
size check enforces 64-bit `double` in the prototype).

The reader accepts `major == 0` with any non-negative `minor` when its required
capabilities are understood; `minor` is currently informational. The writer
always emits `0.1`. Protocols are **not frozen**; future incompatible layouts
must use a different major or required capability bits.

## Primitive encodings

| Name | Bytes | Encoding |
|---|---:|---|
| `u8` | 1 | Unsigned byte |
| `u16` | 2 | Little-endian unsigned 16-bit |
| `u32` | 4 | Little-endian unsigned 32-bit |
| `u64` | 8 | Little-endian unsigned 64-bit |
| `i64` | 8 | Two's-complement signed 64-bit, same bits as `u64` |
| `f64` | 8 | IEEE-754 binary64 bit pattern stored as a little-endian 64-bit word |
| `string` | variable | `u32 length` then `length` bytes; no NUL terminator or padding |
| `type_key` | variable | See [type key](#type-key) |
| `value` | variable | See [value](#value) |

Names and module/symbol strings are ASCII identifiers limited to 255 bytes.
String *values* are length-delimited UTF-8 and may contain embedded NUL bytes.
Byte values are arbitrary. No alignment or padding is inserted anywhere.

## Header (40 bytes at offset 0)

| Offset | Size | Field | Value / rule |
|---:|---:|---|---|
| 0 | 8 | `magic` | `51 57 49 52 42 49 4E 00` (`Q W I R B I N NUL`) |
| 8 | 2 | `major` | `0` in QWB 0.1; any other value returns `QWIR_E_VERSION` |
| 10 | 2 | `minor` | Writer writes `1`; reader currently accepts any minor with major `0` if capability checks pass |
| 12 | 2 | `header_size` | `40` or greater; directory starts at this offset. Less than 40 or greater than `total_size` is corrupt |
| 14 | 2 | `header_flags` | `0`; unknown nonzero flags are unsupported |
| 16 | 4 | `required_capabilities` | Bit mask; see below |
| 20 | 4 | `optional_capabilities` | Reader accepts unknown bits and ignores them (they are not retained on re-encode) |
| 24 | 8 | `total_size` | Exact full file size in bytes. Shorter input is `TRUNCATED`; extra input is `CORRUPT` |
| 32 | 4 | `chunk_count` | Number of 32-byte directory entries |
| 36 | 4 | `reserved` | `0`; nonzero is corrupt |

Capability bits:

| Bit | Name | Meaning |
|---:|---|---|
| `0x00000001` | `BASE` | The 0.1 graph/header rules. Required in every file |
| `0x00000002` | `BLOCKS` | The file contains block payload chunks |

The writer sets `required_capabilities = BASE | (BLOCKS when block_count > 0)`
and `optional_capabilities = 0`. A file requiring an unknown capability bit, or
missing `BASE`, returns `QWIR_E_UNSUPPORTED`. Unknown *optional* bits are
allowed for forward-compatible readers; this prototype does not preserve them
when re-encoding. A file that contains `BLOCK` chunks without declaring
`BLOCKS` in its required capabilities is corrupt.

The reader accepts `header_size > 40`, skipping extension bytes before the
directory. No extension header fields are defined in 0.1.

## Chunk directory and payload ranges

Immediately after `header_size` are `chunk_count` entries of 32 bytes each,
starting at `directory = header_size`. Payload data begins at
`data_start = header_size + 32 * chunk_count`.

| Entry offset | Size | Field | Rule |
|---:|---:|---|---|
| 0 | 4 | `chunk_type` | `1 = GRAPH`, `2 = BLOCK`, or an unknown type; zero is reserved/corrupt |
| 4 | 4 | `flags` | Bit 0 = `REQUIRED`; all other bits unsupported |
| 8 | 8 | `offset` | Absolute file byte offset of payload start |
| 16 | 8 | `length` | Payload length in bytes |
| 24 | 8 | `id` | `0` for GRAPH; block id for BLOCK; opaque id for unknown chunks |

Directory entries must be sorted by payload range and non-overlapping: the
first `offset >= data_start`, each later `offset >= previous offset+length`,
and `offset + length <= total_size` without overflow. Gaps and zero-length
payloads are allowed. Any range violation is `QWIR_E_CORRUPT`.

A **known** chunk type is understood regardless of whether its `REQUIRED` flag
is set. An unknown chunk type with `REQUIRED` set returns
`QWIR_E_UNSUPPORTED`. An unknown chunk type with `REQUIRED` clear is an opaque
optional chunk: its type, flags, id, and payload are accepted and retained for
binary re-encoding. Unknown flag bits on any chunk return
`QWIR_E_UNSUPPORTED`.

The file must contain exactly one `GRAPH` chunk. Its payload starts with header
fields and continues with the graph. `BLOCK` chunks hold one block each:

```text
BLOCK payload := type_key block-raw-bytes
```

The directory entry's `id` is the block id; `length` includes the `type_key`.
Block ids must be positive and strictly increasing in directory order. Blocks
are imported before graph object properties are materialized. While staging
the graph, reference prechecks are deferred; block existence, type and range
errors are therefore reported by the final commit validation (often with a
zero diagnostic offset), not at the property's byte offset.

### Writer chunk order

`qwir_binary_encode` emits chunks in this deterministic order:

1. one `GRAPH` chunk (`flags = REQUIRED`, `id = 0`);
2. `BLOCK` chunks in ascending block id order (`flags = REQUIRED`, `id =
   block_id`);
3. opaque unknown chunks retained from a decoded snapshot, in their original
   relative order, preserving type, flags, id, and payload bytes.

All chunks are contiguous, with no padding. The payload starts immediately
after the 32-byte directory.

## Type key

Custom numeric type ids are **never** written as identity. They are resolved
from a persistent key and the host context's type registry:

```text
type_key := 0x00 u8 builtin_type_id                 // id 1..9
          | 0x01 string namespace string name u32 version
```

Built-in ids are `1 bool`, `2 int`, `3 float`, `4 string`, `5 bytes`,
`6 length`, `7 pixels`, `8 angle`, `9 duration`. Any other built-in tag is
corrupt. A custom key is looked up by exact `(namespace, name, version)`;
missing types return `QWIR_E_UNSUPPORTED` in the prototype (the host must
register dialect types first). Type keys appear in object/operation headers,
values, and block payloads. Relation names are stored as strings in edges and
likewise must be registered in the context.

## Value

```text
value := type_key u8 kind payload(kind)
```

| Kind | Name | Payload |
|---:|---|---|
| 1 | `BOOL` | `u8` 0 or 1; other values corrupt |
| 2 | `INT` | `i64` |
| 3 | `FLOAT` | `f64` |
| 4 | `STRING` | `u32 length` then UTF-8 bytes |
| 5 | `BYTES` | `u64 length` then raw bytes |
| 6 | `LENGTH` | `f64` points |
| 7 | `PIXELS` | `f64` pixels |
| 8 | `ANGLE` | `f64` degrees |
| 9 | `DURATION` | `f64` milliseconds |
| 10 | `OBJECT_REF` | `u64` target object id; `type_key` is the target's custom type |
| 11 | `VALUE_REF` | `u64` producing operation/value id; `type_key` is its result type |
| 12 | `BLOCK_REF` | `u64 block_id`, `u64 offset`, `u64 length`; `type_key` is the block's type |

Unknown kinds are corrupt. Scalar kind/type consistency, finite numbers, UTF-8
strings, type compatibility, reference targets, in-bounds block ranges,
required properties, cycles, and other graph constraints are checked by the
transaction/commit validation. The decoder uses a staging transaction that
defers reference-resolution prechecks while reading graph fields (so forward
object/value references are representable), then clears that staging state
before the final full validation. A failed decode commits nothing.

## GRAPH chunk payload

`string` below is the length-delimited form above; counts are unsigned 32-bit.
There is no padding between fields. Graphs are written in ascending object id,
operation/value id, and block order.

```text
GRAPH :=
  u64 revision
  u64 next_object_id
  u64 next_block_id
  u64 next_value_id

  u32 object_count
  object[object_count]

  u32 edge_count
  edge[edge_count]

  u32 operation_count
  operation[operation_count]

object :=
  u64 id
  string module
  u8 has_symbol               // 0 or 1
  string symbol               // present only when has_symbol == 1
  type_key object_type
  u32 property_count
  property[property_count]

property :=
  string key
  value

edge :=
  string relation_name
  u64 source_object_id
  u64 target_object_id

operation :=
  u64 value_id
  string module
  string qualified_operation_name
  type_key result_type
  u32 input_count
  value[input_count]
  u32 parameter_count
  parameter[parameter_count]

parameter :=
  string key
  value
```

The decoder requires the graph chunk to be consumed exactly (no trailing
bytes). It requires the four header counts to be nonzero, strictly increasing
object/value/block ids below their corresponding `next_*` bound, unique
module-local symbols, and valid modules/operation names. Blocks must have ids
below `next_block_id`. Edge endpoints and operation references are resolved
after all graph fields are read; semantic errors use the normal validator
statuses (for example `QWIR_E_DANGLING`, `QWIR_E_CYCLE`,
`QWIR_E_TYPE_MISMATCH`). Duplicate parameters are corrupt rather than silently
replaced by the decoder.

QWB persists `revision` (including its value from the source snapshot) and the
`next_*` high-water marks, so object/value/block ids remain stable across a
binary save/reload and IDs of deleted objects are not reused. The decoder
creates the snapshot at the stored revision rather than adding a new revision.

## Decode acceptance and failure summary

The decoder first checks the 40-byte header:

- fewer than 40 input bytes, or `total_size > input size`, or a directory that
  does not fit in `total_size`: `QWIR_E_TRUNCATED`;
- bad magic, nonzero reserved field, invalid header size, extra input bytes
  beyond `total_size`, invalid directory range/order, reserved chunk type 0,
  wrong/duplicate graph chunk, invalid type/value markers, trailing graph
  bytes, zero/invalid ids, duplicate parameters, or block chunks without the
  `BLOCKS` capability: `QWIR_E_CORRUPT`;
- nonzero major version: `QWIR_E_VERSION`;
- unknown required capability, missing `BASE`, nonzero header flags, unknown
  chunk flags, or unknown required chunk type: `QWIR_E_UNSUPPORTED`;
- unknown required dialect type, relation, or type key missing from the host
  registry: `QWIR_E_UNSUPPORTED`;
- semantic validation of the assembled transaction: normal statuses
  (`QWIR_E_TYPE_MISMATCH`, `QWIR_E_DANGLING`, `QWIR_E_CYCLE`, etc.);
- allocation failure/budget while reading or committing: `QWIR_E_NOMEM` /
  `QWIR_E_BUDGET`, with no snapshot published.

Structural read errors set the diagnostic's absolute byte `offset` where a
position is available. Errors raised only by final semantic validation report
the structured code/object/value and message; they may have offset zero.
Unknown optional capabilities are not a failure, but this prototype does not
preserve those bits. Unknown optional chunks are not interpreted and are
preserved as described above; a text encode of such a snapshot does not carry
opaque chunks because QWIR has no syntax for them.

## Determinism and limits

For a given snapshot in a fixed context, `qwir_binary_encode` is deterministic
and produces byte-identical output on repeated calls. A normal binary
decode→encode round trip is byte-identical. No compression, encryption,
checksums, random access index, zero-copy payload view, or streaming decoder
is provided in 0.1. Header/count arithmetic is range-checked before use, and
all allocations go through the context budget/statistics.

## Compatibility statement

QWB 0.1 is a **prototype test format**, not a published standard:

- the fixed header, directory, capability negotiation, and explicit
  little-endian encodings are intended to be a sound base for the later
  protocol;
- the exact field set, type vocabulary, and preservation rules may change;
- incompatible changes must use a new major version or new required capability
  bits, and readers must not silently accept an unknown required feature;
- no interoperability certification or third-party implementation claim exists
  yet. The frozen prototype fixture
  [`tests/vectors/minimal.qwb`](../tests/vectors/minimal.qwb) (586 bytes) is
  paired with [`minimal.qwir`](../tests/vectors/minimal.qwir) and pinned by
  `quirewise_ir_vector_test`; it exercises both codecs, every scalar value
  kind, one block, and one operation. Changing it requires an explicit
  protocol/fixture decision, not an incidental test update.
