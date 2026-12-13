# amc query

Answer one question about an artifact: a type, a function, or compatibility with another artifact.

## When to use it

You need a fact from a contract without generating source and without reading the whole artifact. `query` prints exactly one answer and exits.

## Command

amc query <file.abix> --type=<name> [--layout] amc query <file.abix> --function=<name> amc query <file.abix> --compatible=<other.abix>

Exactly one of `--type`, `--function`, `--compatible` is required.

## Options

--type=<name> match a type name --function=<name> match a function name --compatible=<file> compare against another artifact --layout include layout details (size, align, offsets) --format=text|json output format

## Output

Text:

query: types matches=1 [1] const struct Point & kind=primitive size=8 align=8 id=0X... layout=0X...

JSON: the same fields in one object. Use `--format=json` when a program, not a person, reads the answer.

## What it refuses

usage/options: query requires exactly one of --type, --function or --compatible usage/options: --type expects a name io/read_abix: cannot open input: <path>

A name that matches nothing prints `matches=0` and exits 1, so a script can tell "absent" from "unreadable" (which exits 1 with an `io/read_abix` line instead).

## Related

amc inspect <file.abix> one-line summary of the whole artifact amc diff <a.abix> <b.abix> compare two artifacts amc query --help every option
