# Zig

<p align="center">
  <a href="README_ZH.md">中文</a> · English
</p>

Zig is both an ABIX target and an experimental source language: AMC can project an existing `.abix` artifact to Zig, and the `zig` frontend can parse a small FFI subset of Zig source into ABIX IR.

> **Status: experimental.** The Zig source frontend covers `extern struct`, `opaque`, `enum`, aliases, `extern fn` and `export fn`; `packed struct` bit layout, packed unions and extern unions are supported; tagged unions are rejected. Non-ABI project code (plain `fn`/`struct`, `test`, `comptime`, globals, `@import`) is skipped, not guessed; `[[zig.expose]]` states the concrete ABI of a `comptime @export` or imported-module symbol. Generics and `anytype` are rejected. The generated `build.zig`/`build.zig.zon` expose the module but do not link the provider. `[[owned]]` handles and ABIX owner/owned-view types emit RAII wrappers, externs declare `callconv(.c)`, and an optional `amc_signature_check.zig` asserts function signatures. The generated names and shapes may change.

## What you get

- `extern struct` records with layout-compatible fields.
- `extern fn` declarations for the exported symbols, with `callconv(.c)`.
- `[*c]` typed pointers and opaque handles; C pointer spellings are projected inline, not as quoted `@"..."` aliases.
- `OwnerOf<Type>` RAII for `[[owned]]` handles (`create` / `from_raw` / `destroy` / `deinit` / `as_ptr`).
- `OwnerOf<T>` RAII for ABIX owner handles and `OwnedString*` / `OwnedText*` / `OwnedSpan*` RAII for owned views (`from_raw` / `view` / `slice` or `items` / `deinit` / `into_raw`).
- `comptime` size / align / offset / enum-tag assertions, plus an optional function-signature and calling-convention check module.
- optional `amc-zig-helper`: a host-only `@typeInfo` probe that returns layout/signature facts as `amc.zig.semantic/1`.

## Role

- `amc --describe-language zig` reports `frontend backend protocol=jsonl-v1`.
- `amc-zig` is a standalone provider process; it consumes the same ABIX IR as the Rust and C++ backends.
- A Zig source import uses `[[import]] language = "zig"`; the same artifact can then drive `amc generate -l cpp|rust|zig`.

## Zig source import

```toml
[[import]]
language = "zig"
files = ["api.zig"]
symbols = ["Point", "add"]
```

```bash
amc build -c api.abic.toml -B build/
```

The parser discovers `extern struct`, `opaque`, `enum`, aliases, `extern fn` and `export fn`; the layout engine computes C ABI size/align/offset for primitives, pointers, arrays, extern structs, packed structs/unions and extern unions. `packed struct` fields are recorded as bit-fields and projected as exact byte blobs by the backends; packed/extern unions keep their size/alignment as blobs. Non-ABI project declarations (plain `fn`/`struct`, `test`, `comptime`, globals, `@import`) are skipped without entering the surface; a selected or referenced non-ABI declaration still fails with its reason. Tagged unions, generics, `anytype`, slices and optional values fail closed. `[[zig.expose]]` records an explicit C signature for a `comptime @export` or imported-module symbol. The full contract is in [the source subset](subset.md).

## Generated projection

```bash
amc generate build/package.abix -l zig -o gen/
```

`amc_generated.zig` contains:

- `extern struct` declarations for layout-compatible records;
- `extern fn` declarations for exported functions, with `callconv(.c)`;
- `[*c]` typed pointers, with nullable pointers for opaque pointees;
- `OwnerOf<Type>` wrappers for `[[owned]]` handles, `OwnerOf<T>` for ABIX owner handles, and `OwnedString*` / `OwnedText*` / `OwnedSpan*` for owned views;
- `ABIX_*` constants for type identity, size, align and field offsets;
- a `comptime` block with `@sizeOf`, `@alignOf` and `@offsetOf` assertions;
- an optional `amc_signature_check.zig` with function-signature assertions;
- generated `build.zig` / `build.zig.zon` with an `amc_abi` module and a `zig build check` step.

The same artifact that drives the Rust projection drives the Zig projection. `tests/interop/` builds one native library and runs both consumers against it; no Zig-specific information is added to AMC.

## Next

- [Source subset contract](subset.md)
- [Quick start](quickstart.md)
- [Advanced: layout checks and limits](advanced.md)
- [Migration cost preview](../migration.md)
