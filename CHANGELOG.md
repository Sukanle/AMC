# Changelog

## Unreleased — v0.6.0

### Added

- AMOD-07: one version source. `SKL_AMC_VERSION_*` and every workspace `mcpp.toml` are checked together by `tools/check_version.py` (CI + pre-commit); the provider JSONL schema is now `amc.provider/1`, with `abix.plugin/1` still readable for one release.
- AMOD-01: `.abic` accepts `[plugin]`, `[[requires]]` and `[[provides]]`. Strict semver, known keys only, ABIX capacity limits, `t4` requires a host `BuildID` and rejects `[[adapt]]`, and a capability must be proved by an `[[interface]]` in the same artifact. The policy is distribution data: it never enters `TypeID`, `LayoutHash`, `CALL_ABI` or `ABIHash`.
- AMOD-02: `amc plugin manifest` emits a C translation unit defining `abix_plugin_query`. Requirements are host **module** version ranges; the host artifact proves each required interface, pins `abi_hash`, and supplies the capability `interface_id`. T4 writes its BuildID into `amc_plugin_extension` (`SKL/AMC/Plugin/Extension.h`).
- AMOD-03: `.abix` gains the optional `PLUGIN_POLICY`, `PLUGIN_REQUIREMENTS` and `PLUGIN_CAPABILITIES` sections. They are not marked required, so old readers skip them; `abi_hash` and the canonical encoding ignore them. `amc plugin manifest` reads the section and falls back to `.abix.meta`.
- AMOD-04: `amc plugin check` runs ABIX's load-time plugin graph rules in CI. It checks manifest structure and capacity, dependency existence, host module versions, `abi_hash` pins, interface provability, same-name/different-contract capabilities, cycles, duplicates and `t4` BuildID pinning, and emits `amc.diagnostics/1` with ABIX `PluginError` names as codes (`--search-dir`, `--host`, `--build-id`).
- AMOD-05: `[[implements]].interface_ref = "<artifact>#<Interface>"` binds an adapter to the host's interface contract. The imported record keeps the host's `interface_id`, version and method signatures; a missing interface, a same-name/different-contract interface, an unexported type or a different adapter call shape fails the build. `amc verify -c` resolves the same declarations.
- AMOD-06: `amc bundle` writes a deterministic `.abixbundle` carrying the distributed payload, the `.abix` image and its `.abix.meta`, with separate SHA-256 `artifact_digest`, `image_digest` and `bundle_digest`. `--verify --signature` checks an external `abix.signature/1` digest-binding envelope; AMC never implements the signature algorithm and the host still calls `abix_integrity_provider.verify`. `.abix.meta` gains a `[build]` section.
- AMOD-08: the plugin C ABI header `SKL/AMC/Plugin/CAPI.h` and `libplugin_capi` expose opaque module handles, `abi_version`/`struct_size` options, borrowed plugin views and `amc_plugin_check`. `tools/check_capi_header.py` compiles a consumer as strict C11 and C++17. Public headers are gated against LLVM/Clang includes. The C ABI path is LLVM-free: `read_abix_bytes`/`write_abix_bytes` and a standard-C++ core file-support layer replaced LLVM Support, `amc.plugin` uses a self-contained SHA-256, and the host LLVM runtime moved to the opt-in `amc.llvm` package. `ldd libplugin_capi.so` has no LLVM/Clang entries.
- mcpp build plugin `skl.mplugin.amc` (`plugins/mcpp/`). It puts AMC on the `mcpp build` path: a managed `.abic.toml` derived from the mcpp target triple, files and flags; `amc build`, `amc generate` (C++/Rust/Zig/Lua) and `amc verify` as declared build edges; `plan`/`submit` for callers that need to edit an edge; transitive `#include` tracking. A consumer fixture and `tests/run.sh` cover the end-to-end path. See `plugins/mcpp/README.md`.
- WAMC-10: C and AssemblyScript guest SDKs. `--wasm-guest` is repeatable (`rust`, `c`, `assemblyscript`, `typescript`, `all`). The C SDK is freestanding (`<stdint.h>`/`<stdbool.h>` only, fixed static buffers) and compiles with Clang `--target=wasm32`. The AssemblyScript SDK emits typed record classes, canonical codecs and the same `on_event` entry. Both use the same `.wasmcontract` identity, function ids and EPCD errors as the Rust SDK.
- WAMC-11: TypeScript declarations plus an ESM JavaScript helper. `guest/typescript/amc_wasm.d.ts` describes the records, function signatures and `AmcResult<T>`; `amc_wasm.js` provides the canonical codec and a transport-agnostic `createAmcWasm(transport)` facade. It is a host-side/AI helper, not a JavaScript guest runtime.
- WAMC-12: async events and the bridge task queue. `--wasm-feature async-events` selects the feature; the guest keeps `on_event` and gains `abix_wasm_on_event_ex` / `on_async` / `on_cancel` entries. The generated bridge exposes `submit_event` / `poll_event` / `cancel_task` / `expire_tasks` with timeout isolation and cancellation.
- WAMC-13: shared memory. `--wasm-feature shared-memory` selects the feature; `abix_wasm_shared_span` is a 16-byte record with an offset/len/flags/generation descriptor. The bridge owns `create_shared` / `validate_shared` / `shared_data` / `release_shared`; `Memory::data` provides the zero-copy view and shared spans fail closed when the runtime cannot expose one.

- WAMC-14: nested records, fixed arrays and optional fields. `--wasm-feature nested-records` selects the feature. Nested POD records encode inline, `T[N]` encodes N packed elements with no header, and `abix_optional<T>` encodes a `u32` discriminant, a required-zero reserved word and the value at offset 8. The sidecar keeps its existing `type_id`/`canonical_size`/`fields` schema via synthetic fields; pointers, strings and spans inside records stay rejected.

- WAMC-15: wasm64 evaluation. `--wasm-feature wasm64` sets `guest_pointer_bits = 64` and adds the feature to `wasm_contract_id`; it is not an ABIX target and `target.pointer_bits` stays `64`. Canonical offsets/lengths remain `u32` and regions stay `UINT32_MAX`-bounded. The C SDK builds for `wasm64-unknown-unknown`; Rust target availability depends on the toolchain; generation emits `wasm.wasm64.experimental`.

- WAMC-16/17: Python/JS and Component Model/WIT evaluation reports. `docs/lang/wasm/python-js-paths.md` compares Pyodide, MicroPython, RustPython, QuickJS, Javy and sidecar paths; `docs/lang/wasm/component-model-wit.md` compares the AMC canonical ABI with WIT and recommends keeping `wasm_contract_id` as the gate with WIT as a future adapter projection.

## v0.5.2 — 2026-12-06 (rebuilt 2026-12-07)

### Breaking (2026-12-07 rebuild)

