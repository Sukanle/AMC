# Diagnostics

One line per failure; a structured envelope on request.

## Text form

amc: <stage>/<reason>: <message> (file: <path>)

amc: io/read_abix: cannot open input: /nope: No such file or directory (file: /nope) amc: usage/options: query requires exactly one of --type, --function or --compatible

`stage` names the layer that failed (`io`, `config`, `usage`, `provider`, `frontend`, `validation`). `file` is absent when the failure has no path.

## Exit codes

0 success 1 the command ran and failed: contract, IO, validation, provider 2 usage: unknown option, wrong arity, no skill sheet for the command

Scripts should branch on the exit code, not on the message text.

## JSON form

amc build --error-format=json api.abic.toml

{"schema":"abix.error/1", "error":{"code":"AMC-CONFIG","category":"config","domain":"0x1003...", "value":2,"stage":"build", "message":"File could not be opened for reading", "file":"api.abic.toml","detail":null}}

Fields: `schema`, `code` (stable identity), `category`, `domain` (error domain identity, part of the contract), `value` (within the domain), `stage`, `message`, `file`, `detail`. The envelope goes to stderr, so stdout stays clean for data.

## Fail-closed

A declaration AMC cannot represent faithfully is reported with `file:line:column` and the build exits non-zero instead of writing an artifact that silently omits it. Acknowledging one is explicit:

[[ignore]] declaration = "ns::PackedHeader" reason = "layout agreed with the consumer"

An `[[ignore]]` that matches nothing produces a warning, so a stale acknowledgement stays visible.

## Next

amc build --agent-skill-doc the configuration surface amc --skill=artifact what the build writes
