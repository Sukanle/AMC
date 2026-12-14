# L3 Adaptation Examples

<p align="center">
  <a href="l3-adaptation_zh.md">中文</a> · English
</p>

L3 is the explicit adaptation layer: the producer/library owns semantics that cannot be inferred from a plain C ABI. AMC records those rules as contracts and the generated bindings expose them without guessing.

## Patterns

| L3 concern              | Contract                                                        |
| ----------------------- | --------------------------------------------------------------- |
| owner handle            | `[[owned]]` + `[[contract]]`                                    |
| borrowed return         | `[[contract]]` with `returns = "borrowed"`                      |
| callback                | ABIX-STD callback type or an explicit function-pointer contract |
| named errors            | `[[error-set]]` + `[[error]]`                                   |
| handle-shaped interface | `[[interface]]` + `[[implements]]`                              |
| native STL parameter    | `[[adapt]]`                                                     |

## Example: M7 fixture

`packages/tests/python/interop/m7/` is a self-contained L3 example with one native library and one `.abix` contract:

- `l3_session_create` / `l3_session_destroy` are recorded as `[[owned]]`;
- `l3_session_div` has a named `M7Errors` error set and a typed `Result`;
- `l3_session_subscribe` passes a caller-owned callback;
- `L3SessionOps` binds `l3_session_get` / `l3_session_set` as a handle-shaped interface;
- C++, Rust and Zig consumers use the same native library and the same `m7.abix`.

Run it directly:

```bash
python3 packages/tests/python/interop/m7/m7_test.py target/*/bin/cli .
```

The script also covers negative cases:

- target mismatch is rejected by `amc target`;
- a stale `.lowering` sidecar is rejected by `amc generate`;
- a native header with a different layout is rejected by the generated ABI check at compile time;
- interface version mismatch is rejected at bind time;
- cross-artifact interface version drift is reported by `amc verify`;
- the generated proxy releases its `InterfaceLease` on drop/deinit.

## Example: real projects

`packages/tests/python/interop/opencv/` wraps OpenCV's C++ API in a thin shim, declares the contract, and drives it from a `#![deny(unsafe_code)]` Rust consumer through the AMC-generated safe facade. The consumer never sees OpenCV's C++ classes, templates or STL layout; it sees only the recorded contracts.

`packages/tests/python/killer/` is the broader story: one zlib provider, one `.abix` artifact and C++/Rust/Zig/Lua consumers, plus the failure modes — field-width drift rejected by the generated `static_assert`, signature drift reported by `amc diff`, and a stale lowering.

## Design rule

L3 never means "infer an adapter from a type name". It means:

1. the user declares the contract;
2. AMC validates that the contract can be represented safely;
3. the backend emits a typed wrapper or rejects generation.

If a type cannot be proven safe, `amc build` / `amc generate` must fail with a diagnostic instead of silently degrading to raw bytes.