- Rebuilt against the rebuilt ABIX v0.6.0 tag (`3c5c35c`). ABIX made the WASM feature mask and `guest_pointer_bits` part of `wasm_contract_id`, and made `features` mandatory in `abix.wasmcontract/1`. `wasm_profile_version` / `wasm_contract_version` stay `100000`, so equal versions no longer imply a compatible contract.
- Artifacts generated by the original v0.5.1 / v0.5.2 releases (before this rebuild) have no `features`, carry the pre-feature id, and their source calls the old four-argument `abix_wasm_contract_id`. They are legacy: the rebuilt v0.5.2 rejects them fail-closed. Regenerate the contract, guest SDK and bridge with the rebuilt v0.5.2 (2026-12-07) or newer. Do not patch `features` into a legacy sidecar.

### Added (2026-12-07 rebuild)

- WASM feature identity across the projection: sorted `features` in the sidecar, `features` / `features_mask` in the bridge manifest, `features` / `features_mask` in `amc context`, `WASM_FEATURES*` constants in the Rust guest SDK, `--wasm-feature name`, `wasm_feature_changed` / `wasm_guest_pointer_bits_changed` diagnostics, and a load gate built on ABIX `abix_wasm_check_contract`.

### Added

- WASM runtime line (WAMC-05/06/08a). `amc generate -l wasm` now emits `guest/rust/amc_wasm.rs` + `Cargo.toml`, `bridge/amc_wasm_bridge.h/.cpp`, the `bridge/amc_wasm_runtime.h/.md` adapter contract and `bridge/amc_wasm_manifest.json`. The default `--wasm-runtime user` keeps AMC runtime-agnostic; `--wasm-runtime wamr` additionally emits the optional `bridge/amc_wasm_wamr.cpp` reference demo. The Rust guest builds for `wasm32-unknown-unknown`, maps canonical scalars/POD/string/span/handle and EPCD errors, and calls the bridge through one generic import. The runtime-agnostic bridge core implements the handle table with generation checks, capability gating and bounds-checked copy-in/copy-out. `--wasm-contract-only` keeps the v0.5.1 contract-only output; `--wasm-capability name` seeds the manifest. Tests: `amc-wasm-guest-test` (Node host smoke) and `amc-wasm-bridge-test` (generated bridge + C++ smoke).
- WASM contract gate (WAMC-07/08b/09). `amc verify --wasm-contract` and `amc diff *.wasmcontract.json` compare only the WASM-safe subset, so host ABI/package changes are not reported; `amc diff --format json` emits `abix.wasmdiff/1`. `amc context` adds a `wasm` section with the contract id, safe functions/types and rejected diagnostics. Added `docs/lang/wasm/*`, `docs/ai/wasm-context.md`, `examples/wasm/hello`, native-vs-guest conformance and bridge-core timing. `amc-wasm-contract-test` covers the gate.

## v0.5.1 — 2026-12-06

### Breaking (dependency)

- AMC now pins ABIX v0.6.0. The C ABI headers moved under `SKL/ABIX/CABI/`; the runtime ABI is `0.3.0`, the owner/lease ABI is `0.2.0`, the lease API is `0.1.0`, the discovery entry is `abix_module_query`, and `abix_str8/16/32` are the canonical C records. Rebuild consumers and generated hosts against the same ABIX revision; providers exporting only `abix_module_query_v1` are rejected.

### Added

- WASM contract projection, v0.5.1 contract line (WAMC-01..04). `amc generate -l wasm` adds `Language::Wasm`, a WASM-safe classifier, and the `abix.wasmcontract/1` sidecar with a canonical `wasm_contract_id` computed by ABIX. The command writes the contract by default and warns that guest/bridge generation is scheduled for v0.5.2; `--wasm-contract-only` is silent. `host_abi_id` / `host_image_id` come from the artifact and its `.abix.meta`; `wasm_profile_version` and `wasm_contract_version` are packed `100000`.
- `[[contract-type]]` accepts `string-view` and `sequence-view` for types that already are canonical ABIX records (for example `abix_str8`), with the same `element`/`mutable` facts as `[[instantiate]]`.

### Fixed

- Generated C++ includes `SKL/ABIX/CABI/OwnerLease.h` and `SKL/ABIX/CABI/STD/OwnedString.h`; the reference lease fixture links the split `abix-runtime-search` library and asserts the packed lease API version.

## v0.5.0 — 2026-12-05

### Breaking

- AMC now pins ABIX v0.5.0 (`91b6fac8b43a92b91dbdd4f0f976fb2fd14e1868` until the ABIX tag exists). The loader source API changed: `Object::resolve` is now `Object::find_symbol`, `load` / `reload` / `unload` return `Status`, `LoadOptions` selects `contract` / `raw` / `automatic`, and the old `RawFunction<FnPtr>` is `RawPointer<FnPtr>`. AMC's loader-facing fixtures use `LoadMode::automatic` for modules without an ABIX export table.
- The transitional `abix_str_utf8` / `abix_owned_str_utf8` aliases are gone. Generated code, fixtures and docs use the canonical `abix_str8` / `abix_owned_str8`; typed owned views use `abix_owned_text_<enc>`. Rust/C++/Zig owned-string wrappers therefore become `OwnedString8` (typed text remains `OwnedStringUtf8`).
- The AMC minor version is now 0.5: `SKL_AMC_ABI_VERSION` is `500000` and the opt-in artifact shared libraries use `SOVERSION 0.5`. The `.abix` wire format remains `400000`, and the ABIX runtime soname remains `2`.

### Added

- Zig source frontend Z0–Z3. The lexer/parser discovers `extern struct`, `opaque`, `enum`, alias, `extern fn` and `export fn` declarations with source locations; the target-aware layout engine computes primitive/pointer/array/extern-struct size/align/offset; the builder produces ABI types, pointees, C ABI functions and signature hashes. `amc build` now accepts `[[import]] language = "zig"` through the `amc-zig` `FRONTEND` capability. Z4 adds packed struct bit layout, packed unions and extern union size/alignment; packed fields are projected as exact byte blobs, tagged unions and `comptime`/generics/slices/optional values fail closed.
- Zig source frontend Z5/Z6. One Zig source builds a native library and `.abix`, then C++/Rust/Zig consumers call the same functions, read the same record layouts and exercise a declared `[[owned]]` widget and `[[error]]` result. Non-ABI project declarations (plain `fn`/`struct`, `test`, `comptime`, globals, `@import`) are skipped without entering the surface; selecting or referencing one still fails with its reason. `[[zig.expose]]` states the concrete C signature of a `comptime @export` or imported-module symbol. `amc-zig-project-test` covers a multi-file project and the skip/expose policy, and `amc-zig-oracle-test` compares layout with `zigc @sizeOf`/`@alignOf`/`@offsetOf`/`@bitOffsetOf` when `zig` is installed. The versioned subset contract is `docs/lang/zig/subset*.md`.

## v0.4.3 — 2026-12-05

### Added

