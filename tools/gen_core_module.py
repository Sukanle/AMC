#!/usr/bin/env python3
"""Generate the `skl.amc.core` module interface and its implementation partitions.

`core` is the bottom of the module graph (see memory/plan-mcpp.md §10). Its
headers form one strongly connected component, so they cannot be split into
partitions that import each other: they all live in the single primary
interface unit, included inside an `export { }` block.

Every former `.cpp` becomes an implementation partition:

    module;
    <its external includes>
    module skl.amc.core:<part>;
    import skl.amc.core;

    <body>

An implementation unit cannot import its own module (clang rejects it), and a
textual definition would be attached to the global module and would not satisfy
the exported declaration, so the partition form is the one that works.

The original sources under `src/SKL/AMC/` are untouched: the CMake build keeps
using them, and the module is generated from them.

NOT WIRED IN (2026-12-12): the conversion was measured and reverted; see
memory/plan-mcpp.md §10.5. This script is the verified recipe for the next
attempt: it emits a working interface + implementation partitions, but the
consumer side (an import in every .cpp, and CMake/mcpp dual shape) is the part
that made it a multi-day change rather than a one-file one.

Run from the repository root: python3 tools/gen_core_module.py
"""

from __future__ import annotations

import importlib.util
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "packages" / "core" / "modules"
IMPL = ROOT / "packages" / "core" / "src"

CORE_DIRS = ["Core", "IR", "Semantic", "Support", "Util", "Diagnostics"]
ROOT_HEADERS = ["Export.h", "Version.h", "Error.h", "SkillDocs.h"]

INCLUDE = re.compile(r'#\s*include\s*([<"][^>"]+[>"])')


def core_headers() -> list[str]:
    names = [f"SKL/AMC/{h}" for h in ROOT_HEADERS if (ROOT / "include" / "SKL" / "AMC" / h).exists()]
    for directory in CORE_DIRS:
        for path in sorted((ROOT / "include" / "SKL" / "AMC" / directory).glob("*.h")):
            # Macro-only headers cannot be exported; generators include them.
            if path.name.endswith("Macros.h"):
                continue
            names.append(f"SKL/AMC/{directory}/{path.name}")
    return names


def external_includes(paths: list[pathlib.Path]) -> list[str]:
    """Every external include the headers read, in first-seen order.

    Only the interface uses this: its global module fragment must already
    contain the standard and third-party declarations, otherwise a header that
    re-includes them inside the export block attaches them to the module and
    every importer that includes the same header conflicts with it.
    """
    seen: list[str] = []
    for path in paths:
        for match in INCLUDE.finditer(path.read_text(encoding="utf-8")):
            token = match.group(1)
            if token.startswith('"SKL/AMC/'):
                continue
            # ABIX/MICS/EPCD are modules now; only their macro headers stay
            # textual, because a macro does not cross a module boundary.
            name = token.strip('"')
            if name in MACRO_ONLY or name.startswith("SKL/ABIX/CABI/"):
                pass  # the C ABI is a header, and macros never cross a module
            elif token.startswith(('"SKL/EPCD/', '"SKL/MICS/', '"SKL/ABIX/')):
                continue
            if token not in seen:
                seen.append(token)
    return seen


# Standard headers pulled in transitively by the ones above. Listing them here
# keeps them in the global module, which is what an importer that includes them
# textually expects.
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


def strip_core_includes(text: str) -> str:
    lines = [line for line in text.splitlines() if not re.match(r'#\s*include\s*"SKL/AMC/', line)]
    return "\n".join(lines)


def partition_name(source: str) -> str:
    """src/SKL/AMC/IR/Verify.cpp -> ir_verify; Version.cpp -> version."""
    parts = source.split("/")
    stem = parts[-1].removesuffix(".cpp")
    tail = [p.lower() for p in parts[3:-1]] if len(parts) > 4 else []
    return "_".join(tail + [stem.lower()])


# Headers that only define macros stay textual: a macro does not cross a module
# boundary.
MACRO_ONLY = ("SKL/AMC/Macros.h", "SKL/ABIX/Macros.h", "SKL/EPCD/Macros.h", "MICS.h")

# The ABIX/MICS/EPCD packages are modules; a core unit that reached them
# through a header imports them.
DEPENDENCY_MODULES = (
    "skl.mics",
    "skl.epcd",
    "skl.abix.interface",
    "skl.abix.runtime",
    "skl.abix.binary",
    "skl.abix.metadata",
    "skl.abix.model",
    "skl.abix.error",
    "skl.abix.utils",
)


def write_macros() -> None:
    """Macros a body needs, in a header a module unit may include in its GMF."""
    (IMPL / "core_macros.h").write_text(
        "// Generated by tools/gen_core_module.py -- do not edit.\n"
        "#pragma once\n"
        # MICS.h names these namespaces in its macros; the fragment declares
        # them before the module that owns them is imported.
        "namespace skl::mics::ct {}\n"
        "namespace skl::mics::rt {}\n"
        "namespace skl::mics::utils {}\n"
        '#include "SKL/AMC/Macros.h"\n',
        encoding="utf-8",
    )


