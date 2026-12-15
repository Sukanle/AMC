# C++ ABI policy for the artifact layer

<p align="center">
  English · <a href="cpp-abi-policy_zh.md">中文</a>
</p>

Status: **active since v0.4**. This page defines the binary contract that `-DAMC_ARTIFACT_SHARED=ON` exposes, and the review rules that keep it stable.

## Scope

The policy covers the six artifact-layer targets:

| Target             | Installed name           | CMake target    |
| ------------------ | ------------------------ | --------------- |
| `libabix-format`   | `libabix-format.a/.so`   | `AMC::format`   |
| `libabix-abi`      | `libabix-abi.a/.so`      | `AMC::abi`      |
| `libabix-metadata` | `libabix-metadata.a/.so` | `AMC::metadata` |
| `libabix-tools`    | `libabix-tools.a/.so`    | `AMC::tools`    |
| `amc-platform`     | `libamc-platform.a/.so`  | `AMC::platform` |
| `amc-io`           | `libamc-io.a/.so`        | `AMC::io`       |

It does **not** cover the stable wire formats (`.abix`, `.semantic`, `.lowering`, metadata regions), which have their own versioning and are documented in [abi-metadata.md](abi-metadata.md). Those formats are serialized primitive records and are never derived from in-memory C++ layouts.

## Two build modes, two contracts

### Default: static archives

`AMC_ARTIFACT_SHARED=OFF` is the default and the only mode the provider modules, generated consumers and interop fixtures assume. The contract is "headers plus an archive": every consumer recompiles against the headers it was given and links the archive by path. There is no runtime loader requirement, no SONAME and no ABI promise beyond "this combination was built together".

In this mode `SKL_AMC_API` is a no-op in practice: on ELF it expands to `visibility("default")`, which changes nothing without `-fvisibility=hidden`, and on Windows it expands to nothing because `SKL_AMC_SHARED` is not defined. Visibility stays at the compiler default.

### Opt-in: versioned shared libraries

`AMC_ARTIFACT_SHARED=ON` builds the same targets as shared libraries:

- `C_VISIBILITY_PRESET` / `CXX_VISIBILITY_PRESET` = `hidden`;
- `VISIBILITY_INLINES_HIDDEN` = `ON`;
- `VERSION` = `PROJECT_VERSION` (`0.5.0`), `SOVERSION` = `0.5`;
- `SKL_AMC_SHARED` is propagated to consumers, `SKL_AMC_EXPORTS` is private;
- `INSTALL_RPATH` is `$ORIGIN` for the libraries and `$ORIGIN/../lib` for the installed tools.

Only declarations annotated with `SKL_AMC_API` are exported. Everything else, including the embedded `ljson` C library, stays hidden, so the dynamic symbol table is the _reviewable_ ABI surface.

## Toolchain lockstep

`SKL_AMC_ABI_VERSION` tracks the AMC minor series; it does **not** describe the toolchain that produced the library. The exported surface still exposes C++ types: `std::string`, `std::vector`, `std::unordered_map`, `std::mutex` and the class layouts built on them appear in signatures and members, and inline functions are compiled into the consumer.

Consequently the shared build is a _same-toolchain_ ABI, not a portable prebuilt-library ABI. Library and consumer must agree on:

- compiler family and version (GCC vs Clang, and the major version);
- standard library and version (libstdc++ vs libc++);
- `_GLIBCXX_USE_CXX11_ABI` (the `[abi:cxx11]` mangling tag);
- exception and RTTI mode (`-fno-exceptions` / `-fno-rtti` change layouts and which personality routines cross the boundary);
- target triple and the C++ runtime symbols the linker sees.

The ABI number cannot detect a mismatch: two builds can agree on `500000` and still disagree on `std::string`. A `_GLIBCXX_USE_CXX11_ABI` mismatch usually fails at link time because it is part of the mangled name, but that is a convenience, not a guarantee — a `std::string` member inside an exported struct, or an inline function compiled into the consumer, can cross the boundary silently.

Rules:

- within one toolchain, replacing the shared library is supported and is the intended upgrade path;
- across toolchains, rebuild the library and every consumer from the same headers; never mix prebuilt artifacts from different toolchains;
- a distribution that must ship a prebuilt drop-in ABI needs a C ABI facade (opaque handles, no STL types, explicit sizes and ownership). AMC does not provide one today; `abix_lease_api` and the ABIX runtime C ABI are the model to follow if one is added.

The `SOVERSION` / `SKL_AMC_ABI_VERSION` check therefore answers "did AMC's own contract change", not "is this binary compatible with my toolchain".

## Versioning

Two numbers move together:

