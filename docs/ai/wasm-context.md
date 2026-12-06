# WASM context for AI tools

`amc context` and `amc context --format json` include a `wasm` section computed by the same WASM-safe classifier used by `amc generate -l wasm`.

## LLM outline

```bash
amc context fixture.abix
```

The document ends with:

```text
## WASM projection
wasm_contract_id: 0x...:0x...
profile: 100000 contract: 100000 guest_pointer_bits: 32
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
- Use `wasm_contract_id` as the load gate; host ABI, package name and unrelated types are excluded.
- Runtime selection is the host's job. AMC does not bundle WAMR/wasmtime.
- Do not claim native plugins are sandboxed; only the embedded runtime can enforce sandboxing.
- Business errors use the EPCD `(domain, value)` identity, not `abix_status`.
- String/span returns are outside v0.5.x; use parameters or handles.
