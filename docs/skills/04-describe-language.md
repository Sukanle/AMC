# amc --describe-language

Ask which languages are installed and what one of them can do.

## When to use it

Before writing a `.abic.toml`, to know which `language` values are legal, or when a build fails inside a provider.

## Commands

amc --list-languages amc --describe-language <language>

## Output

$ amc --list-languages cpp lua rust zig

$ amc --describe-language cpp cpp frontend backend protocol=jsonl-v1

The description names the language, its roles, and its protocol. `direct` providers are built into `amc` (the Lua/Aue backend); `jsonl-v1` providers are separate processes (see `amc --skill=provider-protocol`).

## Where the list comes from

1. `amc-providers.toml` beside the `amc` executable, or the file named by `AMC_PROVIDERS_FILE`.
2. The provider executable named in that manifest, resolved next to `amc`.
3. `protocol = "direct"` entries, which have no executable.

## What it refuses

usage/options: --describe-language expects one of: cpp, lua, rust, zig config/provider_manifest: <why the manifest could not be read>

An unreadable manifest is a hard failure: AMC will not guess a provider set.

## Next

amc build --agent-skill-doc writing the configuration amc --skill=provider-protocol the wire protocol
