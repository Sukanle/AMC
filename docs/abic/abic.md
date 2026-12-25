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
| Declare source         | `[[expose]]`                | Language and the files to scan, plus optional flags / compilation database |
| Declare export scope   | `[[expose]].symbols`        | Which types and functions form the exported ABI surface                    |
| Declare output         | `[[expose]].output`         | Where the `.abix` artifact is written                                      |
| Declare ownership      | `[[owned]]`, `[[contract]]` | Release policies and per-interaction ownership modes                       |
| Declare error boundary | `[[error]]`                 | Where a function reports status and carries its result                     |
| Declare target         | `[[expose]].triple`         | Compiler target; `[target]` only holds optional assertions                 |

## Format: TOML

`.abic` is intended for **humans**, therefore it uses a readable format like TOML.

## Complete Example

```toml
[package]
name = "mylib"
version = "2.0"

[[expose]]
output = "build/mylib.abix"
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

# Optional target assertions. The target itself comes from [[expose]].triple.
[target]
pointer_bits = 64
c_long_bits = 32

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

### `[options]` and `[default]`

```toml
[options]
allow_bring_expose_conflict = false   # true: warning instead of error; expose wins
exception_barrier = "none"            # none | fallback (catch escaping C++ exceptions)

[default]
encoding = "utf8"                     # default string encoding for bring adaptation (utf8, gbk, ...)
```

`[options].allow_bring_expose_conflict` controls the source marker conflict between `[[amc(expose)]]` and `[[amc(bring)]]` on the same declaration (default: fail closed). `[options].exception_barrier = "fallback"` wraps generated C++ thunks in `try`/`catch` and reports escaping exceptions without requiring `abix_result_*`: a non-void thunk returns `int` status (`0` success, `1` exception, `2` invalid/null out pointer) and takes a trailing `R *out` plus `abix_str8 *error` (void thunks take only `abix_str8 *error`); the error view is a borrowed UTF-8 message valid until the next fallback call on the same thread. Functions returning `abix_result_*` keep their typed error contract. The option also changes the registered ABI signatures, so consumers and projections see the status/out/error shape; the consumer-side class projection rethrows `std::runtime_error(message)`. The default `"none"` keeps the plain C ABI signatures. `[default].encoding` is the fallback string encoding when a target `.abix` does not fix one. The removed `[[import]]` / `[[export]]` tables and the old language-specific `[[*.expose]]` tables are rejected with migration diagnostics.

### `[[expose]]`

Exactly one `[[expose]]` per file. It selects the language frontend and the source that is imported into the ABIX contract (source → ABIX).

| Field              | Type               | Description                                                                                            |
| ------------------ | ------------------ | ------------------------------------------------------------------------------------------------------ |
| `language`         | string             | `cpp` or `rust`. (`lua` / `zig` have no frontend and are used only with `amc generate -l`.)            |
| `files`            | string[]           | Source/header files to scan (relative to the `.abic.toml` directory)                                   |
| `symbols`          | string[]           | Types and functions that form the exported ABI surface                                                 |
| `flags`            | string[]           | Compiler flags for the frontend (optional)                                                             |
| `compile_commands` | string             | `compile_commands.json` path; when present it replaces `flags` (optional)                              |
| `triple`           | string             | LLVM target triple; `host` selects the toolchain default; omitted = host                               |
| `output`           | string or string[] | Optional `.abix` output path(s), relative to the build directory; absent for import/bridge-only builds |

`files` is required. `symbols` is an explicit export list; it may be omitted when source attribute markers (e.g. `[[amc(expose)]]`) already select declarations. AMC scans only the listed files, not the whole project. For `cpp` and `rust` exposes, `triple` selects the compiler target and therefore the mangling ABI (Itanium vs MSVC), layouts and calling convention. `[target]` only holds optional data-model assertions and never selects the compiler. The removed `arch` / `os` / `abi` / `endianness` keys are rejected with a migration message.

`symbols` is a contract, not a filter: every entry must match a declaration in the imported files. A typo, a rename or a declaration removed by conditional compilation fails the build with `symbol '<name>' was not found in the imported files` instead of producing a smaller artifact.

### `[[owned]]` — release policy

| Field     | Type   | Description                                                                     |
| --------- | ------ | ------------------------------------------------------------------------------- |
| `type`    | string | Value type whose lifetime is managed by the library                             |
| `create`  | string | Factory function name (optional; `auto` emits a `Box::new` thunk for Rust)      |
| `destroy` | string | Release function name (required; `auto` emits a `Box::from_raw` thunk for Rust) |

`create` (when present) must return the owned type or a pointer to it; `destroy` must take exactly one such handle and return `void` or an integer status.

### `[[contract]]` — per-interaction ownership

| Field      | Type     | Description                                             |
| ---------- | -------- | ------------------------------------------------------- |
| `function` | string   | Function whose return/parameters the contract describes |
| `returns`  | string   | Mode of the return value: `borrowed` / `owned` / `copy` |
| `release`  | string   | Release function name for an `owned` return             |
| `params`   | string[] | Positional modes for the parameters                     |

Ownership is a **contract, not a layout fact**: it never participates in `TypeID` / `LayoutHash` / `ABIHash`. An absent contract means `unspecified`; a reader must not infer `borrowed` or `owned`. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §9.

Mode words other than `borrowed`/`borrow`, `owned`/`owned-view`, and `copy` fail closed. When `returns = "owned"`, `release` must take a single handle compatible with the return value and return `void` or an integer status; `params` may not exceed the declared parameter count. `[[implements]]` bindings are signature-checked against their interface methods for both local and `interface_ref` interfaces (a local interface may declare a generic `void*` handle parameter that a concrete pointer adapter narrows). These checks run on the effective configuration after source attributes override TOML entries, so an override cannot bypass them.

### `[[error]]` — error boundary

| Field       | Type       | Description                                                                                                                                        |
| ----------- | ---------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `function`  | string     | Function whose status/result the contract describes                                                                                                |
| `domain`    | string/int | **Required.** Non-zero 64-bit error identity domain (for example `"0x1003000000000001"`); a v1 declaration without it is rejected                  |
| `condition` | string/int | Generic condition for a failure (EPCD spelling such as `invalid_argument` or `std::errc::io_error`; default `unknown`)                             |
| `status`    | string     | `return` (default) or `parameter`; also `return_field` when the return value is an aggregate (emitted automatically for an `abix_result_*` return) |
| `success`   | int        | Status value that means success (default `0`)                                                                                                      |
| `value`     | int        | Parameter index carrying the result value (omit when the return value is the result)                                                               |

The error contract is v2: `domain` is mandatory and is recorded as the stable error identity, and `condition` maps the failure onto a frozen EPCD `GenericCondition` so unrelated domains remain comparable. A consumer can preserve an unknown status numerically instead of folding it into a generic failure. AMC no longer reads the v1 error schema; a declaration without `domain` fails the build with a migration diagnostic. It lets a backend turn a bare C status code into a typed result; a language-native exception/panic must not cross the ABI boundary. See [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §6.1. With `status = return_field` the status and value are fields of the returned record: when `[[bring]]` emits a thunk that returns `abix_result_*` it records `return_field` with the status and value field indices. A source frontend that returns an `abix_result_*` record is detected the same way even when the declaration writes `status = "return"`, so a consumer gets a typed `Result` for the exposed method.

### `[[error-set]]` — named error-code table

An error boundary can reference a named, versionless error set with `error_set = "Name"`. The set assigns stable numeric identities and generic conditions to failures without changing the boundary contract.

| Field       | Type       | Description                                                                   |
| ----------- | ---------- | ----------------------------------------------------------------------------- |
| `name`      | string     | **Required.** Unique set name; its identity is a hash of this name            |
| `domain`    | string/int | Optional non-zero domain; every referencing `[[error]]` must use the same one |
| `condition` | string/int | Default generic condition for codes without their own mapping                 |

Each `[[error-set.code]]` entry adds one code (an inline `code = [{ ... }]` array on `[[error-set]]` is equivalent):

| Field       | Type       | Description                                                        |
| ----------- | ---------- | ------------------------------------------------------------------ |
| `name`      | string     | **Required.** Unique code name inside the set                      |
| `value`     | int        | **Required.** Non-zero positive `i32`; `0` is reserved for success |
| `condition` | string/int | Optional override of the set's default generic condition           |

The C++ source attribute takes the same list through `codes = [{ name = "...", value = 1, condition = "..." }]`; `condition` is optional per code, and a malformed table or non-positive value fails the build with a `file:line:column` diagnostic:

```cpp
struct [[abix(error-set, name = "DemoErrors", domain = "0x1003000000000001",
              codes = [{ name = "invalid_input", value = 1, condition = "invalid_argument" },
                       { name = "denied", value = 2, condition = "permission_denied" }])]] DemoTag {};
