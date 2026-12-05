# Rust advanced topics

<p align="center">
  <a href="advanced_ZH.md">中文</a> · English
</p>

Frontend contracts, generated wrappers, the safe facade and current limits.

## Frontend

`.abic.toml` selects `language = "rust"` and lists the source and exported symbols:

```toml
[[import]]
language = "rust"
triple = "host"                        # or an explicit rustc target triple
files = ["src/lib.rs"]
symbols = ["DemoVec2", "demo_add"]

[[export]]
output = "demo.abix"
```

The target triple is the single target source. Omit it to use the rustc host triple. `pointer_bits`, `endianness` and `c_long_bits` are derived; only 64-bit targets are supported, and 32-bit/16-bit targets are rejected with an explicit diagnostic (see [platform support](../../architecture/platform-support.md)). An optional `[target]` block can assert `pointer_bits` or override `c_long_bits`.

The frontend is intentionally a preliminary extractor: it understands the subset that crosses an FFI boundary — `#[repr(C)]` structs/enums and `extern "C"` functions — and computes the same layout the C++ frontend gets from Clang. Generics, traits, lifetimes and bit-fields are out of scope; unsupported constructs are ignored rather than guessed.

### Explicit export handoff

`[[rust.expose]]` selects the functions that cross the boundary. The source function does not have to be `extern "C"`: AMC records the exported symbol and emits a `#[export_name = "<symbol>"] pub extern "C"` forwarding wrapper in the `[thunks]` output.

For a function that is already exported (for example `#[no_mangle] pub extern "C" fn`), an explicit `#[export_name = "..."]` or `#[link_name = "..."]` on the declaration is recorded as `Function.symbol`; generated Rust uses that value for `#[link_name]` instead of the Rust source name.

```toml
[[rust.expose]]
function = "internal_add"
as = "demo_add"          # optional; defaults to the source function name

[thunks]
output = "demo_thunks.rs"
```

Compile the generated file as a module in the same crate:

```rust
mod demo_thunks;
```

Rules:

- `function` must be a free function at crate root and visible to the generated module (`pub` or `pub(crate)`);
- methods with `self` are rejected in v0.3.3;
- a function that is already `extern "C"` and keeps its name needs no wrapper;
- a generated wrapper requires `[thunks] output`;
- `symbols` still selects types (and already-`extern "C"` functions); `[[rust.expose]]` is the explicit wrapper path for ordinary Rust functions.

### Optional rustc helper (v0.4.0)

The v0.4.x helper process is a stable probe: it parses public syntax with `syn`, asks `rustc -vV` / `rustc --print cfg` for target facts, and compiles a generated `size_of` / `align_of` / `offset_of!` crate for authoritative layouts. It reports target/crate facts, walks nested modules and impls, extracts `repr(C)` / `repr(transparent)` / packed / union records, concrete generic instances, public `extern "C"` functions, generic declarations, traits/impls, and `Result` error enums, and emits the stable `amc.rust.semantic/1` envelope. When a Cargo manifest is available it also fills workspace and feature facts from `cargo metadata`. AMC imports the helper's types and functions into ABIX/Semantic IR and cross-checks their layouts against the source parser. The helper builds with a stable toolchain; no `rustc-dev` or `RUSTC_BOOTSTRAP` is required. `cmake -DAMC_BUILD_RUST_HELPER=ON` builds `tools/rustc-helper/` with Cargo into the build tree; without that option the helper test builds it on demand. The layout probe runs on the host target; cross-target layouts still come from `[target]` + the AMC parser.

```toml
[rust]
helper = "path/to/amc-rustc-helper"
manifest = "path/to/Cargo.toml"   # optional, explicit Cargo manifest
target = "x86_64-unknown-linux-gnu"  # optional, rustc target triple
edition = "2024"                    # optional, 2015 | 2018 | 2021 | 2024
features = ["default", "std"]

[[instantiate]]
template = "Wrapper"
args = ["u64"]
as = "WrapperU64"
```

