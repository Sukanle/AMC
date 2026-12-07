# WASM context for AI tools

<p align="center">
  <a href="wasm-context_zh.md">中文</a> · English
</p>

`amc context` and `amc context --format json` include a `wasm` section computed by the same WASM-safe classifier used by `amc generate -l wasm`.

## LLM outline

```bash
amc context fixture.abix
```

The document ends with:

```text
## WASM projection
wasm_contract_id: 0x...:0x...
profile: 100000 contract: 100000 guest_pointer_bits: 32 features: copy-in-out
safe functions:
  - hello_add
  - hello_make_point
safe types:
  - HelloPoint
rejected/unsafe:
  - wasm.unsupported.pointer: ...
```

## JSON

```bash
amc context --format json fixture.abix
```

```json
{
  "wasm": {
    "wasm_contract_id": "0x...:0x...",
    "wasm_profile_version": 100000,
    "wasm_contract_version": 100000,
    "features": ["copy-in-out"],
    "features_mask": 1,
    "guest_pointer_bits": 32,
    "types": ["HelloPoint"],
    "functions": [{ "name": "hello_add", "signature": "0x...:0x..." }],
    "interfaces": [],
    "events": [],
    "rejected": []
  }
}
```

`--no-names` replaces type/function names with their hashes; the indices and contract id remain stable.

## Prompt guidance

- The WASM-safe subset is a **projection**, not a 32-bit target. Do not suggest changing `target.pointer_bits` or adding a `wasm32` target.
- Use `wasm_contract_id` as the load gate; host ABI, package name and unrelated types are excluded. The id covers the profile/contract versions, the feature mask, `guest_pointer_bits` and the canonical body, so equal `100000` versions are not enough.
- Pre-rebuild AMC 0.5.x sidecars and guests predate the feature mask. Regenerate them with the rebuilt v0.5.2 (2026-12-07) or newer; never patch `features` into a legacy sidecar or relax the load gate.
- Runtime selection is the host's job. AMC does not bundle WAMR/wasmtime.
- `--wasm-guest` selects `rust` (default), `c`, `assemblyscript`, `typescript` or `all`; the TypeScript helper is host-side, not a JavaScript guest runtime.
- `--wasm-feature` can add `shared-memory`, `async-events`, `nested-records` and `wasm64`; all change `wasm_contract_id`. Shared spans need `Memory::data` for zero-copy; async events use the bridge task queue and the `abix_wasm_on_event_ex` / `on_async` / `on_cancel` entries.
- Do not claim native plugins are sandboxed; only the embedded runtime can enforce sandboxing.
- Python/JS and Component Model/WIT are evaluation reports, not supported guest runtimes or the wire format. See `docs/lang/wasm/python-js-paths.md` and `docs/lang/wasm/component-model-wit.md`.
- Business errors use the EPCD `(domain, value)` identity, not `abix_status`.
- String/span returns are outside v0.5.x; use parameters or handles.
