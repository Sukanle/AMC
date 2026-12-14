# Roadmap and deferred work

<p align="center">
  <a href="roadmap_zh.md">中文</a> · English
</p>

Status: living document, last updated 2026-12-01.

## Current phase

AMC is in a fast-iteration phase. The focus is on making the C++/Rust/Zig/Lua frontends, projections, artifacts and runtime correct and usable. LLVM/Clang are first-class dependencies; a lightweight toolchain is not the current product differentiator.

## Deferred: lite toolchain

**Decision (2026-12-01): do not implement the lite tool series in the current iteration, and do not use it as a P1 acceptance condition.**

The lite series means:

- `amc-dump` and two-file `amc verify` without linking LLVM;
- `amc generate -l rust|zig|lua` and the corresponding providers without linking LLVM;
- an optional `find_package(LLVM)` build tier and its CI matrix.

It does **not** include `amc-cpp`, `amc coverage`, or any path that needs the Clang AST, LLVM Object or DWARF. Those remain LLVM/Clang tools.

### Why it is deferred

- Commands, generated files, artifact formats and ABI are still changing quickly; a second lite path would have to chase them.
- The current priority is semantic and generation correctness, not the smallest possible dependency set.
- Current tools are acceptable to build against LLVM. Make the complete tools good first; make them small later.

### What it would require

Recorded from the 2026-12-01 investigation:

- a non-LLVM file-I/O layer (`amc-io-lite`) so `libabix-format` can stop depending on `llvm::MemoryBuffer` / `llvm::raw_fd_ostream` / `llvm::sys::fs`;
- ~~replacing `llvm::cl` in the CLI and language providers with a smaller parser~~ — done: `mcpplibs.cmdline` 0.5.0;
- replacing `llvm::raw_fd_ostream` in the Rust/Zig backends and `CodeIn`;
- splitting command executables or adding a dedicated `amc-verify` / `amc-dump` lite binary, because the current monolithic `amc` also contains `coverage` (LLVM Object/DWARF/PDB);
- making `find_package(LLVM)` optional, with install-export, provider discovery and CI-matrix changes;
- removing `llvm::raw_ostream` from public `Query` / `Context` headers, which is a public C++ ABI/API change.

### Re-evaluation triggers

Re-open the design when any of these is true:

1. CLI, artifact/generated formats and ABI are stable across at least one minor release;
2. a concrete distribution, container, air-gapped CI or embedded-SDK user needs `dump` / `verify` without installing LLVM;
3. `libabix-format` / `libabix-abi` must ship as standalone artifact libraries with no LLVM dependency;
4. the maintenance cost of the lite path becomes lower than its packaging and CI benefit.

Until then, roadmap item **5a (reproducible build)** remains active and **5b (lite toolchain)** is deferred.

## Validation policy (v0.4.x -> v0.5.0)

- **v0.4.x**: global `validation = "none" | "boundary" | "debug"` in `.abic.toml` (default `boundary`), recorded in the optional `VALIDATION` artifact section. C++ thunks and Zig slice helpers validate typed string views at the boundary; `debug` is compiled only without `NDEBUG`; Rust safe `&str` entry points always validate. `amc diff`/`verify` report `validation_changed`; `amc compatibility` treats it as binary-compatible.
- **v0.5.0**: the Zig frontend and RAII projections consume the recorded policy for borrowed/owned/optional/result boundaries, keep `boundary` as the default, and gate `debug` on the Zig Debug build. `none` is explicit-only and never a silent fallback.

## Related

- [Platform support](platform-support.md)
- [C++ ABI policy](cpp-abi-policy.md)
- [Hostile header corpus](hostile-corpus.md)
