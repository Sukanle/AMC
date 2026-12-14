# Lease runtime and generated guards

<p align="center">
  <a href="lease-runtime_zh.md">中文</a> · English
</p>

## Status

| Layer                | Location                                     | Status     |
| -------------------- | -------------------------------------------- | ---------- |
| ABIX lease C ABI     | `SKL/ABIX/CABI/OwnerLease.h`                 | ABIX v0.6  |
| Host runtime         | `SKL/AMC/Support/LeaseRegistry.h`            | AMC v0.4.0 |
| Generated C++ guard  | `LeaseGuard<OwnerOf*>` in the C++ projection | AMC v0.4.0 |
| Generated Rust guard | `LeaseGuard<O>` in `amc_generated.rs`        | AMC v0.4.0 |

## Two layers, one lifecycle

The lease path has two layers that are deliberately separate:

```text
Host runtime (AMC)                         Consumer wrapper
┌─────────────────────────────┐            ┌──────────────────────────────┐
│ skl::amc::support::         │            │ LeaseGuard<OwnerOf*>         │
│ LeaseRegistry               │            │                              │
│                             │            │ acquire(api, registry, m)    │
│ registry_create/destroy     │abix_lease  │ create() -> owner            │
│ acquire/release             │_api        │ Drop: destroy -> release     │
│ module table / draining     │            │                              │
└─────────────────────────────┘            └──────────────────────────────┘
```

- `LeaseRegistry` is the Host: it owns the registry, the module table, the lease count and the `abix_lease_api` function table.
- `LeaseGuard` is the consumer policy: it holds the owner handle, the registry handle and the lease token, and enforces `acquire -> create -> destroy -> release`.
- In the Rust projection, generated owner handles are split by typestate: `BorrowedOwnerOf*` is borrowed and never destroys; `OwnerOf*` proves ownership but dropping it bare leaks; `LeaseGuard<OwnerOf*>` owns the handle and calls `destroy_handle` before releasing the lease. API-07's dangling-destroy path is therefore not expressible through the safe guard, and `LeaseGuard<BorrowedOwnerOf*>` does not type-check.

The guard does not implement a registry, and the runtime does not know any generated owner type. The only shared contract is the ABIX C ABI.

## Host runtime

```cpp
#include "SKL/AMC/Support/LeaseRegistry.h"

skl::amc::support::LeaseRegistry host;
abix_lease_api api = host.make_api();

abix_lease_registry *registry = nullptr;
if (host.create_registry(&registry) != ABIX_SUCCESS) return 1;

skl::abix::poly::ModuleControl control;
control.name = "demo";
if (host.register_module(control) != ABIX_SUCCESS) return 2;

// Tell the provider which module instance owns its handles.
amc_module_set_instance(control.id);
```

`unregister_module` starts draining and returns `ABIX_ERROR_BUSY` while a lease is live. The module is not unloaded until every guard has released its lease.

The Host never runs the ABIX pin/unpin hook while holding a Host lock. A module initializer or destructor invoked by `dlopen`/`dlclose` may therefore call back into `acquire`, `release` or `find_module`; a re-entrant `acquire` fails closed with `ABIX_ERROR_UNLOADING` instead of deadlocking. The ABIX module table tracks a reservation for each in-flight acquire and snapshot, and `unregister_module` reports `ABIX_ERROR_BUSY` while any reservation or module lease remains. A `find_module` snapshot is the safe way to read a registration: it holds a reservation and keeps the caller's `ModuleControl` alive until it is dropped.

## State machine

The module lifecycle is a four-state machine plus an independent pin substate. `ModuleControl` is caller-owned; `ModuleTable` owns the registration and the in-flight reservations.

```text
state:      loading ──activate──▶ active ──begin_unload──▶ draining ──idle──▶ unloaded
pin state:  idle ──pin──▶ pinning ──ok──▶ pinned ──last release──▶ unpinning ──unpin──▶ idle
                                    └──fail──▶ failed
```

