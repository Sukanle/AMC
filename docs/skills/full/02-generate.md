# amc generate

Project one `.abix` artifact as source for another language.

## When to use it

You have a contract (see `amc build --agent-skill-doc`) and need declarations a compiler in another language can consume. `generate` reads the artifact and writes source; it does not compile, link, or run anything.

## Command

amc generate <file.abix> -l <language> -o <dir-or-file>

-l cpp|lua|rust|zig|wasm projection language -o <path> output directory, or a file for one-file output

## What it writes

cpp amc_generated.hpp declarations and ABI constants amc_abi_check.hpp static_asserts for size, alignment, offset

rust amc_generated.rs self-contained binding; the metadata parser is embedded unless --rust-no-metadata

zig amc_generated.zig declarations amc_signature_check.zig comptime signature checks build.zig, build.zig.zon

lua amc_lua_contract.hpp Aue contract header --lua-ffi writes a LuaJIT ffi.cdef module instead

wasm a .wasmcontract sidecar; requires --wasm-contract-only

## Language options

--rust-embedded-metadata default: the file carries its own metadata reader --rust-shared-metadata use the skl-abix-metadata crate instead --rust-no-metadata declarations and externs only --rust-module omit crate-level inner attributes for build.rs

--lua-ffi LuaJIT FFI binding rather than the Aue contract

--wasm-contract-only write only the sidecar --wasm-capability=<name> declare a capability, repeatable

## What it refuses

usage/options: unknown language -l got something not in the list io/read_abix: cannot open input: <path> the artifact is missing validation/generate_wasm: ... the artifact has no WASM form

A projection only carries what the contract recorded. A pointer or a reference has no WASM canonical form, so a WASM projection of such a signature fails instead of inventing a representation.

## Next

amc inspect <file.abix> what the artifact records amc verify <contract.abix> <impl.abix> check an implementation amc generate --help every option
