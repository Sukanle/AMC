# Skill sheets

Agent-facing documentation that ships inside the binaries.

## Layout

```
docs/skills/full/           amc
docs/skills/dump/           amc-dump
docs/skills/mcp/            amc-mcp
```

`full/` holds one flat `NN-<topic>.md` per `amc` command; `dump/` and `mcp/` hold the per-program layout `mcpplibs.cmdline` reads (`<program>/SKILL.md` is the program's own sheet, `<program>-<command>/SKILL.md` a subcommand's).

## `amc` (`full/`)

`docs/skills/full/*.md` is embedded into `packages/core/modules/core_base.cppm` by `tools/gen_skill_docs.py`, and printed by:

```
amc --agent-skill-doc              # 00-overview
amc build --agent-skill-doc        # 01-build
amc --list-skills                  # the names, one per line
```

The block is checked in, so the build needs no Python. CI runs `python3 tools/gen_skill_docs.py --check` and fails on drift.

## Rules

- At most 100 lines per sheet. An agent must be able to read one in a single pass.
- ASCII only. No box drawing, no emoji, no smart quotes.
- Name the file `NN-<topic>.md`; `<topic>` is the `amc` subcommand it documents, and `00-overview` is the entry point.
- Answer, in this order: when to use it, what it writes, what it refuses and why, what to read next.
- No design history, no motivation, no roadmap. That belongs in `docs/architecture/` and `memory/`.
- Every refusal names a reason token an agent can search for.
- Keep the wording stable; agents cache these sheets.

## Adding a sheet

1. Write `docs/skills/full/NN-<topic>.md`.
2. Run `python3 tools/gen_skill_docs.py` to refresh the sheet block in `core_base.cppm`.
3. `amc <topic> --agent-skill-doc` prints it; `amc --list-skills` lists it.

## The other programs

`amc-dump` and `amc-mcp` carry their own sheets, in the layout of `mcpplibs.cmdline`'s `--agent-skill-doc` (a build program renders `packages/<pkg>/docs/<app>-skills/` into a module, so the binary reads no file):

```
packages/dump/docs/dump-skills/dump/SKILL.md           amc-dump --agent-skill-doc
packages/dump/docs/dump-skills/dump-diff/SKILL.md      amc-dump diff --agent-skill-doc
packages/mcp/docs/mcp-skills/mcp/SKILL.md              amc-mcp --agent-skill-doc
```

The frontmatter `name` must equal the directory name (`dump`, `dump-diff`, `mcp`); the `description` is what the root sheet's index prints. The rules above apply to them too.