```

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

### `[[bring]]` — consumer target artifact and capability generation

`[[bring]]` has two roles:

1. Consumer target artifact (ABIX → source): one `[[bring]]` entry may declare `artifact = "vendor/libfoo.abix"` (string or array of strings) to point at the target `.abix` used by C++ `bring` declarations and `amc generate -p iwyu`.
2. Type capability generation (old `[[expose]]`, unchanged fields):

| Field         | Type     | Description                                                        |
| ------------- | -------- | ------------------------------------------------------------------ |
| `type`        | string   | Concrete type to expose (e.g. `widget::MemoryHistory`)             |
| `methods`     | string[] | Member function names to expose (inherited methods included)       |
| `constructor` | string[] | Constructor parameter spellings (omit/empty = default constructor) |
| `destructor`  | bool     | Emit a destroy entry (default `true`)                              |
| `opaque`      | bool     | Consumers see an opaque handle (default `true`)                    |

The C++ frontend emits `abix_<Type>_create/_destroy/_<method>` **thunks** and records them as ABI entities, so neither the producer nor the consumer writes an adapter by hand. Only public members are supported, and only representations the bridge can express: a parameter or return type that is not a known, layout-safe type is rejected (`... needs a contract`) rather than guessed at. A signature that mentions an ABIX-STD boundary type (`abix_span_*`, `abix_str_*`, `abix_result_*`) records the matching contract automatically; a native STL parameter type needs an explicit `[[adapt]]` mapping. An `abix_result_*` return binds to the error boundary automatically (see `[[error]]`).

### `[[cpp.bring]]` — explicit C++ free-function export

| Field      | Type     | Description                                                                                                                           |
| ---------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| `function` | string   | Qualified source function name (e.g. `math::add`); it must be a free or namespace function                                            |
| `as`       | string   | Exported C symbol; defaults to `abix_<sanitized qualified name>` (overloads add a deterministic identity suffix when `as` is omitted) |
| `params`   | string[] | Optional ordered ABI parameter type spellings used to select one overload (e.g. `["int32_t", "double"]`)                              |
| `returns`  | string   | Optional return type spelling used as an additional selector check (e.g. `int32_t`)                                                   |

The source function does not have to be `extern "C"`. AMC records it in the ABI and emits a small `extern "C"` wrapper in the `[thunks]` source that calls the source function. Only representations the bridge can express are accepted: parameters may use a declared `[[adapt]]` mapping, returns must be layout-safe (an `abix_result_*` return binds to the error boundary automatically). For overloaded functions an explicit `params` (and optionally `returns`) selector picks one overload; type spellings are resolved to ABI type identities, so fixed-width aliases such as `int32_t` match the canonical `int` record. An overload set without a selector fails closed with the candidate signatures listed; a selector matching no or more than one overload is also an error. When `as` is omitted for an overloaded function, the symbol gets a deterministic identity suffix (`abix_<name>_<identity>`). The wrapper is also projected as an ABI function entry, so consumers can resolve it through the `.abix` contract like any other function. When the imported file is a C++ module interface (`.cppm` / `.ixx` / `.cxxm`), the generated thunk emits `import <module>;` instead of including the file; the build compiles the interface to a BMI and supplies it to the thunk compiler.

### C++ source markers — `[[abix(...)]]` and `[[amc(expose)]]`

`[[amc(expose)]]` takes no arguments and selects the annotated record or free function automatically, without `[[expose]].symbols` or a `[[cpp.bring]]` entry; a source marker overrides a matching TOML `[[cpp.bring]]` declaration for the same function. The C ABI entry name of a free function is declared with `[[abix(expose, name = "symbol")]]` (`name` is optional, must be a valid C identifier, and must be unique across exported functions); it may be combined with `[[amc(expose)]]` or stand alone, and a source `name` overrides the TOML `as`. The old `[[amc(expose, as = "...")]]` spelling fails closed with a migration diagnostic. C++ grammar requires the attribute after `export` and, for a class/struct, after the class key (`export struct [[amc(expose)]] Point { ... };`, `export [[amc(expose)]] int64_t add(Point a, Point b);`).

`[[amc(expose)]]` on public member functions and constructors synthesizes an opaque-handle capability for the owner type, equivalent to a `[[bring]]` entry with `opaque = true` and `destructor = true`:

```cpp
struct Counter {
    [[amc(expose)]] explicit Counter(int start) : value(start) {}
    [[amc(expose)]] int32_t get() const { return value; }
    [[amc(expose)]] void add(int32_t delta) { value += delta; }
    int32_t hidden() const;   // not marked: no thunk, no ABI entry
};
```

Each distinct marked member-function name becomes an `abix_<Type>_<method>` thunk (methods are matched by name like `[[bring]]`, so a marked overloaded name exposes its overload set). A marked constructor supplies the `create` parameter spellings; more than one marked constructor for a type is rejected. `destroy` is generated by default; unmarked member functions are not exported. The record marker itself is optional for member capability export; a record marked with `[[amc(expose)]]` and no marked members stays a plain data record. A source-derived capability overrides a matching TOML `[[bring]]` entry for the same type. `[[amc(expose)]]` accepts no arguments on records, members and free functions; the free-function ABI entry name is `[[abix(expose, name = "...")]]` (free functions only), and unknown arguments fail closed with a `file:line:column` diagnostic.

`[[abix(...)]]` declares a contract next to the C++ declaration it describes; AMC scans the raw source prefix because Clang does not know the vendor attribute and drops it from the AST. Every attribute takes an attribute kind followed by optional `key = value` arguments; values are strings, integers or string arrays. An attached record defaults `type`/`name` to its qualified record name, and an attached function defaults `function` to its qualified function name.

| Source attribute            | TOML equivalent      | Arguments (besides the kind)                                                            |
| --------------------------- | -------------------- | --------------------------------------------------------------------------------------- |
| `[[abix(owned, ...)]]`      | `[[owned]]`          | `type`, `create`, `destroy`                                                             |
| `[[abix(contract, ...)]]`   | `[[contract]]`       | `function`, `returns`, `release`, `params = ["..."]`                                    |
| `[[abix(error, ...)]]`      | `[[error]]`          | `function`, `domain` (required), `condition`, `error_set`, `status`, `success`, `value` |
| `[[abix(error-set, ...)]]`  | `[[error-set]]`      | `name`, `domain`, `condition`, `codes = [{ name, value, condition }]`                   |
| `[[abix(interface, ...)]]`  | `[[interface]]`      | `name`, `version`, `methods = ["..."]`                                                  |
| `[[abix(implements, ...)]]` | `[[implements]]`     | `interface` or `interface_ref`, `type`, `methods = ["..."]`                             |
| `[[abix(expose, ...)]]`     | `[[cpp.bring]]` `as` | `name` (free functions only; names the C ABI entry)                                     |

`[[amc(ignore)]]` (optional `reason = "..."`) is the in-source equivalent of `[[ignore]]`: it selects the declaration and explicitly accepts an unsupported construct (for example a union or packed record) instead of failing closed; an ignore marker that matches no unsupported construct warns like the TOML entry.

`[[amc(adapt, param = "name"|index, target = "abix_...")]]` on a function or method adapts one parameter slot of that declaration to an ABIX-STD boundary type. `param` is the declared parameter name or its zero-based index (the implicit `this` is not counted); `target` is the complete boundary type spelling — `abix_str8`/`abix_str16`/`abix_str32` or a known `abix_text_<encoding>` for `std::string`/`std::string_view`, and `abix_span_<element>` for `std::vector`/`std::span`. There are no separate `native`, `element`, `encoding` or `owned` keys: the C++ parameter type comes from Clang and the target name is the single source of the boundary contract.

```cpp
[[amc(expose)]]
[[amc(adapt, param = "text", target = "abix_text_gbk")]]
int32_t gbk_len(const std::string& text);