`[rust] manifest` is forwarded as `--manifest-path`, so the helper can resolve workspace members, default members, dependencies and the target directory through `cargo metadata`. `[rust] target` is forwarded as `--target` and selects the rustc target used for both layout and target facts. On Linux the vendor component may be `unknown` or `pc`: both `x86_64-unknown-linux-gnu` (rustc) and `x86_64-pc-linux-gnu` (LLVM) are accepted. `[rust] edition` selects the rustc edition (default `2021`, or the Cargo package edition when a manifest is present and the key is omitted); unsupported values fail before the helper runs. `[rust] features` is forwarded to the helper as `--features`. Each `[[instantiate]]` entry is forwarded as `--instantiate` and forces one concrete local generic instance. Type arguments may be primitives or non-generic local types; const-generic arguments are decimal integer literals. The helper still does not enumerate every monomorphization.

When configured, `amc-rust` runs the helper and uses its target facts. If the helper executable cannot be run, AMC falls back to the parser/probe path using the facts derived from `[[import]].triple` and emits a warning; a helper that runs and rejects the source is fatal and preserves the rustc diagnostics. The warning includes the first lines of the helper's stderr, so rustc errors keep their `error[E…]`, source location and message instead of collapsing to an exit status.

`Option<T>`, `Box<T>`, `String` and `Vec<T>` are recorded as semantic facts, not as implicit ABI layouts. Selecting a function or field that uses one of them requires an explicit `[[contract]]`; otherwise the build fails with a diagnostic naming the container instead of silently guessing an owner or buffer representation. Trait objects are rejected the same way because `&dyn Trait` is a fat pointer and cannot be lowered as a plain pointer without an explicit contract.

### Container contracts (`String`, `Vec<T>`, `Option<T>`)

Rust containers must not cross the boundary raw. Declare a `[[adapt]]` mapping and expose an ordinary Rust function through `[[rust.expose]]`:

```toml
[[adapt]]
native = "String"
target = "abix_str_utf8"

[[adapt]]
native = "Vec"
target = "abix_span_i32"
element = "i32"

[[adapt]]
native = "Option"
target = "abix_optional_i32"
element = "i32"

[[rust.expose]]
function = "container_string_len"
as = "container_string_len"

[thunks]
output = "container_thunks.rs"
```

AMC synthesizes the boundary record, emits the matching `#[repr(C)]` struct in the thunk source, and generates the marshalling code:

- `String` / `&str` → `abix_str_utf8` (`&str` is zero-copy; `String` copies into an owned value);
- `Vec<T>` → `abix_span_<T>` (`to_vec()`; use `native = "&[T]"` for a zero-copy slice);
- `Option<T>` → `abix_optional_<T>` (the wrapper reads the value through `MaybeUninit` only when the discriminant is `Some`).

`Option<T>` returns are supported as value contracts: the wrapper turns `Some` into `{ discriminant: 1, value: MaybeUninit::new(value) }` and `None` into `{ discriminant: 0, value: MaybeUninit::uninit() }`. `Box<dyn Trait>` is a fat pointer and is rejected; use an opaque handle contract instead.

`Box<T>` can target the ABIX owner handle `abix_owner_<T>`: the wrapper stores `Box::into_raw` in `owner.object`, sets `mode = owned` and puts an `Box::from_raw` trampoline in `owner.destroy`. The consumer releases through the handle. Generated Rust destroy trampolines install a `catch_unwind` barrier, so a panicking `Drop` cannot unwind across the C ABI; the allocation leaks instead of aborting the process. A foreign destroy entry must be `noexcept`/`nounwind`. The older explicit `*mut T` + `[[owned]]` path remains available:

```toml
[[adapt]]
native = "Box"
target = "abix_owner_Widget"
```

`Box<T>` uses the explicit owned-handle path: declare the pointer target, an `[[owned]]` release policy, and the per-interaction `[[contract]]` modes. AMC does not synthesize create/destroy.

```toml
[[adapt]]
native = "Box"
target = "*mut Widget"

[[owned]]
type = "Widget"
create = "widget_make"
destroy = "widget_destroy"

[[contract]]
function = "widget_make"
returns = "owned"
release = "widget_destroy"

[[contract]]
function = "widget_use"
params = ["owned"]
```