- Zig ABIX owner and owned-view RAII. `amc generate -l zig` now emits `OwnerOf<T>` for `abix_owner_<T>` handles and `OwnedString*` / `OwnedText*` / `OwnedSpan*` for `abix_owned_str*` / `abix_owned_text_<enc>` / `abix_owned_span_<T>`. `from_raw` checks the owner envelope (`flags == 0`, owned/copied mode, non-null object and destroy); `deinit` releases through `owner.destroy(owner.object)` exactly once and clears the owner, so a repeated call is a no-op; `into_raw` transfers ownership. Owned strings expose `view`/`slice`, owned spans expose `items`/`len`/`is_empty`, and both expose `module_instance`.
- Zig comptime assertions now cover enum tags, aliases, arrays, bit-fields, unions and packed records. Enums assert size, alignment and `@typeInfo(E).int.bits`; aliases and arrays assert size/alignment; bit-field, union and packed records stay exact byte blobs with size/alignment assertions and no claimed field offsets. The projection also records `pointer_bits` / `endianness` and fails the consumer build when its data model differs.
- `amc generate -l zig` writes `build.zig` and `build.zig.zon` next to the projection. The script exposes an `amc_abi` module and a `zig build check` step that compiles the projection and signature checks; it does not link the provider or take over the consumer's build. A `build.zig` that AMC did not write is preserved, and the generated content goes to `amc_build.zig` instead.
- `amc-zig-layout-test` covers the new projections with a fixture containing an enum, alias, array field, bit-field record, union and packed record, and runs `zig build check` in a clean directory.
- The container and Box provider tests run Zig consumers against the same artifact and native library as the C++/Rust consumers, covering owned string/span views, owner handles, ownership transfer, repeated `deinit` and borrowed/missing-destroy rejection.

### Fixed

- Zig validation for dynamic string views no longer rejects a runtime encoding. `abix_str8` / `abix_str_utf8` carry the encoding in the view, so only typed `abix_text_<enc>` views pin the tag.
- `amc_signature_check.zig` qualifies module record types with the `abi.` module prefix and asserts `callconv(.c)`; previously a record-typed parameter produced a reference to an undeclared identifier.
- Zig constants for array and namespaced type names use a valid identifier prefix instead of emitting declarations such as `unsigned char[8]_ABIX_*`.

## v0.4.2 — 2026-12-05

### Added

