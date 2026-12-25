# AMC

AMC compiles interfaces, not programs. It reads declarations from one language, builds a language-neutral ABI model (ABIX IR), validates it, and projects it as source for another language.

## Mental model

.abic.toml configuration: what to import, what to export
|
v amc build -> one .abix artifact (the ABI contract)
|
v amc generate -> C++, Rust, Zig, ... declarations that match the contract

AMC never compiles machine code and never links. Your compiler and linker still do that. A generated file is ordinary source; if it does not compile, the contract was wrong, not the generator.

## Commands

build Compile a .abic.toml configuration into an artifact generate Project an artifact to a language backend inspect Summarize a .abix artifact validate Validate a .abix artifact query Query types, functions or compatibility diff Compare two artifacts compatibility Compare two artifacts for contract compatibility coverage Report binary exports an artifact does not declare context Emit LLM/JSON context for an artifact metadata Read, verify or extract a metadata region target Inspect or verify target facts verify Verify a contract against an implementation adapter Generate an adapter between two artifacts cache Inspect or prune the instantiation cache publish Publish an artifact to the symbol store fetch Fetch an artifact from the symbol store frontend Run one language frontend directly backend Run one language backend directly

## Three flows

1. Produce a contract

amc build api.abic.toml # writes the artifact named in [[expose]].output

2. Consume it in another language

amc generate api.abix -l rust -o out/

3. Check an implementation against it

amc verify api.abix impl.abix

## Languages

Language support is a provider process, not a built-in:

amc --list-languages amc --describe-language cpp

A provider is an executable named `amc-<language>` next to `amc` (or listed in `amc-providers.toml`). `cpp` speaks the JSONL protocol; `lua` is built in.

## Failures

Every failure is one line: `amc: <category>: <message> (file: <path>)`. Exit code 0 is success, 1 is a build/contract failure, 2 is a usage error. `--error-format=json` wraps the same fields in a structured envelope.

## Next

amc build --agent-skill-doc writing a .abic.toml amc --list-skills every sheet this binary carries amc --help the command list

Long-form documentation lives in `docs/amc/` in the source tree.