[[amc(expose)]]
[[amc(adapt, param = 0, target = "abix_span_i32")]]
int32_t sum_values(const std::vector<int32_t>& values);
```

The mapping is scoped to the attached declaration and overrides a module-wide TOML `[[adapt]]` default for that parameter slot; unmarked declarations keep the TOML default. The same native type may map to different targets in different functions or even in two parameters of one function when each slot is named. A return slot uses a separate form: `[[amc(adapt, returns = "abix_owned_str8")]]` (or an 8-bit `abix_owned_text_<encoding>`, or `abix_owned_span_<element>` for `std::vector<T>`); returning a borrowed view target is rejected, and `returns` cannot be combined with `param`/`target` on the same attribute. Unknown parameter names/indexes, duplicate slot mappings, unsupported native types and incompatible target spellings also fail closed at the attribute's `file:line:column`.

```cpp
[[amc(expose)]]
[[amc(adapt, returns = "abix_owned_str8")]]
std::string title() const;

[[amc(expose)]]
[[amc(adapt, returns = "abix_owned_span_i32")]]
std::vector<int32_t> values();
```

The attribute arguments mirror the corresponding TOML table and go through the same resolvers. A declaration carrying `[[abix(...)]]` is selected for ABI extraction even without `[[expose]].symbols`, but `[[abix(...)]]` only records contract facts — exposing a C ABI symbol still requires `[[amc(expose)]]`, `[[cpp.bring]]` or `[[bring]]`. Source attributes are merged into the in-memory configuration with source precedence: an entry whose identity (`owned.type`, `contract.function`, `error.function`, `error-set.name`, `interface.name`, or the `implements` type/interface target) matches a source attribute is replaced by it, while unrelated TOML entries stay. Effective provenance is recorded in `.abix.meta` as `[[config_source]]` entries with `table`, `identity`, `origin = "source" | "toml"`, optional `attribute` (for example `abix(contract)`) and `value` (for example an `[[abix(expose)]]` name), and source `file`/`line`/`column`; overwritten TOML entries appear only as source, while untouched TOML entries keep `origin = "toml"`. The `[[owned]]`/`[[contract]]`/`[[implements]]` signature cross-checks above run after the override merge, so a source override still has to satisfy the actual function signatures. Unknown kinds/arguments, malformed values or an invalid attribute fail closed with a file:line:column diagnostic. While AMC suppresses the unknown-attribute warning during its own Clang analysis, the user's compiler may still warn about the vendor attribute.

### C++ consumer `bring` markers — `[[amc(bring)]]` and `[[abix(bring, ...)]]`

`bring` is the ABIX → source direction used by a C++ consumer. The consumer file is listed in `[[expose]].files` and `[[bring]].artifact` names the target `.abix`. Two declaration forms are accepted:

```cpp
// Full C++ declaration + default configuration
struct [[amc(bring)]] Point;
[[amc(bring)]]
int64_t add(Point a, Point b);

