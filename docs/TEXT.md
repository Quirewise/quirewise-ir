# QWIR text language prototype, version 0.1

QWIR is the optional human-readable codec in `quirewise/ir/text.h`. This
document specifies the implemented **0.1 prototype**, not a frozen standard.
The decoder accepts only the exact header version `0.1`; the writer always
emits it. The input is a UTF-8 byte sequence (a UTF-8 BOM is not accepted).
Byte offsets and 1-based byte columns are reported in diagnostics for lexer and
parser errors.

```text
qwir 0.1;

// Blocks are document-level and must precede modules.
block $pixels : bytes = hex "01020304";
block $picture : org.example.image:Image@1 = hex "a1b2c3";

module org.example.shared {
  export @image;
  @image : org.example.image:Image@1 {
    data = $pixels[0, 4];
  }
}

module org.example.doc {
  import common = "org.example.shared";
  export @page, @drawing;
  %gray : org.example.image:Image@1 =
      image.grayscale(common:@image, amount = 0.5);
  @page : org.example.page:Page@1 {
    width = 200pt;
    height = 25.4mm;
    title = "Hello 世界\nline2";
    background = $picture[0, 3];
    link contains -> @drawing;
  }
  @drawing : org.example.draw:Drawing@1 {
    image = %gray;
    label = "ghost";
  }
}
```

`contains` is a host-registered relation; `Image`, `Page`, and `Drawing` are
host-registered custom types and `image.grayscale` is a dialect operation
name. No dialect or operation implementation is loaded from the document.

## Grammar summary

Whitespace is insignificant except for separating tokens. Both `//` line
comments and non-nested `/* ... */` block comments are recognized. Semicolons
are required after declarations except that a writer-emitted object, module,
or optional trailing semicolon is tolerated after a closing `}`.

```text
document       := "qwir" "0.1" ";" block-decl* module*
block-decl     := "block" "$" ident ":" type "=" "hex" string ";"
module         := "module" dotted-name "{" module-item* "}" [";"]
module-item    := import | export | object-decl | operation-decl
import         := "import" ident "=" string ";"
export         := "export" "@" ident ("," "@" ident)* ";"
object-decl    := "@" ident ":" type "{" object-item* "}" [";"]
object-item    := "link" dotted-name "->" object-ref ";"
                | ident "=" value ";"
operation-decl := "%" ident ":" type "=" dotted-name "(" arguments? ")" ";"
arguments      := argument ("," argument)* [","]
argument       := value | ident "=" value

type           := builtin-type
                | dotted-name ":" ident "@" unsigned-integer
object-ref     := "@" ident | ident ":" "@" ident
value          := "true" | "false" | string | "hex" string | number [unit]
                | object-ref | "%" ident | "$" ident ["[" uint "," uint "]"]
```

An identifier is ASCII `[A-Za-z_][A-Za-z0-9_-]*`. Dotted names are one or more
identifiers separated by `.`. The prototype caps each identifier, dotted name,
type key, module name, symbol, and value/parameter name at 255 bytes (reported
as `QWIR_E_LIMIT`). Operation names need at least two dotted parts. Relation
names, module names, and type namespaces accept one or more parts.

## Type references and values

Built-in type tokens are `bool`, `int`, `float`, `string`, `bytes`, `length`,
`pixels`, `angle`, and `duration`. A custom type is written
`namespace:Name@version`, for example `org.example.page:Page@1`. The host must
already have registered that type on the context, otherwise decoding fails
with `QWIR_E_TYPE_MISMATCH`.

Literal forms:

| Source | Value | Notes |
|---|---|---|
| `true`, `false` | `bool` | |
| `42`, `-7` | `int` | signed 64-bit range; overflow is `QWIR_E_OVERFLOW` |
| `1.5`, `1e3`, `-0.0` | `float` | decimal point or exponent makes it a float |
| `12pt`, `-1.5pt` | `length` (points) | canonical storage is points |
| `25.4mm` | `length` (points) | converted to points by `72/25.4` |
| `96px` | `pixels` | remains pixels; never implicitly converted to points |
| `90deg` | `angle` | degrees |
| `250ms` | `duration` | milliseconds |
| `"text"` | `string` | valid UTF-8 only |
| `hex "01 aF"` | `bytes` | whitespace between hex digit pairs is allowed; an odd count or non-hex char is a syntax error |
| `@name` | object reference | local module object |
| `alias:@name` | object reference | explicitly imported and exported object |
| `%name` | operation value reference | module-local, defined earlier |
| `$name` | block reference | full block range; `$name[offset,length]` selects a range |

