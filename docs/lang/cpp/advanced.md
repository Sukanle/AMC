# C++ advanced topics

<p align="center">
  <a href="advanced_zh.md">中文</a> · English
</p>

Projection details, the header-only interface layer and the implementation layout.

## Interface layer

The C++ interface layer is header-only and lives in [`SKL/ABIX/Interface/`](https://github.com/Sukanle/ABIX/tree/main/include/SKL/ABIX/Interface):

- `Contract.h`: `InterfaceId`, `method_signature`, `interface_id`, `InterfaceMethod` and `InterfaceImplementation`.
- `Proxy.h`: `UniqueInterfaceProxy<Traits>`; a generated or hand-written proxy gives `shape.area()`.
- `Catalog.h` / `Ref.h`: in-process registration and one-time resolution.
- `Module.h` / `ModuleCatalog.h` / `Lease.h` / `Discovery.h`: dynamic module manifests and leases.
- `Owner.h` / `CABI/OwnerLease.h`: cross-module ownership and the canonical owner/lease C ABI.
- `Declaration.h`: declaration sugar (`SKL_ABIX_INTERFACE_DECLARE`) and version packing helpers.

A provider keeps its classes, virtual functions and layout. The adapter is the only bridge, and the interface never feeds `TypeID` / `LayoutHash` / `ABIHash`.

## Implementation layout

The provider is split by concern so the Clang frontend and the emitter backend stay maintainable:

| Path                                                  | Responsibility                                     |
| ----------------------------------------------------- | -------------------------------------------------- |
| `packages/frontend/modules/frontend_cpp_cpp_api.cppm` | public frontend entry (`run_frontend`)             |
| `packages/backend/modules/backend_cpp_cpp_api.cppm`   | public backend entry (`run_backend`)               |
| `packages/impl/modules/`                              | `Native`, `Extractor`, `ThunkEmitter` declarations |
| `packages/impl/src/`                                  | Clang visitor and thunk implementation             |
| `packages/impl/modules/`                              | emitter declarations                               |
| `packages/impl/src/`                                  | projection/interface/handle/error/check emitters   |
| `CodeIn/Cpp/Prologue.hpp`                             | runtime-loaded generated prologue                  |

`Extractor` is a non-owning Clang visitor; `ThunkEmitter` is a non-owning operation object. The C++ backend entry only loads the artifact, applies lowering and calls the emitters. Private partitions are exported by `skl.amc.impl` only, never by a package primary.

## Generated projection details

```bash
amc generate build/package.abix -l cpp -o gen/
```

`amc_generated.hpp` contains layout-compatible C++ types and typedefs, ABI constants, ownership and error-boundary helpers, and metadata-region accessors. For an interface contract it also emits `k<Name>Interface`, `k<Name>Version`, the `<Name>_<method>_fn` typedefs, a `Traits` struct with a typed zero-based `Slots` table and expected signatures, and, when every method takes the object handle first, an `UniqueInterfaceProxy`-derived proxy.

Every projection is nested under `skl::amc::generated::<package>`, where `<package>` is the sanitized `[package].name` from `.abic.toml`. The package namespace is `inline`, so a single artifact keeps the historical `skl::amc::generated::Foo` spelling, while two artifacts that both define `Foo` can be included in one translation unit:

```cpp
#include "a/amc_generated.hpp"   // skl::amc::generated::pkg_a::Foo_ABIX
#include "b/amc_generated.hpp"   // skl::amc::generated::pkg_b::Foo_ABIX
static_assert(skl::amc::generated::pkg_a::Foo_ABIX::size == 16);
```

The same package namespace is applied to the generated Lua/Aue contract header.

`amc_abi_check.hpp` is the compile-time layout check. Include it after the native declarations it names:

```cpp
#include "demo_api.hpp"
#include "amc_abi_check.hpp"
```

It asserts `sizeof`, `alignof`, per-field `offsetof` and per-field width. Bit-fields and implicitly named types are skipped because `offsetof` / `sizeof` are not defined for them. A non-standard-layout record, or a record with a private/protected non-static member, keeps only the `sizeof`/`alignof` assertions: `offsetof` is conditionally-supported there and the member name is not accessible.

## C++ overloads

`symbols` selects source entities, not individual ABI entries: listing `f` imports every overload of `f`. Each entry keeps the source name for diagnostics and records the Clang-mangled linker symbol separately. This covers ordinary overloads (`f(int)` vs `f(double)`) and call-shape variants (`f(int)` vs `f(int, ...)`, different calling conventions or `this`).

The Rust and Zig projections use the logical name when it is unique and a stable `name_<identity>` form when it is shared, and bind the raw entry through the recorded symbol (`#[link_name = "..."]` in Rust, an `extern fn` symbol in Zig). The C++ projection consumes the native declarations directly. The logical `signature` remains the ABIX-compatible method signature; the call-shape variant is carried by `function_identity` and the call-ABI record.

## Limits and notes

- C++ STL types must not cross the boundary raw; declare a `[[view]]`, `[[instantiate]]` or `[[expose]]` mapping, or use an ABIX-STD contract.
- The recorded ABI is target-specific. Use the same target, compiler ABI and calling convention on both sides.
- The interface layer does not require inheritance or virtual functions; a plain `struct` works.
- The generated C++ header targets C++17.
- An overload set is only projectable when every entry has a distinct linker symbol. The C++ frontend records the mangled symbol; a hand-written artifact must set `Function::symbol` instead of relying on the source name.
- The Clang frontend requires LLVM / Clang development libraries; the Rust and Zig providers do not.