// Attribute-only declaration (semicolon): signature parsed from the attribute
[[abix(bring, name = "add", params = ["Point", "Point"], returns = "int64_t")]];
```

An explicit `[[abix(bring, ...)]]` can also be attached to a declaration. It supports `name` (ABI canonical name), `symbol` (native linker symbol), `params` and `returns`, plus `size`/`align` on type declarations; explicit constraints are cross-checked against the target `.abix` and the C++ layout. The mapping precedence is: explicit attribute > target `.abix` boundary type > TOML `[[adapt]]` > `[default].encoding` > built-in default (`std::string`/`std::string_view` map to text views, `std::vector`/`std::span` to span views; target `.abix` wins when a boundary type is already recorded).

AMC validates the declaration against the target `.abix` (0 or multiple matches fail closed), accepts a forward-declared type only when the target `.abix` carries its layout, and generates declaration/implementation pairs so the consumer calls the declared function directly (`add`). Output paths:

- HPP/CPP inputs: `generated/abix/bring.hpp` + `generated/abix/bring.cpp`;
- `.cppm`/`.ixx`/`.cxxm` module inputs: `generated/abix/bring.cppm` exporting `skl.amc.generated.<input module name>` (the package segment is replaced by the input module name).

The generated wrapper calls the target native symbol at link time and emits `static_assert` checks for `sizeof`/`alignof`/`offsetof` and signatures. A declaration carrying both `[[amc(bring)]]` and `[[amc(expose)]]` fails closed unless `[options].allow_bring_expose_conflict = true` (warning; expose wins). `bring` declarations are not written back to the exported `.abix` surface. Standalone `a.bring` files, Rust/Zig bring markers and automatic signature-dependency closure are deferred; incomplete forward declarations with no layout source fail closed.

### Rust source markers — `#[amc(expose)]`, `#[abix(expose, ...)]` and `#[abix(owned|contract|error|error-set|interface|implements)]`

