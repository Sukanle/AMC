# AMC

<p align="center">
  <a href="README_ZH.md">中文</a> · English
</p>

AMC is an interface compiler and code-generation toolchain. This is the standalone AMC repository.

## Documentation

- [Documentation index](docs/README.md)
- [AMC toolchain and CLI](docs/amc/amc.md)
- [`.abic.toml` configuration](docs/abic/abic.md)
- [Cross-language projections](docs/lang/README.md)
- [MCP tool catalogue](docs/ai/MCP.md)
- [Binary metadata inspection](docs/architecture/elf-inspection.md)
- [Benchmarks and performance analysis](docs/bench/README.md)
- [Changelog](CHANGELOG.md)

## Platform support

AMC and ABIX target 64-bit platforms only. 32-bit and 16-bit targets are unsupported and deferred indefinitely; they are not on the v0.4.x/v0.5.0 roadmap. See [platform support](docs/architecture/platform-support.md) for the identity-hash, metadata/query-table and ABI reasons.

| Target          | Layout / metadata | Call-ABI classifier | `amc verify` default              |
| --------------- | ----------------- | ------------------- | --------------------------------- |
| x86-64 SysV     | supported         | SysV x86-64         | passes call-ABI checks            |
| x86-64 Windows  | supported         | Win64 x64           | passes call-ABI checks            |
| AArch64         | supported         | not implemented     | fails with `call_abi_unsupported` |
| RISC-V 64       | supported         | not implemented     | fails with `call_abi_unsupported` |
| 32-bit / 16-bit | unsupported       | unsupported         | rejected at configuration time    |

Layout-only verification of an AArch64/RISC-V artifact is explicit: `amc verify --allow-unsupported-call-abi ...`. The default is fail-closed so a missing classifier is never mistaken for compatibility.

## Tests and analysis

The unified entry point is `python tools/run.py` (build + CTest). Use `tools/run_build.py` or `tools/run_test.py` when only one stage is needed:

```bash
python tools/run.py                         # build + all CTest suites
python tools/run.py --build-only            # configure and build
python tools/run.py --elf-pe                # build + ELF/PE metadata test
python tools/run.py --bootstrap             # build + metadata bootstrap test
python tools/run.py --interop               # build + interop tests
python tools/run.py --mcp --host h.abix --plugin p.abix
```

- `packages/tests/python/cli/elf_pe_metadata_test.py` verifies the ABIX metadata section in a native binary (CTest: `amc-elf-pe-metadata-test`).
- `packages/tests/python/cli/bootstrap_test.py` verifies AMC's own metadata bootstrap through `amc_add_abi` (CTest: `amc-bootstrap-test`).
- `packages/tests/python/cli/mcp_compat_test.py` drives `amc-mcp` over JSON-RPC for an ABI compatibility verdict.
- `scripts/abix_token_cost.py` compares the source and `amc context --format llm` token costs.

## Build

AMC is built with [mcpp](https://github.com/mcpp-community/mcpp) (C++23 modules). The workspace manifest is `mcpp.toml`; the packages under `packages/` mirror the logical modules (`core`, `platform`, `lang`, `artifact`, `frontend`, `backend`, `pass`, `query`, `compilation`, `cli`, `dump`, `mcp`, and the three provider programs).

```bash
python3 tools/bootstrap_deps.py     # host adapter + libstdc++ provider links
mcpp build --toolchain llvm@23      # build the workspace
mcpp test                           # unit tests + benchmarks (mcpplibs.mtest)
```

`tools/bootstrap_deps.py` creates the gitignored symlink farm the `skl.amc.extern` package points at: LLVM/Clang and toml++ headers, the host shared libraries, and the `vendor/libstdcxx` provider. Set `AMC_LLVM_DEV_PREFIX`, `AMC_TOML_PREFIX` and `AMC_GCC_PREFIX` when those live outside `/usr` and the mcpp store; `tools/check_llvm.py` reports what is missing.

On Windows the same script also supports the MSYS2/UCRT64 Clang package (the one that ships `libclang-cpp.dll`): it discovers the prefix from `clang++` or `AMC_LLVM_DEV_PREFIX`, creates directory junctions for the headers, and materializes the `.dll.a` import libraries plus the DLL closure in `packages/extern/lib`. Build that target with the MinGW-w64 sysroot selected by mcpp:

```powershell
python tools/bootstrap_deps.py
mcpp build --target x86_64-windows-gnu
```

`mcpp.toml` selects `llvm@23.1.3` paired with the MinGW-w64 GCC payload for `x86_64-windows-gnu` and uses dynamic linkage so the executable and `libclang-cpp.dll` share one `libstdc++-6.dll`.

The providers are separate executables (`amc-cpp`, `amc-rust`, `amc-zig`) that `amc` resolves beside itself, so a runnable layout puts them in one directory:

```bash
mkdir -p stage
cp target/*/*/bin/cli/amc stage/
cp target/*/*/bin/provider/amc-cpp stage/
cp providers.toml stage/amc-providers.toml
stage/amc --list-languages
```

Required packages:

- ABIX 0.7.0, MICS 0.1.2 and EPCD 0.2.0 from the mcpp index by default (root `[workspace.dependencies]`); local development points the entries at a checkout with a `path` and `override = true`
- LLVM and Clang (`clang-cpp`); the provider links shared `libLLVM`
- toml++ 3.4 or newer
- LJSON (`skl.ljson`, pinned by `mcpp.lock` to the `v5.0.6` tag of `github.com/Sukanle/LJSON`; mcpp fetches it, no checkout needed)
- a C++23 toolchain: `mcpp build --toolchain llvm@<major>` (GCC cannot compile the Clang headers together with modules)

The CMake build and its `find_package(AMC)` export were retired with the switch to mcpp; `cmake/` and `CMakeLists.txt` no longer exist.

## License

AMC is licensed under the [Apache License, Version 2.0](LICENSE). See [`NOTICE`](NOTICE) for the project notice and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for bundled dependencies. The vendored `ljson` sources remain under the MIT license.
