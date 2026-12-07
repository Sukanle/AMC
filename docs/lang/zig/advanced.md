# Zig advanced topics

<p align="center">
  <a href="advanced_zh.md">中文</a> · English
</p>

Layout verification, cross-language interop and current limits.

> **Status: experimental.** The Zig projection is not a complete toolchain integration: the Zig source frontend covers only the FFI subset; packed structs are bit-field blobs, tagged unions are rejected, and non-ABI project declarations are skipped. `[[owned]]` handles plus ABIX owner/owned-view types emit RAII wrappers, and an optional signature-check module is generated. `[[zig.expose]]` states an explicit C signature for a `comptime @export` or imported-module symbol. Full Zig AST/toolchain support is deferred beyond v0.5.0.

## Layout checks

The `comptime` block turns a layout mismatch into a build failure:

```zig
comptime {
    if (@sizeOf(DemoVec2) != 16) @compileError("DemoVec2 size mismatch");
    if (@alignOf(DemoVec2) != 8) @compileError("DemoVec2 align mismatch");
    if (@offsetOf(DemoVec2, "y") != 8) @compileError("DemoVec2::y offset mismatch");
}
```

This is the Zig counterpart of the C++ `static_assert` checks and the Rust `const assert!` checks: the recorded ABI is verified at compile time, before the native call can go wrong.

Enumerations project to their underlying integer; the `comptime` block asserts their size, alignment and tag width (`@typeInfo(E).int.bits`). Aliases and arrays assert size and alignment. Bit-field, union and packed records project as an exact byte blob, so only their size and alignment are asserted and no field offset is claimed.

The projection also records the artifact's `pointer_bits` and `endianness` and emits comptime guards, so a consumer built for a different data model fails at compile time.

## Ownership RAII

Three related wrapper families are generated from the lowering records:

- A `[[owned]]` record (factory + release entry) gets `OwnerOf<Type>` with `create` / `from_raw` / `destroy` / `deinit` / `as_ptr`.
- An ABIX owner handle (`abix_owner_<T>`) gets `OwnerOf<T>` with `from_raw` / `object` / `module_instance` / `deinit` / `into_raw`.
- An ABIX owned view (`abix_owned_str*`, `abix_owned_text_<enc>`, `abix_owned_span_<T>`) gets `OwnedString*` / `OwnedText*` / `OwnedSpan*` with `from_raw` / `view` / `slice` (string code units) or `items` / `len` / `module_instance` / `deinit` / `into_raw`.

```zig
var owner = abi.OwnerOfWidget.create(7) orelse return error.CreateFailed;
defer owner.deinit();

var text = abi.OwnedString8.from_raw(abi.demo_owned_str8(7)) orelse
    return error.InvalidOwner;
defer text.deinit();
_ = text.slice();
```

`from_raw` checks the ABIX owner envelope: `flags == 0`, `mode` is owned or copied, `object != null` and `destroy != null`. The wrappers release through `owner.destroy(owner.object)` exactly once. Zig has no move-only types, so they are move-only by convention: `deinit` and `into_raw` clear the owner, which makes a repeated `deinit` a no-op, but copies taken before release still alias the same allocation.

## Signature checks

`amc generate -l zig` also writes `amc_signature_check.zig`. Import it when the full native library is linked:

```zig
comptime {
    _ = @import("amc_signature_check.zig");
}
```

It asserts the return type, parameter count and parameter types of every free extern function with `@typeInfo(@TypeOf(...)).@"fn"`. It is a separate file so consumers that link only a subset of the projection do not force every extern symbol at link time. `extern fn` declarations already carry `callconv(.c)`.

## Optional Zig helper

`amc-zig-helper` is the Zig counterpart of `amc-rustc-helper`: it compiles a temporary `@typeInfo` probe that imports the source module and reports layout/signature facts as an `amc.zig.semantic/1` document.

```bash
amc-zig-helper --source api.zig --output api.json \
  --types Point,Color --functions add --opaque-types OpaqueHandle
```

The source parser stays the default discovery path. The helper is host-only; cross-target layouts come from the parser + `[[import]].triple`. `extern fn` declarations need `--library` / `--library-path`, or must be defined in the imported module. See [`tools/zig-helper/README.md`](../../../tools/zig-helper/README.md).

## Cross-language interop

The same artifact that drives the Rust projection drives the Zig projection. `tests/interop/` builds one native library and runs both consumers against it; no Zig-specific information is added to AMC.

## Limits and notes

- Zig is experimental: the source frontend covers the FFI subset; tagged unions, generics and `anytype` are not part of the ABI subset. Non-ABI declarations are skipped, and `[[zig.expose]]` records an explicit C signature when source parsing cannot see the symbol.
- `[[owned]]` types get `OwnerOf<Type>`; `[[expose]]` handles get a `*Handle`; ABIX owner handles and owned string/span views get the wrappers described above.
- `amc generate -l zig` writes `build.zig` and `build.zig.zon` next to the projection. The script exposes the `amc_abi` module and a `zig build check` step that compiles the projection and signature checks; it does not take over your build or link the provider. AMC never overwrites a `build.zig` it did not write — the generated content goes to `amc_build.zig` instead.
- The generated surface uses flat names inside one file (`Widget_ABIX_TYPE_ID_LO`, `ShapeProxy`). C pointer spellings such as `void*` or `int (void *, int)*` are projected inline and no longer become `@"..."` aliases. Zig `@import` already gives each generated file its own namespace, so import them as `const a = @import("a.zig"); const b = @import("b.zig");`; do not `usingnamespace` two projections into one scope. Treat the flat names as unstable until the v0.5.x cleanup.
- C++ overloads are projected as distinct entries: the shared source name gets a stable `name_<identity>` alias and the `extern fn` uses the recorded mangled symbol.
- The exported surface still has to be representable in the native ABI; internal Zig types and allocators stay inside the module.
- The recorded ABI is target-specific; build the Zig consumer for the same target and C ABI as the provider.
- `[*c]` pointers keep C pointer semantics, while `extern struct` and `comptime` checks pin the layout.
- Error boundaries project to the generated tagged union `AmcResult(T, E)`, not to a Zig `error{}` / error-set union; native Zig error mapping is deferred.
- No Zig-specific concept is added to ABIX IR; the projection is derived only from the artifact.
