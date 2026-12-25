# AMC Documentation

<p align="center">
  English · <a href="README_ZH.md">中文</a>
</p>

AMC is an **interface compiler and code-generation toolchain**. It parses source-language interfaces, lowers them into ABIX IR, validates the result, and projects it through language backends.

AMC is not a replacement for the user's compiler or linker. It does not emit machine code, optimize programs, or link binaries. Its output is source-level projections and ABI contracts; the user's toolchain still owns compilation and linking.

```text
Source interfaces
      │
      ▼
Frontend ──────► ABIX IR ──────► Pass ──────► Backend
                    │                            │
                    ├── Compilation ─────────────┤
                    └── Interfaces (CLI/MCP) ────┘
```

## What AMC records

AMC makes the native ABI the contract rather than a C header:

- type identity, layout, field offsets and alignment;
- function signatures, calling conventions and symbols;
- ownership, lifetime and error boundaries;
- template declarations, instances and explicit specialisations;
- interface contracts, versions, slots and capabilities;
- optional semantic sidecars for diagnostics and tooling.

The stable wire formats are `.abix`, `.semantic` and `.lowering`. They contain primitive/ABI records, never LLVM in-memory layouts or pointer values.

## Current status

v0.4.0 syncs with ABIX v0.4: the process-level runtime C ABI, CLE v2 structural layout identity, the call-ABI digest and the checked interface binding:

| Area                                              | Status                                                                                                                             |
| ------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| Semantic model and identities                     | complete                                                                                                                           |
| Template declarations / instances / `.semantic`   | complete                                                                                                                           |
| ABI lowering and `.lowering`                      | complete                                                                                                                           |
| C++ / Rust / Zig projections                      | C++ and Rust complete; Zig experimental backend + source frontend (FFI subset; packed structs/unions supported as blobs)           |
| Rust FFI surface                                  | target-aware; probe-validated `repr(C)` / array / alias / enum / packed / transparent / union layout                               |
| Rust adapter                                      | `amc.rust.semantic/1` frozen; explicit `[[rust.bring]]` and ownership/error handoff available; rustc helper available since v0.4.0 |
| Typed `Result`, named error sets, exposed handles | complete                                                                                                                           |
| Interface contracts and proxy layer               | C++ complete; Rust/Zig typed proxies                                                                                               |
| Module boundaries and physical split              | A0–A5 complete; A6 core complete                                                                                                   |
| Performance guardrails                            | pass/artifact/cache/query/multifile suites                                                                                         |
| Multi-file parallelism                            | external `amc` processes, no in-product process pool                                                                               |

### v0.4.0 scope

- The optional Rust helper is covered on Linux: source, build and `-DAMC_BUILD_RUST_HELPER=ON` install. Windows/macOS helper validation and prebuilt distribution remain later work; the frontend keeps the parser/probe fallback.
- The default Rust projection embeds the metadata parser and is standalone. The shared `skl-abix-metadata` crate is opt-in (`--rust-shared-metadata`) until it is published.
- C++ overloads are supported end to end: the frontend records the mangled symbol, call-shape variants (`variadic` / `this` / calling convention) have a distinct `function_identity`, and Rust/Zig use unique names plus the recorded linker symbol.
- `repr(C, packed)` / union backend emission is not part of v0.5.0. AMC validates the layout but does not emit packed/union bindings.
- Zig is an **experimental** target and source language. The source frontend covers the FFI subset (`extern struct`, `opaque`, enum, alias, `extern fn`, `export fn`); `packed struct` bit layout and packed/extern unions are supported as opaque blobs; non-ABI project code is skipped and `[[zig.bring]]` states an explicit C signature; tagged unions, generics and `anytype` are rejected. `[[owned]]` handles emit `OwnerOf<Type>` RAII, externs declare `callconv(.c)`, and an optional `amc_signature_check.zig` checks signatures.
- 32-bit platforms are unsupported and deferred indefinitely.

