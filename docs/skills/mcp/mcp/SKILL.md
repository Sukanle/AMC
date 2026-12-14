---
name: mcp
description: serve ABIX artifacts as an MCP knowledge base over stdio
---

# amc-mcp

Speak the Model Context Protocol (newline-delimited JSON-RPC 2.0) on stdin and stdout, and answer `abix.*` tool calls from one or more artifacts. With more than one artifact the server is a small ABI knowledge base: `abix.list_modules` and `abix.search_type` span every indexed module, and `abix.find_compatible` decides compatibility across the whole index.

## Command

```bash
amc-mcp [<file.abix|libfoo.so>...] [--index <path>] [--abix <file.abix>] [--list-tools]
```

| argument                     | meaning                                                         |
| ---------------------------- | --------------------------------------------------------------- |
| `<path>...`                  | artifacts (or binaries) to index at start-up                    |
| `--index <path>`             | add one more artifact; repeatable                               |
| `--abix <path>`, `-m <path>` | the module `abix.get_module` answers with when no name is given |
| `--list-tools`               | print the tool catalogue as JSON and exit                       |

## Protocol

One JSON-RPC request per line; one response per line. The tools are thin wrappers over the shared query engine, so the CLI and the server answer from one implementation:

| tool                   | answers                                    |
| ---------------------- | ------------------------------------------ |
| `abix.get_module`      | the module descriptor of one artifact      |
| `abix.list_modules`    | every indexed module                       |
| `abix.search_type`     | types whose name matches, across the index |
| `abix.get_type`        | one type with its layout and fields        |
| `abix.find_compatible` | whether two modules are binary compatible  |

## Examples

```bash
amc-mcp counter.abix
amc-mcp --index counter.abix --index zlib.abix
amc-mcp --list-tools
```

## Exit status

`0` when the server ended, `1` when an indexed artifact could not be read, `2` on a usage error.