| Number                | Source                                        | Meaning                                                         |
| --------------------- | --------------------------------------------- | --------------------------------------------------------------- |
| `SKL_AMC_ABI_VERSION` | `packages/macros/include/SKL/AMC/Macros.h`    | numeric C++ ABI generation, reported by `skl_amc_abi_version()` |
| `SOVERSION`           | `PROJECT_VERSION_MAJOR.PROJECT_VERSION_MINOR` | SONAME suffix, e.g. `libabix-format.so.0.5`                     |

While the project is pre-1.0 the ABI is stable **within one minor version**. `0.5.0` and `0.5.4` are ABI-compatible; `0.6.0` may not be. This mirrors the existing `SameMinorVersion` compatibility of `AMCConfigVersion.cmake`.

The number uses the shared packed scheme from `SKL/ABIX/Util/Version.h` (`major * 10'000'000 + minor * 100'000 + patch`) with the patch digit fixed at 0, so `SKL_AMC_ABI_VERSION` is `500000` for the whole 0.5 series. A deliberate ABI change bumps the minor version, which moves both the ABI number and `SOVERSION`.

A consumer that ships its own copy of the headers can verify at startup:

```cpp
import skl.amc.core;   // skl_amc_abi_version()

if (skl::amc::skl_amc_abi_version() != SKL_AMC_ABI_VERSION) {   // macro: skl.amc.macros
    // headers and shared library come from different ABI generations
}
```

## What may change without an ABI bump

Within a minor release (patch releases), all of the following are allowed:

- fixing behaviour of an existing declaration without changing its signature, layout or meaning;
- adding a new translation unit, or moving a definition between libraries in a way that keeps every exported symbol in the same SONAME;
- adding non-exported (hidden) internals;
- documentation, diagnostics text that is not part of a stable machine format.

## What requires an ABI bump

Any of these requires bumping `SKL_AMC_ABI_VERSION` and the minor version, and updating the golden export list:

- adding, removing or renaming an exported symbol, including changing an overload set;
- changing a parameter or return type, a default argument that is part of the mangled name, `noexcept`, or a calling convention;
- changing the layout of an exported class or struct (data members, base classes, virtual functions, `alignas`), including the STL members exposed by `skl::amc::Json`, `skl::amc::support::LeaseRegistry` and `skl::amc::MaterializedModule`;
- changing an exported enum's enumerators or underlying type;
- removing `SKL_AMC_API` from, or adding it to, an existing declaration;
- changing the `SOVERSION` derivation.

## Export rules

1. A declaration reachable from a public header of the six targets must carry `SKL_AMC_API` if it is defined out of line.
2. `inline`, `constexpr`, templates and header-only helpers stay unannotated; consumers instantiate them locally.
3. Classes with out-of-line members annotate the class, not each member (`class SKL_AMC_API Json`). This exports the type's vtable and typeinfo too.
4. Third-party C code (`src/ljson`) is never annotated. It stays hidden.
5. Internal layers (`amc-util`, `amc-lang`, `amc-pass`, `amc-compilation`, CLI, Tool, Frontend, Backend) are implementation libraries and are not part of the shared contract.

## Dependency direction

A shared build makes cycles that static archives hide fatal. The artifact layer must stay acyclic in the direction

```text
io ──► format ──► abi ──► metadata ──► tools
        ▲
     platform
```

`format` may not call into `abi` or `metadata`. This is why `change_kind_name` lives in `packages/core/src/ir_changekind.cpp` on the format side even though its enum is declared in `IR/Verify.h`: `Diagnostics/Verify.cpp` renders change kinds, and diagnostics sits below the ABI library.

## Enforcement

| Gate                     | What it checks                                                                  |
| ------------------------ | ------------------------------------------------------------------------------- |
| `amc-version-test`       | packing round-trip plus the runtime version/ABI accessors                       |
| `amc-abi-export-test`    | the dynamic symbol set matches `packages/tests/python/abi/exported_symbols.txt` |
| `amc-boundary-contracts` | module dependency direction is unchanged                                        |
| `ctest`                  | both build modes keep the full suite green                                      |

`amc-abi-export-test` only runs when shared libraries are present; a static build reports `SKIP`. After an intentional ABI change, regenerate the snapshot:

```sh
python3 packages/tests/python/abi/export_surface_test.py build/Shared --update
```

## Windows

`SKL_AMC_API` maps to `__declspec(dllexport)`/`__declspec(dllimport)` when `SKL_AMC_SHARED` is defined and to nothing otherwise. The installed DLLs land in `bin/` next to the tools, so no RPATH equivalent is required. A DLL build has not been validated on Windows yet; the policy above still applies.