The Rust frontend scans attributes attached to free functions and `struct`/`enum`/`union` definitions. `#[amc(expose)]` selects the declaration automatically without `[[expose]].symbols` or a `[[rust.bring]]` entry. On a type definition the companion `amc-rust-macros` proc macro (in `tools/amc-rust-macros`) injects `#[repr(C)]` and the source scanner treats the marked type as C layout; on a free function it selects the generated export wrapper. `#[abix(expose, name = "<symbol>")]` names the C ABI entry of a free function: `name` is optional, must be a valid C identifier and must be unique across exported functions. It may be combined with `#[amc(expose)]` or stand alone, and source selection overrides a matching TOML `[[rust.bring]]` entry (including its `as`). `#[amc(expose)]` takes no arguments; `as` on it, unknown `#[amc(...)]`/`#[abix(...)]` kinds, `#[abix(expose)]` on a type, markers on fields/parameters and functions with a receiver fail closed with a `file:line:column` diagnostic. Source-marked functions go through the same parameter/return `[[adapt]]`, owned `Box` and `[[contract]]` validation and write to `generated/abix/bridge.rs` when `[thunks]` is omitted, exactly like `[[rust.bring]]`. Markers record `[[source_origin]]` rows and appear in `.abix.meta` as `[[config_source]]` entries with `origin = "source"`; untouched TOML `[[rust.bring]]` entries keep `origin = "toml"`.

