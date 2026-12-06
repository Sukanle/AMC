# WASM projection example

Build the fixture, generate the contract/guest/bridge, and inspect the artifacts. AMC does not bundle a runtime; the host embeds one.

```bash
cd examples/wasm/hello

amc build -c hello.abic.toml -B .
amc generate hello_wasm.abix -l wasm -o out

# contract sidecar: out/hello_wasm.wasmcontract.json
# guest:             out/guest/rust/amc_wasm.rs, Cargo.toml
# bridge:            out/bridge/amc_wasm_bridge.h/.cpp,
#                    out/bridge/amc_wasm_runtime.h/.md,
#                    out/bridge/amc_wasm_manifest.json

rustup target add wasm32-unknown-unknown
cargo build --manifest-path out/guest/rust/Cargo.toml --target wasm32-unknown-unknown
```

The host implements `RuntimeAdapter` (see [`docs/lang/wasm/runtime-adapter.md`](../../../docs/lang/wasm/runtime-adapter.md)) and embeds WAMR, wasmtime, wasm3 or its own runtime. The WAMR reference demo is optional:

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
