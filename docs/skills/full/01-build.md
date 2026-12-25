# amc build

Compile a `.abic.toml` configuration into one `.abix` artifact.

## When to use it

You have declarations in a source language (a header, a Rust crate, a Zig module) and need the ABI contract that other languages will be generated from. `build` runs the language frontend, lowers the declarations into ABIX IR, validates the result, and writes the artifact.

Do not use it to compile programs. AMC writes contracts and source, never object files.

## Minimal configuration

[package] name = "probe" version = "1.0"

[[expose]] language = "cpp" flags = ["-std=c++17"] files = ["probe.hpp"] symbols = ["distance_sq"]

[[expose]].output output = "probe.abix"

Then:

amc build probe.abic.toml

## What it writes

Next to `[[expose]].output`:

probe.abix the artifact (the contract) probe.abix.semantic semantic model sidecar probe.abix.lowering lowering sidecar probe.abix.meta metadata region description

The `.abix` file is what `generate`, `inspect`, `query`, `diff` and `verify` consume. The sidecars are evidence; pass them on when a consumer asks for the semantic model.

## Options

amc build <file.abic.toml> positional configuration path -c <file.abic.toml> same, explicit -B <dir> build directory for intermediates --cache=<dir> instantiation cache --deps=<files> comma-separated extra dependency files --error-format=json structured error envelope

## What it refuses

AMC is fail-closed: a declaration it cannot represent faithfully is reported with `file:line:column` and a reason, and the command exits non-zero instead of writing an artifact that silently omits it.

config/build: [[expose]].output requires output add `output` to the export cpp import requires files and symbols [[expose]] needs both keys provider/frontend: provider closed the response stream `amc-cpp` is missing beside `amc`, crashed, or the language is not installed frontend: <file>:<line>:<col>: <reason> unsupported construct

Unsupported constructs (unions, packed records, anonymous members, flexible arrays) stay failures until the configuration acknowledges them:

[[ignore]] declaration = "ns::PackedHeader" reason = "layout agreed with the consumer"

An `[[ignore]]` that matches nothing is a warning, so a stale acknowledgement does not hide.

## Next

amc generate probe.abix -l cpp -o out/ project the contract amc inspect probe.abix summarize what was recorded amc build --help every option
