# WASM projection example

<p align="center">
  <a href="README_ZH.md">中文</a> · English
</p>

Build the fixture, generate the contract/guest/bridge, and inspect the artifacts. AMC does not bundle a runtime; the host embeds one.

```bash
cd examples/wasm/hello

amc build -c hello.abic.toml -B .
amc generate hello_wasm.abix -l wasm -o out

# contract sidecar: out/hello_wasm.wasmcontract.json
# guest:             out/guest/rust/amc_wasm.rs, Cargo.toml
# when selected:     out/guest/c/amc_wasm.h/.c
#                    out/guest/assemblyscript/amc_wasm.ts, asconfig.json, package.json
#                    out/guest/typescript/amc_wasm.d.ts, amc_wasm.js, package.json
# bridge:            out/bridge/amc_wasm_bridge.h/.cpp,
#                    out/bridge/amc_wasm_runtime.h/.md,
#                    out/bridge/amc_wasm_manifest.json

rustup target add wasm32-unknown-unknown
cargo build --manifest-path out/guest/rust/Cargo.toml --target wasm32-unknown-unknown
```

Generate only one or all guest SDKs with `--wasm-guest`:

```bash
amc generate hello_wasm.abix -l wasm --wasm-guest c -o out-c
amc generate hello_wasm.abix -l wasm --wasm-guest assemblyscript -o out-as
amc generate hello_wasm.abix -l wasm --wasm-guest typescript -o out-ts
amc generate hello_wasm.abix -l wasm --wasm-guest all -o out-all
```

Optional runtime features:

```bash
amc generate hello_wasm.abix -l wasm --wasm-feature shared-memory -o out-shared
amc generate hello_wasm.abix -l wasm --wasm-feature async-events -o out-async
amc generate hello_wasm.abix -l wasm --wasm-feature nested-records -o out-records
amc generate hello_wasm.abix -l wasm --wasm-feature wasm64 -o out-wasm64
# all keep the base copy-in-out feature
```

See [`docs/lang/wasm/README.md`](../../docs/lang/wasm/README.md#guest-sdks) for the C, AssemblyScript and TypeScript helper contracts, and the async/shared-memory sections.

The host implements `RuntimeAdapter` (see [`docs/lang/wasm/runtime-adapter.md`](../../docs/lang/wasm/runtime-adapter.md)) and embeds WAMR, wasmtime, wasm3 or its own runtime. The WAMR reference demo is optional:

```bash
amc generate hello_wasm.abix -l wasm --wasm-runtime wamr -o out-wamr
# out-wamr/bridge/amc_wasm_wamr.cpp
```

The same contract can be gated in CI:

```bash
amc verify --wasm-contract out/hello_wasm.wasmcontract.json other/hello_wasm.wasmcontract.json
amc diff out/hello_wasm.wasmcontract.json other/hello_wasm.wasmcontract.json
```

`hello_add(2, 3)` is a canonical `i32` call; `hello_make_point` returns the packed `HelloPoint` record (`x` then `y`). No host pointer, `sizeof` or `offsetof` crosses the boundary.