- `amc-zig-helper`: a Zig counterpart to `amc-rustc-helper`. It generates a temporary `@typeInfo` probe, imports the requested Zig module, and writes an `amc.zig.semantic/1` document with type kind/size/align/fields and function signatures. It supports `--types`, `--functions`, `--opaque-types`, `--library`/`--library-path`, and is host-only. The source parser remains the default; the helper is an optional compiler-fact provider. `amc-zig-helper-test` covers extern struct layout, enum tags, opaque types, signatures, unknown symbols and invalid identifiers.
- Global `validation = "none" | "boundary" | "debug"` configuration (default `boundary`). The mode is recorded in the optional `VALIDATION` artifact section and drives generated boundary checks: C++ thunks validate typed string views (encoding, type-level tag, flags, canonical empty) and abort on violation; Zig slice helpers do the same (`debug` is gated on the Zig Debug build); Rust safe `&str` entry points always validate. `none` only disables generated checks, never the contract. `amc-string-encoding-test` covers all three modes end to end. `amc diff`/`verify` report `validation_changed`; `amc compatibility` treats the policy change as binary-compatible.
- `amc diff` / `amc verify` report `type_encoding_changed` when a type-level string encoding changes. The change is classified as layout-compatible but semantically breaking: `amc compatibility` exits 0 because the machine layout and call ABI are unchanged, while `diff` / `verify` still report contract drift. Types are paired by name and then by layout, and an encoding-only signature difference no longer reports `function_signature_changed`.
- String encoding projections: `[[adapt]] encoding = "gbk"` desugars to `abix_text_gbk`; `evaluate_string_view` rejects unknown type-level encodings; the Rust safe facade maps non-UTF-8 text to `&[u8]` (UTF-16/32 to `&[u16]`/`&[u32]`) and never `&str`; C++ headers include `String.h` and annotate typed parameters with `/* encoding: gbk */`; Zig emits `<type>_slice` helpers over the view's code units. `amc-string-encoding-test` covers the config, artifact, and all three projections.
- Type-level string encoding: `abix_text_<enc>` / `abix_owned_text_<enc>` records the ABIX-STD encoding in `Type::string_encoding`, the optional `TYPE_STRINGS` section round-trips it, `TypeID` includes it, and `LayoutHash`/`CALL_ABI` do not. Unknown encodings and unknown flag bits fail closed. `amc dump` shows `string_encoding`; `.abix` format moves to 0.5.0 (500000).
- C++ overloads are first-class ABI entries. The frontend records the Clang-mangled linker symbol for each function, `function_identity` adds the call shape (`variadic` / `this` / calling convention), and the call-ABI record is keyed by that identity. Rust and Zig use a stable `name_<identity>` form when a source name is shared and bind the recorded symbol (`#[link_name]` / Zig extern), so `f(int)`, `f(int, ...)` and `f(double)` coexist and link correctly.
- The Rust provider records `#[export_name = "..."]` and `#[link_name = "..."]` as `Function.symbol`, so a Rust `extern "C"` function exported under a different name links through the generated `#[link_name]` instead of the source name.
- Name-based `[[owned]]`, `[[contract]]` and `[[error]]` references now reject an overloaded source name with the same ambiguity diagnostic as `[[interface]]` / `[[implements]]`.
- `amc verify` / `diff` match overloads by identity and include the linker symbol and identity in added/removed details; a link-symbol change reports `FUNCTION_SYMBOL_CHANGED`.
- `-DAMC_ARTIFACT_SHARED=ON` builds the artifact layer (`abix-format`, `abix-abi`, `abix-metadata`, `abix-tools`, `amc-platform`, `amc-io`) as versioned shared libraries with `SOVERSION 0.4`, hidden visibility and `$ORIGIN` RPATHs. The default remains static archives so provider modules, generated consumers and interop fixtures keep linking an archive by path.
- `SKL_AMC_API` (`include/SKL/AMC/Export.h`) marks the exported C++ surface and maps to `__declspec(dllexport/dllimport)` on Windows; `skl_amc_abi_version()` reports `SKL_AMC_ABI_VERSION` so a consumer can detect a header/library mismatch at startup.
- `docs/architecture/cpp-abi-policy.md` defines the artifact-layer ABI rules, and two gates enforce them: `amc-version-test` and `amc-abi-export-test` (golden `tests/abi/exported_symbols.txt`, SKIP in static builds).
- `include/SKL/AMC/Version.h` is the single version system, built on ABIX's `SKL/ABIX/Util/Version.h`: `SKL_AMC_VERSION_NUMBER(major, minor, patch)` packs `major * 10'000'000 + minor * 100'000 + patch`, `SKL_AMC_VERSION` / `SKL_AMC_VERSION_STRING` are derived from the triple, and `skl_amc_version_string()` / `skl_amc_version_number()` report it at runtime. `CMakeLists.txt` reads the triple from the header, so `project(AMC VERSION)`, the installed package version, the providers' reported version and `amc --version` cannot drift.
- Rust projection safe facade: generated bindings now emit `pub mod safe`, which validates owner handles and accepts `OwnerOf*` / `OwnedString*` / `OwnedSpan*` wrappers instead of raw handles. Owner-producing calls return `Result<_, OwnerError>`. A consumer crate can compile with `#![deny(unsafe_code)]`; the generated module allows `unsafe_code` locally so the lint does not fire inside the implementation.
- `OwnerOf*` / `OwnedString*` / `OwnedSpan*` gain safe `from_handle` / `into_handle`; `from_raw` / `into_raw` remain `pub unsafe` escape hatches.
- `OwnedString*` exposes `as_bytes` / `as_str`; `OwnedSpan*` exposes `as_slice` / `len` / `is_empty`, so consumers no longer need `core::slice::from_raw_parts` or raw-pointer dereferences.
- Safe facade covers borrowed ABIX-STD views: `&str` parameters become `abix_str_utf8` (UTF-8, zero reserved) and `&[T]` parameters become `abix_span_<T>`, using the Rust borrow's length. String/slice entry points no longer require `unsafe`; returned borrowed views and other raw pointer contracts stay unsafe.
- Source `&T` / `&mut T` record parameters enter the safe facade as Rust borrows, while raw pointers keep the unsafe contract. `OwnerOf*` gains `as_ref` / `as_mut` so an owned handle can be borrowed without exposing its raw object pointer.
- Generated `LeaseHost`: validates the ABI version, struct size and `acquire`/`release` entries, then acquires through `guard(module, create)` without raw pointers. `LeaseError` distinguishes `InvalidApi`, `InvalidRegistry`, `AcquireFailed` and `CreateFailed`. The raw `LeaseGuard::acquire` / `adopt` escape hatches remain.
- Rust helper failures now preserve the first lines of the helper's stderr, so rustc diagnostics (`error[E…]`, location and message) appear in AMC's warning or fatal error instead of a bare exit status.
- Generated `Owned*::create` uses an internal `from_ptr` helper, and the generated module allows `unused_unsafe`, so including the projection no longer produces nested-unsafe warnings for generated code.
- `examples/rust/ffi-workspace/`: a real Cargo workspace (provider cdylib + consumer bin) that runs `amc build`, Cargo, `amc generate` and a `#![deny(unsafe_code)]` consumer end to end. `amc-rust-workspace-example-test` runs the workflow in a temporary copy.
- `tests/interop/opencv/`: an optional OpenCV bridge test. A Rust provider calls a C++ `cv::Mat` shim, AMC owns the `Box<OpencvMat>` handle, and a `#![deny(unsafe_code)]` consumer reads values and a `cv::sum` through the safe facade. The CTest is skipped when OpenCV or pkg-config is unavailable.
- Provider tests run dedicated `#![deny(unsafe_code)]` consumers for Box and container projections.
- `amc coverage <artifact.abix> --binary <path>` is the surface coverage gate. It compares the binary's exported symbols with the artifact's declared surface and reports what the binary exports that the artifact does not declare — functions from `.dynsym`, plus vtable/typeinfo symbols as type evidence. `amc diff` only compares two artifacts, so a header missing from `[[import]].files` or a type missing from `[[import]].symbols` was previously invisible. `--dwarf` also reads linkage-named functions from `.debug_info` (hidden-visibility exports), `--format json` emits `abix.surface/1`, and the command exits 1 on drift. Declared types cover their own members; variables are out of scope because the `.abix` model has no variable table.
- `amc coverage <artifact.abix> --binary <path> --dwarf --layouts` compares the layouts of the record/alias/enum types the source declared with their DWARF definitions: byte size, field offsets, field widths, bit-field width and absolute bit offset, and `DW_AT_alignment` when present. A mismatch exits `1`; a binary without debug type information is reported as `missing-debug` and stays `covered (layouts unverified)` unless `--strict` is set. `--layouts` implies `--dwarf`, and `module.sources` keeps synthesized support types out of the comparison. The JSON report gains a `layouts` object (`abix.surface/1`) with per-type `header`/`dwarf` records and issues. `amc-layout-coverage-test` covers a matching provider, header/binary drift (size, offset, width, bit-field) and a stripped binary.
- `amc coverage --pdb [--pdb-path <file>]` adds Windows PDB (CodeView) as a debug-info source for `amc coverage`, using LLVM's native PDB reader: `S_PUB32` public symbols are the function surface and the TPI type stream supplies record/union/enum layouts (byte size, field offsets, field widths, bit-field width and offset). `--layouts` now implies `--dwarf` and `--pdb`; each reader only runs on the format it understands, so `--layouts` works unchanged on ELF and PE/COFF. The observed size is labelled by source (`dwarf=` / `pdb=`), a PDB-less image is `missing-debug` (not compatible), an explicit missing `--pdb-path` is an I/O error, and `amc-pdb-coverage-test` cross-compiles a DLL plus PDB to cover matching layouts, drift and the no-PDB case. The static LLVM fallback now links `debuginfopdb`.
- The C++ frontend is fail-closed. Union records, packed records (`__attribute__((packed))`, `#pragma pack`), anonymous struct/union members, colliding field names and flexible array members are reported with `file:line:column` and a reason, and `amc build` exits non-zero instead of writing an artifact that silently omits them. `[[ignore]] declaration = "<record>"` in `.abic.toml` is the explicit opt-out; an acknowledgement that matches nothing produces a warning. The `[[ignore]]` list is part of the instantiation-cache key, so removing an acknowledgement cannot reuse an artifact built while it was accepted. STL, template and reference spellings remain opaque blobs and are not subject to the gate.
- C++ and Lua/Aue projections now live under `skl::amc::generated::<package>`, using an inline namespace so one artifact keeps the historical `skl::amc::generated::Foo` spelling while two artifacts that both define `Foo` can be included in one translation unit. `amc_abi_check.hpp` uses the package-qualified spelling. Rust and Zig rely on their module/import namespaces instead. See [C++ projection](docs/lang/cpp/advanced.md).
- `amc generate -l rust --rust-no-metadata` omits both the embedded ABIX Metadata Region and its reader, leaving the type declarations, raw externs and wrappers. The zlib killer demo now builds its Rust consumer against the shared `skl-abix-metadata` crate by default and keeps the embedded, shared and no-metadata projections side by side (1,243 vs 319 vs 114 lines for the four-function fixture). See [Rust projection](docs/lang/rust/advanced.md).
- `amc generate -l lua --lua-ffi` emits `amc_lua_ffi.lua`: a LuaJIT FFI binding module for a C ABI the consumer does not own, the Lua analogue of the Rust/Zig projections. It carries the `ffi.cdef` text, a load-time guard that compares `ffi.sizeof`/`ffi.offsetof` with the artifact layout, a borrow helper per `abix_span_*` record and `load(path)`, which rejects a library missing a declared symbol. Aggregates the FFI cannot describe exactly stay byte blobs. The Aue `lua_State` contract (`-l lua -o *.hpp`) is unchanged. See [Lua projection](docs/amc/amc.md).
- `amc-killer-demo-test` is the end-to-end zlib demo: one C++ provider plus C++/Rust/Zig/Lua consumers, a field-width drift rejected by the generated `static_assert`, a function-signature drift reported by `amc diff`, and a mismatched `.so` rejected before `dlopen` via its embedded metadata identity. The Rust consumer uses the generated `safe` facade with `&[u8]` span parameters and no `unsafe` block; raw pointer wrappers remain available for advanced callers. The Lua consumer loads the generated LuaJIT binding module instead of writing `ffi.cdef`, and a stale layout entry fails when that module loads. The workspace is kept under `<build>/tmp/killer-demo` (or `KILLER_DEMO_DIR`) so the generated wrappers and artifacts can be inspected. See [killer demo](docs/amc/killer-demo.md).
- `amc-brownfield-demo-test` is the no-source counterpart to the killer demo. Stage 1 builds a contract from the system `/usr/include/zlib.h`; stage 2 deletes the producer config and consumes the artifact with C++/Rust/Zig/Lua against the system `libz.so`. The test asserts that no `api.hpp`, `api.cpp` or header copy exists in the consumer workspace, and `amc coverage` reports the declared/exported gap (5 declared vs 88 exported on a stock Linux zlib). See [brownfield demo](docs/amc/brownfield-demo.md).
- `amc-hostile-corpus-test` runs real public headers through `amc build` and publishes the support/reject/ignore matrix for zlib, SQLite, Vulkan, libpng, OpenSSL and `linux/if.h`. The matrix and the rules for adding a case are in [hostile corpus](docs/architecture/hostile-corpus.md).
- `-DAMC_ABIX_RUNTIME_PROFILE=c` forwards `ABIX_RUNTIME_PROFILE=c` to a fetched ABIX and defines `SKL_ABIX_PROFILE_C=1` for AMC. `amc-freestanding-generated-test` compiles an AMC-generated C++ projection plus a lease/module smoke with `-ffreestanding -fno-exceptions -fno-rtti -nostdlib++` against the C-profile runtime. `tools/run_c_profile.py` builds and runs the gate and prints the executable size.
- `amc-generation-determinism-test` is the generated-output gate. Two clean builds from different absolute checkout paths must produce byte-identical `.abix`, metadata, semantic and lowering files, and every C++/Rust/Zig/Lua projection must be byte-identical. Source origins are now stored relative to the configuration directory (basename for headers outside it), so the checkout path no longer leaks into the artifact.
- `amc verify` reports `call_abi_unsupported` and exits non-zero when a target has no call-ABI classifier (AArch64, RISC-V). `--allow-unsupported-call-abi` is the explicit layout-only opt-out. The README and platform-support matrix now state this per architecture.
- `amc-lease-interleaving-test` is the lease/module concurrency gate. It exercises the state x event table and replays every interleaving of a 3-thread x 5-event module program (756,756 schedules) and a 3-thread x 4-event registry program (34,650 schedules) against the real `ModuleControl` / `ModuleTable` / `LeaseRegistry` code. `-DAMC_TSAN=ON` builds the gate and the real-thread host stress test with ThreadSanitizer; `tools/run_tsan_lease.py` configures an isolated TSan build and runs both, and the Linux CI job invokes it. The ordering and state tables are documented in [lease runtime](docs/architecture/lease-runtime.md).

