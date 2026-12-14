# Rust FFI workspace example

<p align="center">
  <a href="README_ZH.md">中文</a> · English
</p>

A real Cargo workspace that uses AMC end to end:

```text
provider/   Rust cdylib; AMC parses its ordinary functions
consumer/   Rust binary; includes the generated bindings
```

The provider declares `Box<Widget>` ownership in ordinary Rust. AMC generates the `extern "C"` thunks, the owned-handle contract and the Rust projection. The consumer uses only `skl::abix::safe`, so it compiles with `#![deny(unsafe_code)]`.

## Run

```bash
python3 run.py
```

The script:

1. runs `amc build` to emit `provider/src/generated/widget_thunks.rs`;
2. builds the provider cdylib with Cargo;
3. runs `amc generate -l rust` into `consumer/src/generated`;
4. builds and runs the consumer.

Set `AMC=/path/to/amc` when AMC is not on `PATH`. The default Rust projection embeds the ABIX metadata reader, so the workspace has no path dependency on the AMC checkout and can be copied elsewhere. Generated files and `target/` are ignored.

## Cargo `links` / `DEP_*`

The provider package declares a `links = "amc_demo_provider"` key and a small `provider/build.rs`. The consumer depends on the provider and reads `DEP_AMC_DEMO_PROVIDER_LIB_DIR` / `DEP_AMC_DEMO_PROVIDER_LIB_NAME` in its own build script, so the native library location and name come from Cargo metadata instead of being hard-coded in the consumer.
