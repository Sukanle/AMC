# .abic — ABI Configuration

<p align="center">
  <a href="abic_zh.md">中文</a> · English
</p>

<details>

<summary>Contents</summary>

- [Positioning](#positioning)
- [Core Responsibilities](#core-responsibilities)
- [Format: TOML](#format-toml)
- [Complete Example](#complete-example)
- [Configuration Section Details](#configuration-section-details)
- [Runtime Modes](#runtime-modes)
- [Relationship with .abix](#relationship-with-abix)
- [Minimal Example](#minimal-example)
- [Design Principles](#design-principles)

</details>

## Positioning

`.abic` is a **declarative ABI configuration file** that describes the intent and strategy for "how to build ABI", rather than the ABI facts themselves.

```
.abic = Intent / Policy
.abix = Fact / Artifact
```

`.abic` is closer to CMakeLists.txt / Cargo.toml / protobuf options / compiler configuration, rather than a final ABI database.

## Core Responsibilities

| Responsibility         | Section                     | Description                                                                |
| ---------------------- | --------------------------- | -------------------------------------------------------------------------- |
| Declare source         | `[[import]]`                | Language and the files to scan, plus optional flags / compilation database |
| Declare export scope   | `[[import]].symbols`        | Which types and functions form the exported ABI surface                    |
| Declare output         | `[[export]]`                | Where the `.abix` artifact is written                                      |
| Declare ownership      | `[[owned]]`, `[[contract]]` | Release policies and per-interaction ownership modes                       |
| Declare error boundary | `[[error]]`                 | Where a function reports status and carries its result                     |
| Declare target         | `[[import]].triple`         | Compiler target; `[target]` only holds optional assertions                 |

## Format: TOML

`.abic` is intended for **humans**, therefore it uses a readable format like TOML.

## Complete Example

```toml
[package]
name = "mylib"
version = "2.0"

[[import]]
language = "cpp"                       # cpp | rust (frontends); lua/zig are generate-only
triple = "x86_64-pc-windows-msvc"       # compiler target; "host" = toolchain default
flags = ["-std=c++17"]
# compile_commands = "compile_commands.json"   # optional, replaces flags
files = ["src/foo.hpp", "src/bar.hpp"]
symbols = ["Foo", "Bar", "FooKind", "foo_create", "foo_destroy", "bar_process"]

# Release policy: how an owned value is created and released.
[[owned]]
type = "Foo"
create = "foo_create"
destroy = "foo_destroy"

# Per-interaction ownership mode (borrowed / owned / copy).
[[contract]]
function = "foo_create"
returns = "owned"
release = "foo_destroy"

[[contract]]
function = "bar_process"
params = ["borrowed"]

# Error boundary: status in the return value, result through parameter 2.
[[error]]
function = "bar_process"
domain = "0x1003000000000001"
condition = "invalid_argument"
success = 0
value = 2

# Generic instantiation: the frontend instantiates the template and AMC records
# the concrete entity `abix_span_i32`.
[[instantiate]]
template = "abix_std::abix_span"
args = ["int32_t"]
as = "abix_span_i32"

# Optional target assertions. The target itself comes from [[import]].triple.
[target]
pointer_bits = 64
c_long_bits = 32

[[export]]
output = "build/mylib.abix"
```

## Configuration Section Details

### Global: `validation`

```toml
validation = "boundary"   # none | boundary | debug
```

`validation` is the global runtime boundary policy for generated code. It is recorded in the `.abix` artifact (optional `VALIDATION` section) so `amc generate` projects the same policy `amc build` used. It is a code-generation policy, not an ABI fact: it does not enter `TypeID`, `LayoutHash`, `CALL_ABI` or `ABIHash`.

| Value      | Generated behaviour                                                                                                                                                                                           |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `none`     | No generated boundary checks. Use only for trusted, hot paths.                                                                                                                                                |
| `boundary` | Every generated boundary entry validates typed string views (known encoding, matching type-level tag, valid flags, canonical empty). A violation aborts the call path. This is the default: the wire can lie. |
| `debug`    | The same checks are compiled only when `NDEBUG` is not defined.                                                                                                                                               |

The policy applies to generated C++ thunks and Zig slice/accessor helpers. The Rust safe facade still validates `&str` regardless of the policy; `none` never turns a checked `&str` into unchecked bytes. A typed string view's `encoding`/`flags` remains a wire value: `validation` controls whether generated code checks it, not whether the contract exists.

### `[package]`

| Field     | Type   | Description                                                     |
| --------- | ------ | --------------------------------------------------------------- |
| `name`    | string | Package name (recorded in the artifact and the metadata region) |
| `version` | string | Version string (independent of the `.abix` format version)      |

When `[plugin]` is present, `version` must be a strict `major.minor.patch` triple: ABIX encodes it as `abix_semver` and has no field for pre-release or build metadata. A leaf artifact keeps the old free-form version.

### `[plugin]` — module distribution policy

`[plugin]` describes how a module is distributed and loaded. It is policy, not an ABI fact: it never enters `TypeID`, `LayoutHash`, `CALL_ABI` or `ABIHash`. The policy is stored in the optional `PLUGIN_POLICY` section of the `.abix` image (and mirrored in `<artifact>.meta`); the section is not marked required, so a reader that predates it skips it. `amc build` writes both; `amc plugin manifest` reads the section and falls back to the sidecar. A module without `[plugin]` is a legal leaf module.

```toml
[plugin]
tier = "t3"                         # t3 | t4
host = "../../kernel/kernel.abix"   # host artifact: interface identity comes from here
host_build_id = "0x…"               # required for t4; 32 hex digits
loader = "vendor-aes"               # host registry loader_id (informational)
metadata_transport = "encrypted"    # embedded | encrypted | sidecar
image_layout = "standard"           # standard | virtualized
```

| Field                | Type   | Description                                                           |
| -------------------- | ------ | --------------------------------------------------------------------- |
| `tier`               | string | `t3` (declared interfaces) or `t4` (native internals, per host build) |
| `host`               | string | Host artifact path or name; required                                  |
| `host_build_id`      | string | 128-bit ELF BuildID of the host; required for `t4`                    |
| `loader`             | string | Host registry `loader_id`; recorded, not interpreted by AMC           |
| `metadata_transport` | string | How metadata reaches the host; `encrypted` forbids layout coverage    |
| `image_layout`       | string | `standard` or `virtualized` pre-pack image                            |

Unknown keys, unknown enum values and counts over the ABIX limits (64 dependencies, 256 capabilities, 255-byte names) fail the build. `t4` also rejects `[[adapt]]`: a T4 module owns the host layout, so a value-shape adapter would hide drift instead of reporting it.

### `[[requires]]` — a host interface this module needs

```toml
[[requires]]
interface = "IRenderBackend"   # must be provided by the host artifact
min = "1.0.0"
max = "1.9.9"                  # omit = any version
abi_hash = "0x…"               # optional exact ABI pin
```

`min`/`max` are inclusive **module** version bounds for the host artifact, `min` defaults to `0.0.0`, and omitting `max` means `ANY_VERSION`. The required interface name is proved against the host artifact; it is not a second version range (ABIX has no require-side interface version). `abi_hash` is the host's `ABIHash` when present; `0x` is optional. A requirement that names an interface this artifact defines is a contradiction and fails the build.

`amc build` records all of this in `.abix.meta`; `amc plugin manifest` reads it back and emits `abix_plugin_query`:

```bash
amc plugin manifest out/mod.abix --host out/kernel.abix -o amc_plugin.c
```

The emitter groups every `[[requires]]` onto the one host module, intersects their module-version ranges, and refuses a host artifact outside that range. `[[provides]]` uses the host's `interface_id` when the host declares the same contract; a same-name/different-contract interface is an error.

### `[[provides]]` — an interface this module implements

```toml
[[provides]]
interface = "IOverlay"   # must be defined by this file's [[interface]]
```

A capability AMC cannot prove is an error, never a guess: the name must match an `[[interface]]` record in the same artifact. The host's `interface_id` is what the capability carries, not a locally recomputed hash.

### `[[import]]`

Exactly one import per file. It selects the language frontend and the source.

| Field              | Type     | Description                                                                                 |
| ------------------ | -------- | ------------------------------------------------------------------------------------------- |
| `language`         | string   | `cpp` or `rust`. (`lua` / `zig` have no frontend and are used only with `amc generate -l`.) |
| `files`            | string[] | Source/header files to scan (relative to the `.abic.toml` directory)                        |
| `symbols`          | string[] | Types and functions that form the exported ABI surface                                      |
| `flags`            | string[] | Compiler flags for the frontend (optional)                                                  |
| `compile_commands` | string   | `compile_commands.json` path; when present it replaces `flags` (optional)                   |
| `triple`           | string   | LLVM target triple; `host` selects the toolchain default; omitted = host                    |

`files` and `symbols` are required. AMC scans only the listed files, not the whole project.

For `cpp` and `rust` imports, `triple` selects the compiler target and therefore the mangling ABI (Itanium vs MSVC), layouts and calling convention. When it is omitted, AMC uses the toolchain default for C++ and the rustc host triple for Rust. `[target]` only holds optional data-model assertions and never selects the compiler. The removed `arch` / `os` / `abi` / `endianness` keys are rejected with a migration message. Use `triple = "host"` to select the toolchain default explicitly. A `triple` cannot be combined with a `-target`/`--target` flag in `flags`.

`symbols` is a contract, not a filter: every entry must match a declaration in the imported files. A typo, a rename or a declaration removed by conditional compilation fails the build with `symbol '<name>' was not found in the imported files` instead of producing a smaller artifact. The same rule applies to `[[export]].symbols`.

### `[[export]]`

| Field     | Type     | Description                                                                                                     |
| --------- | -------- | --------------------------------------------------------------------------------------------------------------- |
| `output`  | string   | Output path of the `.abix` artifact, relative to the build directory                                            |
| `symbols` | string[] | Optional subset of the imported surface to project; every entry must resolve, exactly like `[[import]].symbols` |

### `[[owned]]` — release policy

| Field     | Type   | Description                                                                     |
| --------- | ------ | ------------------------------------------------------------------------------- |
| `type`    | string | Value type whose lifetime is managed by the library                             |
| `create`  | string | Factory function name (optional; `auto` emits a `Box::new` thunk for Rust)      |
| `destroy` | string | Release function name (required; `auto` emits a `Box::from_raw` thunk for Rust) |

### `[[contract]]` — per-interaction ownership

| Field      | Type     | Description                                             |
| ---------- | -------- | ------------------------------------------------------- |
| `function` | string   | Function whose return/parameters the contract describes |
| `returns`  | string   | Mode of the return value: `borrowed` / `owned` / `copy` |
| `release`  | string   | Release function name for an `owned` return             |
| `params`   | string[] | Positional modes for the parameters                     |

Ownership is a **contract, not a layout fact**: it never participates in `TypeID` / `LayoutHash` / `ABIHash`. An absent contract means `unspecified`; a reader must not infer `borrowed` or `owned`. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §9.

### `[[error]]` — error boundary

| Field       | Type       | Description                                                                                                                                        |
| ----------- | ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `function`  | string     | Function whose status/result the contract describes                                                                                                |
| `domain`    | string/int | **Required.** Non-zero 64-bit error identity domain (for example `"0x1003000000000001"`); a v1 declaration without it is rejected                  |
| `condition` | string/int | Generic condition for a failure (EPCD spelling such as `invalid_argument` or `std::errc::io_error`; default `unknown`)                             |
| `status`    | string     | `return` (default) or `parameter`; also `return_field` when the return value is an aggregate (emitted automatically for an `abix_result_*` return) |
| `success`   | int        | Status value that means success (default `0`)                                                                                                      |
| `value`     | int        | Parameter index carrying the result value (omit when the return value is the result)                                                               |

The error contract is v2: `domain` is mandatory and is recorded as the stable error identity, and `condition` maps the failure onto a frozen EPCD `GenericCondition` so unrelated domains remain comparable. A consumer can preserve an unknown status numerically instead of folding it into a generic failure. AMC no longer reads the v1 error schema; a declaration without `domain` fails the build with a migration diagnostic. It lets a backend turn a bare C status code into a typed result; a language-native exception/panic must not cross the ABI boundary. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §6.1. With `status = return_field` the status and value are fields of the returned record: when `[[expose]]` emits a thunk that returns `abix_result_*` it records `return_field` with the status and value field indices. A source frontend that returns an `abix_result_*` record is detected the same way even when the declaration writes `status = "return"`, so a consumer gets a typed `Result` for the exposed method.

### `[[error-set]]` — named error-code table

An error boundary can reference a named, versionless error set with `error_set = "Name"`. The set assigns stable numeric identities and generic conditions to failures without changing the boundary contract.

| Field       | Type       | Description                                                                   |
| ----------- | ---------- | ----------------------------------------------------------------------------- |
| `name`      | string     | **Required.** Unique set name; its identity is a hash of this name            |
| `domain`    | string/int | Optional non-zero domain; every referencing `[[error]]` must use the same one |
| `condition` | string/int | Default generic condition for codes without their own mapping                 |

Each `[[error-set.code]]` entry adds one code:

| Field       | Type       | Description                                                        |
| ----------- | ---------- | ------------------------------------------------------------------ |
| `name`      | string     | **Required.** Unique code name inside the set                      |
| `value`     | int        | **Required.** Non-zero positive `i32`; `0` is reserved for success |
| `condition` | string/int | Optional override of the set's default generic condition           |

```toml
[[error]]
function = "bar_process"
domain = "0x1003000000000001"
error_set = "DemoErrors"
success = 0
value = 2

[[error-set]]
name = "DemoErrors"
domain = "0x1003000000000001"

[[error-set.code]]
name = "invalid_input"
value = 1
condition = "invalid_argument"

[[error-set.code]]
name = "denied"
value = 2
condition = "permission_denied"
```

### `[[instantiate]]` — generic instantiation

| Field      | Type     | Description                                                                                                                      |
| ---------- | -------- | -------------------------------------------------------------------------------------------------------------------------------- |
| `template` | string   | Generic entity name (may be qualified, e.g. `abix_std::abix_span`)                                                               |
| `args`     | string[] | Canonical type arguments, e.g. `["int32_t"]`                                                                                     |
| `as`       | string   | Exported name of the concrete entity (also emitted as a source alias)                                                            |
| `contract` | string   | ABIX-STD contract to lower to: `sequence-view`, `string-view`, `optional` or `result` (optional; `purpose` is an accepted alias) |
| `element`  | string   | Element spelling the contract requires, e.g. `int` (optional; matched against the pointer's pointee `TypeID`)                    |
| `mutable`  | bool     | Require a non-const data pointer (optional, default `false`)                                                                     |

The **language frontend** performs the instantiation and the constraint check (Clang/Sema for C++); AMC coordinates the request and records the concrete ABI facts. ABIX records concrete entities, not generic parameters. When a `contract` is given, AMC also **lowers** the concrete type against that contract and records the result: `direct` (the type is already the boundary entity), `needs_adapter` (compatible shape, a thin adapter is generated), or a rejection. A successful instantiation does **not** by itself claim ABIX-STD contract compatibility. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §18.

### `[[view]]` — container accessor adapter

| Field           | Type   | Description                              |
| --------------- | ------ | ---------------------------------------- |
| `type`          | string | Container type (its layout stays opaque) |
| `data_accessor` | string | Function returning the data pointer      |
| `size_accessor` | string | Function returning the element count     |

Lowers a container to the sequence view through accessors (for example a `std::vector<T>`'s `data()`/`size()`), without exposing its internal layout. AMC generates a thin adapter; the borrow lifetime and invalidation conditions remain part of the caller's contract.

### `[[contract-type]]` — a non-template contract type

| Field      | Type   | Description                                     |
| ---------- | ------ | ----------------------------------------------- |
| `type`     | string | Concrete type (e.g. `abix_callback`, `DemoMap`) |
| `contract` | string | ABIX-STD contract: `callback` or `opaque`       |

For contract types that are not templates (a callback struct, or an opaque Map / Set handle), so no `[[instantiate]]` is needed. An `opaque` type is used through accessor operations; its layout is not consumed.

### `[[range]]` — iterable range adapter

| Field           | Type   | Description                              |
| --------------- | ------ | ---------------------------------------- |
| `type`          | string | Container type (its layout stays opaque) |
| `size_accessor` | string | Function returning the element count     |
| `at_accessor`   | string | Function returning element `index`       |

Exposes a non-contiguous container as an iterable range (length + indexed access) without assuming contiguous memory.

### `[[expose]]` — automatic capability generation

| Field         | Type     | Description                                                        |
| ------------- | -------- | ------------------------------------------------------------------ |
| `type`        | string   | Concrete type to expose (e.g. `widget::MemoryHistory`)             |
| `methods`     | string[] | Member function names to expose (inherited methods included)       |
| `constructor` | string[] | Constructor parameter spellings (omit/empty = default constructor) |
| `destructor`  | bool     | Emit a destroy entry (default `true`)                              |
| `opaque`      | bool     | Consumers see an opaque handle (default `true`)                    |

The C++ frontend emits `abix_<Type>_create/_destroy/_<method>` **thunks** and records them as ABI entities, so neither the producer nor the consumer writes an adapter by hand. Only public members are supported, and only representations the bridge can express: a parameter or return type that is not a known, layout-safe type is rejected (`... needs a contract`) rather than guessed at. A signature that mentions an ABIX-STD boundary type (`abix_span_*`, `abix_str_*`, `abix_result_*`) records the matching contract automatically; a native STL parameter type needs an explicit `[[adapt]]` mapping. An `abix_result_*` return binds to the error boundary automatically (see `[[error]]`).

### `[[zig.expose]]` — explicit Zig ABI function

| Field      | Type     | Description                                         |
| ---------- | -------- | --------------------------------------------------- |
| `function` | string   | ABI function name, selected by `[[import]].symbols` |
| `symbol`   | string   | Native symbol; defaults to `function`               |
| `returns`  | string   | ABI return spelling; default `void`                 |
| `params`   | string[] | ABI parameter spellings, in order                   |

The Zig source frontend parses the provable FFI subset only. A function exported from `comptime`, or declared in an `@import`ed module that is not listed in `[[import]].files`, cannot be read from source. `[[zig.expose]]` states its concrete C signature; every spelling resolves against the parsed layout, types and primitives, and the name must not collide with a parsed declaration. It is an explicit contract, not inference, and the function still has to be listed in `[[import]].symbols`. The same table does not parse or execute Zig code.

### `[thunks]` — generated thunk source

| Field    | Type   | Description                                                       |
| -------- | ------ | ----------------------------------------------------------------- |
| `output` | string | Path of the generated C thunk source (compiled into the producer) |

Required when `[[expose]]` is present.

### `[[adapt]]` — native↔ABIX-STD parameter adaptation

| Field      | Type   | Description                                                                                                                                                                                                                                                                       |
| ---------- | ------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `native`   | string | Native kind: `std::string`, `std::string_view`, `std::vector`, `std::span`, `String`, `&str`, `Vec`, `&[T]`, `Option` or `Box`                                                                                                                                                    |
| `target`   | string | ABIX-STD boundary type the parameter is marshalled onto (e.g. `abix_str8`, `abix_span_i32`, `abix_owner_<T>`, `abix_owned_str8`, `abix_owned_span_<T>`)                                                                                                                           |
| `element`  | string | Element spelling for `std::vector`/`std::span` (e.g. `int32_t`); ignored otherwise                                                                                                                                                                                                |
| `encoding` | string | Optional ABIX-STD encoding for a string adaptation (`utf8`, `utf16le`, ..., `gbk`, `cp932`, `cp949`). It desugars `target` into `abix_text_<enc>`; it is not a per-parameter annotation. `bytes` has no typed view; `latin1`, `shift_jis` and `euc_kr` are rejected as ambiguous. |

An STL type must not cross the boundary raw (see [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §18): a declared mapping is required before `[[expose]]` will adapt a method that takes it. `encoding = "gbk"` is configuration sugar: the target becomes `abix_text_gbk`, so the encoding is part of the type identity rather than a note on the parameter. On a match the generated thunk takes the boundary type and marshals it onto the native type (`std::string(data, len)`, `std::vector<T>(data, data + len)`, ...); the adapter is generated and linked, never inferred. Only **parameters** are adapted — a return value mapped to a borrowed view would dangle, so returns still need their own contract. Rust `String`/`&str`/`Vec`/`&[T]`/`Option` use the `[[rust.expose]]` wrapper and a generated `#[repr(C)]` boundary struct; `Vec`/`Option` accept primitive or local `#[repr(C)]` elements (owned `Vec` requires `Clone`), and `Box` maps to an explicit `*mut T` handle and requires an explicit `[[owned]]` create/destroy pair plus `[[contract]]` ownership modes. A non-const lvalue reference and a mutable `std::span<T>` are not adapted (writing back through a borrowed view is not modelled).

### `[[ignore]]` — acknowledge an unsupported construct

| Field         | Type   | Description                                                         |
| ------------- | ------ | ------------------------------------------------------------------- |
| `declaration` | string | Qualified declaration to accept, e.g. `ns::PackedHeader` or `Value` |
| `reason`      | string | Optional note kept with the configuration; documentation only       |

The C++ frontend is **fail-closed**: a declaration it cannot represent faithfully in the ABI model is reported with `file:line:column` and a reason, and `amc build` returns non-zero instead of writing an artifact that silently omits it. This covers union records, packed records (`__attribute__((packed))`, `#pragma pack`), anonymous struct/union members, colliding field names and flexible array members. `declaration` names the record; it also covers diagnostics reported below it (`Anon` covers `Anon::(anonymous)`). An `[[ignore]]` that matches nothing produces a warning, so a stale acknowledgement is visible. The Rust frontend does not yet report skipped items through this gate.

Ignoring a construct is an explicit promise that the producer and consumer agree on the omitted representation; it is not a substitute for a contract. Only names that the backend projects field-by-field are subject to the gate: STL, template and reference spellings stay opaque blobs, so their internal layout cannot corrupt a binding.

### `[[interface]]` — a named interface contract

| Field     | Type     | Description                                                                                                                  |
| --------- | -------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `name`    | string   | Interface name (part of its identity)                                                                                        |
| `version` | int      | Interface version (default `1`)                                                                                              |
| `methods` | string[] | Interface methods, **in slot order**; each names an already-recorded function whose signature becomes that method's contract |

The interface identity is a content hash over the name, version and ordered method signatures — not a class name and not a vtable address. It is a **contract, not a layout fact**: it never feeds `TypeID` / `LayoutHash` / `ABIHash`. See [`interface.md`](https://github.com/Sukanle/ABIX/blob/main/docs/abix/interface.md).

### `[[implements]]` — bind a concrete type to an interface

| Field           | Type     | Description                                                                                                                    |
| --------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------ |
| `interface`     | string   | The local `[[interface]]` this implementation satisfies                                                                        |
| `interface_ref` | string   | `<artifact>#<Interface>`: bind to the host's interface instead of a local declaration; mutually exclusive with `interface`     |
| `type`          | string   | The concrete type implementing it                                                                                              |
| `methods`       | string[] | In slot order, the recorded adapter function bound to each interface method; its count must equal the interface's method count |

`interface_ref` imports the host artifact's `InterfaceRecord` and method contracts verbatim: the capability and the binding carry the **host's** `interface_id` and `interface_version`, never a locally recomputed hash. The module must export every type the interface mentions; the adapter's return type and parameter order/types must match the host method, while its own name stays local. A same-name interface with a different contract, a missing host interface, or a different call shape fails the build. The host path is relative to the `.abic` file.

The binding maps `(interface_id, slot)` to an adapter function signature; the adapter's first parameter is the object handle. ABIX standardises no private vtable: a provider keeps its own layout and virtual functions, and the adapter is the only bridge. `amc generate -l cpp` projects each interface as `k<Name>Interface`, `k<Name>Version`, a `<Name>_<method>_fn` typedef, a `Traits` struct with a typed zero-based `Slots` table (`Traits::slots.<method>`) and the expected signatures, and — when every method takes the object handle first — an `UniqueInterfaceProxy<Traits>`-derived proxy class, so a consumer can declare, bind and call the interface without touching the provider's layout. See [`interface.md`](https://github.com/Sukanle/ABIX/blob/main/docs/abix/interface.md) and ABI-SPEC §19.

### `[target]`

| Field          | Type | Description                                                 |
| -------------- | ---- | ----------------------------------------------------------- |
| `pointer_bits` | uint | Optional assertion; must be `64` when present               |
| `c_long_bits`  | uint | Optional assertion; `32` or `64`, otherwise derived from OS |

`[target]` is an optional **assertion block**, not a second source of target facts. The concrete architecture, OS, ABI, pointer width and endianness are derived from `[[import]].triple` and recorded in the artifact. An assertion that disagrees with the derived facts is a configuration error.

The former `arch`, `os`, `abi` and `endianness` keys were removed and are rejected with a migration message. Runtime verification still reads the recorded facts, so unknown facts are reported as `unverifiable` rather than assumed compatible. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §10.

> **Platform support:** AMC and ABIX support 64-bit platforms only; 32-bit and 16-bit targets are rejected. See [platform support](../architecture/platform-support.md).

## Runtime Modes

### `static`

All ABI information is determined at compile time, generating `constexpr` metadata and `MapPrivate`.

```
.abic → AMC → .abix → AMC → .abix.hpp → Compiler → inline
```

### `dynamic`

All ABI information is loaded at runtime, queried dynamically via `mmap` + Registry.

```
.abic → AMC → .abix → Runtime → mmap → Registry → dynamic query
```

### `hybrid` (recommended)

Known ABIs take the static path, unknown ABIs take the dynamic path.

```mermaid
flowchart TD
    A[".abix"]

    A --> B["Known ABI"]
    A --> C["Unknown ABI"]

    B --> B1["Compile-time"]
    B1 --> B2["MapPrivate"]
    B2 --> B3["zero/low overhead"]

    C --> C1["Runtime"]
    C1 --> C2["Registry"]
    C2 --> C3["dynamic compatibility"]
```

## Relationship with .abix

```mermaid
flowchart TD
    A[".abic<br/>Intent/Policy"]
    B["AMC"]
    C[".abix<br/>ABI Artifact<br/>+ ABI IR"]

    A --> B
    B --> C
```

- `.abic` is input: describes intent
- `.abix` is output: records facts
- AMC is the compiler: transforms intent into facts

**The Source of Truth is always `.abix`**, not `.abic`. `.abic` is only used at build time and does not participate at runtime.

## Minimal Example

Export a single type; everything else takes a default:

```toml
[package]
name = "minimal"
version = "1.0"

[[import]]
language = "cpp"
files = ["src/foo.hpp"]
symbols = ["Foo"]

[[export]]
output = "build/minimal.abix"
```

AMC records the compiler target facts and fills in defaults for the optional contracts.

## Design Principles

1. **Declarative**: describes "what you want", not "how to do it"
2. **Human-readable**: TOML format, easy to hand-write and version-control
3. **Completable**: all optional fields have sensible defaults
4. **Decoupled from version**: the package `version` is independent of the `.abix` format version
5. **Build-time only**: no dependency on `.abic` at runtime
6. **Contracts are additive**: ownership / error / target sections are optional and never change `TypeID` / `LayoutHash` / `ABIHash`
