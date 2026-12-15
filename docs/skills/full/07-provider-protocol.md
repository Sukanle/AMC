# Provider protocol (jsonl-v1)

A language provider is a separate process that exchanges one JSON object per line with `amc`.

## When to use it

Adding a language, or debugging a build that reports:

provider/frontend: provider closed the response stream

## Registration

`amc-providers.toml` (beside `amc`, or `AMC_PROVIDERS_FILE`):

version = 1

[[provider]] language = "cpp" executable = "amc-cpp" roles = ["frontend", "backend"] protocol = "jsonl-v1" features = ["templates", "interfaces"]

`protocol = "direct"` marks a provider built into `amc`; it has no executable.

## Process contract

1. `amc` spawns `<executable> --ipc`.
2. It writes one request object per line to the provider's stdin.
3. It reads one response object per line from the provider's stdout.
4. Anything on stdout that is not one object per line breaks the session. Diagnostics go to stderr.

## Messages

Every message carries `schema: "amc.provider/1"`, an `id`, and a `type`:

{"schema":"amc.provider/1","id":1,"type":"CAPABILITIES", "language":"cpp","roles":["frontend","backend"], "provider_version":"0.7.0","features":["templates","interfaces"]}

{"schema":"amc.provider/1","id":2,"type":"DESCRIBE_RESULT", "provider":{"language":"cpp","roles":["frontend","backend"], "protocol":"jsonl-v1","provider_version":"0.7.0"}}

{"schema":"amc.provider/1","id":3,"type":"ERROR", "code":"PLUGIN-CAPABILITY-FAILED","message":"..."}

## Failure modes

provider closed the response stream the executable is missing beside `amc`, crashed, or wrote non-JSON to stdout

PLUGIN-UNKNOWN-CAPABILITY the request named a role the provider does not advertise

provider timeout after <n> ms the provider did not answer; bound it with AMC_PROVIDER_TIMEOUT_MS

## Adding a language

1. Build an executable named `amc-<language>`.
2. Advertise the roles you implement (`frontend`, `backend`).
3. Answer `--ipc`; answer `--describe-language` through the manifest.
4. Add the entry to `providers.toml`.
5. `amc --list-languages` now lists it.

## Next

amc --skill=describe-language the discovery surface amc build --agent-skill-doc what a frontend must produce
