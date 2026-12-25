# AMC metadata C ABI (runtime lookup)

```c
#include "SKL/AMC/Metadata/CAPI.h"
```

`libmetadata_capi` resolves types, layouts and C ABI exports at run time from an `.abix` artifact or from the ABIX Metadata Region embedded in a loaded binary (`.abix.metadata` / `__DATA,__abix_metadata` / `.abix`), and loads native libraries through ABIX's loader (`skl.abix.loader-capi`) with hot reload. The C ABI is the same LLVM-free, STL-free boundary as `SKL/AMC/Plugin/CAPI.h`.

## Surface

| Function                           | Meaning                                                                                         |
| ---------------------------------- | ----------------------------------------------------------------------------------------------- |
| `amc_metadata_open`                | Load an `.abix` or an ELF/Mach-O/PE binary carrying an embedded Metadata Region                 |
| `amc_metadata_open_region`         | Validate and copy a raw Metadata Region from caller memory                                      |
| `amc_metadata_close`               | Release the handle and every borrowed export view                                               |
| `amc_metadata_lookup_export`       | Resolve an export by 128-bit signature hash and optional canonical name                         |
| `amc_metadata_lookup_type`         | Look up a type by 128-bit TypeID (also works on no-names regions)                               |
| `amc_metadata_lookup_type_by_name` | Look up a type by canonical name (fails with `NO_NAMES` on a stripped region)                   |
| `amc_metadata_verify_type`         | Look up a type and verify its size/alignment against the caller's expected layout               |
| `amc_library_open`                 | Load a native library through ABIX's loader and verify its embedded Metadata Region             |
| `amc_library_close`                | Unload the native image and release the metadata handle                                         |
| `amc_library_reload`               | Hot reload: verify the replaced library/metadata, remap and swap                                |
| `amc_library_lookup_export`        | Look up an export in the library metadata, then resolve its native symbol through ABIX's loader |
| `amc_library_resolve_symbol`       | Resolve a raw symbol name through ABIX's loader (no metadata validation)                        |
| `amc_library_metadata`             | Borrow the loaded library's metadata handle for type/layout/export queries                      |

`amc_metadata_lookup_export` takes `amc_metadata_hash128{lo, hi}`. The hash is only an index key: every hash candidate is verified against the region's full canonical signature (and the canonical name when `canonical_name` is non-null and non-empty). Outcomes are:

- `AMC_METADATA_OK` — exactly one full match; `amc_metadata_export` carries the canonical `name`, `symbol`, `function_index`, calling convention and flags;
- `AMC_METADATA_NOT_FOUND` — zero full matches (including a hash collision with a different canonical name); `hash_candidates` and `full_matches` are filled;
- `AMC_METADATA_AMBIGUOUS` — more than one full match; reject it;
- `AMC_METADATA_NO_NAMES` — a canonical name was supplied but the region has no names table;
- other non-zero values are argument, I/O, artifact, region, API-version or internal errors.

`name` and `symbol` point into the handle and stay valid until `amc_metadata_close` or the next lookup on that handle. `symbol` is `NULL` when the region's symbol table has no name for the entry (for example a no-names region), in which case only structural lookup remains possible.

### Types and layout verification

`amc_metadata_lookup_type` / `amc_metadata_lookup_type_by_name` decode one `amc_metadata_type` (`type_id`, `layout_hash`, `name`, `size`, `align`, `kind`, `field_count`). `amc_metadata_verify_type` performs the hash lookup and checks `size`/`align` against the consumer's compile-time facts; a mismatch returns `AMC_METADATA_LAYOUT_MISMATCH` while still filling the observed view so the caller can report the drift. Multiple entries with the same TypeID fail as `AMC_METADATA_AMBIGUOUS`; a stripped (no-names) region is still searchable by TypeID but rejects name lookups with `AMC_METADATA_NO_NAMES`.

### Runtime loader integration