| State      | Event                                     | Result                                                        |
| ---------- | ----------------------------------------- | ------------------------------------------------------------- |
| `loading`  | `try_acquire_lease`                       | reject; no pin, no lease                                      |
| `loading`  | `activate_module`                         | `loading -> active`                                           |
| `loading`  | `begin_unload`                            | reject                                                        |
| `active`   | `try_acquire_lease`, `pin_status = idle`  | `0 -> 1`; run `pin`, then `pin_status = pinned`, `leases = 1` |
| `active`   | `try_acquire_lease`, `leases > 0`         | `n -> n+1`; no second pin                                     |
| `active`   | `try_acquire_lease`, pinning/unpinning    | fail closed; no new lease                                     |
| `active`   | `try_acquire_lease`, `pin_status=failed`  | fail closed (sticky)                                          |
| `active`   | `release_lease`, `leases > 1`             | `n -> n-1`; no unpin                                          |
| `active`   | `release_lease`, `leases == 1`            | `1 -> 0`; `unpinning`, run `unpin`, `pin_status = idle`       |
| `active`   | `release_lease`, `leases == 0`            | reject (underflow); count stays at 0                          |
| `active`   | `begin_unload`                            | `active -> draining`                                          |
| `active`   | `wait_for_idle`                           | true only when no lease and no pin/unpin hook is running      |
| `draining` | `try_acquire_lease`                       | reject; existing leases may still release                     |
| `draining` | `release_lease`                           | release normally; the last release still unpins               |
| `draining` | `unregister_module`, no lease/reservation | `ok`; `draining -> unloaded`, entry erased                    |
| `draining` | `unregister_module`, lease/reservation    | `busy`; stay draining, caller retries                         |
| `draining` | `begin_unload`                            | idempotent `ok`                                               |
| `unloaded` | `try_acquire_lease`                       | reject                                                        |
| `unloaded` | `begin_unload` / `mark_unloaded`          | idempotent                                                    |

`ModuleTable::reserve` adds an in-flight reference. An unregister reports `busy` while a reservation or snapshot is alive even when `leases == 0`, so a lookup-then-acquire window cannot be mistaken for a quiescent module.

## Memory ordering

The atomics are deliberately not `seq_cst`. The rule is:

- **mutex-protected transitions** use `relaxed` reads/writes inside `ModuleWaitState::mutex`; the mutex already provides the ordering;
- **publication stores** that a lock-free reader can observe are `release`;
- **lock-free readers** are `acquire`;
- `state` transitions use `acq_rel` compare-exchange and a release store when the final `unloaded` value is published.

| Atomic       | Operation                                            | Order     | Reason                                                                 |
| ------------ | ---------------------------------------------------- | --------- | ---------------------------------------------------------------------- |
| `state`      | `activate_module` / `begin_unload` CAS               | `acq_rel` | Acquire the previous state, release the transition to readers.         |
| `state`      | `module_state` load                                  | `acquire` | Pair with the transition store and see the state it published.         |
| `state`      | `mark_unloaded` store                                | `release` | Publish the final state after all unload-side effects.                 |
| `leases`     | `fetch_add` / store inside `wait.mutex`              | `release` | Update the count and publish it to a lock-free idle/count reader.      |
| `leases`     | load inside `wait.mutex`                             | `relaxed` | The mutex serializes compound transitions; no independent publication. |
| `leases`     | `module_lease_count` / `wait_state_is_idle` load     | `acquire` | Pair with the release count store; read the exact count.               |
| `pin_status` | `pinning` / `pinned` / `unpinning` / `idle` / failed | `release` | Publish the hook transition and the lease count ordered before it.     |
| `pin_status` | loads inside `wait.mutex`                            | `relaxed` | Mutex serializes the transition; no lock-free reader here.             |
| `pin_status` | `module_is_idle` / `wait_state_is_idle` load         | `acquire` | Pair with the release pin store.                                       |

The critical pair is the `0 <-> 1` transition. The writer publishes `leases` before `pin_status`, and the idle reader loads `pin_status` first. Seeing `pinned` or `idle` with an acquire load therefore also sees the matching lease count. Relaxed stores on both variables would allow a weakly ordered CPU to make the pin state visible before the count, which is exactly the "zero leases while the pin hook is still running" bug the state machine exists to prevent.

`ModuleTable` and `LeaseRegistry` use a plain `std::mutex`; their cross-thread publication is the mutex unlock/lock pair, not an atomic.

## ABIX C/freestanding profile

AMC can build the ABIX runtime with `ABIX_RUNTIME_PROFILE=c`:

```bash
cmake -S . -B build/cprofile -G Ninja \
  -DAMC_ABIX_RUNTIME_PROFILE=c \
  -DAMC_BUILD_TESTS=ON \
  -DAMC_BUILD_BENCHMARKS=OFF
```

When AMC fetches ABIX, the option is forwarded as `ABIX_RUNTIME_PROFILE`. When ABIX is an installed package, the package must already have been built with the same profile. AMC also defines `SKL_ABIX_PROFILE_C=1` for its own targets, because `ModuleControl` stores a pointer to its runtime wait state: every translation unit that constructs or manipulates the control must agree on the wait-state layout.

