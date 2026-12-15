#!/usr/bin/env python3
"""Replace pure-standard GMF include blocks with `import std.compat;`.

Module units without LLVM/Clang headers do not need to textually include 35+
standard headers in the global module fragment. `import std.compat;` gives the
same declarations from the prebuilt std module and cuts compile time sharply.

Units that include LLVM/Clang headers are left alone: their textual standard
headers are part of how those third-party headers are parsed.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SKIP = {"private_support_file.cpp"}


def transform(path: Path) -> bool:
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines(keepends=True)
    module_line = None
    for index, line in enumerate(lines):
        if re.match(r"^\s*(export\s+)?module\s+[A-Za-z_]", line):
            module_line = index
            break
    if module_line is None:
        return False
    gmf = lines[:module_line]
    if any(re.match(r'^\s*#\s*include\s*[<"](llvm|clang)/', line) for line in gmf):
        return False
    if any("import std.compat;" in line for line in lines):
        return False

    changed = False
    kept = []
    for line in gmf:
        if re.match(r"^\s*#\s*include\s*<[^>]+>\s*$", line):
            changed = True
            continue
        kept.append(line)
    if not changed:
        return False
    rest = lines[module_line:]
    # Drop a blank run left where the includes were.
    while len(kept) > 1 and kept[-1].strip() == "" and kept[-2].strip() == "":
        kept.pop()
    rest.insert(1, "\nimport std.compat;\n")
    path.write_text("".join(kept + rest), encoding="utf-8")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="*", default=["packages"])
    args = parser.parse_args()
    changed = []
    for root in args.paths:
        for path in sorted(Path(root).rglob("*")):
            if path.suffix not in {".cpp", ".cppm"} or path.name in SKIP:
                continue
            if transform(path):
                changed.append(path)
    for path in changed:
        print(path.resolve().relative_to(ROOT))
    print(f"cleaned {len(changed)} translation units")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