`amc_library_open(path, options, &library)` checks the AMC metadata API version and ABIX loader API version (`AMC_METADATA_ABI_VERSION_MISMATCH` on drift), loads the native image through ABIX's loader C ABI (`skl.abix.loader-capi`), and opens the Metadata Region embedded in that same binary (`amc_metadata_open`). `amc_library_lookup_export` applies the same hash + canonical-identity check to the borrowed metadata, then resolves the entry's `symbol` through the loaded ABIX module and returns the callable pointer. A metadata hit with no matching native symbol returns `AMC_METADATA_SYMBOL_UNAVAILABLE`; `amc_library_resolve_symbol` is the metadata-free raw symbol escape hatch for plugin query entries such as `abix_plugin_query`.

### Hot reload

`amc_library_reload` is a POSIX inode-replacement hot reload: install the new library with an atomic rename (new inode), then reload. The new metadata region is verified first; if the file is corrupt, is not a supported binary, or fails structure/hash/version validation, the call returns the error and the previous image and metadata remain current and callable. On success the old native image is released before the new one is mapped and the metadata handle is swapped. If a valid metadata region cannot be mapped natively, the previous metadata stays current and the previous path is remapped when still loadable; otherwise metadata queries still work and symbol resolution fails closed.

## Build and link

```bash
mcpp build -p skl.amc.metadata-capi
cc consumer.c -I packages/metadata-capi/include \
   -L target/<host>/<hash>/bin -lmetadata_capi
```

`tools/check_capi_header.py` compiles both AMC C ABI headers together as strict C11 and C++17. `libmetadata_capi.so` has no LLVM or Clang entries in `ldd`.

## Producer / consumer loop

`packages/tests/python/interop/consumers_test.py` is the end-to-end proof from the F0 plan:

1. a C++ producer uses `[[amc(expose)]]` / `[[abix(expose, name = "...")]]` without writing `extern "C"`;
2. AMC writes the standard `generated/abix/bridge.cpp`, `metadata.c` and `producer.abix`; the bridge and metadata region compile into the producer library;
3. `amc generate -l cpp|rust|zig` projects the same `.abix`; only C ABI entry points (linker symbol equal to the canonical name) are exposed to consumers, and each language's consumer is compiled and run against the library;
4. a C++ consumer uses `amc_metadata_open` on both the `.abix` and the compiled library, resolves `producer_add` by signature hash + name, and calls the returned symbol through `dlopen`/`dlsym`; it also checks collision/not-found, raw-region, no-names and API-version paths.

The generated metadata region carries the effective symbol table (the same one `.abix` serialization writes), so the C ABI export table can bind each entry to a native symbol even when the in-memory module started with no explicit symbol table.

## Plugin manifests and hot reload

`amc plugin manifest <artifact>` emits a C translation unit defining `abix_plugin_query` **and** embedding the artifact's ABIX Metadata Region (including the C ABI export table v1) in the platform metadata section. A published plugin therefore carries its metadata table next to the native wrapper code; no separate metadata file is needed at load time. `packages/tests/python/interop/runtime_test.py` compiles that manifest as strict C11 together with the generated bridge into a shared library and exercises the full F3 loop against it:

1. `amc_library_open` validates the API versions and loads the embedded region;
2. `amc_metadata_lookup_type` / `lookup_type_by_name` / `verify_type` check the type layout (a mismatched expected size returns `LAYOUT_MISMATCH`);
3. `amc_library_lookup_export` resolves `producer_add` by signature hash + canonical name and calls the native pointer; a wrong signature or name is `NOT_FOUND`, a missing raw symbol is `NOT_FOUND`;
4. `amc_library_resolve_symbol` finds `abix_plugin_query` and the returned manifest reports the plugin name, version and host dependency;
5. an atomic-rename replacement + `amc_library_reload` switches to the new implementation, while reloading a corrupt image fails and keeps the previous image and metadata callable.

## 0.7.0 status

F3 is complete on the AMC side: hash-indexed export/type lookup with full identity checks, ABIX loader integration (`skl.abix.loader-capi`), plugin manifest metadata embedding and hot reload are implemented and covered by `interop/consumers_test.py` and `interop/runtime_test.py`. ABIX's own upstream loader package remains free to depend on the same kind 13 export table and `amc_library_*` C ABI.
