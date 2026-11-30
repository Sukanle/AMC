# Killer demo: zlib across four languages

<p align="center">
  <a href="killer-demo_zh.md">中文</a> · English
</p>

One real library, one `.abix` artifact, four consumers, and three failure demonstrations:

```text
C++ provider (zlib)
      │  amc build
      ▼
  killer.abix
  ├── C++ consumer   (amc generate -l cpp + generated static_asserts)
  ├── Rust consumer  (amc generate -l rust)
  ├── Zig consumer   (amc generate -l zig)
  └── Lua consumer   (amc generate -l lua + LuaJIT FFI)
```

Run it from a normal build:

```bash
ctest --test-dir build -R amc-killer-demo-test --output-on-failure
```

or directly:

```bash
python3 tests/killer/killer_demo_test.py build/Release/bin .
```

## What the demo proves

### 1. One contract, four consumers

The provider is a thin C ABI over zlib:

```c
struct KillerStats { uint32_t input_bytes; uint32_t output_bytes; uint64_t checksum; };
uint32_t killer_crc32(const uint8_t *data, uint64_t length);
int32_t  killer_compress(...);
int32_t  killer_uncompress(...);
KillerStats killer_last_stats(void);
```

C++, Rust, Zig and Lua consumers all compress and decompress the same ten bytes and check the returned `KillerStats`. The C++ consumer includes the generated `amc_abi_check.hpp`; its `static_assert`s run before `main`.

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

## Result

```text
killer cpp: OK (...)
killer rust: OK (...)
killer zig: OK (...)
killer lua: OK (...)
field-width drift is rejected at compile time
function signature drift is reported by amc diff
mismatched .so is rejected before dlopen
20 passed, 0 failed
```

Rust and Zig are skipped when `rustc` / `zig` are unavailable; Lua is skipped when `luajit` is unavailable. The C++ and failure demonstrations still run.

## Inspecting the generated wrappers

The default is `<build>/tmp/killer-demo` (or `AMC_ARTIFACT_DIR/killer-demo` when the test harness sets it). Set `KILLER_DEMO_DIR` to choose a location:

```bash
KILLER_DEMO_DIR=/tmp/killer-demo python3 tests/killer/killer_demo_test.py build/Release/bin .
```

The workspace contains:

- `out/killer.abix` plus `.meta`, `.semantic` and `.lowering`;
- `gen/amc_generated.hpp`, `amc_abi_check.hpp`, `amc_generated.rs`, `amc_generated.zig` and `amc_lua_contract.hpp`;
- the provider `libkiller.so` and the four consumer binaries/sources;
- `gen_bad/` and `libkiller_bad.so` from the signature-drift step;
- `bad_out/killer_bad.abix` and the diff fixtures.

## Files

| File                               | Role                             |
| ---------------------------------- | -------------------------------- |
| `tests/killer/api.hpp`             | the public C ABI over zlib       |
| `tests/killer/api.cpp`             | the provider                     |
| `tests/killer/api.abic.toml`       | the AMC contract                 |
| `tests/killer/api_bad_sig.hpp`     | signature-drift fixture          |
| `tests/killer/api_bad_layout.hpp`  | field-width-drift fixture        |
| `tests/killer/*_consumer.*`        | C++ / Rust / Zig / Lua consumers |
| `tests/killer/killer_demo_test.py` | orchestration and assertions     |
