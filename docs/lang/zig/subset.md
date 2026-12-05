# Zig source subset

<p align="center">
  <a href="subset_ZH.md">中文</a> · English
</p>

The `zig` frontend is a **source ABI reader**, not a Zig compiler. It parses the provable FFI subset and writes an ABIX artifact; everything else is either skipped as non-ABI project code or reported with a `file:line:column` diagnostic. This page is the versioned contract for that subset.

Current subset version: **`zig-source-subset/1`** (AMC 0.5.0).

## Declarations

| Zig declaration                              | Frontend behaviour                                                   |
| -------------------------------------------- | -------------------------------------------------------------------- |
| `pub const X = extern struct { ... };`       | ABI record; C layout (fields, `align(N)`, nested types)              |
| `pub const X = packed struct { ... };`       | ABI record; bit offsets/widths and packed backing size/alignment     |
| `pub const X = extern union { ... };`        | ABI blob; C union size/alignment, no overlapping fields in the model |
| `pub const X = packed union { ... };`        | ABI blob; all fields must share one bit width                        |
| `pub const X = enum(T) { ... };`             | ABI enum with the explicit tag type                                  |
| `pub const X = opaque {};`                   | ABI opaque handle; only usable through pointers                      |
| `pub const X = <type>;`                      | ABI alias with one `underlying` field                                |
| `extern fn name(...) callconv(.c) T;`        | ABI function declaration                                             |
| `export fn name(...) callconv(.c) T { ... }` | ABI function + exported symbol                                       |

`extern fn`/`export fn` without `callconv(.c)` are accepted as C calls only when the source omits the attribute; any other calling convention is rejected.

## Types

Supported ABI spellings:

- `bool`, `iN`/`uN` (8/16/32/64/128), `f16`/`f32`/`f64`/`f128`;
- `c_char`, `c_schar`, `c_uchar`, `c_short`, `c_ushort`, `c_int`, `c_uint`, `c_long`, `c_ulong`, `c_longlong`, `c_ulonglong`, `isize`, `usize`;
- `*T`, `*const T`, `?*T`, `[*c]T`, `[*c]const T`, `[*]T` (normalized to `*const T` / `*mut T` for the backends);
- `[N]T` fixed arrays;
- named records, enums, aliases and opaque pointers declared in the listed files;
- `anyopaque` behind a pointer.

`void` and `noreturn` are accepted as function returns/parameters where the C ABI has no value; they are not value types.

## Non-ABI declarations

These are normal project code and are **skipped**, not added to the artifact:

- plain `fn` (not exported; `export fn`/`extern fn` are the ABI entry points);
- plain `struct` (Zig-defined layout; recorded as a non-ABI type);
- `test` blocks, `comptime` blocks, `usingnamespace`;
- top-level `var` / `threadlocal`;
- `const name = <value>;` and `const name = @import("...");`.

Skipping does not hide a declared symbol. If `symbols` names a skipped declaration, the build fails with the reason (for example “a plain `struct` has Zig-defined layout”). If an ABI type or function references one, layout fails at the reference location. There is no fallback to a guessed layout.

## Rejected constructs

The following fail closed with a source location:

- tagged `union` and error unions (`!T`);
- non-pointer optionals (`?T`);
- slices (`[]T`, `[]const T`) and sentinel-terminated pointers/slices;
- function pointers and `fn(...)` fields;
- `comptime`-typed fields, `anytype`, generic parameters and unresolved instantiations;
- `allowzero`, `noalias`, `volatile`, address spaces and other pointer qualifiers that change the ABI;
- implicit enum tags and enums without an explicit tag type;
- packed fields wider than 255 bits (the ABI field model cannot encode them);
- unknown names and recursive by-value types.

## Explicit ABI functions: `[[zig.expose]]`

A function can be exported by `comptime`/`@export`, or live in an `@import`ed module the frontend does not scan. State its concrete C signature instead of guessing:

```toml
[[zig.expose]]
function = "zig_handle_new"   # name used by [[import]].symbols
symbol = "zig_handle_new"     # native symbol; defaults to function
returns = "*Handle"           # ABI spelling; default is void
params = []                   # ABI spellings, in order
```

Rules:

- every spelling resolves against the parsed layout/types and primitives;
- the function name must not collide with a parsed source declaration;
- `[[zig.expose]]` never parses or executes the Zig source, so it is an explicit contract, not inference;
- list the function in `[[import]].symbols` like any other ABI entry.

## Multi-file projects

All files listed in `[[import]].files` share one declaration namespace. Imports are not resolved by AMC: a type declared in another file is visible by its bare name, and an `@import`ed module that is not listed cannot contribute types. A real project should list the files that contain its FFI types and functions; internal modules can be omitted unless a listed declaration references them.

## Diagnostics

Diagnostics are printed as `file:line:column: message` and the build stops. The frontend never emits a partial artifact for a failed declaration. Test gates:

- `amc-zig-frontend-test` — lexer/parser/layout/builder units;
- `amc-zig-source-test` — source to `.abix` and queries;
- `amc-zig-project-test` — multi-file project, skip policy, `[[zig.expose]]`;
- `amc-zig-source-interop-test` — one source, one artifact, C++/Rust/Zig consumers;
- `amc-zig-oracle-test` — `zigc @sizeOf`/`@alignOf`/`@offsetOf`/`@bitOffsetOf` comparison. The oracle needs an installed `zig`; it is a test gate only and `amc build` never invokes zigc.
