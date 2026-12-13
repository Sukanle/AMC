#!/usr/bin/env python3
"""Turn AMC's private headers into module partitions.

A private header cannot stay a textual include once it names a module-owned
type (`amc::Hash128`, `amc::ABIModule`):

* in the global module fragment those names are not visible, and
* in the purview the header's own `<memory>` / `clang/...` includes attach to
  the module, so every other translation unit that includes them collides
  (`declaration ... follows declaration in the global module`).

A partition solves both: its includes sit in the global module fragment and its
declarations see the module it belongs to. The declaration and its definition
must also be in the same module, so a private header whose functions are
defined by a module unit becomes a partition of that module.

Ownership follows the definition, not the header's directory:

    skl.amc.impl   internals shared by frontend and backend; exported so one
                   import reaches every private partition
    skl.amc.cli    internals of one package, not exported
    skl.amc.core   header-only helpers every CLI-facing package needs

`Private/Support/File.h` stays textual: its definitions live in a plain
translation unit, so header and definitions are both in the global module.

Run from the repository root:
    python3 tools/gen_private_partitions.py
"""

from __future__ import annotations

import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
INCLUDE = ROOT / "include"

# header -> (owner package, partition name, implementation sources)
PRIVATE: dict[str, tuple[str, str, list[str]]] = {
    "SKL/AMC/Private/Frontend/Cpp/Native.h": (
        "impl",
        "private_native",
        ["src/SKL/AMC/Private/Frontend/Cpp/Native.cpp"],
    ),
    "SKL/AMC/Private/Frontend/Cpp/Extractor.h": (
        "impl",
        "private_extractor",
        ["src/SKL/AMC/Private/Frontend/Cpp/Extractor.cpp"],
    ),
    "SKL/AMC/Private/Frontend/Cpp/Thunks.h": (
        "impl",
        "private_thunks",
        ["src/SKL/AMC/Private/Frontend/Cpp/Thunks.cpp"],
    ),
    "SKL/AMC/Private/Backend/Cpp/CppNames.h": (
        "impl",
        "private_cppnames",
        ["src/SKL/AMC/Private/Backend/Cpp/CppNames.cpp"],
    ),
    # `Emitters.h` declares the `Emit` class; its member definitions must live
    # in the same module as the class.
    "SKL/AMC/Private/Backend/Cpp/Emitters.h": (
        "impl",
        "private_emitters",
        [
            "src/SKL/AMC/Private/Backend/Cpp/Handles.cpp",
            "src/SKL/AMC/Private/Backend/Cpp/Errors.cpp",
            "src/SKL/AMC/Private/Backend/Cpp/Interfaces.cpp",
            "src/SKL/AMC/Private/Backend/Cpp/Preamble.cpp",
            "src/SKL/AMC/Private/Backend/Cpp/Projection.cpp",
            "src/SKL/AMC/Private/Backend/Cpp/StaticChecks.cpp",
        ],
    ),
    "SKL/AMC/Private/CLI/CommandLine.h": ("cli", "private_commandline", []),
    "SKL/AMC/Private/Support/CommandLine.h": ("core", "cli", []),
}

MODULE = {"impl": "skl.amc.impl", "cli": "skl.amc.cli", "core": "skl.amc.core"}

# A private partition of a package may import that package's public module;
# `skl.amc.impl` has no public surface, so its partitions import their
# dependencies only.
PUBLIC = {"impl": None, "cli": None, "core": None}

# Imports a private partition may need in addition to its owner's public module.
EXTRA_IMPORTS = {
    "impl": ["import skl.amc.core;", "import skl.amc.lang;"],
    # `:cli` lives in core itself and reads `ErrorFormat` (diagnostics) and the
    # error-format globals (util).
    "core": ["import :diagnostics;", "import :util;"],
}

# Only the shared internal module publishes its partitions; a package's own
# private partition stays invisible to importers of the package.
EXPORTED = {"impl", "core"}

# A public header is a module entity now; including it textually would attach
# it to the including module a second time. This maps it to the module to
# import instead.
PREFIXES = [
    ("SKL/AMC/Core/", "skl.amc.core"),
    ("SKL/AMC/IR/", "skl.amc.core"),
    ("SKL/AMC/Semantic/", "skl.amc.core"),
    ("SKL/AMC/Support/", "skl.amc.core"),
    ("SKL/AMC/Util/", "skl.amc.core"),
    ("SKL/AMC/Diagnostics/", "skl.amc.core"),
    ("SKL/AMC/Error.h", "skl.amc.core"),
    ("SKL/AMC/Version.h", "skl.amc.core"),
    ("SKL/AMC/SkillDocs.h", "skl.amc.core"),
    ("SKL/AMC/Lang/", "skl.amc.lang"),
    ("SKL/AMC/Backend/CodeIn.h", "skl.amc.lang"),
    ("SKL/AMC/Backend/Codegen.h", "skl.amc.lang"),
    ("SKL/AMC/Backend/", "skl.amc.backend"),
    ("SKL/AMC/Frontend/", "skl.amc.frontend"),
    ("SKL/AMC/Compilation/", "skl.amc.compilation"),
    ("SKL/AMC/CLI/", "skl.amc.cli"),
    ("SKL/AMC/Platform/", "skl.amc.platform"),
    ("SKL/AMC/Artifact/", "skl.amc.artifact"),
    ("SKL/AMC/Pass/", "skl.amc.pass"),
    ("SKL/AMC/Query/", "skl.amc.query"),
]


def owner_module(name: str) -> str | None:
    """The module that owns a public AMC header, or None for a macro header."""
    if name.endswith("Macros.h") or name.endswith("OwnerLayoutMacros.h"):
        return None
    for prefix, module in PREFIXES:
        if name.startswith(prefix):
            return module
    return None


INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"][^>"]+[>"])')
MODULE_LINE = re.compile(r"^\s*(export )?module [\w.:]+\s*;\s*$")
HEADER = "// Generated by tools/gen_private_partitions.py -- do not edit."


def is_private(token: str) -> bool:
    return token.strip('"') in PRIVATE


def split(text: str) -> tuple[list[str], list[str]]:
    """Return (includes, body) with `#pragma once` dropped."""
    includes: list[str] = []
    body: list[str] = []
    for line in text.splitlines():
        if line.strip().startswith("#pragma once"):
            continue
        match = INCLUDE_RE.match(line)
        if match:
            includes.append(match.group(1))
            continue
        body.append(line)
    while body and not body[0].strip():
        body.pop(0)
    return includes, body


def partition(header: str) -> pathlib.Path:
    owner, part, _ = PRIVATE[header]
    includes, body = split((INCLUDE / header).read_text(encoding="utf-8"))
    external = [token for token in includes if not is_private(token)]
    imports = []
    for token in includes:
        if not is_private(token):
            continue
        home, other, _ = PRIVATE[token.strip('"')]
        imports.append(f"import :{other};" if home == owner else f"import {MODULE[home]};")
    if PUBLIC[owner]:
        imports.append(f"import {PUBLIC[owner]};")
    imports += EXTRA_IMPORTS.get(owner, [])

    exported = owner in EXPORTED
    if exported:
        # A partition's declarations reach the primary's importers only when
        # they are exported: `export import :part;` makes the partition part of
        # the interface, not its names.
        for index, line in enumerate(body):
            if re.match(r"^namespace [\w:]+ \{", line):
                body[index] = "export " + line
                break
    kind = "export module" if exported else "module"
    lines = [HEADER, f"// {header}", "module;"]
    lines += [f"#include {token}" for token in external]
    lines += ["", f"{kind} {MODULE[owner]}:{part};"]
    lines += list(dict.fromkeys(imports))
    lines += [""] + body
    path = ROOT / "packages" / owner / "modules" / f"{part}.cppm"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def implementation(header: str) -> list[pathlib.Path]:
    owner, part, sources = PRIVATE[header]
    header_includes, _ = split((INCLUDE / header).read_text(encoding="utf-8"))
    written: list[pathlib.Path] = []
    for source in sources:
        path = ROOT / source
        if not path.exists():
            continue
        includes, body = split(path.read_text(encoding="utf-8"))
        # The global module fragment does not travel through an import: the
        # unit needs the header's own external includes again.
        includes = list(dict.fromkeys(includes + header_includes))
        external: list[str] = []
        imports = [f"import :{part};"]
        for token in includes:
            name = token.strip('"')
            if name in PRIVATE:
                home, other, _ = PRIVATE[name]
                imports.append(f"import :{other};" if home == owner else f"import {MODULE[home]};")
            elif name.startswith("SKL/AMC/"):
                module = owner_module(name)
                if module:
                    imports.append(f"import {module};")
                else:
                    external.append(token)
            else:
                external.append(token)
        imports += EXTRA_IMPORTS.get(owner, [])
        stem = pathlib.PurePosixPath(source).stem.lower()
        suffix = f"_{stem}" if len(sources) > 1 else ""
        lines = [HEADER, f"// {source}", "module;"]
        lines += [f"#include {token}" for token in dict.fromkeys(external)]
        lines += ["", f"module {MODULE[owner]}:{part}{suffix}_impl;"]
        lines += list(dict.fromkeys(imports))
        lines += [""] + body
        out = ROOT / "packages" / owner / "src" / f"{part}{suffix}_impl.cpp"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text("\n".join(lines) + "\n", encoding="utf-8")
        written.append(out)
    return written


def primary() -> pathlib.Path:
    parts = dict.fromkeys(part for owner, part, _ in PRIVATE.values() if owner == "impl")
    lines = [HEADER, "module;", "", "export module skl.amc.impl;", ""]
    lines += [f"export import :{part};" for part in parts]
    path = ROOT / "packages" / "impl" / "modules" / "impl.cppm"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


def rewrite_consumers() -> int:
    """Replace `#include "SKL/AMC/Private/..."` with the partition's import."""
    changed = 0
    files = list((ROOT / "packages").rglob("*.cpp")) + list((ROOT / "packages").rglob("*.cppm"))
    for path in files:
        text = path.read_text(encoding="utf-8")
        if "SKL/AMC/Private/" not in text:
            continue
        package = path.relative_to(ROOT).parts[1]
        out: list[str] = []
        imports: list[str] = []
        for line in text.splitlines():
            match = INCLUDE_RE.match(line)
            if match and is_private(match.group(1)):
                owner, part, _ = PRIVATE[match.group(1).strip('"')]
                if owner == package:
                    imports.append(f"import :{part};")
                elif owner != "core":
                    # `import skl.amc.core;` already carries core's `:cli`.
                    imports.append(f"import {MODULE[owner]};")
                continue
            out.append(line)
        if not imports:
            path.write_text("\n".join(out) + "\n", encoding="utf-8")
            changed += 1
            continue
        anchor = next((i for i, line in enumerate(out) if MODULE_LINE.match(line)), None)
        if anchor is None:
            continue
        out[anchor + 1 : anchor + 1] = list(dict.fromkeys(imports))
        path.write_text("\n".join(out) + "\n", encoding="utf-8")
        changed += 1
    return changed


def main() -> int:
    for header in PRIVATE:
        partition(header)
        implementation(header)
    primary()
    owners = sorted({owner for owner, _, _ in PRIVATE.values()})
    print(f"private partitions: {len(PRIVATE)} in {len(owners)} modules ({', '.join(owners)})")
    print(f"rewrote {rewrite_consumers()} consumers")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
