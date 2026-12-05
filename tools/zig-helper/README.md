# amc-zig-helper

`amc-zig-helper` is the Zig counterpart of `amc-rustc-helper`. It generates a temporary Zig probe, imports the requested source module, asks `@typeInfo` / `@sizeOf` / `@offsetOf` for the selected symbols, compiles and runs the probe with the host `zigc`, and writes an `amc.zig.semantic/1` JSON document.

The source parser remains the default discovery path. This helper supplies compiler facts when it is explicitly invoked; production `amc build` does not require `zig` unless the Zig frontend chooses to call the helper.

## Usage

```bash
amc-zig-helper \
  --source path/to/api.zig \
  --output build/api.zig.json \
  --types Point,Color \
  --functions add \
  --opaque-types OpaqueHandle
```

Options:

- `--types A,B`: public type declarations to reflect.
- `--functions f,g`: public function declarations to reflect.
- `--opaque-types X`: types declared as `opaque {}`; the probe reports `size = 0`, `align = 1` instead of asking `@sizeOf` for an uninstantiable type.
- `--target <triple>`: currently host-only; cross-target returns an error and the caller should use the source parser + target facts.
- `--zig <path>`: zigc executable (default `zig`).
- `--library <name>` / `--library-path <dir>`: link native libraries needed by `extern fn` declarations.
- `--output <file>`: required; writes the semantic document.

## Output

```json
{
  "schema": "amc.zig.semantic/1",
  "producer": { "kind": "zig-helper", "version": "0.1.0" },
  "target": { "triple": "host" },
  "types": [
    {
      "name": "Point",
      "kind": "struct",
      "size": 8,
      "align": 4,
      "fields": [
        { "name": "x", "offset": 0 },
        { "name": "y", "offset": 4 }
      ]
    }
  ],
  "functions": [
    { "name": "add", "param_count": 2, "return_type": "i32", "params": [] }
  ]
}
```

## Limits

- Host-only layout probe. Cross-target layouts come from the source parser.
- `comptime` fields are skipped; `comptime`/generic instantiation is not evaluated beyond what `@typeInfo` exposes.
- `extern fn` declarations need the defining library (`--library` / `--library-path`) or must be defined in the imported module.
- The helper is a test/agent tool, not a stable compiler API; the generated probe is versioned with the Zig toolchain used to run it.
