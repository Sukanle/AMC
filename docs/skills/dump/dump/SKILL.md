---
name: dump
description: print one ABIX artifact as text, or compare two artifacts
---

# amc-dump

Read a `.abix` artifact and print its package, target, hash, types, fields, functions, parameters, symbols and call-ABI records. `amc-dump diff` compares two artifacts with the same change model as `amc verify`.

## Commands

| command                                     | what it does                            |
| ------------------------------------------- | --------------------------------------- |
| `amc-dump <file.abix>`                      | print the artifact as text              |
| `amc-dump diff <source.abix> <target.abix>` | print the changes from source to target |

## Options

| option                      | meaning                                                         |
| --------------------------- | --------------------------------------------------------------- |
| `--json <file>`             | write the same information as JSON to a file instead of stdout  |
| `--error-format text\|json` | envelope for diagnostics (a JSON error is one object on stderr) |

## Examples

```bash
amc-dump counter.abix
amc-dump counter.abix --json counter.json
amc-dump diff before.abix after.abix
amc-dump diff before.abix after.abix --json report.json
```

## Exit status

`0` when the artifact was read (and, for `diff`, when nothing changed), `1` when `diff` reports a change, `2` on a usage error or an unreadable artifact.
