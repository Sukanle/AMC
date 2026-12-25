# Python integration suites

These suites drive the `amc` binary and, in several cases, an external toolchain. They are **not** part of `mcpp test`: the C++ suite in `../tests/` is, and it covers the same library paths without a subprocess.

One entry point stages `amc` with its providers and reads each script's own `Usage:` line for its arguments:

```bash
python3 packages/tests/python/run.py --list
python3 packages/tests/python/run.py --suite cli     # only `amc`
python3 packages/tests/python/run.py --all --only interop/free_expose_test.py
python3 packages/tests/python/run.py --all           # including external toolchains
```

`<amc_bin_dir>` defaults to the newest `target/*/*/bin/cli`; the runner copies `amc`, the `provider-*` programs and `providers.toml` (as `amc-providers.toml`) into one temporary directory, and puts the build's `bin/` on `LD_LIBRARY_PATH` so the ABIX shared libraries resolve.

| Directory                                   | Needs                                                                   |
| ------------------------------------------- | ----------------------------------------------------------------------- |
| `cli/`, `corpus/`, `brownfield/`, `killer/` | only `amc`                                                              |
| `cli/wasm_*`                                | `node`, and the AssemblyScript/TypeScript compilers for the guest cases |
| `interop/`, `cross/`                        | a C/C++ toolchain, Rust, Zig or LuaJIT, depending on the case           |
| `providers/`                                | `cargo` (Rust provider) and the Zig toolchain                           |
| `fixtures/`                                 | data used by the suites above                                           |

The cases were written against the CMake build; several now fail against the mcpp build (stale expectations, not harness errors). `run.py` reports them one by one, and `--suite` keeps the run small.
