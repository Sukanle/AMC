# Killer demo: zlib across four languages

<p align="center">
  <a href="killer-demo_zh.md">中文</a> · English
</p>

> This is the **source-to-contract** demo: the contract is extracted from provider source in this repository. For the no-source counterpart — a system header plus an already-shipped binary — see the [brownfield demo](brownfield-demo.md). Both demos share the same `amc build` → `.abix` → `amc generate` path; only the origin of the facts differs.

One provider source (a thin, purpose-built C ABI shim over zlib), one `.abix` artifact, four consumers, and three failure demonstrations:

```text
C++ provider shim (zlib)
      │  amc build
      ▼
  killer.abix
  ├── C++ consumer   (amc generate -l cpp + generated static_asserts)
  ├── Rust consumer  (amc generate -l rust)
  ├── Zig consumer   (amc generate -l zig)
  └── Lua consumer   (amc generate -l lua --lua-ffi + LuaJIT FFI)
```

Run it from a normal build:

```bash
ctest --test-dir build -R amc-killer-demo-test --output-on-failure
```

or directly:

```bash
python3 packages/tests/python/killer/killer_demo_test.py target/*/bin/cli .
```

## What the demo proves

### 1. One contract, four consumers

The provider is a thin C ABI over zlib:

```c
struct KillerStats { uint32_t input_bytes; uint32_t output_bytes; uint64_t checksum; };
uint32_t killer_crc32(abix_span_u8 data);
int32_t  killer_verify(abix_span_u8 data);
int32_t  killer_compress(...);
int32_t  killer_uncompress(...);
KillerStats killer_last_stats(void);
```

C++, Rust, Zig and Lua consumers all compress and decompress the same ten bytes and check the returned `KillerStats`. The C++ consumer includes the generated `amc_abi_check.hpp`; its `static_assert`s run before `main`.

The Rust consumer uses the generated `safe` facade, not the raw pointer wrappers. `abix_span_u8` parameters become `&[u8]`, so the demo calls `safe::killer_crc32(&input)`, `safe::killer_verify(&input)` and `safe::killer_last_stats()` with **no `unsafe` block**. The raw `raw::` module and the pointer-based compress/uncompress entries remain available for advanced callers; the demo does not ask a consumer to hand-write the span offsets or lengths.

The Lua consumer loads the generated LuaJIT binding module (`gen/amc_lua_ffi.lua`) and declares nothing itself:

```lua
local amc = dofile("gen/amc_lua_ffi.lua")
local lib = amc.load("libkiller.so")

local input = ffi.new("uint8_t[10]", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
local crc = lib.killer_crc32(amc.span_u8(input, 10))
```

The module carries the `ffi.cdef` text, a load-time guard that compares `ffi.sizeof`/`ffi.offsetof` against the artifact layout, a borrowed-view helper for each `abix_span_*` record, and `load(path)`, which refuses a library that is missing a declared symbol. A stale or hand-edited cdef therefore fails when the module loads, before the first call.

This demo executes the **LuaJIT FFI** projection. The Aue Lua 5.4 contract (`amc_lua_contract.hpp`) is generated from the same artifact and checked for the same entry points, but the Aue conformance path is not run here; see [`Aue/README.md`](../../packages/aue/README.md).

### 2. Field-width drift is a compile error

`api_bad_layout.hpp` widens `KillerStats::input_bytes` to `uint64_t`. Including it before `amc_abi_check.hpp` fails the build with a size/offset/field-width mismatch. A layout drift is caught when the consumer is rebuilt, not after a production field is read at the wrong offset.

### 3. Function-signature drift is an `amc diff` error

`api_bad_sig.hpp` changes `killer_crc32` to return `uint64_t`. Building the second artifact and running:

```bash
amc diff killer.abix killer_bad.abix
```

reports `function_signature_changed` and exits non-zero.

### 4. A mismatched `.so` is rejected before `dlopen`

The provider embeds the generated ABIX Metadata Region. The demo reads the region from both `.so` files with:

```bash
amc metadata --from-elf --format json libkiller.so
```

