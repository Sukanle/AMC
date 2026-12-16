# WASM projection (v0.5.x)

<p align="center">
  <a href="README_ZH.md">中文</a> · English
</p>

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

| Guest          | Files                                                               | Purpose                                                                                                                                                                                                                                                                           |
| -------------- | ------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Rust           | `guest/rust/amc_wasm.rs`, `Cargo.toml`                              | Full guest SDK; builds for `wasm32-unknown-unknown`.                                                                                                                                                                                                                              |
| C              | `guest/c/amc_wasm.h`, `amc_wasm.c`                                  | Freestanding C guest SDK for Clang `--target=wasm32`; no libc, fixed static input/output buffers (64 KiB by default).                                                                                                                                                             |
| AssemblyScript | `guest/assemblyscript/amc_wasm.ts`, `asconfig.json`, `package.json` | Typed AssemblyScript guest; `asc` compiles it to wasm32.                                                                                                                                                                                                                          |
| TypeScript/JS  | `guest/typescript/amc_wasm.d.ts`, `amc_wasm.js`, `package.json`     | Typed host-side/AI helper plus an ESM codec. It is **not** a JavaScript guest runtime; pass a `transport.call(funcId, input)` implementation. Runs on V8 (Node/Deno): the codec uses `TextEncoder`/`TextDecoder` and `BigInt` data views, which QuickJS-ng 0.18 does not provide. |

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
- one synchronous `on_event` export;
- `async-events`: `abix_wasm_on_event_ex` / `on_async` / `on_cancel` entries plus the bridge task queue;
- `shared-memory`: `abix_wasm_shared_span` descriptor and the bridge shared-buffer table;
- `nested-records`: nested POD records, fixed arrays and `abix_optional<T>` fields;
- `wasm64`: the experimental 64-bit guest pointer width (WAMC-15).

Rejected:

- host pointers/references/`size_t`;
- STL types and allocators;
- union, bitfield, vtable, function pointers;
- string/span returns (v1 copies in, not out);
- owned views;
- non-UTF-8 strings;
- exceptions/panic/RTTI across the boundary;
- pointers, strings and spans inside a record;
- wasm64 without `--wasm-feature wasm64`.

## Record shapes (WAMC-14)

Select with `--wasm-feature nested-records`. The feature is part of `wasm_contract_id` and adds three additive shapes; flat POD records keep their encoding.

- **Nested POD record**: fields are encoded inline in declaration order. The nested record is its own `types[]` entry; the parent field references its `type_id`.
- **Fixed array**: `T[N]` encodes exactly `N` elements with no header, packed in element order. `canonical_size = N * canonical_size(T)`.
- **Optional**: `abix_optional<T>` encodes a `u32 discriminant` (`0 = None`, `1 = Some`), a required-zero `u32 reserved`, then the value. The value starts at canonical offset 8; `canonical_size = 8 + canonical_size(T)`. A consumer rejects a discriminant other than 0/1 or a non-zero reserved word.

Arrays and optionals are represented in the sidecar by synthetic `fields` (the array indices `[0]`... or `discriminant`/`reserved`/`value`), so the existing `type_id`/`canonical_size`/`fields` schema stays valid. A record may contain nested records, arrays and optionals; an array/optional element is a scalar or a POD record, not another dynamic shape. Pointers, strings and spans remain rejected inside records.

## Bridge and runtime

`bridge/amc_wasm_bridge.h/.cpp` is runtime-agnostic:

- canonical little-endian region copy-in/copy-out;
- function dispatch by sorted contract function index;
- handle table `u64 = (generation << 32) | slot`;
- capability mask and required-capability gate;
- EPCD `{domain, value, reserved}` error mapping;
- bounds checks for offsets, lengths and output capacity;
- async task queue (`submit_event` / `poll_event` / `cancel_task` / `expire_tasks`) for `async-events`;
- shared-buffer generations (`create_shared` / `validate_shared` / `shared_data` / `release_shared`) for `shared-memory`.

AMC does **not** embed, vendor or sandbox a WebAssembly runtime. The host implements the generated `bridge/amc_wasm_runtime.h` (`RuntimeAdapter`) and embeds WAMR, wasmtime, wasm3 or its own runtime. See [runtime-adapter.md](runtime-adapter.md).

The optional `--wasm-runtime wamr` output is a **reference demo**, not a dependency. The published runtime remains the host's choice.

## Async events (WAMC-12)

Select with `--wasm-feature async-events`. The guest keeps the synchronous `on_event` and additionally exports `abix_wasm_on_event_ex`, `abix_wasm_on_async` and `abix_wasm_on_cancel`; the generated defaults return `0` until the guest overrides them.

The bridge owns a main-thread task queue:

```cpp
const uint64_t task = bridge.submit_event(event_id, payload, payload_len, timeout_ms, now_ms);
amc_wasm::Event event;
std::vector<uint8_t> payload;
if (bridge.poll_event(event, payload, now_ms)) { /* invoke the guest entry */ }
bridge.cancel_task(task);
bridge.expire_tasks(now_ms);
```