### Fixed

- The Rust helper accepts both Linux vendor spellings: LLVM's `x86_64-pc-linux-gnu` and rustc's `x86_64-unknown-linux-gnu` now resolve to the same target. `default_rust_triple` also normalizes the LLVM fallback from `-pc-linux-` to `-unknown-linux-`, so a missing rustc cannot make AMC forward a triple rustc rejects. The layout probe uses the accepted spelling rather than the requested one.
- Explicit `ms_abi` / `sysv_abi` attributes are now recorded even when they name the host's default ABI. Clang keeps the attribute on an `AttributedType` and normalizes `ms_abi` to `CC_C` on Windows, so reading only `getCallConv()` produced an Itanium/SysV artifact for a Win64/MSVC function.
- `[[import]].symbols` and `[[export]].symbols` are fail-closed: an entry that matches no declaration now fails with `symbol '<name>' was not found in the imported files`. Previously the list was treated as a filter, so a typo, a rename or a declaration removed by conditional compilation silently produced a smaller artifact while `amc build` stayed green. The C++ and Rust frontends check the imported list, the build/verify pipeline re-checks it after loading the artifact, and the symbol list is part of the instantiation-cache key so changing it cannot reuse an artifact built from a different selection.
- `amc coverage` is fail-closed when the binary exposes no functions: `declared_functions > 0 && binary_functions == 0` now reports `no-evidence` and exits `2` instead of `covered`, unless `--allow-empty` is passed. The text result follows the same `strict`/layout/evidence policy as the exit code (a `--strict` missing declaration says `drift`, not `covered`), `--dwarf` falls back to `DW_AT_name` so C libraries built with `-fvisibility=hidden -g` are checkable, and the type-evidence line reports `covered=n/a` when no vtable/typeinfo evidence exists.
- The generated C++ ABI check no longer emits `offsetof(<alias>, underlying)` for a typedef alias. The projection models an alias with a synthetic `underlying` field, but the alias is the target type and has no such member; aliases keep only the size/alignment checks while the underlying record keeps its field checks.
- The generated module-query thunk names its manifest variable `amc_module_manifest` instead of `abix_module_manifest`, which collided with the global `abix_module_manifest` typedef in ABIX's ModuleABI header on newer ABIX checkouts.
- C++ record field ranges no longer absorb fields added while resolving nested record types; a parent `field_count` now covers only its own direct fields and bases. Anonymous unions/structs get a stable per-parent name instead of an absolute source position, and an accepted union/packed record is projected as an exact-size opaque blob rather than a flat struct with overlapping offsets.
- ABIX `8d0f2e1`: the lease state machine publishes `leases` and `pin_status` with release stores, paired with the lock-free idle reader's acquire loads. The previous relaxed stores were safe under the mutex but did not order the cross-variable idle snapshot on weakly ordered targets.

### Breaking

