# skl-abix-metadata (experimental)

Shared, `no_std` reader for the ABIX Metadata Region used by AMC's Rust projection.

Status: **local experiment; publication is indefinitely deferred until the shared projection and source-of-truth migration are stable**.

- `src/lib.rs` includes `CodeIn/Rust/MetaData.rs`; there is no second copy. The crate is therefore valid only inside the AMC checkout until the source is moved or packaged.
- The default projection is standalone and embeds the parser. `amc generate ... -l rust --rust-shared-metadata` opts into `pub use skl_abix_metadata::metadata;`; `--rust-embedded-metadata` names the default, and `--rust-module` is for `build.rs` / `OUT_DIR` inclusion.
- Publication is indefinitely deferred. Do not publish until the generator mode is stable and the source of truth is moved here (or into ABIX).

## Cargo `build.rs` / `OUT_DIR` example

```rust
// build.rs
fn main() {
    let amc = std::env::var("AMC").expect("AMC");
    let abix = std::env::var("AMC_ABIX").expect("AMC_ABIX");
    let out = std::env::var("OUT_DIR").expect("OUT_DIR");
    assert!(std::process::Command::new(amc)
        .args(["generate", &abix, "-l", "rust", "--rust-module", "-o", &out])
        .status().unwrap().success());
    println!("cargo:rerun-if-changed={abix}");
}
```

```rust
// src/lib.rs
include!(concat!(env!("OUT_DIR"), "/amc_generated.rs"));
```