and compares `metadata_id`. The loader gate refuses to map a library whose identity differs from the contract the consumer compiled against. This is a metadata identity check; it is **not** a signature and does not sandbox the native code. See [ABIX metadata](https://github.com/Sukanle/ABIX/blob/main/docs/abix/api.md).

This gate requires a provider that embeds the AMC Metadata Region. A third-party `.so` without that region has no identity to compare, so the gate does not apply to it; the [brownfield demo](brownfield-demo.md) makes no such claim.

## Result

```text
killer cpp: OK (...)
killer rust: OK (...)
killer zig: OK (...)
killer lua: OK (...)
field-width drift is rejected at compile time
FFI layout drift is rejected when the module loads
function signature drift is reported by amc diff
mismatched .so is rejected before dlopen
27 passed, 0 failed
```

Rust and Zig are skipped when `rustc` / `zig` are unavailable; Lua is skipped when `luajit` is unavailable. The C++ and failure demonstrations still run.

## Inspecting the generated wrappers

The default is `<build>/tmp/killer-demo` (or `AMC_ARTIFACT_DIR/killer-demo` when the test harness sets it). Set `KILLER_DEMO_DIR` to choose a location:

```bash
KILLER_DEMO_DIR=/tmp/killer-demo python3 packages/tests/python/killer/killer_demo_test.py target/*/bin/cli .
```

The Rust consumer is compiled against the **shared metadata crate** (`tools/skl-abix-metadata`), which is the ecosystem path that keeps the projection small while still exposing the full metadata module. The demo also generates the self-contained and metadata-free forms so the hidden cost and the lean binding are both inspectable:

| Form                        | File                            | 4-function fixture         |
| --------------------------- | ------------------------------- | -------------------------- |
| shared crate (default demo) | `gen/amc_generated.rs`          | 319 lines / 17,723 bytes   |
| self-contained              | `gen-embedded/amc_generated.rs` | 1,243 lines / 52,732 bytes |
| no metadata                 | `gen-lite/amc_generated.rs`     | 114 lines / 4,624 bytes    |

The shared crate is local and `publish = false`. The demo builds it with `cargo` into `cargo-target/` and passes the rlib to `rustc` with `--extern`. That is the hidden cost: a Cargo project must depend on `skl-abix-metadata` (currently a path dependency), and it is not on crates.io. For a plain-`rustc` consumer or a repository that does not want that dependency, use `--rust-embedded-metadata` (self-contained, heavy) or `--rust-no-metadata` (minimal, no runtime reflection).

To inspect the full embedded output, open `gen-embedded/amc_generated.rs` in the workspace or regenerate it explicitly:

```bash
amc generate out/killer.abix -l rust --rust-embedded-metadata -o gen-embedded
```

The workspace contains:

- `out/killer.abix` plus `.meta`, `.semantic` and `.lowering`;
- `gen/amc_generated.hpp`, `amc_abi_check.hpp`, `amc_generated.rs`, `amc_generated.zig`, `amc_lua_contract.hpp` and `amc_lua_ffi.lua`;
- `gen-embedded/amc_generated.rs`, the self-contained Rust projection;
- `gen-lite/amc_generated.rs`, the Rust projection without the metadata payload;
- `cargo-target/`, the built `skl-abix-metadata` crate used by the Rust consumer;
- the provider `libkiller.so` and the four consumer binaries/sources;
- `gen_bad/` and `libkiller_bad.so` from the signature-drift step;
- `bad_out/killer_bad.abix` and the diff fixtures.

## Files

| File                                               | Role                             |
| -------------------------------------------------- | -------------------------------- |
| `packages/tests/python/killer/api.hpp`             | the public C ABI over zlib       |
| `packages/tests/python/killer/api.cpp`             | the provider                     |
| `packages/tests/python/killer/api.abic.toml`       | the AMC contract                 |
| `packages/tests/python/killer/api_bad_sig.hpp`     | signature-drift fixture          |
| `packages/tests/python/killer/api_bad_layout.hpp`  | field-width-drift fixture        |
| `packages/tests/python/killer/*_consumer.*`        | C++ / Rust / Zig / Lua consumers |
| `packages/tests/python/killer/killer_demo_test.py` | orchestration and assertions     |