- Target configuration is now a single `[[import]].triple` for both `cpp` and `rust` imports; omitted it uses the C++ toolchain default or the rustc host triple, and `triple = "host"` names that default explicitly. `[target]` is reduced to optional `pointer_bits` / `c_long_bits` assertions; `arch`, `os`, `abi` and `endianness` were removed and are rejected with a migration message. Concrete target facts are derived from the triple, recorded in the artifact, and a triple cannot be combined with `-target`/`--target` in `flags`. A helper that runs and rejects the source is now fatal; only an unavailable helper falls back to the parser.
- An explicit `symbols` entry that matches no declaration is now a hard error. A configuration that silently listed a typo, a renamed declaration or a conditionally compiled symbol will fail until the list is corrected; remove the entry or fix the spelling.
- `amc build` now fails when the declared surface contains a construct the frontend cannot model (union, packed record, anonymous struct/union member, colliding field name, flexible array member). Previously those declarations were skipped and the build succeeded. Add `[[ignore]] declaration = "<record>"` to accept a construct explicitly; regenerate any artifact that was produced with a silent omission.
- Sync with ABIX v0.4: the process-level runtime C ABI, CLE v2 structural layout identity, the call-ABI digest and the checked/raw interface binding are required. `find_package(ABIX 0.4.2)` is now the floor; the default `AMC_ABIX_REF` is the released `v0.4.2` tag. ABIX v0.5.0 contains breaking loader/ABI changes and is not consumed by this line.
- `.abix` container versioning moved to the packed numeric scheme and restarts at `0.4.0` (`SKL_ABIX_FORMAT_VERSION == 400000`). The header version field widened from `u16` to `u32`, the header grew from 20 to 24 bytes, and artifacts written with the previous `1`–`5` counter are rejected instead of being decoded. `amc-dump` reports the packed number.
- `amc_abi_check.hpp` no longer emits `offsetof`/field-width assertions for a non-standard-layout record or a record with a private/protected non-static member. Such a record keeps only the size/alignment checks, because naming the member is ill-formed and `offsetof` is conditionally-supported there.
- The default Rust projection is standalone again: it embeds the metadata parser. `--rust-shared-metadata` opts into the local `skl-abix-metadata` crate, which remains unpublished; `--rust-embedded-metadata` names the default explicitly.
- Generated `OwnerOf*::destroy` is now `unsafe`: the caller asserts the provider module lease is still live. `LeaseGuard<OwnerOf*>` remains the safe destruction path. `OwnedString*::as_str` now rejects a non-UTF-8 `encoding` tag and a non-zero `reserved` field before validating the payload.
- Generated error types (`LeaseError`, `BindError`, `OwnerError`, `OwnedStringViewError`, named error sets and function-specific status wrappers) implement `core::fmt::Display` and `core::error::Error`; the unit enums are `#[non_exhaustive]`.
- Zig is documented as an experimental backend-only projection at every entry point (`amc --describe-language zig` reports `maturity=experimental`, the generated file header and the Zig docs carry the status). `[[owned]]` handles now emit `OwnerOf<Type>` RAII, externs declare `callconv(.c)`, and an optional `amc_signature_check.zig` asserts function signatures. There is still no Zig frontend or full `build.zig` integration (a snippet is emitted).

## v0.4.0 — 2026-11-10 (superseded by the current 0.4.0 line)

### Added

- Rust semantic IR extension: `.semantic` now carries a `rust` object with generics, traits/impls, `Result` errors, lifetimes, trait objects and async functions. Impl entries also record the concrete associated type values (`type Unit = f64`). ABIX-compatible types/functions remain in the ABI view.
- Explicit Rust generic selection: `--instantiate Template=arg1,arg2` and `[[instantiate]]` emit a concrete local instance on request instead of enumerating monomorphizations.
- `[rust] features` in `.abic.toml` is forwarded to the helper; without a Cargo manifest the helper still records CLI features.
- Rust `[[error]]` contracts now reuse a matching helper error enum as an error set (name and non-zero variant codes) while the explicit contract still selects the domain, success value and value slot.
- `tools/rustc-helper/`: `amc-rustc-helper` is now a real `rustc_driver` semantic producer. It emits the `amc.rust.semantic/1` envelope and extracts `repr(C)` / `repr(transparent)` / packed / align / union / enum records from nested modules, concrete generic instances, public `extern "C"` functions (including `impl` associated functions), generic declarations, trait/impl metadata and `Result` error enums. Building it requires `rustc-dev`.
- `[rust] helper` config: `amc-rust` imports the helper's types and functions into ABIX/Semantic IR, cross-checks their layouts against the source parser, and writes the semantic sidecar. Parser errors for syntax the helper already proved are downgraded to warnings. The parser/probe remains the fallback when the helper is unavailable.
- Cargo metadata integration: the helper fills crate name, edition and declared features from `cargo metadata` through `--manifest-path` (or a manifest discovered above `--source`), with additive `--features`.
- Rust edition selection: `[rust] edition` (2015/2018/2021/2024) is forwarded to the helper; when omitted, a Cargo manifest supplies the package edition and otherwise the helper uses 2021. The helper reports the edition rustc actually compiled with and keeps the Cargo package edition in `cargo.edition`.
- Cargo workspace facts: the helper records package id, manifest path, workspace root, target directory, workspace/default members and dependencies (kind, requirement, optional, path). `[rust] manifest` and `[rust] target` are forwarded to the helper, and the facts persist under `.semantic` `rust.cargo`.
- Explicit generic instances now accept primitives, non-generic local types and const-generic decimal integer literals. Unknown names, extra arguments and malformed const values fail closed instead of producing a guessed instance.
- Rust container contracts: `[[adapt]]` maps `String`/`&str`, `Vec<T>`/`&[T]` and `Option<T>` parameters exposed through `[[rust.expose]]` onto ABIX-STD StringView, SequenceView and Optional boundary types. AMC synthesizes the boundary record, emits the `#[repr(C)]` structs and marshalling code, and records the lowering. ABIX v0.4.0 owner handles and owned views are now first-class. The Rust projection emits `OwnerOf*`, `OwnedString*` and `OwnedSpan*` RAII wrappers whose Drop releases through the owner handle; the C++ projection emits move-only `OwnerOf*`, `OwnedString*` and `OwnedSpan*` classes (arbitrary owned-span elements are erased to `void` at the projection boundary and recovered through `data<T>()`, Zig backend deferred to v0.5.0); owned String/Vec buffers use a header-prefixed allocation so `owner.object == view.data`: `Box<T>` can target `abix_owner_<T>`, and owned `String`/`Vec` returns target `abix_owned_str_utf8` / `abix_owned_span_<T>` (view + owner, release through `owner.destroy`). `Option<T>` returns map to the Optional boundary as a value contract. `[[contract]] params = ["owned-view"]` makes a `String`/`Vec` parameter consume an ABIX owned view: the adapter copies the payload and releases the caller's allocation through the owner handle. Owner-handle parameters reject a `borrowed` mode at runtime instead of adopting an object the caller still owns. The canonical 64-bit owner-handle layout is read from ABIX's `ABIX_OWNER_HANDLE_JSON` at configure time instead of being mirrored in AMC. The generated RAII wrappers reject null objects, borrowed modes and missing destroy entries before adopting a handle. Owner handles now carry a Host-set provider module instance (`amc_module_set_instance`) instead of a hard-coded `0`, which is the hook for the ABIX lease C ABI. The generated Rust and C++ RAII wrappers expose `module_instance()` for diagnostics and lease association. `Box<dyn Trait>` is rejected as a fat pointer instead of being lowered as a thin owned handle. `Vec<T>` / `Option<T>` adaptation now accepts local `#[repr(C)]` record elements in addition to primitives; owned `Vec` marshalling requires `Clone`. Nested field resolution no longer mixes a parent record's field range with fields added by its element type.
- Public lease runtime and generated guards: `SKL/AMC/Support/LeaseRegistry.h` implements the ABIX lease C ABI Host (registry, module table, acquire/release, draining/CLOSING). The C++ and Rust projections emit move-only `LeaseGuard<OwnerOf*>` wrappers that acquire before create, destroy before release, release on create failure and reject an incompatible API. Generated owner handles carry the Host-set module instance. See [lease runtime](docs/architecture/lease-runtime.md).
- Lease API metadata: ABIX v0.4.0 includes `ABIX_LEASE_API_JSON` (`share/ABIX/lease_api.json`), and `amc-rust` reads its `struct_size`, alignment, field offsets and status values for the generated Rust lease declaration. The v1 layout remains the fallback for older ABIX packages. `AMC_ABIX_REF` is now `v0.4.2`.
- `Box<T>` uses the explicit owned-handle path: `[[adapt]] native = "Box" target = "*mut T"` plus `[[owned]]` create/destroy and `[[contract]]` ownership modes. The mechanical pair can be generated with `create = "auto"` / `destroy = "auto"` (`Box::new` / `Box::from_raw`), and `release = "auto"` reuses the matching owned destroy. Container returns still fail closed until an owned contract exists.
- Standard-container facts: `Option<T>`, `Box<T>`, `String` and `Vec<T>` occurrences are recorded under `.semantic` `rust.containers`. Selecting one for the ABI fails with a diagnostic that asks for an explicit `[[contract]]` instead of assuming a niche layout or ownership.
- `AMC_BUILD_RUST_HELPER=ON` builds `tools/rustc-helper` with Cargo into the build tree (scoped `RUSTC_BOOTSTRAP=1`) and installs the binary next to the AMC tools. Tests keep building the helper on demand when the option is off.
- `amc-rust-helper-test`: builds the helper with Cargo, validates generics/traits/errors/cargo metadata, cross-validates layout with a rustc `size_of`/`align_of`/`offset_of!` probe, and checks the AMC import path.
- `tools/rustc-helper` is now a Cargo project (`Cargo.toml`, `Cargo.lock`, `build.rs`). `clap` handles the command line, `serde_json` emits the envelope, and `cargo_metadata` reads workspace facts instead of hand-written parsers.
- Rust projection: raw FFI declarations move into a `raw` module; generated wrappers keep the source names, are safe `pub fn` for pure value types and `pub unsafe fn` for pointer/owner contracts, and funnel every raw call through the generated `amc_ffi!` macro. `Owned*` and typed `Result` wrappers use the same macro.
- `tools/imhex/`: ImHex Pattern Language definitions for ABIX v4 `.abix` artifacts and ABIX Metadata Regions, including the section directory, all record tables, extension contracts, string names and the assembly-level `.abix.metadata` embedding.
- `tools/run.py` now keeps AMC test artifacts under `build/tmp` by default (`--artifact-dir` overrides it). It exports `AMC_ARTIFACT_DIR` and points `TMPDIR`/`TMP`/`TEMP` there, so `.abix` files, native libraries and test executables survive the test run for inspection.

