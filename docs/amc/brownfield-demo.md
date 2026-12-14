# Brownfield demo: a binary you did not write

<p align="center">
  <a href="brownfield-demo_zh.md">中文</a> · English
</p>

This is the counterpart to the [killer demo](killer-demo.md). The killer demo starts from provider source; this one starts from an asset that is already shipped. There is no `api.hpp`, no `api.cpp`, no shim and no provider build anywhere in the flow:

```text
/usr/include/zlib.h ─┐
                     ├─ amc build ─→ zlib.abix ─┬─ C++ consumer   (system header + generated static_asserts)
system libz.so ──────┘                         ├─ Rust consumer  (generated projection, no header)
                                               ├─ Zig consumer   (generated projection, no header)
                                               └─ Lua consumer   (generated LuaJIT FFI, no header)
```

Run it from a normal build:

```bash
ctest --test-dir build -R amc-brownfield-demo-test --output-on-failure
```

or directly:

```bash
python3 packages/tests/python/brownfield/brownfield_demo_test.py target/*/bin/cli .
```

`BROWNFIELD_ZLIB_HEADER` and `BROWNFIELD_ZLIB_LIBRARY` override discovery; `BROWNFIELD_DEMO_DIR` chooses the workspace (kept after the run).

## The two stages

**Stage 1 — producer input.** The contract names a header the repository does not own:

```toml
[[import]]
language = "cpp"
files = ["/usr/include/zlib.h"]
symbols = ["z_stream_s", "z_stream", "crc32", "compress2", "uncompress", "compressBound", "zlibVersion"]
```

```bash
amc build -c zlib.abic.toml -B out
```

**Stage 2 — consumer input.** The test deletes the producer config and consumes `out/zlib.abix` plus the system `libz.so`. It asserts that the consumer workspace contains no `api.hpp`, no `api.cpp`, and no copy of `zlib.h`. The C++ consumer includes the system `<zlib.h>`; Rust, Zig and Lua include nothing.

## What it proves

### 1. The contract comes from a header/binary pair you do not own

`zlib.h` is a real C header with `ZEXTERN` / `ZEXPORT` (zlib-ng spells them `Z_EXTERN` / `Z_EXPORT`), `z_const`, `#ifdef` and a 14-field `z_stream_s` containing function pointers. The contract records the 14-field record, its `z_stream` typedef alias, and the free functions — without a shim and without a provider build.

### 2. The generated C++ check validates the _system_ header

Including `<zlib.h>` before `amc_abi_check.hpp` turns the system header's layout into a compile-time assertion:

```cpp
#include <zlib.h>
#include "amc_abi_check.hpp"
```

The generated header asserts `sizeof(z_stream_s)`, its alignment, all 14 field offsets and field widths. For the `z_stream` alias it asserts only size and alignment: an alias is the target type and has no members of its own. If the host's zlib differs from the contract, the consumer build fails.

### 3. Three languages consume the artifact with no header at all

Rust, Zig and Lua use only the generated projection. The Rust and Zig sources contain no `zlib.h` and no hand-written `extern` block; the Lua consumer loads the generated `ffi.cdef`, the layout guard and the symbol list from `amc_lua_ffi.lua`.

### 4. The declared surface is compared with the real exports

```bash
amc coverage out/zlib.abix --binary /usr/lib/libz.so
```

On a stock Linux zlib:

```text
functions: declared=5 binary=88 covered=5
undeclared functions (in binary, not in artifact):
  adler32
  ...
  deflate
  ...
result: drift
83 undeclared function(s)
```

Every declared function is observed in the binary (`covered=5`), and the gate exits `1` because the binary exports 83 more functions than the contract declares. That is the honest brownfield result: a contract is a declared subset, and the gate makes the gap visible instead of pretending the header described everything.

## Layout verification on a stripped binary

`--dwarf --layouts` compares the declared records with the binary's DWARF. The system `libz.so` is stripped, so there is nothing to compare:

```bash
amc coverage out/zlib.abix --binary /usr/lib/libz.so --dwarf --layouts
```

```text
layouts: declared=2 compared=0 matched=0 mismatched=0 missing-debug=2
  (no DWARF type definitions observed; use a -g build)
```

The `drift` in the full report is the function-surface drift (83 exports are not declared); the layout section stays `missing-debug=2`, not `compatible`. A vendor that ships a `-g` build (or a PDB) gets the real check; `amc-layout-coverage-test` covers a matching provider and a header/binary drift.

## What it does not prove

- **No metadata identity gate.** The system `libz.so` carries no AMC Metadata Region, so `amc metadata --from-elf` cannot identify it and the killer demo's "mismatched `.so`" gate does not apply. That gate requires a provider built with AMC-generated metadata.
- **No DWARF bootstrap.** The header is still available. A stripped `.so` with no header is a different problem: `amc coverage --dwarf` can enumerate linkage-named functions, but there is no `amc import --from-dwarf` / `--emit-abic` yet.
- **Linux/ELF.** The fixture skips other platforms. The contract path itself is platform-independent; discovery and the system library are not.

## Files

| File                                                       | Role                                              |
| ---------------------------------------------------------- | ------------------------------------------------- |
| `packages/tests/python/brownfield/zlib.abic.toml`          | contract template; the test rewrites the header   |
| `packages/tests/python/brownfield/cpp_consumer.cpp`        | C++ consumer: system `<zlib.h>` + generated check |
| `packages/tests/python/brownfield/rust_consumer.rs`        | Rust consumer: generated projection only          |
| `packages/tests/python/brownfield/zig_consumer.zig`        | Zig consumer: generated projection only           |
| `packages/tests/python/brownfield/lua_consumer.lua`        | LuaJIT consumer: generated FFI module only        |
| `packages/tests/python/brownfield/brownfield_demo_test.py` | two-stage orchestration and coverage assertions   |

## Relation to the killer demo

| Demo                          | Input                                 | Proves                                                                          |
| ----------------------------- | ------------------------------------- | ------------------------------------------------------------------------------- |
| [killer demo](killer-demo.md) | provider source (`api.hpp`/`api.cpp`) | one source contract fans out to four consumers; layout/signature/metadata gates |
| brownfield demo               | system header + system binary         | a contract can be established on an asset with no source in this repository     |

Both use the same `amc build` → `.abix` → `amc generate` path. The difference is where the contract's facts come from.
