# WASM runtime adapter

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

`Memory` exposes `read(ptr, len)`, `write(ptr, data, len)` and `write_u32(ptr, value)`. Every offset/length is validated by the host runtime; the bridge also bounds-checks the canonical region and output capacity.

## Bridge core

The generated `Bridge` owns:

- the handle table: `u64 = (generation << 32) | slot`, owner, capability mask;
- required capabilities: every `amc_wasm_call` checks the manifest's required set;
- EPCD errors: `{domain: u64, value: i32, reserved: u32}`;
- dispatch by `func_id = sorted contract function index`.

The host provides `HostApi { void* user; Dispatch dispatch; }` where `Dispatch` writes the canonical output region or an EPCD error.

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
