#!/usr/bin/env python3
"""Keep the AMC version from two sources of truth.

`SKL_AMC_VERSION_*` in `packages/macros/include/SKL/AMC/Macros.h` is what the
binary prints and what the C/C++ surface exposes; the `version` fields in the
mcpp manifests decide what the packages are published as. AMOD-07 requires them
to be equal, because a plugin manifest now carries a version into an artifact.

MCPP-08 tracked the drift (macros 0.5.2 against packages 0.7.0). This check is
the guard: run it in CI and from the pre-commit hook.

Usage:
    python3 tools/check_version.py           # check
    python3 tools/check_version.py --print   # print the version
"""

from __future__ import annotations

import argparse
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Manifests that must track the AMC version. `skl.amc.extern` and the vendored
# libstdc++ adapter version independently, and tests follow the workspace.
SKIP_PACKAGES = {"extern"}


def header_version() -> tuple[int, int, int]:
    text = (ROOT / "packages/macros/include/SKL/AMC/Macros.h").read_text(encoding="utf-8")
    values = []
    for name in ("MAJOR", "MINOR", "PATCH"):
        match = re.search(rf"^#define SKL_AMC_VERSION_{name} (\d+)$", text, re.MULTILINE)
        if not match:
            raise SystemExit(f"Macros.h is missing SKL_AMC_VERSION_{name}")
        values.append(int(match.group(1)))
    return values[0], values[1], values[2]


def manifest_paths() -> list[Path]:
    paths = sorted((ROOT / "packages").glob("*/mcpp.toml"))
    paths += sorted((ROOT / "packages/fixtures").glob("*/mcpp.toml"))
    paths += sorted((ROOT / "plugins").glob("*/mcpp.toml"))
    return paths


def manifest_version(path: Path) -> str | None:
    with path.open("rb") as handle:
        return tomllib.load(handle).get("package", {}).get("version")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--print", action="store_true", help="print the checked version")
    args = parser.parse_args()

    version = header_version()
    expected = ".".join(str(part) for part in version)
    if args.print:
        print(expected)
        return 0

    problems: list[str] = []
    for path in manifest_paths():
        if path.parent.name in SKIP_PACKAGES:
            continue
        found = manifest_version(path)
        if found != expected:
            problems.append(f"{path.relative_to(ROOT)}: version {found!r}, expected {expected!r}")

    if problems:
        print("version truth source drift:", file=sys.stderr)
        for problem in problems:
            print(f"  {problem}", file=sys.stderr)
        print(
            "\nUpdate SKL_AMC_VERSION_* in packages/macros/include/SKL/AMC/Macros.h "
            "and every workspace manifest together (AMOD-07).",
            file=sys.stderr,
        )
        return 1
    print(f"version {expected}: header and {len(manifest_paths())} manifests agree")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
