# Zig advanced topics

<p align="center">
  <a href="advanced_ZH.md">中文</a> · English
</p>

Layout verification, cross-language interop and current limits.

> **Status: experimental (backend-only).** The Zig projection is not a complete toolchain integration: there is no Zig frontend and no full `build.zig`/`build.zig.zon` helper. `[[owned]]` handles now emit `OwnerOf<Type>` RAII, and an optional signature-check module is generated. Full Zig AST/toolchain support is deferred beyond v0.5.0.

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

## Owned-handle RAII

A `[[owned]]` type gets an `OwnerOf<Type>` wrapper. The wrapper calls the declared factory and release entry; `deinit` is the normal teardown path:

```zig
var owner = abi.OwnerOfWidget.create(7) orelse return error.CreateFailed;
defer owner.deinit();

const widget = owner.as_ptr();
```

The wrapper is `create` / `from_raw` / `destroy` / `deinit` / `as_ptr` and is move-only by convention. It does not use `abix_owner_handle` mode checks; it is the `[[owned]]` create/destroy contract, not the ABIX-STD owner handle.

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

- Zig is experimental and backend-only today: there is no Zig source extractor, so a Zig provider must expose an ABI-compatible boundary through another frontend or a generated artifact.
- `[[owned]]` types get `OwnerOf<Type>`; `[[expose]]` handles get a `*Handle`. ABIX-STD `abix_owner_handle` / owned-string / owned-span RAII wrappers are not generated yet.
- There is no full `build.zig` / `build.zig.zon` integration: a consumer adds `amc_generated.zig` to the module graph and links the provider manually. The generated header carries a small `build.zig` snippet.
- The generated surface uses flat names inside one file (`Widget_ABIX_TYPE_ID_LO`, `ShapeProxy`). C pointer spellings such as `void*` or `int (void *, int)*` are projected inline and no longer become `@"..."` aliases. Zig `@import` already gives each generated file its own namespace, so import them as `const a = @import("a.zig"); const b = @import("b.zig");`; do not `usingnamespace` two projections into one scope. Treat the flat names as unstable until the v0.5.x cleanup.
- C++ overloads are projected as distinct entries: the shared source name gets a stable `name_<identity>` alias and the `extern fn` uses the recorded mangled symbol.
- The exported surface still has to be representable in the native ABI; internal Zig types and allocators stay inside the module.
- The recorded ABI is target-specific; build the Zig consumer for the same target and C ABI as the provider.
- `[*c]` pointers keep C pointer semantics, while `extern struct` and `comptime` checks pin the layout.
- Error boundaries project to the generated tagged union `AmcResult(T, E)`, not to a Zig `error{}` / error-set union; native Zig error mapping is deferred.
- No Zig-specific concept is added to ABIX IR; the projection is derived only from the artifact.
