#!/usr/bin/env python3
"""Turn a package's generated header-wrapper module into a native interface module.

The generated `packages/<pkg>/src/<pkg>.cppm` is:

    module;
    #include <...>                     (system)
    export module skl.amc.<pkg>;
    export import skl.amc.<dep>;
    export {
    #include "SKL/AMC/<Pkg>/X.h"       (the package's public headers)
    }

This script reads that file, takes the header list and the re-exported imports
from it, and writes the same declarations natively: the headers' contents are
inlined, their include guards and includes dropped, and each top-level
`namespace` becomes `export namespace`. The headers can then be deleted.

Run from the repository root, one package at a time, and build in between:

    python3 tools/gen_native_module.py query
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# The wrapper's global module fragment reached these through the AMC headers it
# included. Now that those headers are modules, the standard declarations they
# used to bring in have to be named here.
STD_PRELUDE = [
    "<algorithm>",
    "<array>",
    "<atomic>",
    "<cctype>",
    "<chrono>",
    "<cstddef>",
    "<cstdint>",
    "<cstdio>",
    "<cstring>",
    "<filesystem>",
    "<functional>",
    "<iomanip>",
    "<iosfwd>",
    "<limits>",
    "<list>",
    "<map>",
    "<memory>",
    "<mutex>",
    "<new>",
    "<optional>",
    "<ostream>",
    "<ratio>",
    "<set>",
    "<sstream>",
    "<stdexcept>",
    "<string>",
    "<string_view>",
    "<system_error>",
    "<thread>",
    "<tuple>",
    "<type_traits>",
    "<unordered_map>",
    "<utility>",
    "<variant>",
    "<vector>",
]

WRAPPER_RE = re.compile(r'#include\s+"(SKL/AMC/[^"]+)"')
EXPORT_BLOCK_RE = re.compile(r"^export \{(.*?)^\}", re.M | re.S)
GMF_RE = re.compile(r"^module;(.*?)^export module", re.M | re.S)
GMF_INCLUDE_RE = re.compile(r"^#include\s+.+$", re.M)
SYSTEM_RE = re.compile(r"#include\s+(<[^>]+>)")
QUOTED_RE = re.compile(r'#include\s+"([^"]+)"')
MODULE_RE = re.compile(r"^export module ([\w.]+);", re.M)
IMPORT_RE = re.compile(r"^export import ([\w.]+);", re.M)


def strip_header(text: str) -> tuple[str, set[str], set[str]]:
    """The declarations in `text`, plus the system and quoted headers it used."""
    text = re.sub(r"^/\*.*?\*/\s*", "", text, count=1, flags=re.S)
    systems: set[str] = set()
    quoted: set[str] = set()
    out: list[str] = []
    skip_continuation = False
    for line in text.splitlines():
        stripped = line.strip()
        if skip_continuation:
            skip_continuation = stripped.endswith("\\")
            continue
        if stripped.startswith("#"):
            m = SYSTEM_RE.match(stripped)
            if m:
                systems.add(m.group(1))
            q = QUOTED_RE.match(stripped)
            if q:
                quoted.add(q.group(1))
            skip_continuation = stripped.endswith("\\")
            continue
        out.append(line)
    return "\n".join(out).strip("\n"), systems, quoted


def export_namespaces(body: str) -> str:
    """`namespace X {` at the start of a line becomes `export namespace X {`."""
    return re.sub(r"^namespace ([\w:]+) \{", r"export namespace \1 {", body, flags=re.M)


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        raise SystemExit(__doc__)
    pkg = argv[0]
    wrapper = ROOT / "packages" / pkg / "modules" / f"{pkg}.cppm"
    text = wrapper.read_text()

    module_match = MODULE_RE.search(text)
    if not module_match:
        raise SystemExit(f"{wrapper}: no `export module` line")
    module_name = module_match.group(1)
    imports = IMPORT_RE.findall(text)
    # Only the `export { ... }` block holds the package's own headers; the
    # global module fragment also includes Macros.h, which must stay a header.
    block = EXPORT_BLOCK_RE.search(text)
    if not block:
        raise SystemExit(f"{wrapper}: no `export {{ ... }}` block")
    headers = WRAPPER_RE.findall(block.group(1))
    if not headers:
        raise SystemExit(f"{wrapper}: no package headers")

    # A header may include another header of the same package; concatenating
    # them alphabetically would then use a type before its definition. Order
    # by that include graph, keeping the original order between independent
    # headers.
    by_name = {h: ROOT / "include" / h for h in headers}
    edges: dict[str, list[str]] = {}
    for header, path in by_name.items():
        if not path.exists():
            raise SystemExit(f"{path}: missing")
        text = path.read_text()
        edges[header] = [inc for inc in QUOTED_RE.findall(text) if inc in by_name and inc != header]
    ordered: list[str] = []
    visiting: set[str] = set()
    done: set[str] = set()

    def visit(header: str) -> None:
        if header in done:
            return
        if header in visiting:
            raise SystemExit(f"{pkg}: header include cycle through {header}")
        visiting.add(header)
        for dep in edges[header]:
            visit(dep)
        visiting.discard(header)
        done.add(header)
        ordered.append(header)

    for header in headers:
        visit(header)

    bodies: list[str] = []
    systems: set[str] = set()
    quoted: set[str] = set()
    for header in ordered:
        body, found, found_quoted = strip_header(by_name[header].read_text())
        systems |= found
        quoted |= found_quoted
        bodies.append(body)
    # Quoted headers that are not inlined here (ABIX/MICS/EPCD and Macros.h)
    # stay includes in the global module fragment; a module cannot export them.
    # `SKL/AMC/...` is either inlined here or another package's module, which
    # the module imports; including it textually would attach the same
    # declarations to two different modules.
    quoted = {q for q in quoted if not q.startswith("SKL/AMC/")}

    body = "\n\n".join(bodies)
    body = export_namespaces(body)

    # The generated wrapper's global module fragment is the set of external
    # declarations the package has always needed. Reuse it verbatim: the
    # headers may use a macro from a header they do not include themselves
    # (SKL_RFS_* from MICS, SKL_AMC_API from Macros.h), and the wrapper's GMF
    # is what made that work.
    gmf = GMF_RE.search(text)
    gmf_includes = GMF_INCLUDE_RE.findall(gmf.group(1)) if gmf else []
    # A header of another AMC package is a module, not an include: importing
    # it (the wrapper's `export import`) is what provides those declarations.
    # Macro-only headers cannot cross a module boundary, so they stay.
    macro_headers = (
        '"SKL/AMC/Macros.h"',
        '"SKL/AMC/Export.h"',
        '"SKL/AMC/Support/EnumReflect.h"',
        '"SKL/AMC/Core/GeneratedMacros.h"',
    )
    gmf_includes = [line for line in gmf_includes if '"SKL/AMC/' not in line or any(m in line for m in macro_headers)]
    # `SKL_RFS_ENUM` and friends are defined by MICS, not by EnumReflect.h; a
    # header that uses them may not include MICS itself.
    if "SKL_RFS_" in body and not any("SKL/MICS/MICS.h" in line for line in gmf_includes):
        gmf_includes.append('#include "SKL/MICS/MICS.h"')
    # Every AMC header used to reach Macros.h through Core.h; a native module
    # names it because macros do not cross a module boundary.
    if not any("SKL/AMC/Macros.h" in line for line in gmf_includes):
        gmf_includes.insert(0, '#include "SKL/AMC/Macros.h"')

    lines = [
        f"// Native interface module for {module_name}.",
        "//",
        "// Written by tools/gen_native_module.py from the package's former public",
        "// headers; the declarations live here and the headers are gone.",
        "module;",
        *[f"#include {h}" for h in STD_PRELUDE],
        *gmf_includes,
        "",
        f"export module {module_name};",
        "",
        *[f"export import {i};" for i in imports],
        "",
        body,
        "",
    ]
    wrapper.write_text("\n".join(lines))
    print(f"{pkg}: {module_name}, {len(headers)} header(s) inlined")
    for header in headers:
        print(f"  delete include/{header}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