### Breaking

- Adopt the ABIX v0.4.0 explicit ABIX-STD layouts for `abix_optional`, `abix_result` and `abix_str`. `AMC_ABIX_REF` is now v0.4.0 and `find_package(ABIX 0.4.0)` is required.
- Old v0.3.x `.abix` artifacts and generated bindings are not compatible; regenerate them with this tree.

### Platform

- AMC and ABIX target 64-bit platforms only. 32-bit and 16-bit targets are unsupported and deferred indefinitely; they are not on the v0.4.x/v0.5.0 roadmap. Supporting 32-bit would require redesigning the 64-bit/128-bit identity hashes and the pointer-rich ABIX metadata/query tables, and the owner/lease ABI (`module_instance`, `abix_lease`) is 64-bit. The Rust frontend now rejects `pointer_bits != 64` instead of projecting a best-effort layout. See [platform support](docs/architecture/platform-support.md).

### Scope

- The optional `amc-rustc-helper` is part of v0.4.0 on Linux: source, build and `-DAMC_BUILD_RUST_HELPER=ON` install are covered. Windows/macOS helper validation and prebuilt distribution are deferred to v0.4.x; the Rust frontend keeps the parser/probe fallback.
- `repr(C, packed)` / union backend emission remains deferred to v0.4.x/v0.5.0. v0.4.0 keeps the layout validation only; it does not emit packed/union bindings.
- v0.4.0 ships the Cargo workspace fixture and its workspace/member/path-dependency/target facts. A full real-project fixture plus Cargo profile and extern-dependency facts are deferred to v0.4.x.
- Zig advanced semantics remain v0.4.x/v0.5.0 and are not v0.4.0 acceptance items.

### Changed

- File I/O: the CLI, `.abix` / `.semantic` / `.lowering` artifact paths, build-cache copies, metadata sidecars and the symbol store now use `llvm::MemoryBuffer`, `llvm::raw_fd_ostream` and `llvm::sys::fs` through the new internal `amc-io` target. Paths stay UTF-8 `StringRef`/`std::string` values, so Windows no longer relies on the `std::filesystem::path` to `std::string` conversion. Cache entries use `llvm::MemoryBuffer::getFile`/`getFileSlice`; directory iteration, status, create/remove/rename and cache statistics use `llvm::sys::fs`. fmt is now used for formatting and console output only, not file I/O. `std::filesystem` remains for path algebra.

- The `amc` CLI and the `amc-cpp` / `amc-rust` / `amc-zig` providers now parse arguments with LLVM `CommandLine`. Each command is a registered subcommand with typed options and automatic `--help` / `--version`; the hand-written argv loops, the manual `--format=` splitting and the manual usage text are gone. Command spellings are registered once through MICS `SKL_RFS_ENUM`, and an invocation without a command prints LLVM's subcommand overview. `--error-format` and every per-command `--format` are real LLVM options whose callbacks select the error envelope. The CLI follows a git-style `amc <command> [options]` shape: options are written after the command, so no argv rewriting or bootstrap scan remains. Each command registers its handler next to its implementation and dispatch is a table lookup instead of a switch.
- Language, provider-capability and cache-action dispatch now use MICS-registered enums: `Language` / `Capability` in `Support/Language.h` and `CacheAction` in `Compilation/Reflect.h`. The `generate` language chain, provider capability matching and `cache stats|prune` branch are enum/table based instead of string comparisons.
- Trait objects (`&dyn Trait` / `*const dyn Trait`) are rejected in function signatures and record fields. They are fat pointers, so AMC no longer lowers them as thin pointers without an explicit contract.
- Rust semantic reload now restores async functions as well as the other language extensions.
- C++ namespaces are unified as `skl::amc` (generated code: `skl::amc::generated`) and C++ enum values use `UPPER_SNAKE_CASE`.
- Enum names and parsing for Core/Semantic/IR/Diagnostics/Compilation/Artifact are driven by shared MICS `SKL_RFS_ENUM` tables instead of local switches.
- `evaluate_optional` / `evaluate_result` / `evaluate_string_view` accept the v0.4.0 explicit `reserved` layouts and reject a malformed reserved field.
- Synthesized StringView boundaries and C++ thunks include the explicit reserved word; error-boundary value indices follow the new `status, reserved, value` layout.
- Rust/Zig/C++ interop fixtures use the explicit layouts.

