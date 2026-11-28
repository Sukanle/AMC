# amc-rustc-helper

Stable Rust semantic/layout probe for AMC.

This helper deliberately does **not** link `rustc_driver`, `rustc_interface` or any other compiler-private crate. It uses:

- `syn` to read the public Rust syntax (modules, structs, enums, unions, aliases, generics, traits, impls, extern "C" functions);
- `rustc -vV` / `rustc --print cfg` for stable target facts;
- a generated probe crate using `std::mem::{size_of, align_of, offset_of!}` for the authoritative layout of the selected types;
- `cargo metadata` for optional workspace/feature facts.

The result is the stable `amc.rust.semantic/1` envelope consumed by `amc-rust`.

## What it extracts

- target/crate/provenance facts;
- `repr(C)` / `repr(transparent)` / packed / align / union / enum records, including nested modules, generic declarations and concrete generic instances;
- public `extern "C"` functions, including associated functions in `impl` blocks;
- generic declarations/instances, trait/impl metadata, `Result` error enums, lifetimes, trait objects and standard-container facts when they are visible in the public syntax;
- Cargo workspace facts from `cargo metadata` when a manifest is available.

## Requirements

- a stable Rust toolchain with `rustc` and `cargo`;
- no `rustc-dev` component and no `RUSTC_BOOTSTRAP`;
- the host target for layout probing (see limits below).

## Build

```sh
cd tools/rustc-helper
cargo build --release
# binary: target/release/amc-rustc-helper
```

`Cargo.lock` is checked in. `cargo build --locked` is the supported release build.

## Run

```sh
amc-rustc-helper --crate-name demo --edition 2021 \
  --source src/lib.rs --output demo.semantic.json

amc-rustc-helper --crate-name demo --edition 2021 \
  --source src/lib.rs --manifest-path Cargo.toml \
  --features default,fast --output demo.semantic.json

amc-rustc-helper --crate-name demo --edition 2021 \
  --source src/lib.rs --instantiate 'Wrapper=u64' --output demo.semantic.json
```

If `--output` is omitted, the document is written to stdout. `--manifest-path` is optional: without it the helper searches upwards from `--source` for a `Cargo.toml`. `--features` is additive; declared Cargo feature names are also recorded. `--instantiate` is repeatable and requests one concrete local generic instance for primitive or local type arguments (`Template=arg1,arg2`).

## AMC integration

`amc-rust` runs the helper when the import config declares it:

```toml
[rust]
helper = "path/to/amc-rustc-helper"
```

The helper fills missing `target` facts and validates the ones already present in `[target]`. AMC imports its types and functions into ABIX/Semantic IR and cross-checks their layouts against the source parser. If the helper fails and `[target]` provides the facts, AMC falls back to the parser/probe path with a warning.

The helper is not installed by the AMC CMake package yet; the v0.4.x development tree builds it from this directory. `cmake -DAMC_BUILD_RUST_HELPER=ON` builds it with Cargo into the build tree.

## Limits

- The layout probe compiles and runs on the **host** target. Cross-target layout still needs `[target]` plus the AMC parser; the helper fails closed instead of inventing a cross-target `size_of`.
- The helper reads public syntax, not a full type-checked HIR. Trait resolution, macro expansion and private field access are intentionally out of scope.
- Private fields are not probed (the probe is outside the source module), so only their type spelling is recorded; exposed ABI records should use `pub` fields.
- `crate::` paths inside the source are not rewritten; the probe includes the source as `mod fixture`, so a type that refers to `crate::Foo` may need a parser fallback.