`timeout_ms == 0` means no timeout. `expire_tasks` marks overdue tasks failed so they are not delivered; cancellation is checked before delivery. The host decides which thread drains the queue and how to surface task failures.

## Shared memory (WAMC-13)

Select with `--wasm-feature shared-memory`. A shared span is the 16-byte `abix_wasm_shared_span` descriptor (`offset`, `len`, `flags`, `generation`). The bridge owns a generation table:

```cpp
const uint32_t generation = bridge.create_shared(offset, len);
amc_wasm::SharedSpan span{offset, len, amc_wasm::kSharedSpanFlagShared, generation};
uint32_t len = 0;
const uint8_t* view = bridge.shared_data(memory, span, len); // no copy
bridge.release_shared(generation);
```

`Memory::data(ptr, len)` is the optional zero-copy view. A runtime that cannot expose a stable guest-memory pointer returns `nullptr`; shared spans then fail closed. The bridge rejects stale generations, mismatched offsets/lengths, out-of-bounds regions and `flags != shared`. Release the generation before the guest buffer is reused or unloaded.

The sidecar advertises the feature and emits empty `shared_spans` / `tasks` arrays; AMC has no source-level buffer/task inventory yet. Typed shared-span parameters use a flat `abix_wasm_shared_span` record, so the element type stays fixed by the function contract.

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

| Fact                    | Value                                                                                                                                    |
| ----------------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| `wasm_profile_version`  | `100000` (ABIX 0.1.0 packed)                                                                                                             |
| `wasm_contract_version` | `100000`                                                                                                                                 |
| `features`              | `["copy-in-out"]` by default; selectable `shared-memory`, `async-events`, `nested-records`, `wasm64`; sorted, part of `wasm_contract_id` |
| `guest_pointer_bits`    | `32`                                                                                                                                     |
| `.abix` format          | `400000`                                                                                                                                 |
| `target.pointer_bits`   | `64`                                                                                                                                     |

## ABIX 0.6.0 contract identity

ABIX 0.6.0 made the WASM feature mask and the guest pointer width part of `wasm_contract_id`:

```text
profile || contract || features(u32be) || guest_pointer_bits(u32be) || body
```

The sidecar therefore has a mandatory sorted `features` array, and the load gate is `abix_wasm_check_contract` over the full identity. `wasm_profile_version` and `wasm_contract_version` stay `100000`; equal version numbers alone never prove compatibility.

## wasm64 evaluation (WAMC-15)

Select with `--wasm-feature wasm64`. This is a **guest feature**, not an ABIX target: `guest_pointer_bits` becomes `64`, the feature bit enters `wasm_contract_id`, and `target.pointer_bits` in the host artifact stays `64`.

Limits and status:

- canonical offsets/lengths remain `u32`; a canonical region is still bounded by `UINT32_MAX`;
- the host bridge `Memory` interface still uses `u32` offsets, so a wasm64 runtime must map the guest region into that address space or provide an equivalent offset mapping;
- the generated SDKs are experimental. The C SDK builds with `clang --target=wasm64-unknown-unknown`; Rust `wasm64-unknown-unknown` support depends on the installed toolchain; AS/TS remain host-side/typed helpers;
- `amc generate` emits `wasm.wasm64.experimental` and never selects wasm64 by default.

## Evaluation reports (WAMC-16/17)

- [Python and JavaScript guest paths](python-js-paths.md) — Pyodide, MicroPython, RustPython, QuickJS, Javy and sidecar comparison. This is an evaluation, not official Python/JS guest support.
- [Component Model and WIT alignment](component-model-wit.md) — canonical ABI comparison, adapter options and why WIT is not the v0.6.0 wire format.

Chinese versions: [`python-js-paths_zh.md`](python-js-paths_zh.md) and [`component-model-wit_zh.md`](component-model-wit_zh.md).

## Limitations

- `amc generate` emits `copy-in-out`, `shared-memory`, `async-events`, `nested-records` and the experimental `wasm64`; wasm64 is never enabled by default.
- The AS/TS helpers currently represent fixed arrays and optionals as synthetic record classes (`int_3_`, `abix_optional_i32`); Rust uses `[T; N]` / `Option<T>` and C uses generated structs.
- The generated async event entries are default stubs; guests must override them. The sidecar `shared_spans` / `tasks` arrays are empty because AMC has no source-level inventory yet.
- Shared spans require the runtime adapter to implement `Memory::data`; without it, shared spans fail closed instead of copying.
- Old `.abix` files without a PLATFORM section report `pointer_bits = 0`; the classifier treats that as a 64-bit host and emits `wasm.target.pointer_bits_unknown`.
- `size_t` is ABI-equal to `u64`, so it cannot be distinguished from `.abix` alone.
- Union detection is a field-offset overlap heuristic.
- String/span returns are rejected in v1; copy-out is a v0.6.0 extension.
- The WAMR demo is not built by AMC and is not covered by the default CI.
- The C guest SDK uses fixed static buffers and no allocator; large payloads need a larger `AMC_WASM_BUFFER_SIZE`.
- The TypeScript helper is a host-side codec/typed facade, not a JavaScript guest runtime.
- AssemblyScript compilation requires the `asc` toolchain; the default CI skips the compile step when it is absent.