See [Benchmarks](bench/README.md) for the current P-core baseline and scaling analysis. Release notes are in [CHANGELOG.md](../CHANGELOG.md).

## Repository layout

```text
AMC/
├── packages/                 mcpp workspace members (C++23 modules)
│   ├── macros/               skl.amc.macros: the macro surface (C and C++)
│   ├── core/ impl/           skl.amc.core, skl.amc.impl (private partitions)
│   ├── platform/ query/ artifact/ pass/ lang/
│   ├── frontend/ backend/ compilation/ cli/
│   ├── dump/ mcp/ provider/  programs
│   └── tests/ perf/          mtest suites and benchmarks
├── CodeIn/                   runtime-loaded static templates (C++, Rust, ...)
├── scripts/                  shell completion adapters (bash, zsh, fish, pwsh)
├── tools/                    bootstrap, boundary checks, helper scripts
└── docs/                     this documentation
```

Private implementation is a set of module partitions: `skl.amc.impl` carries the Clang extractor, the thunk emitter and the C++ emitters. The public include surface stays small; `CodeIn/` assets are loaded at runtime through `amc::backend::read_codein_text`.

## Documentation map

### Getting started

| Document                                                                                     | 中文                                                                                       | Description                                              |
| -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------ | -------------------------------------------------------- |
| [amc.md](amc/amc.md)                                                                         | [amc_zh.md](amc/amc_zh.md)                                                                 | `amc` CLI, commands, diagnostics                         |
| [killer-demo.md](amc/killer-demo.md)                                                         | [killer-demo_zh.md](amc/killer-demo_zh.md)                                                 | zlib across C++/Rust/Zig/Lua and the failure demos       |
| [brownfield-demo.md](amc/brownfield-demo.md)                                                 | [brownfield-demo_zh.md](amc/brownfield-demo_zh.md)                                         | a system header/binary contract with no provider source  |
| [abic.md](abic/abic.md)                                                                      | [abic_zh.md](abic/abic_zh.md)                                                              | `.abic.toml` configuration reference                     |
| [mcpp plugin](https://github.com/mcpp-community/mcpp-plugins/blob/main/docs/14-rules-amc.md) | [mcpp 插件](https://github.com/mcpp-community/mcpp-plugins/blob/main/docs/14-rules-amc.md) | AMC as the `mcpp.rules.amc` plugin (feature `rules-amc`) |

### Architecture

| Document                                                        | 中文                                                                  | Description                                                        |
| --------------------------------------------------------------- | --------------------------------------------------------------------- | ------------------------------------------------------------------ |
| [module-boundaries.md](architecture/module-boundaries.md)       | [module-boundaries_zh.md](architecture/module-boundaries_zh.md)       | module responsibilities, dependency rules, private layout          |
| [platform-support.md](architecture/platform-support.md)         | [platform-support_zh.md](architecture/platform-support_zh.md)         | 64-bit platform policy and the 32-bit deferral                     |
| [roadmap.md](architecture/roadmap.md)                           | [roadmap_zh.md](architecture/roadmap_zh.md)                           | current phase and deferred work (lite toolchain)                   |
| [abi-metadata.md](architecture/abi-metadata.md)                 | [abi-metadata_zh.md](architecture/abi-metadata_zh.md)                 | shared ABI metadata and generated declarations                     |
| [lease-runtime.md](architecture/lease-runtime.md)               | [lease-runtime_zh.md](architecture/lease-runtime_zh.md)               | public lease runtime and generated `LeaseGuard`                    |
| [hostile-corpus.md](architecture/hostile-corpus.md)             | [hostile-corpus_zh.md](architecture/hostile-corpus_zh.md)             | real-header support/reject/ignore matrix                           |
| [cpp-abi-policy.md](architecture/cpp-abi-policy.md)             | [cpp-abi-policy_zh.md](architecture/cpp-abi-policy_zh.md)             | artifact-layer export macro, SONAME and C++ ABI policy             |
| [Benchmarks](bench/README.md)                                   | [基准测试](bench/README_ZH.md)                                        | suites, current results, scaling and regression gates              |
| [rust-adapter.md](architecture/rust-adapter.md)                 | [rust-adapter_zh.md](architecture/rust-adapter_zh.md)                 | `amc.rust.semantic/1` adapter contract for the future rustc helper |
| [canonical-dispatcher.md](architecture/canonical-dispatcher.md) | [canonical-dispatcher_zh.md](architecture/canonical-dispatcher_zh.md) | optional native single-entry dispatcher vs. the WASM bridge        |

### Languages

| Document                               | 中文                                         | Description                                                     |
| -------------------------------------- | -------------------------------------------- | --------------------------------------------------------------- |
| [lang/README.md](lang/README.md)       | [lang/README_ZH.md](lang/README_ZH.md)       | the ABIX projection model                                       |
| [lang/migration.md](lang/migration.md) | [lang/migration_zh.md](lang/migration_zh.md) | migration cost: what you write for source or DLL                |
| [C++](lang/cpp/README.md)              | [C++ 中文](lang/cpp/README_ZH.md)            | C++ frontend/backend and compile-time checks                    |
| [Rust](lang/rust/README.md)            | [Rust 中文](lang/rust/README_ZH.md)          | Rust provider, `repr(C)`, ownership and `Result`                |
| [Zig](lang/zig/README.md)              | [Zig 中文](lang/zig/README_ZH.md)            | Zig backend projection, source FFI subset and `comptime` checks |

### AI and agents

| Document              | 中文                        | Description                                 |
| --------------------- | --------------------------- | ------------------------------------------- |
| [MCP.md](ai/MCP.md)   | [MCP_zh.md](ai/MCP_zh.md)   | `amc-mcp` server and ABI tools              |
| [troi.md](ai/troi.md) | [troi_zh.md](ai/troi_zh.md) | token-efficiency metric for agent workflows |

### Binary inspection

| Document                                            | 中文                                                      | Description                   |
| --------------------------------------------------- | --------------------------------------------------------- | ----------------------------- |
| [elf-inspection.md](architecture/elf-inspection.md) | [elf-inspection_zh.md](architecture/elf-inspection_zh.md) | ABIX metadata in ELF / Mach-O |
| [pe-inspection.md](architecture/pe-inspection.md)   | [pe-inspection_zh.md](architecture/pe-inspection_zh.md)   | ABIX metadata in Windows PE   |

## Build, test and benchmark

```bash
python3 tools/bootstrap_deps.py   # once per checkout
mcpp build                        # every workspace member
mcpp test                         # mtest suites, including the benchmarks
```

`mcpp test -p skl.amc.perf --profile release` runs the benchmark suite with optimisation on. The Python integration suites (external toolchains) live in `packages/tests/python/` and are not part of `mcpp test`.

## Design invariants

1. IR does not depend on a source language, Clang AST, or a backend.
2. A backend consumes validated IR only; it never parses source languages.
3. ABI lowering must not mutate the semantic model.
4. `.abix` / `.semantic` / `.lowering` stay stable primitive records.
5. Private implementation headers are not part of the public install surface.
6. Multi-file parallelism belongs to the build system, not to an in-product process pool.
7. Every optimisation keeps CTest and `boundary --strict` green.

## Related ABIX documents

- [ABIX documentation index](https://github.com/Sukanle/ABIX/blob/main/docs/README.md)
- [ABIX API reference](https://github.com/Sukanle/ABIX/blob/main/docs/abix/api.md)
- [ABIX ABI specification](https://github.com/Sukanle/ABIX/blob/main/.agents/ABI-SPEC.md)
- [Using ABIX without AMC](https://github.com/Sukanle/ABIX/blob/main/docs/abix/without_amc.md)
