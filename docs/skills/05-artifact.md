# The .abix artifact

One file is the contract. Three sidecars are evidence.

## When to use it

When you need to know what a build recorded, or why two consumers disagree about the same interface.

## What `amc build` writes

api.abix the artifact: package identity, types, functions, layout api.abix.semantic semantic model (identities, versions, capabilities) api.abix.lowering lowering record (how declarations became ABI facts) api.abix.meta metadata region description

Only `api.abix` is a contract. The sidecars explain how it was produced and are passed to consumers that ask for the semantic model.

## Reading it

amc inspect api.abix one line: package and counts amc validate api.abix exit 0 when the artifact is well-formed amc query api.abix --type=<name> one fact amc diff a.abix b.abix compatibility between two artifacts amc metadata api.abix --format=json the metadata region amc context api.abix LLM/JSON context for the artifact

## Rules

- `.abix` is a stable wire format. Never edit it by hand; rebuild it.
- The sidecars are evidence, not contracts. A consumer reads `.abix`.
- No reader reads the original source. The artifact is self-contained.

## What it refuses

io/read_abix: cannot open input: <path> the file is missing validation/...: <reason> the file is malformed

`validate` is silent on success: exit 0 and no output. Use `--format=json` when a program needs the verdict.

## Next

amc generate api.abix -l cpp -o out/ project it amc build --agent-skill-doc how it was produced amc --skill=diagnostics what the failures look like