def write_bridge(headers: list[str], externals: list[str]) -> None:
    """One include that means `import skl.amc.core` or the same headers."""
    lines = [
        "// Generated by tools/gen_core_module.py -- do not edit.",
        "#pragma once",
        "",
        "// The core module in both build shapes. A translation unit that needs the",
        "// module imports `skl.amc.core` itself (mcpp resolves an import per",
        "// source file); the CMake build includes the headers instead. Either way",
        "// a header only includes this bridge.",
        "",
        '#include "SKL/AMC/Macros.h"',
    ]
    # The core headers used to bring these in transitively. ljson and LLVM stay
    # out: ljson declares file-local helpers that must be included once, and
    # LLVM is only needed by the headers that name its types.
    lines += [f"#include {token}" for token in externals if "ljson" not in token and "llvm/" not in token]
    lines += ["", "#ifndef AMC_MCPP_MODULES"]
    lines += [f'#include "{header}"' for header in headers]
    lines += ["#endif", ""]
    (ROOT / "include" / "SKL" / "AMC" / "ModuleBridge.h").write_text("\n".join(lines), encoding="utf-8")


def write_interface(headers: list[str], externals: list[str]) -> None:
    lines = [
        "// Generated by tools/gen_core_module.py -- do not edit.",
        "//",
        "// The core headers are one strongly connected component, so they share a",
        "// single interface unit: partitions may not import each other in a cycle.",
        "module;",
        "",
    ]
    lines += [f"#include {token}" for token in externals]
    lines += ["", "export module skl.amc.core;", "", "export {"]
    lines += [f'#include "{header}"' for header in headers]
    lines += ["}", ""]
    (OUT / "core.cppm").write_text("\n".join(lines), encoding="utf-8")


def split_prologue(text: str) -> tuple[list[str], list[str]]:
    """Split a translation unit into its leading include region and the rest.

    The region keeps its conditional structure, so `#ifdef _WIN32` blocks stay
    intact; only `#include "SKL/AMC/..."` lines are dropped (the interface
    provides those declarations).
    """
    lines = text.splitlines()
    last = -1
    for index, line in enumerate(lines):
        if line.strip().startswith("#include"):
            last = index
    if last < 0:
        return [], lines
    # Keep trailing conditional closers that belong to the include region.
    end = last
    while end + 1 < len(lines) and lines[end + 1].strip().startswith(("#endif", "#else", "#elif")):
        end += 1
    # Drop the SKL/AMC includes: their declarations come from the imported
    # module, and keeping them would make every exported name ambiguous. The
    # macros a body needs live in the generated core_macros.h instead, because
    # macros do not cross a module boundary.
    exported = set(core_headers())

    def keep(line: str) -> bool:
        match = re.match(r'#\s*include\s*"([^"]+)"', line.strip())
        if not match:
            return True
        name = match.group(1)
        if name in exported:
            return False  # a module entity: the import provides it
        if name in MACRO_ONLY or name.startswith("SKL/ABIX/CABI/"):
            return True  # the C ABI is a header; macros never cross a module
        if name.startswith(("SKL/EPCD/", "SKL/MICS/", "SKL/ABIX/")):
            return False  # these packages are modules now
        return True

    prologue = [line for line in lines[: end + 1] if keep(line)]
    return prologue, lines[end + 1 :]


def write_partition(source: str, externals: list[str]) -> str:
    prologue, body = split_prologue((ROOT / source).read_text(encoding="utf-8"))
    # The interface's externals are added wholesale: a body may have reached
    # ABIX or fmt through an AMC header that is no longer included here.
    prologue += [f"#include {token}" for token in externals if f"#include {token}" not in prologue]
    prologue += ['#include "core_macros.h"']
    name = partition_name(source)
    head = ["// Generated by tools/gen_core_module.py -- do not edit.", "module;"]
    head += prologue
    head += ["", f"module skl.amc.core:{name};", "import skl.amc.core;"]
    head += [f"import {module};" for module in DEPENDENCY_MODULES]
    head += [""]
    (IMPL / f"{name}.cpp").write_text("\n".join(head + body) + "\n", encoding="utf-8")
    return name


def core_sources() -> list[str]:
    spec = importlib.util.spec_from_file_location("packages", ROOT / "tools" / "gen_mcpp_packages.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)  # type: ignore[union-attr]
    sources, _, _ = module.MODULES["core"]
    # File.cpp stays a plain TU: its header names LLVM types, and nothing in the
    # module interface may. Its partitions see it through the global module.
    return [s for s in sources if s.endswith(".cpp") and not s.endswith("Private/Support/File.cpp")]


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    IMPL.mkdir(parents=True, exist_ok=True)
    headers = core_headers()
    header_paths = [ROOT / "include" / h for h in headers]
    sources = core_sources()

    # The interface needs every external the headers read; a partition needs
    # every external its own body reads.
    write_macros()
    externals = external_includes(header_paths)
    for token in STD_PRELUDE:
        if token not in externals:
            externals.append(token)
    write_bridge(headers, externals)
    # The interface is native now (`tools/gen_native_core.py`): declarations
    # live in core.cppm instead of an `export { #include ... }` block. Only the
    # partitions and the macro header are generated here.
    # write_interface(headers, externals)

    partitions = [write_partition(source, externals) for source in sources]

    print(f"core.cppm: {len(headers)} headers, {len(partitions)} partitions")
    for name in partitions:
        print(f"  {name}")


if __name__ == "__main__":
    main()
