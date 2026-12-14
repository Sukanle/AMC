# WASM runtime adapter

<p align="center">
  <a href="runtime-adapter_zh.md">中文</a> · English
</p>

`amc generate -l wasm` emits the ABIX bridge core, not a WebAssembly runtime. The host picks the runtime (WAMR, wasmtime, wasm3, an interpreter, or its own) and connects it through `bridge/amc_wasm_runtime.h`.

## Contract

```cpp
struct RuntimeAdapter {
    void* user;
    int (*instantiate)(void* user, const uint8_t* wasm, size_t size, Memory** memory);
    int (*register_natives)(void* user, GuestAbi* abi);
    int (*on_event)(void* user, uint32_t event_id, uint32_t payload_ptr, uint32_t payload_len);
    void (*unload)(void* user);
};
```

The host must:

1. instantiate the guest `.wasm` and return a `Memory` view;
2. register `GuestAbi::call`, `GuestAbi::release` and `GuestAbi::capability` under the `env` import module (wasm signatures `(iiiiiii)i`, `(I)i`, `(ii)i`);
3. invoke the guest `on_event` export;
4. unload and invalidate handles.

`Memory` exposes `read(ptr, len)`, `write(ptr, data, len)` and `write_u32(ptr, value)`. For `shared-memory`, it also exposes an optional `data(ptr, len)` zero-copy view; returning `nullptr` makes shared spans fail closed. Every offset/length is validated by the host runtime; the bridge also bounds-checks the canonical region and output capacity.

## Load gate

The guest identity is four `u32` fields plus the contract id, not just the two version numbers:

```c
typedef struct abix_wasm_identity {
    uint32_t profile_version;   /* 100000 */
    uint32_t contract_version;  /* 100000 */
    uint32_t features;          /* sorted feature mask */
    uint32_t guest_pointer_bits;/* 32 unless the wasm64 feature is set */
    abix_wasm_hash128 contract_id;
} abix_wasm_identity;
```

Before dispatching, the host builds the expected identity from the sidecar / manifest and the actual identity from the loaded guest, then calls `abix_wasm_check_contract(expected, actual)`. The host must support every feature the guest declares; an unknown feature, a `wasm64` bit that disagrees with `guest_pointer_bits`, or a contract id mismatch is a load failure (`ABIX_WASM_UNSUPPORTED_FEATURE` / `ABIX_WASM_CONTRACT_MISMATCH`), not a runtime fallback. AMC's `parse_wasm_contract_json` uses the same gate and never defaults a missing `features` array.

## Bridge core

The generated `Bridge` owns:

- the handle table: `u64 = (generation << 32) | slot`, owner, capability mask;
- required capabilities: every `amc_wasm_call` checks the manifest's required set;
- EPCD errors: `{domain: u64, value: i32, reserved: u32}`;
- dispatch by `func_id = sorted contract function index`.

The host provides `HostApi { void* user; Dispatch dispatch; }` where `Dispatch` writes the canonical output region or an EPCD error.

## Async events and shared memory

With `async-events`, the bridge owns `submit_event` / `poll_event` / `cancel_task` / `expire_tasks`. The host decides which thread drains the queue and invokes the guest's `abix_wasm_on_event_ex` / `on_async` / `on_cancel` entries. `timeout_ms == 0` means no timeout; overdue tasks are marked failed and never delivered.

With `shared-memory`, the bridge owns `create_shared` / `validate_shared` / `shared_data` / `release_shared`. `shared_data` returns a pointer from `Memory::data`; the bridge does not copy the span. Reject stale generations, mismatched offsets/lengths and `flags != kSharedSpanFlagShared`. Release the generation before the guest reuses or unloads the buffer.

## WAMR reference

`--wasm-runtime wamr` additionally emits `bridge/amc_wasm_wamr.cpp`. It is a reference adapter only:

```cpp
extern "C" int amc_wasm_register_wamr(amc_wasm::Bridge* bridge);
```

Build it with WAMR headers and libraries, call `wasm_runtime_full_init()`, load/instantiate the module, then register the bridge before executing the guest. AMC does not link WAMR and does not run the WAMR demo in its default build or CI.

## Capability model

```bash
amc generate fixture.abix -l wasm --wasm-capability world.read -o out/wasm
```

The manifest records `world.read`; the host must call `Bridge::add_capability("world.read")` before dispatch. A missing required capability returns `kCapabilityDenied`. Per-handle `capability_mask` is checked by `Bridge::use_handle`.

Capabilities are host/loader policy; they are not ABIX types and are not part of `wasm_contract_id`.

## Error mapping

The bridge writes an EPCD value, never a host exception or a diagnostic string:

```text
status != 0 -> err_ptr = { domain: u64, value: i32, reserved: u32 }, out_len = 0
```

`abix_status` is only for ABIX lease/loader operations. Business errors stay EPCD, so native and WASM consumers observe the same `(domain, value)`.

## Security

AMC does not provide a sandbox. Only the embedded runtime can enforce memory, capability and resource limits. Do not describe a native plugin as sandboxed; describe the WASM runtime you chose.