Contract attributes mirror the C++ names and arguments: `#[abix(owned, ...)]` on a type definition, `#[abix(contract, ...)]`/`#[abix(error, ...)]` on a function, `#[abix(interface, ...)]`/`#[abix(error-set, ...)]` (also spelled `error_set`) on a type definition, and `#[abix(implements, ...)]` on the concrete type. The frontend parses string/integer/boolean arguments, arrays and arrays-of-tables (for `error-set` `codes`) and validates them with the same shared sidecar writer as C++; the emitted `.attrs.toml` (`[[owned]]`, `[[contract]]`, `[[interface]]`, `[[implements]]`, `[[error]]`, `[[error-set]]`) goes through the same source-precedence merge, signature cross-checks and provenance as C++. The proc macro injects `#[repr(C)]` for `#[abix(...)]` on type definitions too, and source `owned`/`contract` entries also feed the Rust frontend's own wrapper synthesis (auto Box thunks and owned contracts). Unknown kinds/arguments, mistyped values and contract attributes attached to fields or parameters fail closed with a `file:line:column` diagnostic.

### `[[zig.bring]]` — explicit Zig ABI function

| Field      | Type     | Description                                         |
| ---------- | -------- | --------------------------------------------------- |
| `function` | string   | ABI function name, selected by `[[expose]].symbols` |
| `symbol`   | string   | Native symbol; defaults to `function`               |
| `returns`  | string   | ABI return spelling; default `void`                 |
| `params`   | string[] | ABI parameter spellings, in order                   |

The Zig source frontend parses the provable FFI subset only. A function exported from `comptime`, or declared in an `@import`ed module that is not listed in `[[expose]].files`, cannot be read from source. `[[zig.bring]]` states its concrete C signature; every spelling resolves against the parsed layout, types and primitives, and the name must not collide with a parsed declaration. It is an explicit contract, not inference, and the function still has to be listed in `[[expose]].symbols`. The same table does not parse or execute Zig code.

