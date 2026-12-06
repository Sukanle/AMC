# WASM projection (v0.5.x)

WASM is an **ABIX contract profile**, not an ABIX target and not a 32-bit AMC target. The host `.abix` keeps `target.pointer_bits = 64`; the guest is `wasm32` only inside the bridge.

```text
.abix (64-bit host ABI)
  └─ wasm profile (canonical value ABI)
       ├─ guest SDK (wasm32)
       └─ host bridge (native 64-bit, marshalling)
```

## Commands

```bash
# contract + Rust guest + runtime-agnostic bridge
amc generate fixture.abix -l wasm -o out/wasm

# only the sidecar
amc generate fixture.abix -l wasm --wasm-contract-only -o out/wasm

# optional WAMR reference adapter demo (not an AMC dependency)
amc generate fixture.abix -l wasm --wasm-runtime wamr -o out/wasm

# declare a required capability in the manifest
amc generate fixture.abix -l wasm --wasm-capability world.read -o out/wasm
```

Output:

```text
out/wasm/
  fixture.wasmcontract.json
  guest/rust/amc_wasm.rs
  guest/rust/Cargo.toml
  bridge/amc_wasm_bridge.h
  bridge/amc_wasm_bridge.cpp
  bridge/amc_wasm_runtime.h
  bridge/amc_wasm_runtime.md
  bridge/amc_wasm_manifest.json
  # only with --wasm-runtime wamr:
  bridge/amc_wasm_wamr.cpp
```

The guest crate builds with:

```bash
rustup target add wasm32-unknown-unknown
cargo build --manifest-path out/wasm/guest/rust/Cargo.toml --target wasm32-unknown-unknown
```

## Safe subset (v0.5.x)

Allowed:

- `bool`, `i8/i16/i32/u8/u16/u32`, `i64/u64`, `f32/f64`, enum;
- UTF-8 string **parameters**;
- span **parameters** whose element is a scalar or flat POD;
- flat scalar POD records;
- opaque handles (`u64`);
- interfaces (one receiver handle + scalar/POD signatures);
- one synchronous `on_event` export.

Rejected:

- host pointers/references/`size_t`;
- STL types and allocators;
- union, bitfield, vtable, function pointers;
- string/span returns (v1 copies in, not out);
- owned views, nested records;
- non-UTF-8 strings;
- exceptions/panic/RTTI across the boundary;
- asynchronous events and shared memory (v0.6.0).

## Bridge and runtime

`bridge/amc_wasm_bridge.h/.cpp` is runtime-agnostic:

- canonical little-endian region copy-in/copy-out;
- function dispatch by sorted contract function index;
- handle table `u64 = (generation << 32) | slot`;
- capability mask and required-capability gate;
- EPCD `{domain, value, reserved}` error mapping;
- bounds checks for offsets, lengths and output capacity.

AMC does **not** embed, vendor or sandbox a WebAssembly runtime. The host implements the generated `bridge/amc_wasm_runtime.h` (`RuntimeAdapter`) and embeds WAMR, wasmtime, wasm3 or its own runtime. See [runtime-adapter.md](runtime-adapter.md).

The optional `--wasm-runtime wamr` output is a **reference demo**, not a dependency. The published runtime remains the host's choice.

## Verify and diff

```bash
amc verify --wasm-contract host.wasmcontract.json guest.wasmcontract.json
amc diff host.wasmcontract.json guest.wasmcontract.json
amc diff --format json host.wasmcontract.json guest.wasmcontract.json
```

- `wasm_contract_id` is the load gate; a mismatch is rejected.
- A change outside the WASM-safe subset (host ABI, package, unrelated types) does not change the contract id and is not reported.
- A change inside the subset reports `wasm_contract_changed` plus stable per-entity codes (`wasm_function_added`, `wasm_type_changed`, ...).

## Version facts

| Fact                    | Value                        |
| ----------------------- | ---------------------------- |
| `wasm_profile_version`  | `100000` (ABIX 0.1.0 packed) |
| `wasm_contract_version` | `100000`                     |
| `guest_pointer_bits`    | `32`                         |
| `.abix` format          | `400000`                     |
| `target.pointer_bits`   | `64`                         |

## Limitations

- Old `.abix` files without a PLATFORM section report `pointer_bits = 0`; the classifier treats that as a 64-bit host and emits `wasm.target.pointer_bits_unknown`.
- `size_t` is ABI-equal to `u64`, so it cannot be distinguished from `.abix` alone.
- Union detection is a field-offset overlap heuristic.
- String/span returns are rejected in v1; copy-out is a v0.6.0 extension.
- The WAMR demo is not built by AMC and is not covered by the default CI.
