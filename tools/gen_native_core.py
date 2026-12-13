#!/usr/bin/env python3
"""Split `skl.amc.core`'s declarations into interface partitions.

The core headers form one strongly connected component at the *type* level, but
not at the *directory* level:

    Core <-> IR <-> Semantic          (one cycle: they name each other's types)
    Core -> Support, Export
    Diagnostics -> Support, Error
    Util -> Core, Diagnostics

So the declarations are grouped into partitions along the acyclic part of that
graph, and the cycle stays inside one partition:

    :base         Export.h, Version.h, Error.h, SkillDocs.h
    :support      Support/*.h
    :diagnostics  Diagnostics/*.h
    :model        Core/*.h, IR/*.h, Semantic/*.h   (the cycle)
    :util         Util/*.h

The primary interface re-exports all of them, so `import skl.amc.core;` keeps
working for every consumer and for the implementation partitions.

Run from the repository root:

    python3 tools/gen_native_core.py
"""

from __future__ import annotations

import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import gen_core_module as g  # noqa: E402

# partition -> (header directory or explicit headers, partitions it imports)
GROUPS: dict[str, tuple[list[str], list[str]]] = {
    "base": (["Export", "Version", "Error", "SkillDocs"], []),
    "support": (["Support"], ["base"]),
    "diagnostics": (["Diagnostics"], ["base", "support"]),
    "model": (["Core", "IR", "Semantic"], ["base", "support"]),
    "util": (["Util"], ["base", "diagnostics", "model"]),
}

ORDER = ["base", "support", "diagnostics", "model", "util"]

ABIX_MODULES = [
    "skl.abix.interface",
    "skl.abix.runtime",
    "skl.abix.binary",
    "skl.abix.metadata",
    "skl.abix.model",
]

# Macro-generated reflection tables: they specialise templates from
# EnumReflect.h, so they must live in the same (global) module as it.
REFLECT_HEADERS = [
    "SKL/AMC/Core/Reflect.h",
    "SKL/AMC/IR/Reflect.h",
    "SKL/AMC/Semantic/Reflect.h",
    "SKL/AMC/Diagnostics/Reflect.h",
    "SKL/AMC/Support/LanguageReflect.h",
]


def strip(text: str) -> str:
    text = re.sub(r"^/\*.*?\*/\s*", "", text, count=1, flags=re.S)
    out: list[str] = []
    skip_continuation = False
    for line in text.splitlines():
        stripped = line.strip()
        if skip_continuation:
            skip_continuation = stripped.endswith("\\")
            continue
        if stripped.startswith("#"):
            skip_continuation = stripped.endswith("\\")
            continue
        out.append(line)
    body = "\n".join(out).strip("\n")
    return re.sub(r"^namespace ([\w:]+) \{", r"export namespace \1 {", body, flags=re.M)


def group_headers(group: str) -> list[str]:
    directories = GROUPS[group][0]
    selected: list[str] = []
    for header in g.core_headers():
        path = pathlib.PurePosixPath(header)
        directory = path.parts[2] if len(path.parts) > 3 else path.stem
        if directory in directories:
            selected.append(header)
    return selected


def order_headers(headers: list[str]) -> list[str]:
    """Order a group's headers so a declaration precedes its users."""
    import re as _re

    include = _re.compile(r'#\s*include\s+"(SKL/AMC/[^"]+)"')
    edges = {}
    for header in headers:
        text = (g.ROOT / "include" / header).read_text()
        edges[header] = [i for i in include.findall(text) if i in headers and i != header]
    ordered, done, visiting = [], set(), set()

    def visit(h):
        if h in done:
            return
        if h in visiting:
            return  # a cycle stays in header order
        visiting.add(h)
        for dep in edges[h]:
            visit(dep)
        visiting.discard(h)
        done.add(h)
        ordered.append(h)

    for h in headers:
        visit(h)
    return ordered


def write_partition(group: str, headers: list[str]) -> None:
    headers = order_headers(headers)
    paths = [g.ROOT / "include" / header for header in headers]
    externals = g.external_includes(paths)
    for token in g.STD_PRELUDE:
        if token not in externals:
            externals.append(token)

    # The macro-only MICS.h is included instead; the full header declares the
    # same namespaces with different aliases.
    # ABIX, EPCD and MICS are modules now; their headers must not be included
    # beside the import. The C-ABI headers are the exception: they have no
    # module and the partitions include them explicitly.
    def is_module_header(token: str) -> bool:
        name = token.strip('"')
        return (
            name.startswith("SKL/EPCD/") or name.startswith("SKL/ABIX/") or name == "SKL/MICS/MICS.h"
        ) and "/CABI/" not in name

    externals = [t for t in externals if not is_module_header(t)]

    bodies = [strip(path.read_text()) for path in paths]
    lines = [
        f"// Native interface partition `{group}` of skl.amc.core.",
        "// Written by tools/gen_native_core.py.",
        "module;",
        '#include "SKL/AMC/Macros.h"',
        "namespace skl::mics::ct {}",
        "namespace skl::mics::rt {}",
        "namespace skl::mics::utils {}",
        '#include "MICS.h"',
        '#include "SKL/AMC/Support/OwnerLayoutMacros.h"',
        '#include "SKL/AMC/ErrorMacros.h"',
        '#include "SKL/EPCD/Macros.h"',
        *[f"#include {token}" for token in externals],
        "",
        f"export module skl.amc.core:{group};",
        "",
        *[f"export import :{dep};" for dep in GROUPS[group][1]],
        "import skl.mics;",
        "import skl.epcd;",
        *[f"import {m};" for m in ABIX_MODULES],
        "",
        "\n\n".join(bodies),
        "",
    ]
    (g.OUT / f"core_{group}.cppm").write_text("\n".join(lines))
    print(f"core_{group}.cppm: {len(headers)} headers")


def main() -> int:
    all_headers = g.core_headers()
    assigned: set[str] = set()
    for group in ORDER:
        headers = group_headers(group)
        assigned |= set(headers)
        write_partition(group, headers)
    missing = sorted(set(all_headers) - assigned)
    if missing:
        raise SystemExit(f"unassigned headers: {missing}")

    lines = [
        "// Native interface module for skl.amc.core.",
        "//",
        "// The declarations are split into interface partitions (see",
        "// tools/gen_native_core.py); this unit re-exports them so",
        "// `import skl.amc.core;` keeps working.",
        "module;",
        '#include "SKL/AMC/Macros.h"',
        "",
        "export module skl.amc.core;",
        "",
        *[f"export import :{group};" for group in ORDER],
        # The CLI option category and the --error-format policy are written by
        # hand: they are header-only helpers over llvm::cl, not a header set.
        "export import :cli;",
        "",
    ]
    (g.OUT / "core.cppm").write_text("\n".join(lines))
    print(f"core.cppm: {len(all_headers)} headers in {len(ORDER)} partitions")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
