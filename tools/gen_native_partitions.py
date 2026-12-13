#!/usr/bin/env python3
"""Split a package's native interface module into interface partitions.

`src/<pkg>.cppm` becomes a re-export file:

    module;
    #include "SKL/AMC/Macros.h"
    export module skl.amc.<pkg>;
    export import skl.amc.<pkg>:<part>_api;   (one per partition)

and each header of the package becomes `src/<pkg>_<stem>_api.cppm`:

    module;
    #include "SKL/AMC/Macros.h" <externals>
    export module skl.amc.<pkg>:<stem>_api;
    export import skl.amc.<pkg>:<dep>_api;    (headers it includes)
    <the header's declarations>

The `_api` suffix keeps the declaration partition distinct from the
implementation partition of the same name (`module skl.amc.<pkg>:<stem>;`,
generated from the `.cpp` by tools/gen_module.py).

Run from the repository root, with the package's headers restored:

    python3 tools/gen_native_partitions.py platform query artifact pass
"""

from __future__ import annotations

import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import gen_module as gm  # noqa: E402
import gen_native_module as gn  # noqa: E402

MACRO_HEADERS = set(gm.MACRO_HEADERS)

ABIX_MODULES = [
    "skl.abix.interface",
    "skl.abix.runtime",
    "skl.abix.binary",
    "skl.abix.metadata",
    "skl.abix.model",
    "skl.abix.error",
    "skl.abix.utils",
]


def partition_name(header: str) -> str:
    path = pathlib.PurePosixPath(header)
    stem = path.stem
    tail = [p for p in path.parts[3:-1]]
    name = "_".join(tail + [stem])
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_") + "_api"


def split_package(pkg: str) -> None:
    module_name = gm.PACKAGES[pkg][1]
    reexports = gm.PACKAGES[pkg][2]
    headers = gm.package_headers(pkg)
    edges: dict[str, list[str]] = {}
    bodies: dict[str, str] = {}
    externals: dict[str, list[str]] = {}

    headers = [h for h in headers if (pathlib.Path("include") / h).exists()]
    for header in headers:
        path = pathlib.Path("include") / header
        text = path.read_text()
        body, systems, quoted = gn.strip_header(text)
        bodies[header] = gn.export_namespaces(body)
        edges[header] = [i for i in quoted if i in headers and i != header]
        ext = [f"#include {h}" for h in sorted(systems)]
        ext += [
            f'#include "{h}"'
            for h in sorted(quoted)
            if h not in headers
            and not h.startswith("SKL/AMC/")
            and not (
                h.startswith(("SKL/ABIX/", "SKL/MICS/", "SKL/EPCD/"))
                and not h.startswith("SKL/ABIX/CABI/")
                and h not in ("SKL/ABIX/Macros.h", "SKL/EPCD/Macros.h", "MICS.h")
            )
        ]
        externals[header] = ext

    out = pathlib.Path("packages") / pkg / "modules"
    for header in headers:
        part = partition_name(header)
        deps = [partition_name(dep) for dep in edges[header]]
        lines = [
            f"// Interface partition `{part}` of {module_name}.",
            "// Written by tools/gen_native_partitions.py.",
            "module;",
            '#include "SKL/AMC/Macros.h"',
            *(
                [
                    "namespace skl::mics::ct {}",
                    "namespace skl::mics::rt {}",
                    "namespace skl::mics::utils {}",
                    '#include "MICS.h"',
                ]
                if "SKL_RFS_" in bodies[header]
                else []
            ),
            *externals[header],
            "",
            f"export module {module_name}:{part};",
            "",
            *[f"export import :{dep};" for dep in deps],
            *[f"import {d};" for d in reexports],
            *(["import skl.mics;"] if "SKL_RFS_" in bodies[header] else []),
            *[f"import {m};" for m in ABIX_MODULES],
            "",
            bodies[header],
            "",
        ]
        (out / f"{pkg}_{part}.cppm").write_text("\n".join(lines))

    lines = [
        f"// Native interface module for {module_name}.",
        "//",
        "// The declarations are split into interface partitions (see",
        "// tools/gen_native_partitions.py); this unit re-exports them so",
        "// `import " + module_name + ";` keeps working.",
        "module;",
        '#include "SKL/AMC/Macros.h"',
        "",
        f"export module {module_name};",
        "",
        *[f"export import :{partition_name(h)};" for h in headers],
        "",
    ]
    (out / f"{pkg}.cppm").write_text("\n".join(lines))
    print(f"{pkg}: {len(headers)} partitions")


def main(argv: list[str]) -> int:
    for pkg in argv:
        split_package(pkg)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
