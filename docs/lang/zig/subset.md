# Zig source subset

<p align="center">
  <a href="subset_zh.md">中文</a> · English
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

- plain `fn` (not exported; `export fn`/`extern fn` are the ABI entry points, unless selected by a source annotation);
- plain `struct` (Zig-defined layout; recorded as a non-ABI type; targeting one with a source annotation fails closed and requires `extern struct` or `packed struct`);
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

## Source annotations: `// @amc(expose)` and `// @abix(expose, name = "...")`

Zig has no attribute syntax, so AMC scans line comments immediately above a declaration:

```zig
// @amc(expose)
pub const Point = extern struct { x: i32, y: i32 };

// @amc(expose)
pub fn add(a: i32, b: i32) i32 { return a + b; }

// @amc(expose)
// @abix(expose, name = "zig_point_sum")
pub fn point_sum(point: Point) i32 { return point.x + point.y; }
```

- `// @amc(expose)` selects a declaration automatically (no `[[expose]].symbols` or `[[zig.bring]]` entry is required). `// @abix(expose)` selects a function; `name = "<symbol>"` overrides the ABI entry name of a generated plain-function wrapper (valid C identifier).
- Marked declarations must be `pub` so the generated bridge can reference them. Blank lines and ordinary comments may separate a marker from its declaration; markers on fields/inside blocks, at EOF, with unknown kinds/arguments or a `name` on a type/non-plain function fail closed with `file:line:column`.
- Marked `extern struct` / `packed struct` / `extern union` / `packed union` / `enum(T)` / `opaque` / alias declarations are registered as ABI types. A marked plain `struct` is rejected fail-closed with a `file:line:column` diagnostic: Zig's automatic layout has no guaranteed C ABI representation and emitters reject it in `export fn`; use `extern struct` or `packed struct`.
- Marked `extern fn` and `export fn` declarations keep their source name/symbol and are selected directly (no wrapper is generated). Marked plain `pub fn` declarations are Zig-internal and get a generated C ABI wrapper in `generated/abix/bridge.zig`: the default ABI entry/symbol is `abix_<name>` and `// @abix(expose, name = "...")` overrides it.
- When source markers exist, unmarked declarations are not exported unless they are listed in `[[expose]].symbols` (the two selections are combined). Source markers take precedence over a matching TOML `[[zig.bring]]` entry, and each marker is recorded as `[[source_origin]]` / `.abix.meta` `[[config_source]]` (`table = "expose"` for types, `table = "zig.bring"` for functions).

### Generated bridge and comptime checks

For a source-marked producer AMC writes `generated/abix/bridge.zig` (or the explicit `[thunks].output` path). It contains:

1. `export fn <symbol>(...) callconv(.c)` forwarding wrappers for marked plain `pub fn` declarations;
2. a centralized comptime registry: expected tables generated from the `.abix` (`amc_expected_types`, `amc_expected_functions`) and reflected tables built with `@typeInfo`, `@sizeOf`, `@alignOf`, `@offsetOf` and function introspection (`amcReflectType`, `amcCheckFields`, `amcReflectFunction`, `amcCheckFunction`);
3. `comptime` assertions. If Zig's actual layout/field names/types/offsets or function signatures differ from the `.abix`, compilation fails with `AMC ... mismatch` instead of emitting an unsafe bridge.

The bridge imports source files as Zig modules (`amc_src_N`; each import has a `// source module amc_src_N = <file>` comment). Because Zig modules cannot `@import` files outside their module root, AMC also writes the build helper `generated/abix/build.zig`, which creates the `amc_src_N` modules and wires them with `addImport`. Import it from the project's root `build.zig`:

```zig
const std = @import("std");
const amc_bridge = @import("generated/abix/build.zig");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const lib = amc_bridge.addLibrary(b, "zig_annotated", target, optimize);
    b.installArtifact(lib);
}
```

`amc_bridge.addModule(b, target, optimize)` is available when the bridge should be used as a dependency of another module. The helper uses paths relative to the project root, so the root `build.zig` must be at the configuration directory (the directory containing `api.zig`).

### Contract annotations

`// @abix(owned|contract|error|error-set|interface|implements, ...)` comment annotations above a declaration use the same argument names and validation as C++/Rust: strings, integers, booleans, string arrays and arrays of scalar tables (for `error-set` `codes = [{ name = "...", value = 1, condition = "..." }]`). They are written to the shared `.attrs.toml` sidecar (`[[owned]]`, `[[contract]]`, `[[error]]`, `[[error-set]]`, `[[interface]]`, `[[implements]]`) and go through the same source-precedence merge, signature cross-checks and `.abix.meta` provenance as C++/Rust; a source annotation overrides a matching TOML entry. The default declaration name for plain-function contracts is its ABI wrapper name (`abix_<name>` or `@abix(expose, name = ...)`), and types default `owned.type`/`interface.name`/`error-set.name` to the type name. A plain `pub fn` with contract annotations must also carry `// @amc(expose)` so the bridge can generate its wrapper. TOML tables remain the alternative for declarations without source annotations.

## Explicit ABI functions: `[[zig.bring]]`

A function can be exported by `comptime`/`@export`, or live in an `@import`ed module the frontend does not scan. State its concrete C signature instead of guessing:

```toml
[[zig.bring]]
function = "zig_handle_new"   # name used by [[expose]].symbols
symbol = "zig_handle_new"     # native symbol; defaults to function
returns = "*Handle"           # ABI spelling; default is void
params = []                   # ABI spellings, in order
```

Rules:

- every spelling resolves against the parsed layout/types and primitives;
- the function name must not collide with a parsed source declaration;
- `[[zig.bring]]` never parses or executes the Zig source, so it is an explicit contract, not inference;
- list the function in `[[expose]].symbols` like any other ABI entry.

## Multi-file projects

All files listed in `[[expose]].files` share one declaration namespace. Imports are not resolved by AMC: a type declared in another file is visible by its bare name, and an `@import`ed module that is not listed cannot contribute types. A real project should list the files that contain its FFI types and functions; internal modules can be omitted unless a listed declaration references them.

## Diagnostics

Diagnostics are printed as `file:line:column: message` and the build stops. The frontend never emits a partial artifact for a failed declaration. Test gates:

- `amc-zig-frontend-test` — lexer/parser/layout/builder units;
- `amc-zig-source-test` — source to `.abix` and queries;
- `amc-zig-project-test` — multi-file project, skip policy, `[[zig.bring]]`;
- `amc-zig-source-interop-test` — one source, one artifact, C++/Rust/Zig consumers;
- `amc-zig-oracle-test` — `zigc @sizeOf`/`@alignOf`/`@offsetOf`/`@bitOffsetOf` comparison. The oracle needs an installed `zig`; it is a test gate only and `amc build` never invokes zigc.
