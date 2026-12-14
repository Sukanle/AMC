# Python and JavaScript guest paths (WAMC-16)

<p align="center">
  <a href="python-js-paths_zh.md">中文</a> · English
</p>

Status: evaluation report for v0.6.0. This is **not** a promise of an official Python or JavaScript guest runtime.

## Scope

AMC already generates a runtime-agnostic host bridge and a Rust/C/AssemblyScript guest SDK. This report evaluates the two remaining language families that users commonly ask for:

- Python through a WASM runtime (Pyodide, MicroPython, RustPython, ...);
- JavaScript through a WASM runtime (QuickJS, Javy, ...), or a native sidecar.

The constraints are fixed:

- the contract remains `abix.wasmcontract/1` with `wasm_contract_id` as the load gate;
- the guest uses the same `env.amc_wasm_call` import and canonical region;
- AMC does not bundle or sandbox a runtime;
- Python/JS stay WASM guests or host-side/sidecar integrations, never new ABIX native providers.

## Candidate paths

### Python

| Path           | Model                    | Strengths                                                         | Costs                                                                          |
| -------------- | ------------------------ | ----------------------------------------------------------------- | ------------------------------------------------------------------------------ |
| Pyodide        | CPython compiled to WASM | full CPython, large stdlib, wheels/C extensions, familiar tooling | large download (tens of MB), slow cold start, memory pressure, JS glue for FFI |
| MicroPython    | small Python subset      | small image, fast start, easy embedding                           | limited stdlib, fewer C modules, custom bridge module needed                   |
| RustPython     | Rust implementation      | no CPython ABI, easier to embed in Rust hosts                     | Python coverage is partial; performance and ecosystem gaps                     |
| Native sidecar | separate process         | full Python ecosystem and native wheels                           | no WASM sandbox, lifecycle/IPC/security cost                                   |

Pyodide is the best fit for tooling and CPU-heavy scripts; MicroPython and RustPython fit small event handlers. None of them is a drop-in replacement for the generated Rust/C guest SDK.

### JavaScript

| Path              | Model                   | Strengths                                        | Costs                                                 |
| ----------------- | ----------------------- | ------------------------------------------------ | ----------------------------------------------------- |
| QuickJS           | small C interpreter     | small image, ES2020, simple C API, good for mods | no Node APIs, FFI must be exposed as native functions |
| Javy              | QuickJS-based toolchain | JS-to-WASM pipeline, plugin-oriented             | narrower runtime surface, toolchain coupling          |
| Node.js/Deno host | host-side JS            | full ecosystem                                   | not a WASM guest; cannot run inside the guest sandbox |
| Native sidecar    | separate process        | full npm/Node ecosystem                          | no WASM sandbox, IPC/lifecycle/security cost          |

QuickJS is the most plausible embedded JS guest. The existing TypeScript `.d.ts` + `amc_wasm.js` helper is host-side and does not change this conclusion.

## Integration model

All candidates need the same three bridge imports:

```text
env.amc_wasm_call(func_id, in_ptr, in_len, out_ptr, out_cap, out_len_ptr, err_ptr) -> i32
env.amc_wasm_release(handle) -> i32
env.amc_wasm_capability(name_ptr, name_len) -> i32
```

The runtime exposes them to the guest language:

- Pyodide: a small JS/Python shim that copies bytes into Python `bytes` and converts EPCD errors;
- MicroPython: a C module or native function table;
- QuickJS: `JS_NewCFunction` wrappers around the host bridge;
- Javy: the generated host imports.

The canonical codec remains the same. A language SDK is a convenience layer; the wire format and contract id do not change.

## Evaluation matrix

| Criterion           | Pyodide         | MicroPython | RustPython | QuickJS    | Javy         | Sidecar       |
| ------------------- | --------------- | ----------- | ---------- | ---------- | ------------ | ------------- |
| Guest sandbox       | yes             | yes         | yes        | yes        | yes          | no            |
| Image size          | very large      | small       | medium     | small      | small        | n/a           |
| Cold start          | high            | low         | medium     | low        | low          | process start |
| Python coverage     | full            | subset      | partial    | n/a        | n/a          | full          |
| JS coverage         | n/a             | n/a         | n/a        | ES2020     | ES2020       | full Node     |
| Native/C extensions | wheels          | limited     | limited    | C API      | limited      | full          |
| Bridge FFI          | JS glue         | C module    | Rust FFI   | C API      | host imports | RPC           |
| Async/event loop    | browser/JS loop | small loop  | Rust async | event loop | event loop   | host          |
| Toolchain maturity  | high            | medium      | medium     | high       | medium       | high          |
| Fits small mods     | poor            | good        | medium     | good       | good         | poor          |
| Recommended default | no              | optional    | optional   | optional   | optional     | no            |

## Decision

For v0.6.0:

- do **not** ship a Python or JavaScript guest runtime;
- keep Python/JS as external runtimes or host-side/sidecar integrations;
- keep `wasm_contract_id`, the bridge imports and EPCD unchanged;
- publish this comparison instead of implying official language support.

If a host wants one runtime, prefer:

- **QuickJS** for small JS event handlers and mod scripts;
- **MicroPython** for small Python handlers;
- **Pyodide** only for tooling/offline generation, not per-mod hot paths;
- a **sidecar** when the full Python/JS ecosystem is required and the host accepts the loss of WASM sandboxing.

## Follow-up experiments

1. Build a QuickJS bridge adapter and run the `safe` fixture end to end.
2. Measure Pyodide cold start and memory for a small event handler.
3. Compare MicroPython and RustPython on the same canonical codec.
4. Document the exact host API for each runtime; do not add a new ABIX type system for Python/JS.