The wrapper turns a returned `Box<T>` into `Box::into_raw` and a `Box<T>` parameter into `Box::from_raw`. The create/destroy pair stays explicit by default; the mechanical pair can be generated opt-in:

```toml
[[owned]]
type = "Widget"
create = "auto"
destroy = "auto"

[[contract]]
function = "widget_make"
returns = "owned"
release = "auto"
```

`create = "auto"` emits a `fn(T) -> *mut T` factory (`Box::new`), and `destroy = "auto"` emits `Box::from_raw` plus drop. `release = "auto"` reuses the matching `[[owned]]` destroy signature. Owned `String`/`Vec` returns map to `abix_owned_str_utf8` / `abix_owned_span_<T>`: the generated value contains the borrowed view plus an `abix_owner_handle` whose destroy trampoline drops the Rust allocation. `Option<T>` returns are value contracts. `Vec<T>`/`Option<T>` elements may be primitives or local `#[repr(C)]` records; owned `Vec<T>` marshalling requires `T: Clone`.

### Ownership and error contracts

The generic `[[owned]]`, `[[contract]]` and `[[error]]` declarations apply to Rust functions too. They are resolved after the frontend records the ABI, so the Rust projection emits the same RAII and `Result` wrappers as the C++ path.

```toml
[[owned]]
type = "RustOwnedBuffer"
create = "rust_owned_create"
destroy = "rust_owned_destroy"

[[contract]]
function = "rust_owned_create"
returns = "owned"
release = "rust_owned_destroy"

[[error]]
function = "rust_div"
status = "return"
success = 0
value = 2
domain = 0x1003000000000001
```

The generated projection then contains:

- `OwnedRustOwnedBuffer` with `Drop` calling the declared destroy entry;
- `rust_div_result(...) -> Result<..., RustDivError>`.

The declarations reference types and functions that must be present in the module, either through `symbols` or `[[rust.expose]]`.

A provider source looks like this:

```rust
#[repr(C)]
pub struct DemoVec2 {
    pub x: i32,
    pub y: f64,
}

#[no_mangle]
pub extern "C" fn demo_add(a: i32, b: i32) -> i32 {
    a + b
}
```

## Generated projection

```bash
amc generate build/package.abix -l rust -o gen/
```

`amc_generated.rs` contains:

- `#[repr(C)]` records and enums;
- a `raw` module with the `unsafe extern "C"` declarations for the exported functions;
- generated function wrappers and the `amc_ffi!` macro that owns the one `unsafe` call site;
- `ABIX_*` constants for the type identity, size, align and field offsets;
- `const _: () = assert!(core::mem::size_of::<T>() == ...)` / `align_of` / `offset_of!` checks;
- an optional metadata-region module for run-time inspection.

The default projection embeds the ABIX metadata parser, so a generated file copied to another project stays self-contained and compiles with plain `rustc`. `--rust-shared-metadata` opts into the local `tools/skl-abix-metadata` crate instead, removing roughly 900 lines of parser from every artifact; that crate is a local, unpublished experiment, so it is not the default until it is published. `--rust-no-metadata` goes further and omits both the metadata-region byte array and the reader, leaving only the type declarations, raw externs and wrappers — use it for a committed binding file that never needs runtime reflection. The zlib [killer demo](../amc/killer-demo.md) uses the shared path by default and keeps all three projections for comparison. `--rust-embedded-metadata` names the standalone default explicitly. `--rust-module` omits crate-level inner attributes so the generated file can be included from a Cargo `build.rs` / `OUT_DIR` directory.

Rust already has a module system, so the generated file does not add another package namespace. Import each projection as its own module (`#[path = "gen/a.rs"] mod a;`) and use `a::Foo` / `b::Foo`; do not `include!` two generated files into the same module. `--rust-module` is the supported form when the file is included from a build script or `OUT_DIR`.

C-ABI scalars project to `core::ffi::c_*` aliases (`c_int`, `c_double`, ...) derived from the ABI-normalised primitive identity, rather than fixed-width spellings, so the alias encodes the target's C ABI.

