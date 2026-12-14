# skl.mplugin.amc — AMC in the mcpp build flow

<p align="center">
  English · <a href="README_zh.md">中文</a>
</p>

`skl.mplugin.amc` is an [mcpp build plugin](https://github.com/mcpplibs/mcpp-index/blob/main/docs/build-plugins.md) that puts the AMC interface compiler on the `mcpp build` path. It turns an interface surface into ABIX contracts and cross-language projections without a second build description, a shell step or a hand-written `.abic.toml`.

```text
C++ public header  ──amc build──►  .abix  ──amc generate──►  C++ conformance header
   (the contract)                  │                          Rust bindings
                                   │                          Zig bindings
                                   └──amc verify──►           Lua / LuaJIT bindings
                                      drift is a build error
```

The plugin is a **tool** in mcpp's taxonomy: it does not compile a translation unit mcpp cannot compile, and it does not link. It declares `amc build`, `amc generate` and `amc verify` as build edges, so the work is incremental, parallel, attributed, and visible in `build.ninja` like every other step.

## Quick start

```toml
# mcpp.toml
[build-dependencies]
skl.mplugin.amc = { version = "0.7.0", host-module = true }
```

```cpp
// build.mcpp
import std;
import mcpp;
import skl.mplugin.amc;

int main() {
    skl::mplugin::amc::options o;
    o.input.files        = {"include/math_api.hpp"};
    o.input.symbols      = {"math::add", "math::Point"};
    o.input.include_dirs = {"include"};
    o.projections        = {{.language = "cpp"}, {.language = "rust"}};
    return skl::mplugin::amc::configure(o) ? 0 : 1;
}
```

```bash
AMC=/path/to/amc mcpp build
```

`AMC` is only needed when `amc` is not already on `PATH`; the plugin resolves the tool from `options::tool`, then `$AMC`, then `PATH`. The providers must be installed beside the `amc` executable (as `mcpp-index`/`xim` layouts do); use `options::providers` or `$AMC_PROVIDERS_FILE` when they are elsewhere.

The managed manifest is written into mcpp's output directory, and the four projections land under `target/.build-mcpp/out/<configuration>/<package>/amc/<artifact>/<language>/`. Nothing is written into the source tree.

## Two modes

### Managed mode (the default)

The plugin derives `.abic.toml` from `options::input`:

- `files` and `symbols` are the contract, exactly as AMC defines them;
- `triple` defaults to the mcpp target triple (`mcpp::target()`), so a cross build states its target once, in `mcpp.toml`;
- `include_dirs` become `-I` flags, and `standard` becomes `-std=` unless `flags` already names one;
- `output` defaults to `<package>.abix`.

`symbols` is a contract, not a filter: AMC fails when a listed declaration no longer resolves. That is deliberate — a rename is a contract change.

The manifest itself is a build edge, emitted with `${mcpp.self} write`, so `mcpp emit build-database` can plan the project without running AMC and without a configure-time side effect.

### Full-manifest mode

For `[[owned]]`, `[[contract]]`, `[[error]]`, `[[expose]]`, `[[adapt]]` and the rest of the AMC configuration language, keep a real `.abic.toml` and name it:

```cpp
skl::mplugin::amc::options o;
o.manifest     = "interfaces/math_api.abic.toml";
o.projections  = {{.language = "rust"}, {.language = "zig"}};
return skl::mplugin::amc::configure(o) ? 0 : 1;
```

The plugin reads only the names it needs for the graph — `[[import]].files`, `[[import]].flags`, `[[export]].output` — and leaves every other field to AMC's own reader, which reports errors with the file and line.

## ABI verification as a check

A frozen contract plus `amc verify` becomes a build check:

```cpp
o.verify          = "contract/math_api.abix";
o.verify_blocking = true;   // compile waits for the verdict
```

`amc verify` exits non-zero on drift, so a field inserted into a header fails the build at the `verify` edge instead of at runtime. Without `blocking`, the check runs alongside compilation and still fails the build when it drifts.

## Options

| Option                                        | Meaning                                                                              |
| --------------------------------------------- | ------------------------------------------------------------------------------------ |
| `tool`, `providers`                           | `amc` executable and `AMC_PROVIDERS_FILE`; empty = `$AMC` / beside the tool / `PATH` |
| `manifest`                                    | full-manifest mode; when set, `input` is ignored                                     |
| `input.files`, `input.symbols`                | the managed interface surface (required in managed mode)                             |
| `input.language`                              | frontend, `cpp` (default) or `rust`                                                  |
| `input.triple`                                | empty = the mcpp target triple                                                       |
| `input.flags`, `input.include_dirs`           | frontend flags; include dirs become `-I`                                             |
| `input.standard`                              | `-std=` value (default `c++23`; skipped when `flags` has one)                        |
| `package_name`, `package_version`, `artifact` | managed manifest identity and export name                                            |
| `build_dir`, `cache`, `cache_dir`             | where `amc build` writes, and its instantiation cache                                |
| `artifacts`                                   | export outputs; overrides a full manifest's `[[export]].output`                      |
| `inputs`, `dependencies`, `args`              | extra watched files, `--deps`, and raw `amc build` arguments                         |
| `projections`                                 | `amc generate` edges: `language`, `artifact`, `directory`, `args`, `outputs`         |
| `projection_dir`                              | base for projections; default `<out_dir>/amc/<artifact>/<language>`                  |
| `verify`, `verify_blocking`                   | frozen `.abix` check edge                                                            |
| `scan_includes`                               | watch quoted/angle includes transitively (default `true`)                            |
| `environment`                                 | extra environment variables for every edge                                           |

`projection::outputs` is the escape hatch for a language or flag combination whose output names the plugin does not know. Known names:

| Language | Files                                                                        |
| -------- | ---------------------------------------------------------------------------- |
| `cpp`    | `amc_generated.hpp`, `amc_abi_check.hpp`                                     |
| `rust`   | `amc_generated.rs`                                                           |
| `zig`    | `amc_generated.zig`, `amc_signature_check.zig`, `build.zig`, `build.zig.zon` |
| `lua`    | `amc_lua_contract.hpp`, or `amc_lua_ffi.lua` with `--lua-ffi`                |

## Plan / submit

`configure` is a composition, not the only entry point. A caller that needs to change an edge builds the plan, edits it and submits it:

```cpp
std::string error;
auto plan = skl::mplugin::amc::make_plan(o, error);
if (!plan) { std::cerr << error << '\n'; return 1; }
for (auto &edge : plan->edges)
    edge.env.push_back({"MY_TOOLCHAIN", "..."});
skl::mplugin::amc::submit(*plan);
```

`make_plan` reads declared inputs only and writes nothing. `submit` is the only function that emits `mcpp:action` lines.

## Incrementality

- The manifest, the interface files and the caller's `inputs` are inputs of the `amc build` edge.
- Included headers are found by scanning `#include "…"` / `#include <…>` from the interface files through `input.include_dirs` and the manifest's `-I` flags. An edited transitive header re-runs the artifact. Turn this off with `scan_includes = false` when a header is produced by another edge.
- Each projection is a separate edge consuming the artifact, so editing a Rust projection's arguments does not regenerate Zig.
- `amc`'s instantiation cache is enabled by default under `<out_dir>/amc-cache` and is safe for concurrent AMC processes.
- The artifact path is the export's own `output`; the `.meta`, `.semantic` and `.lowering` sidecars are produced but not declared as graph outputs.

## Limits

- The surface is **headers/sources**, not C++ named modules. AMC parses through Clang; a `.cppm` module interface is not part of the current frontend input model.
- AMC has no depfile yet, so the plugin scans includes conservatively. Generated or conditionally included headers belong in `options::inputs`.
- `amc verify` compares the first artifact. A multi-export manifest that wants each artifact verified states one plan per artifact.
- The plugin does not deploy projections beside the binary. Use `mcpp::deploy` with the paths returned by `make_plan` when a consumer should install them.
- The tool and its providers are a runtime dependency; the plugin does not bundle AMC.

## Layout

```text
plugins/mcpp/
├── mcpp.toml              package skl.mplugin.amc (module = id)
├── src/amc.cppm           options, plan, submit, configure
└── tests/
    ├── run.py             end-to-end fixture (needs AMC=… and mcpp)
    └── consumer/          an ordinary mcpp project using the plugin
```

Build the plugin alone with `mcpp build` in this directory. Run the fixture with:

```bash
AMC=/path/to/staged/amc python3 tests/run.py
```

## Publishing to mcpp-index

The package follows the index rules for `<owner>.mplugin.<name>`:

- package/module/namespace are `skl.mplugin.amc`, `skl.mplugin.amc` and `skl::mplugin::amc`;
- the plugin is a general tool, so it lives in its own repository (this one) and a consumer writes one `[build-dependencies]` row;
- the descriptor goes in `pkgs/mcpp/skl.mplugin.amc.lua`, tested by a `tests/mcpp/skl-amc/` consumer member.

Nothing here is published yet; the repository has to be tagged and the descriptor added before `mcpp add --build skl.mplugin.amc` can resolve it.