There is no implicit `px`/`pt` conversion in the language. Unknown numeric
suffixes are syntax errors. Parsed lengths in millimetres are normalized to
points in memory and on output. The language has no `px`↔`pt` operator; use the
C API `qwir_unit_convert` with an explicit DPI for physical conversion.

String escapes are `\"`, `\\`, `\n`, `\r`, `\t`, `\0`, and `\xHH` (exactly two
hex digits). Raw bytes below `0x20` must be escaped. Decoded string values must
be valid UTF-8; `\xHH` can be used to spell a UTF-8 sequence. `hex "..."` is
not a string: it accepts only hex digits and whitespace, and inserts no
escapes.

Range validation for `$name[offset,length]` happens immediately: `offset` and
`length` are unsigned 64-bit integers; a range outside the declared block size
is `QWIR_E_DANGLING`. If the range is omitted, `offset = 0`, `length = block
size`. A block reference's type is the block's declared type; a host property
of `bytes` or a matching resource type accepts it.

## Blocks

Blocks are declared at document scope, before any module, with a unique
`$name`. A block has one type (`bytes` or a host custom `RESOURCE` type), an
id assigned in declaration order, and a byte payload. Empty payloads
(`hex ""`) are valid. The writer always emits blocks in ascending block id
order, before modules.

This differs from module-local `%` values: blocks are document-global and may
be referenced from any module. Text has no syntax to delete or append to an
existing block after declaration; such edits are expressed through the C API
and re-serialized as a full block.

## Modules, imports and exports

A module has a unique dotted name. Inside a module:

- `@name` object symbols are unique. Before the body is read, the decoder
  pre-scans module-level `@name : type {` declarations and creates all objects,
  so local object references may forward-reference objects declared later in
  the same module. This permits cycles through ordinary object properties and
  non-acyclic relations within a module. Duplicate symbols are
  `QWIR_E_DUPLICATE`.
- `export @a, @b;` lists objects exported to importers. Names must exist in the
  module (the pre-scan makes later declarations available), must be unique,
  and may be exported before or after their declaration. Only objects are
  exported; blocks, modules, and values are not re-exported.
- `import alias = "module.name";` binds a local alias to an **earlier module in
  the same document**. Forward module imports are not supported by the 0.1
  reader; an unknown or later target is `QWIR_E_NOT_FOUND`. Aliases are unique
  per module and must be declared before they are used. They are resolved
  before module values/objects that need them.
- An imported object is referenced as `alias:@symbol`. The target module must
  actually export `symbol`; otherwise decoding fails with `QWIR_E_NOT_FOUND`.
  Aliases are any ASCII identifier, including literal-looking words such as
  `true`, `false`, or `hex`; a qualified `alias:@symbol` reference is
  recognized before literal keywords. Imports do not load external files,
  plugins, or libraries.
- `%name` operation values are local to the module, must be unique in it, and
  must be defined before a reference. `%name` inside the operation currently
  being defined is reported as `QWIR_E_CYCLE` with a self-dependency message.
  Cross-module value references have no text syntax in 0.1.

The writer orders modules topologically by cross-module object references so
that imported modules appear before their users. If object references between
modules form an import cycle, encoding returns `QWIR_E_CYCLE` rather than
emitting an unreadable document. It generates alias names `m<N>` based on its
deterministic module list and emits all objects as exported.

## Objects, properties, relations and operations

Object bodies contain property assignments and typed `link` statements in any
order. Property keys must be ASCII identifiers and declared by the object's
type; unknown or wrongly typed properties fail decoding. Required properties
are checked by commit, so a syntactically valid document missing a required
property fails with `QWIR_E_NOT_FOUND` and publishes no snapshot. There is no
inheritance, wildcard property, or implicit property conversion.
`link` is a contextual item keyword: it introduces a relation statement only
when not followed by `=`, so a type that declares a property named `link` can
still write and round-trip `link = value;` as a property.

`link relation -> object-ref;` requires a host-registered relation whose
endpoint types match the current object and target. Duplicate edges are
rejected. A relation with `QWIR_RELATION_ACYCLIC` may not contain a directed
cycle; the cycle is detected at commit and reported as `QWIR_E_CYCLE`. Other
registered relations allow cycles. Relation and object-reference cycles are
not generally forbidden.

