# Component Model and WIT alignment (WAMC-17)

<p align="center">
  <a href="component-model-wit_zh.md">中文</a> · English
</p>

Status: evaluation report for v0.6.0. AMC does **not** adopt the WASM Component Model or WIT as its wire format yet.

## Scope

This report compares:

- the AMC/ABIX WASM profile (`abix.wasmcontract/1`, canonical region, EPCD, handles, events, shared memory, feature mask);
- the WASM Component Model and WIT canonical ABI.

The question is whether AMC can project a `.wasmcontract` to a WIT world without changing `wasm_contract_id`, the bridge semantics or the host API.

## Current AMC model

- one canonical byte region per call/event;
- `u32` offsets and lengths relative to that region;
- UTF-8 strings and copy/shared spans;
- flat POD, nested records, fixed arrays and optionals;
- opaque `u64` handles with bridge-side generation;
- EPCD `{domain, value}` as an out-parameter;
- synchronous `on_event`, plus additive async entries and a task queue;
- feature mask (`copy-in-out`, `shared-memory`, `async-events`, `nested-records`, `wasm64`).

## WIT / Component Model model

WIT describes typed imports and exports. The Component Model canonical ABI handles lowering/lifting:

- scalars, `string`, `list<T>`, `record`, `tuple`, `variant`, `enum`, `option`, `result`, `flags`;
- resources with `own` / `borrow` handles;
- `future` / `stream` for async;
- package/world/version metadata;
- adapter components for core modules.

## Alignment matrix

| AMC concept        | WIT / Component Model            | Alignment                                                                                   |
| ------------------ | -------------------------------- | ------------------------------------------------------------------------------------------- |
| scalar / enum      | scalar / enum                    | good                                                                                        |
| flat record        | `record`                         | good; ownership/encoding differences are small                                              |
| nested record      | `record` nesting                 | good                                                                                        |
| fixed array `T[N]` | `list<T>` or tuple               | partial; WIT lists are dynamic                                                              |
| optional           | `option<T>`                      | good semantically; AMC uses tag/reserved/value bytes                                        |
| UTF-8 string       | `string`                         | partial; WIT lifting/lowering uses pointer/len + realloc, AMC uses a preallocated region    |
| span               | `list<T>`                        | partial; AMC copy/shared spans and u32 region semantics have no direct WIT equivalent       |
| handle             | resource `own`/`borrow`          | partial; AMC exposes opaque `u64` with generation, WIT resources carry own/borrow semantics |
| EPCD error         | `result<T, E>`                   | partial; AMC uses `i32` status + out-param                                                  |
| event              | export function                  | good for a single `on-event`; payload encoding differs                                      |
| async entries      | `future`/`stream`                | partial; AMC task queue and timeout are not WIT primitives                                  |
| shared memory      | no core WIT equivalent           | AMC-specific                                                                                |
| feature mask       | package/world versions           | different gate; AMC uses `wasm_contract_id`                                                 |
| `wasm_contract_id` | component instance/type identity | not interchangeable                                                                         |

## Interop options

### Option A: keep AMC ABI and generate a WIT adapter

Generate a WIT world and a thin component adapter that wraps the core module:

```wit
package amc:wasm-contract;

world guest {
  import amc:host/call;
  export on-event: func(event-id: u32, payload: list<u8>) -> result<_, u32>;
}
```

The adapter owns the canonical region and translates WIT types to the AMC region. The core guest and `wasm_contract_id` stay unchanged. This is the lowest-risk path and can be added later as an output projection.

### Option B: replace the AMC ABI with the WIT canonical ABI

This would remove the bridge's canonical region, EPCD out-parameter and generation table in favor of resources and `result`. It is a breaking redesign of the guest ABI, not an evaluation-only change. It also loses the existing shared-memory and timeout semantics unless they are rebuilt on `future`/`stream` and host extensions.

### Option C: dual profile

Emit both `abix.wasmcontract/1` and a WIT package, and gate the guest on the AMC contract id plus a WIT world version. This is useful for interop experiments but adds a second identity and toolchain to maintain. It should not be the default until the Component Model toolchain is ubiquitous.

## Decision

For v0.6.0:

- keep the AMC canonical ABI as the runtime contract;
- do not replace EPCD, handles, shared spans or the task queue with WIT types;
- treat WIT as a **future projection/adapter**, not the wire format;
- keep `wasm_contract_id` as the load gate; a WIT world name is not a substitute;
- do not advertise Component Model support until a real adapter and conformance tests exist.

## Follow-up experiments

1. Generate a WIT world for the `safe` fixture and wrap the core module with `wasm-tools component new`.
2. Measure the adapter overhead for scalar, record and list calls.
3. Map EPCD to `result<T, E>` and compare error identity across the boundary.
4. Prototype resource `own`/`borrow` against the existing `u64` handle table.
5. Evaluate `future`/`stream` against the current async task queue and timeout model.

## Non-goals

- no Component Model runtime dependency in AMC;
- no WIT-generated native bindings in v0.6.0;
- no change to `.abix` `400000` or `target.pointer_bits = 64`;
- no claim that a WIT world is interchangeable with `wasm_contract_id`.