C++ overloads become distinct entries: when a source name is shared, the wrapper gets a stable `name_<identity>` suffix and the raw declaration carries `#[link_name = "<mangled symbol>"]`. Ordinary overloads and call-shape variants (`f(int)` / `f(int, ...)`, `this`, different calling conventions) therefore compile and link.

## Ownership and errors

The backend turns recorded contracts into Rust-native wrappers:

- an `owned` factory becomes an `Owned*` wrapper with `Drop`, `as_ref`, `as_ptr` and `into_raw`; the release entry point is the one recorded in the artifact, so Rust never frees foreign memory itself;
- an error boundary becomes a typed `Result<T, E>` wrapper such as `demo_div_result`;
- ABIX-STD span/string/optional/callback types project as typed records with their recorded layout.

## Safe wrappers

The raw declarations live in `abix::raw`. Generated wrappers keep the source function names and split into two tiers:

- **safe** `pub fn` when every parameter and the return value are plain ABI values (primitives, enums, records without raw pointers). Calling these needs no `unsafe` block;
- **`pub unsafe fn`** when a parameter or result is a raw pointer, an owner or a type containing one. The unsafe contract is now explicit at the call site instead of implicit in an `extern` block.

Every wrapper funnels its actual FFI call through one generated macro:

```rust
macro_rules! amc_ffi {
    ($function:path($($arg:expr),* $(,)?)) => {
        unsafe { $function($($arg),*) }
    };
}
```

`Owned*` RAII methods and typed `Result` wrappers also use `amc_ffi!`, so the generated unsafe block is centralised. The ABI itself is still explicit: the `raw` module and `ABIX_*` constants remain available to advanced consumers.

The projection also emits an additive `pub mod safe` facade. It validates owner handles, accepts `OwnerOf*` / `BorrowedOwnerOf*` / `OwnedString*` / `OwnedSpan*` wrappers instead of raw handles, and returns `Result<_, OwnerError>` for owner-producing calls. Borrowed owner returns use `BorrowedOwnerOf*`; owned returns use `OwnerOf*`. A consumer crate can therefore compile with `#![deny(unsafe_code)]` and call the generated API. Creating and borrowing an owner stays safe; destroying a bare `OwnerOf*` requires `unsafe` (or a `LeaseGuard`), because the provider module lease must still be live:

```rust
#![deny(unsafe_code)]
use skl::abix::safe::*;

let owner = box_widget_make(7)?;
assert_eq!(box_widget_value(owner), 7);
```

Owned views expose safe accessors:

```rust
let text = container_owned_string(7)?;
assert_eq!(text.as_str()?, "7");

let points = container_owned_points(5)?;
assert_eq!(points.as_slice()[0].x, 5);
```

The raw API keeps the same shape, but `OwnerOf*::destroy` is now `unsafe`; v0.4.0 consumers that called it from safe code must use a `LeaseGuard` or add the explicit unsafe block. `from_raw` / `into_raw` remain as `pub unsafe` escape hatches on the owner and owned-view wrappers; the safe facade uses `from_handle` / `into_handle` internally. The generated module carries `#![allow(unsafe_code)]`, so the consumer's `deny(unsafe_code)` does not fire on the generated implementation.

Borrowed ABIX-STD views are rebuilt from safe Rust borrows, so string and slice parameters also disappear from the unsafe surface:

```rust
assert_eq!(container_string_len("hello"), 5);
assert_eq!(container_vec_sum(&[1, 2, 3]), 6);
assert_eq!(container_points_sum(&[ContainerPoint { x: 1, y: 2 }]), 3);
```

`&str` becomes `abix_str_utf8` with UTF-8 encoding, and `&[T]` becomes `abix_span_<T>`; the length comes from the Rust slice and empty slices are passed as a zero-length view. `OwnedString*::as_str` checks the ABI view's `encoding` and `reserved` fields before validating UTF-8 and returns `OwnedStringViewError::{Encoding, Reserved, Utf8}`, so a differently encoded payload is rejected even when its bytes happen to be valid UTF-8. A source `&T` / `&mut T` record parameter also stays a Rust borrow, and `OwnerOf*::as_ref` / `as_mut` borrows the owned payload without exposing `object()`. A returned borrowed view and any raw pointer contract stay `unsafe`, because their lifetime is not proven by the signature.

