---
name: dump-diff
description: compare two ABIX artifacts and print what changed
---

# amc-dump diff

Compare a contract with an implementation and print the change list. The model is the one `amc verify` uses, so an entry that was removed cannot disappear from the report: removed, added, retyped, moved and call-shape changes are all listed, and the exit status says whether the two are consistent.

## Command

```bash
amc-dump diff <source.abix> <target.abix> [--json <report.json>]
```

## What it reports

- package, target and hash of each side;
- per-type layout changes (size, alignment, field offsets and widths);
- function signature and call-ABI changes;
- the binary-compatibility verdict (`consistent`, `binary compatible`, `drift`).

## Options

| option                      | meaning                  |
| --------------------------- | ------------------------ |
| `--json <file>`             | write the report as JSON |
| `--error-format text\|json` | envelope for diagnostics |

## Exit status

`0` when the two artifacts are consistent, `1` when they drifted, `2` on a usage error or an unreadable artifact.
