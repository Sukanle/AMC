# tools

| File                           | Use                                                                                                                                                                   |
| ------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `bootstrap_deps.py`            | Recreate the gitignored `packages/extern/{include,lib}` symlink farm (LLVM/Clang, toml++, host libraries) and the `vendor/libstdcxx` provider. Run once per checkout. |
| `check_llvm.py`                | Report what the LLVM/Clang install under a prefix is missing; `bootstrap_deps.py` calls it.                                                                           |
| `pack.py`                      | `mcpp pack` the CLI, the tools and the providers into one distribution (`amc-only` or `amc-full`).                                                                    |
| `gen_skill_docs.py`            | Embed `docs/skills/full/*.md` into `packages/core/modules/core_base.cppm`; `--check` is what CI runs.                                                                 |
| `gen_completions.py`           | Write `scripts/<shell>/<program>.<ext>` from `<program> completions <shell>`; `--check` is what CI runs.                                                              |
| `run_multiprocess_bench.py`    | Throughput of N independent `amc generate` processes.                                                                                                                 |
| `stress_concurrent_build.py`   | Concurrent `amc build` against one shared cache.                                                                                                                      |
| `rustc-helper/`, `zig-helper/` | Provider helpers built on demand.                                                                                                                                     |
| `skl-abix-metadata/`           | Standalone reader for the metadata region.                                                                                                                            |

The LLDB command and the ImHex patterns live in `plugins/LLDB/` and `plugins/imhex/`.