### `[thunks]` — generated thunk source override

| Field    | Type   | Description                                                                                                                     |
| -------- | ------ | ------------------------------------------------------------------------------------------------------------------------------- |
| `output` | string | Optional explicit path of the generated C/C++/Rust bridge source. Omitting it uses the standard `generated/abix/` layout below. |

When `[thunks]` is omitted, C++ bridge source is written to `generated/abix/bridge.cpp` and Rust wrapper source to `generated/abix/bridge.rs` next to `.abic.toml` (creating the directory if needed). An explicit `output` is kept as the legacy single-file override and does not generate the standard layout.

### Generated bridge layout (`generated/abix/`)

A build without an explicit `[thunks].output` materializes the standard bridge layout next to `.abic.toml`:

- `bridge.cpp` (C++: `[[amc(expose)]]`, `[[cpp.bring]]`, `[[bring]]` wrappers) or `bridge.rs` (Rust `[[rust.bring]]` wrappers). Headers in `bridge.cpp` are included relative to the bridge directory (`../../<header>`) so the generated source resolves from `generated/abix/`. A C++ thunk that exposes type capabilities imports the `skl.abix.interface` and `skl.abix.conf` modules and defines `abix_module_query` directly; its manifest version comes from `skl::abix::MANIFEST_VERSION`. A thunk with adapted string or sequence parameters imports `skl.abix.std` and, for string boundary records, includes `SKL/ABIX/CABI/STD/String.h`.
- `metadata.c`: a C translation unit embedding the artifact's ABIX Metadata Region in `.abix.metadata` (`.abix` on PE, `__DATA,__abix_metadata` on Mach-O). Compile it with a C compiler and link the object (the `metadata_table.o`) into the producer; `amc metadata --from-elf` and loaders can then read the module contract from the built binary.
- `manifest.json` (`amc.bridge/1`): deterministic index with package identity, language, the bridge path relative to the config directory (`null` when no bridge source exists) and one entry per export: configured `output`, the `.abix` copy name, the metadata source file and its C symbol.
- a byte-identical copy of each exported `.abix`. A single export uses `metadata.c` and `amc_metadata_region`; multiple exports use `metadata_<stem>.c` and `amc_metadata_region_<stem>` and de-duplicate colliding artifact names.

`[[zig.bring]]` currently emits no bridge source, so a Zig build does not create the layout.

`amc generate -l cpp` additionally writes `amc_class_projection.cppm` when the artifact carries exposed handle types with a constructor and destructor. The module name is `skl.amc.generated.<package>.classes`; it preserves the producer's class names/namespaces and standard-library method signatures (`std::string`, `std::string_view`, `std::vector<T>`, primitives), converts to/from the C ABI boundary thunks and owned views, and (under `[options].exception_barrier = "fallback"`) rethrows caught exceptions as `std::runtime_error(message)`. Class methods are emitted `const` and the wrapper is move-only; the consumer compiles the module interface object like any other C++ module and links it with the producer library, so the same consumer code can switch between the producer source header and the binary projection. Unsupported record/pointer method signatures are skipped rather than guessed.

### `[[adapt]]` — native↔ABIX-STD parameter adaptation

| Field      | Type   | Description                                                                                                                                                                                                                                                                       |
| ---------- | ------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `native`   | string | Native kind: `std::string`, `std::string_view`, `std::vector`, `std::span`, `String`, `&str`, `Vec`, `&[T]`, `Option` or `Box`                                                                                                                                                    |
| `target`   | string | ABIX-STD boundary type the parameter is marshalled onto (e.g. `abix_str8`, `abix_span_i32`, `abix_owner_<T>`, `abix_owned_str8`, `abix_owned_span_<T>`)                                                                                                                           |
| `element`  | string | Element spelling for `std::vector`/`std::span` (e.g. `int32_t`); ignored otherwise                                                                                                                                                                                                |
| `encoding` | string | Optional ABIX-STD encoding for a string adaptation (`utf8`, `utf16le`, ..., `gbk`, `cp932`, `cp949`). It desugars `target` into `abix_text_<enc>`; it is not a per-parameter annotation. `bytes` has no typed view; `latin1`, `shift_jis` and `euc_kr` are rejected as ambiguous. |