`packages/tests/python/corpus/freestanding_generated_test.py` is the consumer gate:

- it builds a small artifact and generates the C++ projection;
- it compiles the generated header plus a lease/module smoke with `-ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdlib++`;
- it links the C-profile `libabix-runtime-rcu` / `libabix-runtime-pool` and runs the smoke;
- it prints `size` for the resulting executable.

Run it from a normal checkout with:

```bash
python3 tools/run_c_profile.py
```

The runtime DSO still requires C++ TLS destructor support because the RCU reader slot is `thread_local`; the profile removes STL types from the public headers, not the TLS ABI requirement. ABIX's own smoke and size report are documented in [ABIX runtime profile](https://github.com/Sukanle/ABIX/blob/main/docs/abix/api.md#runtime-profile-abix_runtime_profilec).

## Generated C++ guard

```cpp
using Guard = skl::amc::generated::LeaseGuard<skl::amc::generated::OwnerOfWidget>;

auto guard = Guard::acquire(&api, registry, control.id, [] {
    return skl::amc::generated::OwnerOfWidget(widget_make(7));
});
if (!guard) return 3;
```

The guard is move-only. Dropping it calls the owner's destroy entry and then `api.release(host_context, registry, lease)`.

`LeaseGuard::adopt` takes an already-acquired lease and an owner handle when the Host has performed `acquire` itself.

## Generated Rust guard

```rust
let guard = LeaseGuard::<OwnerOfWidget>::acquire(api, registry, module, || {
    OwnerOfWidget::from_raw(widget_make(7))
})
.expect("lease guard");
```

The generated guard:

- rejects a null API, an unsupported `abi_version`, a short `struct_size` and missing `acquire`/`release` entries;
- releases the lease if `create` returns `None`;
- destroys the owner before releasing the lease in `Drop`;
- is move-only and does not implement `Clone`.

## Failure and lifetime rules

- `acquire` must happen before `create`; there is no create/acquire window.
- If creation fails, release the lease immediately.
- `destroy` runs before `release`.
- `registry_destroy` returns `ABIX_ERROR_BUSY` while leases are live.
- `unregister_module` returns `ABIX_ERROR_BUSY` while leases are live.
- A duplicate release of the same token is a no-op.
- `api`, `registry` and `host_context` must outlive every guard created from them.

## Declarations and metadata

The C++ guard uses ABIX's `CABI/OwnerLease.h` directly. The Rust projection emits a `#[repr(C)] abix_lease_api` declaration, but its size, alignment, field offsets and status values come from `ABIX_LEASE_API_JSON` when the ABIX package or checkout provides it; the ABIX 0.6.0 values remain the fallback. [ABI metadata and shared declarations](abi-metadata.md) describes the single-source model.

## Tests

- `tests/unit/lease_interleaving_test.cpp`: the state x event table above, plus a cooperative exhaustive interleaver. It replays all 756,756 orderings of a 3-thread x 5-event module program and all 34,650 orderings of a 3-thread x 4-event registry program against the real `ModuleControl` / `ModuleTable` / `LeaseRegistry` code. The interleaver checks the lease count, idle predicate, pin/unpin balance and the draining/unloading invariants after every step.
- `tests/unit/lease_host_test.cpp`: real threads through blocking pin/unpin hooks, busy unregister, registry CLOSING during a pin, failed-pin fan-out and snapshot reservations.
- `tests/interop/lease/lease_test.py`: Host registry lifecycle, draining, duplicate release, concurrency and C++/Rust/Zig consumers.
- `packages/tests/python/providers/rust/box_adapt_test.py`: generated C++ `LeaseGuard` and Rust `LeaseGuard` against a real Rust provider (`acquire`, create failure, adopt, module-instance check, destroy then release, invalid API rejection).

ThreadSanitizer gate:

```bash
python3 tools/run_tsan_lease.py
```

It configures a separate `build/Tsan` with `-DAMC_TSAN=ON` and builds only `amc-lease-interleaving-test` and `amc-lease-host-tsan-test`, so Clang/LLVM is not instrumented. The CI Linux job runs the same script.

## Boundaries

- `Support/LeaseRegistry` depends on ABIX `Lease.h` / `CABI/OwnerLease.h`; it does not depend on a frontend, backend or CLI command.
- Generated guards depend only on the ABIX C ABI, not on AMC's runtime type, so a consumer can supply another Host implementation.