Lease users get a validated `LeaseHost`, so the guard no longer takes raw pointers:

```rust
let host = LeaseHost::new(&LEASE_API, registry)?;
let guard = host.guard(module, || box_widget_make(7).ok())?;
assert!(!guard.owner().object().is_null());
```

`LeaseHost::new` validates the ABI version, struct size and `acquire`/`release` entries. `LeaseGuard::acquire` / `adopt` stay as the raw-pointer escape hatch, and `LeaseError` distinguishes an invalid API, an invalid registry, a failed acquire and a failed create. The generated owner surface is split by typestate: `BorrowedOwnerOf*` proves mode `borrowed` and never destroys; `OwnerOf*` proves `owned`/`copied` and destroys only through the **`unsafe`** `destroy` or a `LeaseGuard<OwnerOf*>`; `OwnedString*` / `OwnedSpan*` are owning RAII views. `LeaseGuard<O: LeaseOwned>` takes ownership of `O` and calls `destroy_handle` before releasing the lease, so `LeaseGuard<BorrowedOwnerOf*>` does not type-check. Dropping a bare `OwnerOf*` without a guard leaks rather than calling `destroy` without a live lease. `OwnerOf*::destroy` nulls the handle afterwards and is a no-op when repeated; calling it from safe code requires an `unsafe` block that asserts the module lease is still held.

## Full example

```rust
#[path = "gen/amc_generated.rs"]
pub mod abix;

mod skl {
    pub use crate::abix;
}

use skl::abix::*;

fn main() {
    // Value-only entry points are safe wrappers.
    assert_eq!(demo_add(2, 3), 5);

    // Pointer and owner operations keep an explicit unsafe contract.
    unsafe {
        let v = DemoVec2 { x: 4, y: 2.5 };
        assert_eq!(demo_scale(&v, 2.0), 13.0);
    }

    let owned = OwnedDemoVec2::create(7, 1.5).expect("create");
    assert_eq!(owned.as_ref().x, 7);
    assert_eq!(demo_div_result(10, 2), Ok(5));
}
```

The Rust file still needs to link the native library; the projection provides `#[link]` support through `ABIX_LIBRARY_NAME` when the `abix_link` option is enabled.

## Limits and notes

- The source parser is not a full `rustc` AST: only `#[repr(C)]` / `extern "C"` surfaces are extracted; generics, traits, lifetimes and bit-fields stay inside the module. The optional helper supplies the rustc view for generic instances, traits, lifetimes and standard containers.
- `repr(C)` layout is validated against a generated rustc probe in the provider conformance test (`amc-rust-layout-probe-test`); the probe currently covers the Host target only.
- `repr(C, packed)` / `repr(C, packed(N))` and `repr(C)` unions are layout-validated only. Backend emission is deferred beyond v0.5.0, together with the first-class union/packed/transparent model; AMC validates the layout but does not emit packed/union bindings.
- `repr(transparent)` currently requires exactly one field; extra zero-sized fields are not modelled in v0.3.x.
- The recorded ABI is target-specific; compile the Rust consumer for the same target and C ABI as the provider.
- `isize` / `usize` keep their Rust spelling in the projection; `c_long` / `c_ulong` map to `core::ffi::c_long` / `c_ulong`. Other primitives use the ABI-width mapping.
- Panics and exceptions must not cross the boundary; the error boundary contract is the supported path.
- The generated file is ordinary Rust and can be wrapped in a safe crate API.
- `amc-rust` links LLVM Support but not Clang AST; its frontend computes the layout itself.
- v0.4.0 moves Rust semantic discovery to the independent rustc helper; the adapter contract is [amc.rust.semantic/1](../../architecture/rust-adapter.md). Configure with `-DAMC_BUILD_RUST_HELPER=ON` to build and install it with Cargo.