An STL type must not cross the boundary raw (see [`ABI-SPEC.md`](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md) §18): a declared mapping is required before `[[bring]]` will adapt a method that takes it. `encoding = "gbk"` is configuration sugar: the target becomes `abix_text_gbk`, so the encoding is part of the type identity rather than a note on the parameter. A source-level `[[amc(adapt, param = ..., target = ...)]]` marker overrides this module-wide default for the attached declaration's parameter slot (source precedence); see the C++ source-markers section. On a match the generated thunk takes the boundary type and marshals it onto the native type (`std::string(data, len)`, `std::vector<T>(data, data + len)`, ...); the adapter is generated and linked, never inferred.

**Owned returns:** a return value uses an owned ABIX-STD copy so the consumer owns and releases it: `std::string`/`std::string_view` map to `abix_owned_str8` (or an 8-bit `abix_owned_text_<encoding>`) and `std::vector<T>` maps to `abix_owned_span_<T>`. A module-wide `[[adapt]]` entry whose target is an owned type applies to return slots (borrowed targets keep applying to parameter slots); a source marker states it as `[[amc(adapt, returns = "abix_owned_str8")]]`. The generated thunk heap-allocates the value, fills the `view` and `owner` envelope (mode `ABIX_OWNER_OWNED`, `owner.destroy` releases the allocation), and the consumer releases it through `owner.destroy(owner.object)` or the generated owned-view RAII wrapper. Returning a borrowed view is rejected because it would dangle. Rust `String`/`&str`/`Vec`/`&[T]`/`Option` use the `[[rust.bring]]` wrapper and a generated `#[repr(C)]` boundary struct; `Vec`/`Option` accept primitive or local `#[repr(C)]` elements (owned `Vec` requires `Clone`), and `Box` maps to an explicit `*mut T` handle and requires an explicit `[[owned]]` create/destroy pair plus `[[contract]]` ownership modes. A non-const lvalue reference and a mutable `std::span<T>` are not adapted (writing back through a borrowed view is not modelled).

### `[[ignore]]` — acknowledge an unsupported construct

| Field         | Type   | Description                                                         |
| ------------- | ------ | ------------------------------------------------------------------- |
| `declaration` | string | Qualified declaration to accept, e.g. `ns::PackedHeader` or `Value` |
| `reason`      | string | Optional note kept with the configuration; documentation only       |

The C++ frontend is **fail-closed**: a declaration it cannot represent faithfully in the ABI model is reported with `file:line:column` and a reason, and `amc build` returns non-zero instead of writing an artifact that silently omits it. This covers union records, packed records (`__attribute__((packed))`, `#pragma pack`), anonymous struct/union members, colliding field names and flexible array members. `declaration` names the record; it also covers diagnostics reported below it (`Anon` covers `Anon::(anonymous)`). An `[[ignore]]` that matches nothing produces a warning, so a stale acknowledgement is visible. The Rust frontend does not yet report skipped items through this gate.

A C++ declaration can carry the acknowledgement directly as `[[amc(ignore)]]` or `[[amc(ignore, reason = "..." )]]`; the source marker selects the declaration and accepts the construct without a TOML entry.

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

`[target]` is an optional **assertion block**, not a second source of target facts. The concrete architecture, OS, ABI, pointer width and endianness are derived from `[[expose]].triple` and recorded in the artifact. An assertion that disagrees with the derived facts is a configuration error.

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

[[expose]]
output = "build/minimal.abix"
language = "cpp"
files = ["src/foo.hpp"]
symbols = ["Foo"]

```

AMC records the compiler target facts and fills in defaults for the optional contracts.

## Design Principles

1. **Declarative**: describes "what you want", not "how to do it"
2. **Human-readable**: TOML format, easy to hand-write and version-control
3. **Completable**: all optional fields have sensible defaults
4. **Decoupled from version**: the package `version` is independent of the `.abix` format version
5. **Build-time only**: no dependency on `.abic` at runtime
6. **Contracts are additive**: ownership / error / target sections are optional and never change `TypeID` / `LayoutHash` / `ABIHash`
