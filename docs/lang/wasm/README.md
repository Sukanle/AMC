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
# contract + Rust guest + runtime-agnostic bridge (default)
amc generate fixture.abix -l wasm -o out/wasm

# C guest SDK
amc generate fixture.abix -l wasm --wasm-guest c -o out/wasm

# AssemblyScript and TypeScript helper
amc generate fixture.abix -l wasm --wasm-guest assemblyscript --wasm-guest typescript -o out/wasm

# every guest SDK
amc generate fixture.abix -l wasm --wasm-guest all -o out/wasm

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
  # selected by --wasm-guest c / assemblyscript / typescript / all:
  guest/c/amc_wasm.h
  guest/c/amc_wasm.c
  guest/assemblyscript/amc_wasm.ts
  guest/assemblyscript/asconfig.json
  guest/assemblyscript/package.json
  guest/typescript/amc_wasm.d.ts
  guest/typescript/amc_wasm.js
  guest/typescript/package.json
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

## Guest SDKs

`--wasm-guest` is repeatable and defaults to `rust`; only the selected guest directories are written. `all` selects `rust`, `c`, `assemblyscript` and `typescript`. Every SDK is generated from the same `.wasmcontract`, so the contract id, feature mask and function ids are identical.

| Guest          | Files                                                               | Purpose                                                                                                                                       |
| -------------- | ------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------- |
| Rust           | `guest/rust/amc_wasm.rs`, `Cargo.toml`                              | Full guest SDK; builds for `wasm32-unknown-unknown`.                                                                                          |
| C              | `guest/c/amc_wasm.h`, `amc_wasm.c`                                  | Freestanding C guest SDK for Clang `--target=wasm32`; no libc, fixed static input/output buffers (64 KiB by default).                         |
| AssemblyScript | `guest/assemblyscript/amc_wasm.ts`, `asconfig.json`, `package.json` | Typed AssemblyScript guest; `asc` compiles it to wasm32.                                                                                      |
| TypeScript/JS  | `guest/typescript/amc_wasm.d.ts`, `amc_wasm.js`, `package.json`     | Typed host-side/AI helper plus an ESM codec. It is **not** a JavaScript guest runtime; pass a `transport.call(funcId, input)` implementation. |

The C SDK exports a weak default `on_event`; override it in your guest. It uses `AMC_WASM_BUFFER_SIZE` (default `64 * 1024`) for the canonical input/output region and never calls `malloc`.

The TypeScript helper is transport-agnostic:

```js
import { createAmcWasm } from "./guest/typescript/amc_wasm.js";
const api = createAmcWasm({
  call(funcId, input) {
    /* your host bridge */
  },
});
const result = api.wasm_add(2, 3);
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

- `wasm_contract_id` is the load gate; a mismatch is rejected. The id covers the feature mask and `guest_pointer_bits`, so a legacy v0.5.x id never passes.
- A change outside the WASM-safe subset (host ABI, package, unrelated types) does not change the contract id and is not reported.
- A change inside the subset reports `wasm_contract_changed` plus stable per-entity codes (`wasm_function_added`, `wasm_type_changed`, ...); a feature-set change also reports `wasm_feature_changed`.

## Version facts

| Fact                    | Value                                                            |
| ----------------------- | ---------------------------------------------------------------- |
| `wasm_profile_version`  | `100000` (ABIX 0.1.0 packed)                                     |
| `wasm_contract_version` | `100000`                                                         |
| `features`              | `["copy-in-out"]` by default; sorted, part of `wasm_contract_id` |
| `guest_pointer_bits`    | `32`                                                             |
| `.abix` format          | `400000`                                                         |
| `target.pointer_bits`   | `64`                                                             |

## ABIX 0.6.0 contract identity

ABIX 0.6.0 made the WASM feature mask and the guest pointer width part of `wasm_contract_id`:

```text
profile || contract || features(u32be) || guest_pointer_bits(u32be) || body
```

The sidecar therefore has a mandatory sorted `features` array, and the load gate is `abix_wasm_check_contract` over the full identity. `wasm_profile_version` and `wasm_contract_version` stay `100000`; equal version numbers alone never prove compatibility.

### Pre-rebuild 0.5.x artifacts are legacy

Artifacts generated by v0.5.1 / v0.5.2 **before the 2026-12-07 rebuild** were produced before that identity change:

- their source calls the old four-argument `abix_wasm_contract_id`; it does not compile against the ABIX v0.6.0 headers;
- their `.wasmcontract` sidecars have no `features` and use the pre-feature id;
- their bridge manifests have no `features` / `features_mask`;
- their guest SDK has no `WASM_FEATURES` / `WASM_GUEST_POINTER_BITS` constants.

The original release trees were built against the ABIX 0.6.0 development commit `a142a51`; ABIX later rebuilt the `v0.6.0` tag as `3c5c35c` with the feature mask. Rebuilding the original AMC v0.5.1/v0.5.2 trees against today's ABIX `v0.6.0` tag therefore fails at compile time. The rebuilt tags carry the feature-aware code. The reverse is also fail-closed: pre-rebuild AMC binaries compute the pre-feature id and reject a new sidecar.

The rebuilt v0.5.2 rejects legacy artifacts fail-closed:

- a sidecar without `features` fails with the legacy-sidecar diagnostic;
- a sidecar with a legacy id fails `wasm.contract.mismatch`, even if the JSON versions still read `100000`;
- features are never defaulted; do not hand-add `features` to an old sidecar.

Regenerate the contract, guest SDK and bridge with the rebuilt v0.5.2 (2026-12-07) or newer instead.

## Limitations

- The rebuilt v0.5.2 parses and validates all five v1 feature names, but `amc generate` still emits `copy-in-out` only. `--wasm-feature shared-memory`, `async-events`, `nested-records` and `wasm64` fail closed until the corresponding v0.6.0 generators land.
- Old `.abix` files without a PLATFORM section report `pointer_bits = 0`; the classifier treats that as a 64-bit host and emits `wasm.target.pointer_bits_unknown`.
- `size_t` is ABI-equal to `u64`, so it cannot be distinguished from `.abix` alone.
- Union detection is a field-offset overlap heuristic.
- String/span returns are rejected in v1; copy-out is a v0.6.0 extension.
- The WAMR demo is not built by AMC and is not covered by the default CI.
- The C guest SDK uses fixed static buffers and no allocator; large payloads need a larger `AMC_WASM_BUFFER_SIZE`.
- The TypeScript helper is a host-side codec/typed facade, not a JavaScript guest runtime.
- AssemblyScript compilation requires the `asc` toolchain; the default CI skips the compile step when it is absent.
