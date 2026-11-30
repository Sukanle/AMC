# Zig advanced topics

<p align="center">
  <a href="advanced_ZH.md">中文</a> · English
</p>

Layout verification, cross-language interop and current limits.

> **Status: experimental (backend-only).** The Zig projection is not a complete toolchain integration: there is no Zig frontend, no `build.zig`/`build.zig.zon` helper and no `[[owned]]` RAII wrapper yet. Full Zig AST/toolchain support is deferred beyond v0.5.0.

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

## Cross-language interop

The same artifact that drives the Rust projection drives the Zig projection. `tests/interop/` builds one native library and runs both consumers against it; no Zig-specific information is added to AMC.

## Limits and notes

- Zig is experimental and backend-only today: there is no Zig source extractor, so a Zig provider must expose an ABI-compatible boundary through another frontend or a generated artifact.
- `[[owned]]` types project as raw `extern fn` create/destroy pairs; there is no generated owner wrapper or `deinit` lifecycle yet. `[[expose]]` handles get a `*Handle`, but that does not cover `[[owned]]`.
- There is no `build.zig` / `build.zig.zon` integration: a consumer adds `amc_generated.zig` to the module graph and links the provider manually.
- The generated surface uses flat names inside one file (`Widget_ABIX_TYPE_ID_LO`, `ShapeProxy`, `@"struct S*"`). Zig `@import` already gives each generated file its own namespace, so import them as `const a = @import("a.zig"); const b = @import("b.zig");`; do not `usingnamespace` two projections into one scope. Treat the flat names as unstable until the v0.5.x cleanup.
- C++ overloads are projected as distinct entries: the shared source name gets a stable `name_<identity>` alias and the `extern fn` uses the recorded mangled symbol.
- The exported surface still has to be representable in the native ABI; internal Zig types and allocators stay inside the module.
- The recorded ABI is target-specific; build the Zig consumer for the same target and C ABI as the provider.
- `[*c]` pointers keep C pointer semantics, while `extern struct` and `comptime` checks pin the layout.
- Error boundaries project to the generated tagged union `AmcResult(T, E)`, not to a Zig `error{}` / error-set union; native Zig error mapping is deferred.
- No Zig-specific concept is added to ABIX IR; the projection is derived only from the artifact.