Operation declarations attach positional arguments and named parameters:

```text
%value : result-type = dialect.operation(arg1, arg2, key = value, other = value);
```

Positional values and `key = value` arguments may be mixed in any order and a
trailing comma is accepted. A named key must be an identifier and may occur
only once in one declaration (`QWIR_E_DUPLICATE`). The parser/transaction
checks present object, value, block and type references. Inputs may refer to
objects by any valid reference and to `%` values already defined in the same
module. The result type is any registered type. Depths of operation dependency
are checked at commit; self and multi-node cycles fail there.

Value names are local and are not themselves persisted as names by the QWIR
format: they exist only to resolve references in this document. The writer
regenerates them as `%v<value-id>`.

## Canonical writer

`qwir_text_encode` emits a deterministic document for a given snapshot:

1. `qwir 0.1;`
2. all blocks, in ascending id order, named `$b<id>`, with lowercase hex data.
3. modules in dependency order. Each module begins with imports for the modules
   it references, then an export line listing all its objects (if any), then
   operation declarations in dependency order, then object declarations in
   snapshot order (ascending object id).

Generated names are:

- operations `%v<value-id>`, in a module-local scope; the writer emits the
  operations before objects so object properties may reference them;
- blocks `$b<block-id>`, document-wide;
- an object without a stored symbol receives `@_o<object-id>`; if that would
  collide with an existing symbol in its module, extra leading underscores are
  added until unique within the 255-byte identifier bound (if even the
  longest candidate collides, encoding returns `QWIR_E_LIMIT`). Objects that
  have a symbol keep it unchanged.

Object references to a different module use `m<N>:@symbol` and require an
import line for the target module. Value references must target an operation
in the same module; a snapshot containing a cross-module value reference
(possible through the C API) fails text encoding with `QWIR_E_UNSUPPORTED`.
The writer reports `QWIR_E_CYCLE` for cyclic cross-module object imports and
`QWIR_E_DANGLING` for a reference it cannot resolve.

Scalar formatting:

- integers use decimal `%lld`; floats use `%.17g`, adding `.0` when a float
  would otherwise look like an integer; non-finite numbers are rejected.
- lengths are written in `pt`, pixels in `px`, angles in `deg`, durations in
  `ms`. Millimetre input is normalized to points.
- strings are UTF-8 with quote, backslash, newline, return, tab, and other
  control bytes escaped; bytes use lowercase `hex "..."`.
- block references are always written explicitly as `$b<id>[offset,length]`.
  Object refs are local `@symbol` or imported `m<N>:@symbol`.

The output is whitespace/formatting canonical, not a preservation of comments,
names, original units, or object ids. Text decoding assigns local numerical ids
in fresh order (revision 1), so numeric handles are not preserved across text
reload; use QWB when persistent numeric ids/revision are needed. Text is
intended as an editable semantic representation.

## Prototype limits and diagnostics

- Input must be a complete document. There is no include resolver, external
  file import, streaming parser, or partial-document merge in 0.1.
- Blocks must precede all modules; imports must target earlier modules;
  operation value references are definition-before-use and module-local.
  Cyclic modules and cross-module value refs cannot be encoded back to text.
- Unknown custom types and relations require host registration; there is no
  unknown-dialect payload preservation in text 0.1.
- Lexer/parser errors set `QWIR_E_SYNTAX` (or a more specific error such as
  `QWIR_E_VERSION`, `QWIR_E_TYPE_MISMATCH`, `QWIR_E_LIMIT`,
  `QWIR_E_INVALID_UTF8`) with byte `offset`, 1-based `line`, and `column`.
  Setter errors discovered while parsing are wrapped with the current token
  location. Errors found only at final commit (for example missing required
  properties, acyclic relation cycles, operation dependency cycles) set the
  structured code/object/value and message but may have `line == 0`.
- Text syntax is **not frozen** in 0.1. Future incompatible changes will be
  gated by a new version token or a separate compatibility path; no automatic
  upgrade is promised yet. The frozen prototype fixture
  [`tests/vectors/minimal.qwir`](../tests/vectors/minimal.qwir) is paired with
  [`minimal.qwb`](../tests/vectors/minimal.qwb) and must be updated only with a
  deliberate format/fixture decision.
