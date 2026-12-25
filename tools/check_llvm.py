#!/usr/bin/env python3
"""Check that the LLVM/Clang a build will use is actually installed.

    python3 tools/check_llvm.py              # the host install (/usr)
    python3 tools/check_llvm.py /opt/llvm    # a prefix, e.g. an llvm-dev payload

AMC does not download LLVM: it compiles against whatever LLVM/Clang the
machine already has (Homebrew, the distribution, MSYS2, an LLVM installer or a
source build) and links its shared libraries. This check turns "the build died
in a Clang header" into "install this".

What it needs, and why:

    include/llvm, include/clang   AMC compiles against the C++ APIs
    libLLVM.<so|dylib|dll>        IR, passes, support
    libclang-cpp.<so|dylib|dll>   the frontend
    lib/clang/<major>/include     clang's builtin headers, used by the cpp
                                  provider at run time (amc-cpp validates the
                                  major against the one it was built with)
"""

from __future__ import annotations

import os
import re
import subprocess
import sys
from pathlib import Path


def find_library(prefix: Path, stem: str) -> Path | None:
    """The first shared/import library for `stem` under the prefix."""
    matches: list[Path] = []
    for directory in (prefix / "lib", prefix / "lib64", prefix / "bin"):
        if not directory.is_dir():
            continue
        matches += sorted(directory.glob(f"{stem}.so*")) + sorted(directory.glob(f"{stem}.dylib"))
        matches += sorted(directory.glob(f"{stem}.dll")) + sorted(directory.glob(f"{stem}-*.dll"))
        matches += sorted(directory.glob(f"{stem}.dll.a")) + sorted(directory.glob(f"{stem}-*.dll.a"))
    return matches[0] if matches else None


def check(prefix: Path) -> int:
    failures = 0

    def say(message: str) -> None:
        print(message)

    def bad(message: str) -> None:
        nonlocal failures
        print(f"error: {message}", file=sys.stderr)
        failures += 1

    say(f"checking LLVM/Clang under {prefix}")

    version = ""
    major = ""
    config = prefix / "include" / "llvm" / "Config" / "llvm-config.h"
    if config.is_file():
        text = config.read_text(encoding="utf-8", errors="replace")
        found = re.search(r'^#define LLVM_VERSION_STRING "(.*)"$', text, re.MULTILINE)
        version = found.group(1) if found else ""
        found = re.search(r"^#define LLVM_VERSION_MAJOR ([0-9]+)$", text, re.MULTILINE)
        major = found.group(1) if found else ""
        say(f"  headers  llvm {version or 'unknown'}")
    else:
        bad(f"no {config} — the LLVM development headers are not installed here")

    if not (prefix / "include" / "clang" / "AST" / "ASTContext.h").is_file():
        bad(f"no {prefix / 'include' / 'clang'} — the Clang development headers are not installed here")

    llvm_library = find_library(prefix, "libLLVM")
    clang_library = find_library(prefix, "libclang-cpp")
    if llvm_library:
        say(f"  libLLVM      {llvm_library}")
    else:
        bad(
            f"no libLLVM.so/libLLVM.dylib/libLLVM.dll/libLLVM.dll.a under {prefix / 'lib'} — "
            "AMC links the LLVM shared library, not the static archives"
        )
    if clang_library:
        say(f"  libclang-cpp {clang_library}")
    else:
        bad(
            f"no libclang-cpp.so/libclang-cpp.dylib/libclang-cpp.dll/libclang-cpp.dll.a under "
            f"{prefix / 'lib'} — AMC links the Clang frontend as a library"
        )

    resource: Path | None = None
    for candidate in sorted((prefix / "lib" / "clang").glob("*")):
        if (candidate / "include" / "stddef.h").is_file():
            resource = candidate
    if resource is None and prefix == Path("/usr"):
        # Only for the host install: a custom prefix must carry its own
        # resource directory, or the provider would mix two LLVM majors.
        try:
            candidate = Path(
                subprocess.run(
                    ["clang", "-print-resource-dir"], capture_output=True, text=True, check=True
                ).stdout.strip()
            )
        except (OSError, subprocess.CalledProcessError):
            candidate = None
        if candidate and (candidate / "include" / "stddef.h").is_file():
            resource = candidate
    if resource is not None:
        say(f"  resource dir {resource}")
        if major and resource.name != major:
            bad(
                f"clang's resource dir is {resource.name} but the headers are LLVM {major}; "
                "the cpp provider exits when the major does not match"
            )
    else:
        bad(
            "no clang resource directory (lib/clang/<major>/include) — "
            "the cpp provider needs clang's builtin headers at run time"
        )

    if failures:
        print(
            """
Install one of these, then re-run:

  Debian/Ubuntu   apt install llvm-<major>-dev libclang-<major>-dev clang-<major>
  Fedora          dnf install llvm<major>-devel clang<major>-devel
  Arch            pacman -S llvm clang
  openSUSE        zypper install llvm<major>-devel clang<major>
  macOS           brew install llvm@<major>
                  then: export AMC_LLVM_DEV_PREFIX="$(brew --prefix llvm@<major>)"
  MSYS2           pacman -S mingw-w64-ucrt-x86_64-clang   (ships libclang-cpp.dll)
  Windows         the upstream LLVM installer ships LLVM-C.dll but NOT
                  clang-cpp; use MSYS2, or build LLVM from source

Or point AMC at a prefix you built yourself:

  export AMC_LLVM_DEV_PREFIX=/path/to/llvm
  export AMC_CLANG_RESOURCE_DIR=/path/to/llvm/lib/clang/<major>
  python3 tools/bootstrap_deps.py

The LLVM major must match what AMC was built against; libLLVM's C++ ABI also
has to agree with the C++ standard library AMC was built with (libstdc++ on
Linux, libc++ on macOS, MSVC on Windows).""",
            file=sys.stderr,
        )
        return 2

    print(f"ok: LLVM {version} at {prefix}")
    return 0


def main(argv: list[str]) -> int:
    prefix = Path(argv[0]) if argv else Path(os.environ.get("AMC_LLVM_DEV_PREFIX", "/usr"))
    return check(prefix)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
