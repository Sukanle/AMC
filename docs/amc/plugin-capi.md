# AMC plugin C ABI (preview)

```c
#include "SKL/AMC/Plugin/CAPI.h"
```

`libplugin_capi` answers one question before a host calls ABIX's loader:

```text
read .abix / .abix.meta  →  validate the graph  →  abix_module_open / PluginGraph
```

AMC never loads the module. It returns facts and diagnostics; loading, unloading and the transaction belong to ABIX.

## Surface

| Function              | Meaning                                                     |
| --------------------- | ----------------------------------------------------------- |
| `amc_module_open`     | Read an `.abix` (and `.meta` when present); opaque handle   |
| `amc_module_close`    | Release the handle and every borrowed view                  |
| `amc_module_abi_hash` | 16-byte `ABIHash` in `Hash128{lo, hi}` order                |
| `amc_module_build_id` | 16-byte metadata BuildID (zero when absent)                 |
| `amc_module_plugin`   | Borrowed `amc_plugin_view`; `MANIFEST_MISSING` for a leaf   |
| `amc_plugin_check`    | Run the build-time graph rules; report has a copied message |

The ABI follows ABIX's C ABI discipline: opaque handles, `abi_version` + `struct_size` in every options struct, no STL, no exceptions and no C++23 module at the boundary. `amc_status` values 0–12 match ABIX `PluginError`; AMC-specific failures start at 100 so the vocabularies never collide. Strings in a view are owned by the handle and stay valid until `amc_module_close`.

## Build and link

```bash
mcpp build
cc consumer.c -I packages/plugin-capi/include \
   -L target/<host>/<hash>/bin -lplugin_capi
```

`tools/check_capi_header.py` compiles a header-only consumer as strict C11 and C++17 in CI.

## 0.7.0 status

The header and ABI are frozen for 0.7.0, and the C ABI path is LLVM-free:

- the `.abix` reader/hash moved to `read_abix_bytes` / `write_abix_bytes` in `core_core` with no LLVM references;
- `skl.amc.core`'s private file-support layer is now standard C++ (`fopen` / `std::filesystem`); it no longer links LLVM Support;
- `skl.amc.plugin` uses a self-contained SHA-256 instead of `llvm::SHA256`;
- the host LLVM/Clang runtime lives in the opt-in `skl.amc.llvm` package, which only the frontend/backend/compiler/CLI packages depend on.

As a result `libplugin_capi.so` and its `libamc_core.so` / `libamc_plugin.so` dependencies have zero `libLLVM` / `libclang-cpp` entries in `ldd`:

```bash
mcpp build -p skl.amc.plugin-capi
ldd target/*/bin/libplugin_capi.so | grep -ci 'llvm\|clang'   # 0
```

The C ABI remains the only host-facing surface: consumers do not import `skl.amc.*` and are not tied to the toolchain's C++23 module ABI.