### Validation

- Linux CTest: 35/35 passed.
- `amc-rust-helper-test`: 131 checks, including Cargo workspaces, const/local generic instances, container facts, trait-object rejection and rustc layout probes.
- The rustc frontend work continues separately; this entry records the ABIX lockstep only.

## v0.3.3 — 2026-11-09

### Added

- AMC Host implementation of the ABIX cross-language lease C ABI: `abix_lease_registry`, the `abix_lease_api` function table, synchronous module-instance lookup, CLOSING/BUSY states and draining validation.
- `tests/interop/lease/`: a C++ contract test plus Rust/Zig owned-object wrappers that exercise acquire -> create -> destroy -> release, draining, duplicate release and registry destroy.
- Zig -> Rust handoff fixture: Zig creates the object and lease, a Rust cdylib adopts them (`destroy -> release`) and Zig performs the final unregister.
- `amc-lease-interop-test`: builds the provider, Host bridge and C++/Rust/Zig consumers against the same ABIX checkout.
- Explicit `[[rust.expose]]` handoff: AMC records the exported symbol and emits `#[export_name = "<symbol>"] pub extern "C"` wrappers for ordinary Rust functions. `amc-rust-expose-test` compiles and calls the generated wrappers.
- Rust ownership / error contract handoff: `[[owned]]`, `[[contract]]` and `[[error]]` are validated end to end for Rust; `amc-rust-contract-test` compiles a native provider and checks the generated RAII and `Result` wrappers.

### Changed

- Track ABIX v0.3.4 (`AMC_ABIX_REF=v0.3.4`), the docs-only lockstep correction on top of the additive v0.3.3 surface; no STD layout changes.
- `[export] symbols` no longer records a plain Rust function as C ABI; use `[[rust.expose]]` to generate an explicit wrapper.
- Fixed duplicate TypeIDs when a Rust pointer or array spelling appears in more than one signature.
- Rust projections preserve `isize` / `usize` and map `c_long` / `c_ulong` to `core::ffi::c_long` / `c_ulong` instead of collapsing every pointer-sized primitive to `c_longlong`.
- Windows x64 (`os=1`) now defaults `c_long` / `c_ulong` to 32 bits; an explicit `c_long_bits` still overrides it.

### Fixed

- `amc` invoked through PATH (a bare `argv[0]`) now resolves `amc-<language>` next to the real executable instead of the current directory. Installed tools no longer fail with "provider closed the response stream".
- Windows: the expose interop test now skips the Zig interface-proxy consumer when Zig is unavailable, matching the existing Zig handle/STD consumer guards.

### Compatibility

- ABIX v0.4.0's breaking `abix_optional` / `abix_result` / `abix_str` update is not part of this release. AMC v0.4.0 will perform the lockstep migration and regenerate all artifacts.

### Known limitations

- cross-target probe remains future work; the Host layout probe is stable.
- `packed` / `transparent` / `union` backend emission is deferred to v0.4.x/v0.5.0, together with the first-class representation model. v0.3.x and v0.4.0 keep layout validation only.

### Validation

- Linux: CTest 34/34 passed.
- `amc-boundary-contracts` and `amc-boundary-edges --strict`: passed.
- `amc-lease-interop-test`, `amc-rust-expose-test`, `amc-rust-contract-test`, `amc-rust-clong-test`: passed.
- `amc-provider-path-test`: passed.
- Install smoke: `cmake --install` followed by `amc build` invoked through PATH.
- Windows/macOS: passed (validated before tagging).

## v0.3.2 — 2026-11-07

### Added

- Frozen `amc.rust.semantic/1` adapter contract for the future rustc helper, including target, crate, types, fields, functions and parameter ownership.
- `amc-rust-semantic-schema-test`: validates the sample document, unknown optional fields and required-field failures.
- Rust layout support for `#[repr(transparent)]`, `#[repr(C, packed(N))]` and `#[repr(C)]` unions.
- rustc probe coverage for transparent, packed(N) and union layout.

### Changed

- v0.3.x Rust work is now explicitly a transition adapter for the v0.4.0 rustc frontend; full trait/generic/macro/Cargo semantics are deferred.
- Rust parser validates `repr(transparent)` as a single-field layout.

### Known limitations

- advanced repr forms are layout-validated only; C++/Rust/Zig backend emission for packed and union is not complete.
- `repr(transparent)` does not yet model extra zero-sized fields.
- cross-target probe, explicit `[[rust.expose]]` wrapper handoff and error/ownership contract handoff remain later v0.3.x work.

### Validation

- CTest: 29/29 passed.
- `boundary --strict`: passed.
- `amc-rust-layout-probe-test`: passed.
- `amc-rust-semantic-schema-test`: passed.

## v0.3.1 — 2026-11-07

### Added

- Rust FFI surface now reads `[target]` facts (`arch`, `os`, `abi`, `pointer_bits`, `endianness`, optional `c_long_bits`) and records them in the ABI module.
- `amc-rust-layout-probe-test`: compares AMC layout with a generated rustc `size_of` / `align_of` / `offset_of!` probe.
- Rust parity fixtures for pointer-sized primitives, fixed arrays, type aliases, non-default enum representation and packed structs.
- `repr(C, packed)` layout validation against rustc.
- Void-returning `extern "C"` functions are now recorded instead of skipped.
- Host target validation against `rustc --print cfg`.

### Changed

- **Breaking for Rust imports:** a Rust `.abic.toml` now requires a `[target]` section with `pointer_bits`. Existing configs must add:

  ```toml
  [target]
  arch = 1
  os = 1
  abi = 1
  pointer_bits = 64
  endianness = "little"
  ```

- Rust `pointer`, `isize`, `usize`, `c_long` and `c_ulong` are target-aware; the old hard-coded 8-byte assumption is removed.
- Project and provider versions are aligned to `0.3.1`; the MCP server version is aligned as well.

### Fixed

- `#[repr(C, packed)]` field offsets are now packed; previously only the overall alignment was reduced.
- `#[repr(C, packed)]` layout is validated against rustc.
- Rust functions returning `()` are no longer silently dropped.

### Known limitations

- The layout probe is Host-only. Cross-target reflection is deferred.
- `repr(C, packed)` is layout-validated but backend emission for packed types is not implemented yet; it is not advertised as a complete projection feature.
- Primitive aliases such as `isize` / `c_long` may share the ABI type with `i32` / `i64`; source-spelling retention is a follow-up.
- Windows x64 users must set `c_long_bits = 32` explicitly when the target uses the Windows C ABI.
- Advanced Rust semantics (trait, associated type, trait object, complex lifetimes, Cargo workspace) remain v0.4.0 work.

### Validation

- CTest: 28/28 passed.
- `boundary --strict`: passed.
- `amc-rust-test`: passed.
- `amc-rust-layout-probe-test`: passed.

## v0.3.0 — 2026-11-06

Semantic architecture release: semantic model, identities, templates, ABI lowering, C++/Rust/Zig projections, error contracts, interface proxies, cache and the v0.3 benchmark baseline. See the `v0.3.0` git tag.
