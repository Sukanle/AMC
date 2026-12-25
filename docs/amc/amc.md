# AMC — ABI Meta Compiler

<p align="center">
  <a href="amc_zh.md">中文</a> · English
</p>

<details>

<summary>Contents</summary>

- [Configuration](#configuration)
- [Commands](#commands)
- [Structured errors](#structured-errors)
- [Other tools](#other-tools)

</details>

AMC is the ABIX toolchain entry point. It extracts ABI information from a language AST, projects it into ABIX IR, and provides inspection, comparison, verification, generation and distribution tooling.

> **Repository:** AMC is an independent repository: <https://github.com/Sukanle/AMC>. This page is kept as a toolchain-contract reference; relative paths below are relative to the AMC repository root. AMC prefers an installed ABIX runtime package and otherwise fetches ABIX into `dependencies/`.

```mermaid
graph TD
    A["AMC"] --> B["Parse"]
    A --> C["Generate"]
    A --> D["Analyze"]
    B --> E["ABIX IR"]
    C --> E
    D --> E
```

AMC is an extensible toolchain, not a language-specific compiler: language frontends extract ABI, ABIX IR stays the common representation.

## Configuration

Builds are described by an `.abic.toml` file:

```toml
[package]
name = "math_api"
version = "1.0"

[[expose]]
output = "build/math_api.abix"
language = "cpp"
triple = "aarch64-pc-windows-msvc"
flags = ["-std=c++17"]
files = ["math_api.hpp"]
symbols = ["math::add", "math::Point"]

```

A `symbols` entry selects a source entity, so listing `math::add` imports every overload of `add`. Each ABI entry keeps the source name and separately records the Clang-mangled linker symbol; Rust and Zig use unique generated names plus that symbol.

A module may also declare optional **contracts**. They are semantic contracts, not layout facts, and never change `TypeID`/`LayoutHash`:

```toml
# Release policy: how an owned value is created and released.
[[owned]]
type = "Vec2"
create = "vec2_create"
destroy = "vec2_destroy"

# Per-interaction ownership mode (borrowed / owned / copy).
[[contract]]
function = "vec2_create"
returns = "owned"
release = "vec2_destroy"

[[contract]]
function = "scale"
params = ["borrowed"]

# Error boundary: where a function reports its status and carries the value.
[[error]]
function = "div"
success = 0
value = 2

# Optional target assertions; the target comes from [[expose]].triple.
[target]
pointer_bits = 64
c_long_bits = 32
```

`[[expose]].triple` selects the C++ compiler target (and therefore the mangling ABI); `[target]` only holds optional data-model assertions. Omitting `triple` uses the toolchain default.

See [`abic.md`](../abic/abic.md) for the complete reference.

## Commands

### `amc build`

Runs the configured frontend, projects the requested symbols and writes the `.abix` artifact (plus a `.abix.meta` indexing sidecar, which also lists the effective configuration provenance as `[[config_source]]` entries with `origin = "source" | "toml"` and source locations):

```bash
amc build -c package.abic.toml [-B <build_dir>]
```

A build without an explicit `[thunks].output` materializes the standard `generated/abix/` layout next to the config: `bridge.cpp` (or `bridge.rs`), `metadata.c` embedding the ABIX Metadata Region, `manifest.json` and an `.abix` copy. Compile `metadata.c` as C and link the resulting object into the producer so `amc metadata --from-elf` can read the contract from the binary. See [`abic.md`](../abic/abic.md#generated-bridge-layout-generatedabix).

The C++ frontend is fail-closed: a union, packed record, anonymous struct/union member, flexible array member or colliding field name in the declared surface stops the build with `file:line:column` and a reason. Accept a construct explicitly with `[[ignore]] declaration = "<record>"` in `.abic.toml`; a stale acknowledgement is reported as a warning. See [`abic.md`](../abic/abic.md#ignore--acknowledge-an-unsupported-construct).

C++23 module interface files (`.cppm`/`.ixx`/`.cxxm`) are accepted as C++ frontend input in addition to headers and source files. For a module interface, only declarations in an exported context are selectable: a symbol listed in `[[expose]].symbols` that is not exported is rejected rather than silently recorded. The module-interface rule is applied per translation unit, so a mixed `[[expose]].files` list keeps header declarations selectable. Multiple files in one `[[expose]]` are merged into one artifact with duplicate namespaces, types and functions deduplicated across translation units; `export import` re-exports and module partitions contribute the declarations reachable from those interfaces. Imported modules and partitions must be resolved by Clang through the normal `-fmodule-file=<module>=<bmi>` flags in `[[expose]].flags` or the compile database (a partition is named by its partition module id, for example `-fmodule-file=pkg:part=part.pcm`).

### Instantiation cache

`amc build` and `amc verify` can reuse a previously generated frontend artifact:

```bash
amc build -c package.abic.toml -B build --cache build/.amc-cache
```

The cache can also be selected with `[cache] dir = "..."` in `.abic.toml`. Entries are keyed by the source digest, declared dependencies, target facts and lowering rules. A miss on the fast path returns `not_found`; diagnosis mode scans manifests to report the precise reason. Concurrent `amc` processes stage entries in process-unique temporary directories and commit with rename, so a build system can safely run several instances against one cache.

### `amc plugin manifest`

Emits the C translation unit that answers `abix_plugin_query` for a module with a `[plugin]` policy. ABIX's loader reads that symbol; AMC only writes it.

```bash
amc plugin manifest out/mod.abix --host out/kernel.abix -o amc_plugin.c
```

The artifact's optional `PLUGIN_POLICY` section carries `[plugin]`, `[[requires]]` and `[[provides]]`; `.abix.meta` mirrors it for offline readers. `-c package.abic.toml` overrides the section with the configuration (it must describe the same package name and version). The host artifact supplies the dependency name, proves every required interface and pins the capability ids; `[[requires]]` with no readable host is an error. The generated source includes only `SKL/ABIX/Plugin/Manifest.h` and `SKL/AMC/Plugin/Extension.h`, and `amc build`/`amc plugin manifest` are pure functions of their inputs.

### `amc plugin check`

Runs ABIX's load-time graph rules in CI, so a broken graph fails before a host tries to install it:

```bash
amc plugin check out/mod.abix \
    --search-dir out/plugins \
    --host out/kernel.abix \
    --build-id 0x… \
    --format diagnostics-json
```

Checks manifest structure and capacity, dependency existence, host module version range, `abi_hash` pin, required-interface provability, same-name/ different-contract capabilities, cycles, duplicate modules and `t4` BuildID pinning. Diagnostics use `amc.diagnostics/1`; the `code` is the ABIX `PluginError` name (`dependency_missing`, `version_mismatch`, `abi_mismatch`, `invalid_manifest`, `dependency_conflict`, `dependency_cycle`, `duplicate_module`, `capacity_exceeded`, `tier_mismatch`). Exit 1 on an error; warnings (unreadable search directories or candidates) keep exit 0.

`--search-dir` is scanned recursively for `*.abix`; `--host` is added to the candidate set, and otherwise `[plugin].host` is matched by file name or by the dependency's package name. Ambiguous matches are reported, never guessed.

### `amc inspect` / `amc validate`

```bash
amc inspect  file.abix      # one-line summary
amc validate file.abix      # structural + hash validation
amc inspect  libfoo.so      # decode the embedded Metadata Region
```

`validate` also recomputes function signatures, interface method signatures and interface identities. A stale or tampered signature is rejected instead of being trusted as an opaque provider value.

### `amc query`

Structured queries for humans and agents. Accepts `.abix` or a compiled binary.

```bash
amc query file.abix --type Foo --layout          # type + field offsets
amc query file.abix --function Foo::bar          # signature, params, return
amc query file.abix --compatible other.abix      # strict ABI comparison
amc query file.abix --type Foo --format json     # abix.query/1 JSON
```

`--type`/`--function` accept exact names, `Owner::name`, substrings, or a `0x`-prefixed `TypeID`.

### `amc context`

Dense ABI context for LLMs: types/fields/functions are indexed (`T0/F0/P0`) so cross references stay short instead of repeating 128-bit hashes.

```bash
amc context file.abix --format llm
amc context file.abix --format json --no-names
```

### `amc diff` / `amc compatibility`

```bash
amc diff v1.abix v2.abix [-o report.abix]
amc compatibility v1.abix v2.abix        # exit 1 when the ABI is not identical
```

`diff` and `compatibility` use the same change model as `verify`: removed/added types, layout changes, field changes, function-signature changes and type-level string-encoding changes are all reported. `diff` and `verify` exit 1 on contract drift; `compatibility` exits 1 only on a **binary** break. A pure `type_encoding_changed` is reported as `layout-compatible, semantically breaking`: the bits and call ABI are unchanged, so `amc compatibility` succeeds, while `amc diff`/`verify` still flag the contract change. `-o` still writes the map-compatible report for `diff`, but a map is an adapter input, not a binary compatibility verdict; use `amc adapter` when a mapping is actually wanted.

### `amc verify`

Compares a frozen contract against a regenerated implementation, or two artifacts directly.

```bash
amc verify -c package.abic.toml [-B <build_dir>]
amc verify contract.abix implementation.abix
amc verify contract.abix implementation.abix --format diagnostics
amc verify contract.abix implementation.abix --format diagnostics-json
amc verify --allow-unsupported-call-abi contract.abix implementation.abix
```

A target without a call-ABI classifier (AArch64, RISC-V) fails by default with `call_abi_unsupported`. `--allow-unsupported-call-abi` opts into layout-only verification; it does not claim call compatibility.

`--format diagnostics` emits `file:line:column: error: ABI <kind> ...` lines using the contract's Source Origin, for editors and CI annotations.

`--format diagnostics-json` emits the shared `amc.diagnostics/1` schema:

```json
{
  "schema": "amc.diagnostics/1",
  "status": "error",
  "notes": 0,
  "warnings": 0,
  "errors": 1,
  "diagnostics": [
    {
      "severity": "error",
      "code": "abi_layout_changed",
      "stage": "verify",
      "message": "ABI layout_changed for demo::Widget",
      "file": "widget.hpp",
      "line": 12,
      "column": 3
    }
  ]
}
```

Pass, verify and build diagnostics use the same aggregation model; `abix.error/1` remains the single-error envelope selected by `--error-format json`.

Verification also reports calling-convention, call-ABI, ownership-contract and error-boundary drift (`calling_convention_changed`, `call_abi_changed`, `ownership_changed`, `error_boundary_changed`). These are contract-level changes: they never enter `TypeID`/`LayoutHash`, and ownership/error differences are not folded into the layout compatibility classification. A type-level string encoding is part of `TypeID` but not `LayoutHash`/`CALL_ABI`; changing it reports `type_encoding_changed` and sets `binary=compatible`, so the artifact pair remains usable as a binary drop-in while the text contract is different. A change to the global `validation` policy is reported as `validation_changed`; it is also a code-generation policy, not a machine-ABI fact, so `amc compatibility` stays compatible while `diff`/`verify` report the policy drift.

Call ABI is a separate compatibility dimension. Its digest is stored in the optional `CALL_ABI` section, keyed by function signature, and includes register/stack shape (sret, `this`, variadic, eightbyte classes, vector registers, spill slots, stack offsets and required stack alignment). An array must carry an explicit element TypeID; a missing identity makes the function unsupported instead of guessed from the source spelling. The digest is deliberately not folded into `signature_hash`: two functions can share a nominal signature and still be uncallable across a boundary. `verify`, `diff` and `compatibility` recompute the digest when a record is missing, so an artifact without `CALL_ABI` is not treated as automatically compatible.

### `amc bundle`

Packages the distributed bytes, the `.abix` image and the `.abix.meta` sidecar into one deterministic `.abixbundle`, or verifies a detached signature envelope against it:

```bash
amc bundle out/mod.so out/mod.abix out/mod.abix.meta --build-id 0x… -o dist/
amc bundle --verify dist/mod-<build_id>.abixbundle --signature out/mod.sig
```

The container stores bytes verbatim: compression or encryption is the distributor's job and does not change what AMC records. It carries three separate facts, never interchangeable:

| Field             | Covers                                                       |
| ----------------- | ------------------------------------------------------------ |
| `artifact_digest` | SHA-256 of the payload bytes (possibly encrypted/compressed) |
| `image_digest`    | SHA-256 of the canonical `.abix` image                       |
| `bundle_digest`   | SHA-256 of the container itself, for tamper detection        |

`--signature` takes an `abix.signature/1` envelope produced by an external signer:

```json
{
  "schema": "abix.signature/1",
  "algorithm": "ed25519",
  "artifact_digest": "sha256:…",
  "image_digest": "sha256:…",
  "signature": "<opaque signer output>"
}
```

AMC verifies the **digest binding** only (the envelope names these exact bytes). It does not implement a signature algorithm and does not manage keys; the host still calls `abix_integrity_provider.verify(digest, signature)`. A modified bundle, a missing signature or a mismatched digest fails closed. `a hash is not a signature`: `bundle_digest` proves the container is intact, not that a trusted party signed it.

### `amc target`

Prints the target platform recorded in an artifact (or embedded in a binary), or verifies it against an expected target — the static, CI-side counterpart to the runtime reader verification.

```bash
amc target file.abix                                          # describe
amc target file.abix --expect arch=1,os=1,abi=1,pointer_bits=64,endianness=1
amc target libfoo.so --expect arch=1 --format json
```

`platform`, `layout` and `calling_convention` are reported independently; an unknown fact is `unverifiable`, never `compatible`. The exit status is `1` when any checked dimension is `incompatible`.

### `amc coverage`

Surface coverage gate: compares the exports a compiled binary actually carries with the surface the artifact declares. `amc diff` can only compare two `.abix` files, so a symbol that was never declared — a header missing from `[[expose]].files`, a type missing from `[[expose]].symbols`, a forgotten `[[bring]]` — is invisible to it. The dynamic symbol table is the ground truth for "what the ABI actually is".

```bash
amc coverage file.abix --binary libfoo.so
amc coverage file.abix --binary libfoo.so --binary libfoo_plugin.so --format json
amc coverage libfoo.so --binary libfoo.so --dwarf      # declare and inspect the same binary
amc coverage file.abix --binary libfoo.so --dwarf --layouts  # header vs binary layout check
amc coverage file.abix --binary foo.dll --pdb --layouts      # Windows: header vs PDB layout check
```

| Option          | Meaning                                                                                                               |
| --------------- | --------------------------------------------------------------------------------------------------------------------- |
| `--binary`      | Binary to inspect (`--binary` may repeat). Shared libraries, executables, relocatable objects and `.a` archives       |
| `--format`      | `text` (default) or `json` (`abix.surface/1`)                                                                         |
| `--dwarf`       | Also read linkage-named and C `DW_AT_name` functions from `.debug_info`; finds hidden-visibility exports (needs `-g`) |
| `--pdb`         | Also read public function symbols from the Windows PDB the PE/COFF image references                                   |
| `--pdb-path`    | Read the PDB at this path instead of the image-referenced one; implies `--pdb`                                        |
| `--layouts`     | Compare declared record/alias/enum layouts with debug info; implies `--dwarf` and `--pdb` (needs `-g` / a PDB)        |
| `--include-std` | Keep `std::` / `__gnu_cxx::` / `__cxxabiv1::` symbols instead of treating them as toolchain instantiations            |
| `--ignore`      | Drop symbols whose raw or demangled name contains the substring (repeatable)                                          |
| `--strict`      | Also fail when a declared function is not observed, or a declared record has no debug definition (`--layouts`)        |
| `--allow-empty` | Accept a binary that exposes no functions at all (otherwise the gate exits `2`)                                       |

Evidence comes from `.dynsym` (the set `dlsym` can see), plus `vtable` / `typeinfo` symbols as type evidence. A declared type covers its own members, so `ns::Foo::bar` is not reported when `ns::Foo` is declared. Function and type names are matched through the mangled `Function.symbol` when the frontend recorded one. `--dwarf` adds linkage-named functions and, for C, `DW_AT_name`; a C library built with `-fvisibility=hidden -g` is therefore still checkable. `--pdb` adds the `S_PUB32` function symbols from a CodeView PDB, which is the Windows equivalent: a DLL built without `/DEBUG` has no function evidence and fails closed. PDB publics are the linker-visible set, so an external function the DLL does not export is still reported; use `--ignore` for provider-internal helpers.

The report separates:

- **undeclared** — exported by the binary, absent from the artifact. This is the drift the gate exists for and it exits `1`.
- **missing** — declared by the artifact but not observed in the binary. Informational: inline and never-emitted functions land here. `--strict` makes it fail too.

The gate exits `0` when covered, `1` on drift, and `2` when the binary exposes no functions at all while the artifact declares some (`no-evidence`). The `no-evidence` result is fail-closed: a hidden-visibility binary, a wrong path or a stripped shared object must not be reported as covered. Pass `--allow-empty` only when an empty surface is intentional. `--strict` also turns a declared-but-unobserved function or record into `drift`.

Type evidence is limited to `vtable` / `typeinfo` symbols. When the binary has none, the text reports `covered=n/a` instead of implying that every declared type failed; use `--layouts` to compare record layouts against debug info.

With `--layouts`, every record, alias and enum the source declared is compared with its DWARF or CodeView/PDB definition: byte size, field offsets, field widths, bit-field width and absolute bit offset, and `DW_AT_alignment` when the debug info carries it. This is the check that catches a header and a shipped binary that disagree:

```bash
amc coverage libz.abix --binary libz.so --dwarf --layouts
amc coverage foo.abix --binary foo.dll --pdb --layouts
```

```text
  layouts: declared=2 compared=2 matched=2 mismatched=0 missing-debug=0
    layout: Widget  header=8 dwarf=8  OK
    layout: Bits    header=8 dwarf=8  OK
```

A mismatch exits `1` and names the field:

```text
    layout: Widget  header=8 dwarf=16  MISMATCH
      size: artifact=8 dwarf=16
      field value: width artifact=4 dwarf=8
```

The observed size is labelled with the source that produced it: `dwarf=` for `.debug_info` and `pdb=` for a PDB. A binary without either is not a mismatch: the records are counted as `missing-debug` and the result stays `covered (layouts unverified)`. `--strict` turns that into a failure, so CI can require a `-g` build or a shipped PDB for the layout gate. `--layouts` implies `--dwarf` and `--pdb`; each reader only runs on the binary format it understands, so one command works for both ELF and PE/COFF. PDB layouts come from the TPI type stream and cover byte size, field offsets, field widths, and bit-field width/offset; CodeView has no alignment attribute, so `align` is only compared when DWARF provides it. An explicit `--pdb-path` that cannot be loaded is an I/O error; an absent auto-discovered PDB is reported as missing debug info.

Variables are not part of the `.abix` model, so data symbols are ignored except as type evidence. When the artifact input is a binary with an embedded Metadata Region, the declared surface is read from that region.

The command composes with `amc verify`: coverage answers "is everything in the binary declared", `verify` answers "did the declared contract change".

### `amc generate`

```bash
amc generate file.abix -l cpp  -o generated.hpp    # native C++17 projection
amc generate file.abix -l rust -o generated.rs     # Rust `repr(C)` projection
amc generate file.abix -l zig  -o generated.zig    # Zig `extern` projection
amc generate file.abix -l lua  -o aue_contract.hpp # Aue contract (header)
amc generate file.abix -l lua  -o conformance.lua  # generated Lua test case
amc generate file.abix -l lua --lua-ffi -o gen-lua # LuaJIT FFI binding module
```

`-p/--provider` selects the projection slice: `full` (default, the historical behavior) projects every exported ABI entry; `iwyu` requires `-c consumer.abic.toml` and projects only declarations explicitly marked with `bring` (`[[amc(bring)]]` / `[[abix(bring, ...)]]`) in `[[expose]].files`. The `iwyu` projection does not pull in signature-dependency types automatically and is currently supported for `-l cpp` only (`-l rust` / `-l zig` fail closed).

The Lua projection emits an `aue::Contract` consumed by Aue (`packages/aue/README.md`): function entries plus record field descriptors. L1 pre-builds the name → entry index once at registration, and record metatables resolve fields through a pre-built offset index; unsupported field kinds stay inaccessible instead of being guessed.

`--lua-ffi` emits `amc_lua_ffi.lua` instead: a module a LuaJIT consumer loads directly (`dofile`/`require`) for a C ABI it does not own, the Lua analogue of the Rust and Zig projections. It contains the `ffi.cdef` text for the declared records and free functions, a load-time guard that compares `ffi.sizeof`/`ffi.offsetof` against the artifact layout (the runtime counterpart of the generated C++ `static_assert` header), a borrowed-view helper for each `abix_span_*` record, and `load(path)`, which refuses a library missing a declared symbol. Aggregates the FFI cannot describe exactly (bit-fields, a vptr, an unmodelled field) are kept as byte blobs, and functions with a non-C calling convention or an unspellable parameter are skipped with a comment rather than guessed.

The C++ provider writes `amc_generated.hpp` (the projection), `amc_generated.cppm`, `amc_abi_check.hpp` and, when the artifact carries exposed handle classes, `amc_class_projection.cppm` (module `skl.amc.generated.<package>.classes`, a consumer-side class-shape projection over the C ABI thunks with standard-type conversion and fallback-exception rethrow). A C ABI export entry (a function whose linker symbol is its canonical name, e.g. a `[[cpp.bring]]` wrapper or an `extern "C"`/export function) also gets consumer-side call wrappers: a raw `extern "C"` declaration in a private `_amc_extern` namespace plus a typed inline function in `skl::amc::generated::<package>` that forwards to it. The `.hpp` projection emits wrappers for all C ABI exports; the `.cppm` module projection emits only self-contained primitive signatures because it cannot see native record declarations that were not part of the module. `amc_generated.cppm` is the C++23 module interface projection exporting `skl.amc.generated.<package>` (the package segment is sanitized to a C++ identifier); it re-exports the ABIX modules the projection uses, so a module consumer can `import` it directly instead of including the header and importing ABIX modules itself. `amc_abi_check.hpp` is a compile-time ABI check that turns layout drift into an ordinary compiler/clangd diagnostic while editing, with no clangd plugin:

```cpp
#include "my_native_types.hpp"   // declares ns::Foo
#include "amc_abi_check.hpp"     // static_asserts sizeof/alignof/offsetof
```

Include the check header _after_ the native declarations it names. It asserts `sizeof`, `alignof`, per-field `offsetof` **and per-field width** (`sizeof(static_cast<T *>(nullptr)->field)`) for every type whose ABIX name is a valid C++ qualified name, so a mismatch such as an inserted field is reported at the point of inclusion instead of at runtime. The width assertion catches a field whose type changed to another type of a different size without moving the following offsets or the total size — the part of the LayoutHash comparison the offset checks miss. Bit-fields are skipped because `offsetof`/`sizeof` are not defined for them, and types AMC names implicitly (`struct Foo *`, anonymous enums) are skipped.

The Rust provider (`amc-rust`) writes `amc_generated.rs`: `#[repr(C)]` aggregates, `extern "C"` declarations, associated `ABIX_*` constants and `const _: () = assert!(...)` size/align/offset checks. C-ABI scalars project to their `core::ffi::c_*` aliases (`c_int`, `c_double`, ...) derived from the ABI-normalised primitive identity, rather than to fixed-width spellings, so the alias encodes the target's C ABI. Because the Rust provider reads the language IR directly, `[[expose]] language = "rust"` accepts `#[repr(C)]` structs/enums and `extern "C"` functions from `.rs` files without build flags.

The Zig provider (`amc-zig`) is a **backend-only** consumer of the same IR: `amc generate -l zig` writes `amc_generated.zig` with `extern struct` types, `extern fn` declarations, `[*c]` typed pointers and `comptime` `@sizeOf` / `@alignOf` / `@offsetOf` assertions. It carries no Zig-specific model, so the same `.abix` that drives the Rust projection drives the Zig projection; see `tests/interop/`, where both consumers link the same native library.

### Language providers

```bash
amc --list-languages              # cpp, lua, rust, zig
amc --describe-language rust      # rust frontend backend protocol=jsonl-v1
amc --describe-language zig       # zig backend protocol=jsonl-v1
```

The list and descriptions come from `providers.toml`, copied next to the built `amc` as `amc-providers.toml`. `AMC_PROVIDERS_FILE` overrides the manifest path. Each entry declares its language, executable, roles, protocol and optional feature set; `AMC_DEFAULT_PROVIDERS_FILE` is the source-tree fallback compiled into the driver. `cmake --install` keeps `amc`, the providers and the manifest together in the install `bin` directory.

Every `amc-<language>` executable is a standalone provider; `amc` dispatches to the one named by the manifest, the `.abic.toml` `language` field, or `-l` for `generate` / `frontend`. A new language is a separate provider process and does not change ABIX IR — see [`LANGUAGE-PLUGIN.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/LANGUAGE-PLUGIN.md).

Providers speak the `amc.provider/1` JSONL protocol: `HELLO`/`READY`, `QUERY_CAPABILITIES`, `DESCRIBE`, `ANALYZE` for frontend extraction and `PROJECT` for backend projection. The driver correlates `id`s, validates the advertised capability, captures capability stderr into `diagnostics`, and supports `CANCEL` plus `AMC_PROVIDER_TIMEOUT_MS` (disabled when unset) for a stuck provider.

### `amc adapter`

Generates a standalone C++ ABI adapter from the mapping between two artifacts: a raw-memory `apply(source, target)` per compatible type, plus an entry table. The target buffer is zero-initialised, so `add_default`/`skip_field` need no code, and `convert_int`/`convert_float` are emitted as widening/narrowing casts. Unsignedness is not tracked by the model, so conversions go through signed intermediates.

```bash
amc adapter foo_v1.abix foo_v2.abix -o adapter_foo.hpp
```

```cpp
const auto *entry = abix_adapter::find("ns::Foo", "ns::Foo");
if (entry) entry->apply(&foo_v1, &foo_v2);
```

With `--typed`, it also emits an `abix::adapter<Source, Target>` specialization over the generated C++ projection types (`<namespace>::<type>_ABIX`). Include the projection header, define `ABIX_ADAPTER_TYPED`, then include the adapter:

```cpp
#define ABIX_ADAPTER_TYPED 1
#include "amc_generated.hpp"   // skl::amc::generated::ns_Foo_ABIX
#include "adapter_foo.hpp"
abix::adapter<skl::amc::generated::ns_Foo_v2_ABIX,
              skl::amc::generated::ns_Foo_v2_ABIX>::apply(&v2, &v1);
```

`--typed-namespace <ns>` overrides the projection namespace (default `skl::amc::generated`).

`--shim` emits the adapter as a translation unit with a C ABI, so it can be compiled into a standalone shim shared library:

```bash
amc adapter foo_v1.abix foo_v2.abix --shim -o shim.cpp
clang++ -std=c++17 -shared -fPIC shim.cpp -o libabix_shim.so
```

```c
/* host side */
void *h = dlopen("./libabix_shim.so", RTLD_NOW);
bool (*apply)(const char *, const char *, const void *, void *) =
    dlsym(h, "abix_adapter_apply");
apply("ns::Foo", "ns::Foo", &foo_v1, &foo_v2);
```

### `amc metadata`

The self-describing Metadata Region (manifest + desc + hash + names), emitted, verified and scanned offline.

```bash
amc metadata file.abix -o region.abixmeta [--no-names] [--build-id 0x...]
amc metadata --verify region.abixmeta
amc metadata --from-elf libfoo.so --format json
amc metadata --verify libfoo.so --format json
amc metadata file.abix --lookup-export 0X<32 hex> [--name <canonical>] [--format json]
```

`--lookup-export` looks up a C ABI export in the region's extension kind 13 table by its 128-bit signature hash; `--name` verifies the canonical name and resolves hash collisions. Exit status is `0` found, `1` not found, `2` ambiguous (duplicate full match); a canonical-name lookup against a region with names stripped fails closed.

### `amc publish` / `amc fetch`

A local symbol server keyed by the ELF GNU BuildID:

```bash
amc publish libfoo.so --root ~/.abix/symbols
amc publish file.abix --root ~/.abix/symbols --build-id 0x...
amc fetch libfoo.so -o libfoo.abixmeta
amc fetch --build-id 0x... -o libfoo.abix
```

Store layout: `{root}/{build_id[0:2]}/{build_id[2:]}.{abix|abixmeta}` plus `.meta`. Remote fallback is not implemented yet.

## Structured errors

Every AMC tool can emit one error envelope on stderr:

```bash
amc validate missing.abix --error-format json
```

```json
{
  "schema": "abix.error/1",
  "error": {
    "code": "AMC-IO",
    "category": "io",
    "domain": "0x1003000000000001",
    "value": 3,
    "stage": "read_abix",
    "message": "cannot open input: missing.abix",
    "file": "missing.abix",
    "detail": null
  }
}
```

`--format json` on a command also switches errors to JSON.

The optional `domain` / `value` fields carry the stable EPCD identity of the AMC error category. Older consumers can ignore them; `code` / `category` / `stage` / `message` remain stable.

## L3 adaptation

See [l3-adaptation.md](l3-adaptation.md) for explicit ownership, callbacks, named errors and handle-shaped interface examples.

## Capability discovery

See [capability-discovery.md](capability-discovery.md) for what AMC can prove from source, what it can discover from a compiled module, and how stale lowering sidecars are rejected.

## Other tools

| Tool                        | Purpose                                                                                                           |
| --------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `amc-cpp`                   | C++ frontend/backend provider (JSON-lines IPC)                                                                    |
| `amc-rust`                  | Rust frontend/backend provider (JSON-lines IPC); links LLVM Support for filesystem/IO, but does not use Clang AST |
| `amc-zig`                   | Zig backend-only provider (JSON-lines IPC); consumes the same IR and links LLVM Support for filesystem/IO         |
| `amc-dump`                  | raw `.abix` dump (text / JSON)                                                                                    |
| `amc-mcp`                   | MCP server exposing ABIX tools; indexes multiple artifacts as a knowledge base ([MCP.md](../ai/MCP.md))           |
| `plugins/LLDB/lldb_abix.py` | LLDB `abix` command; it shells out to `amc`, so the debugger never grows a second `.abix` parser                  |
| `abix-conformance`          | Aue L0/L1 differential runner (when Lua is present)                                                               |
