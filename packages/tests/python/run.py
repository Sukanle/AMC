#!/usr/bin/env python3
"""Run the Python integration suites against an mcpp build.

The C++ suite in `../tests/` is what `mcpp test` runs. These scripts drive the
`amc` binary and, in some suites, an external toolchain; each one states its
arguments in its own `Usage:` line, and this runner reads that line instead of
keeping a second table.

    python3 packages/tests/python/run.py --list
    python3 packages/tests/python/run.py                 # every case with no external tool
    python3 packages/tests/python/run.py --suite cli
    python3 packages/tests/python/run.py --all           # including the external toolchains

`<amc_bin_dir>` is the directory holding `amc` (default: the newest
`target/*/*/bin/cli`), `<source_root>` the checkout, `<build_dir>` the newest
`target/<triple>` directory.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PYTHON = ROOT / "packages" / "tests" / "python"

# Suites whose cases need something besides `amc`. `--all` includes them.
EXTERNAL = {
    "providers": "cargo (Rust provider) and the Zig toolchain",
    "wasm": "AssemblyScript / TypeScript guest toolchains",
    "interop": "C, Rust, Zig or LuaJIT depending on the case",
    "cross": "a cross compiler",
    "conformance": "the provider harness fixtures",
    "fixtures": "data only",
}

# Cases whose needs the directory does not state.
NEEDS = {
    "cli/wasm_assemblyscript_guest_test.py": "node and the AssemblyScript compiler",
    "cli/wasm_guest_test.py": "node",
    "cli/wasm_typescript_guest_test.py": "node and the TypeScript compiler",
}

TOKEN = re.compile(r"[<\[](amc_bin_dir|source_root|build_dir)[>\]]")


def stage(amc_dir: Path, build_bin: Path) -> Path:
    """`amc` and its providers in one directory, as `providers.toml` expects."""
    dest = Path(tempfile.mkdtemp(prefix="amc-bin-"))
    shutil.copy2(amc_dir / "amc", dest / "amc")
    for provider in build_bin.glob("provider*"):
        for executable in provider.glob("amc-*"):
            shutil.copy2(executable, dest / executable.name)
    shutil.copy2(ROOT / "providers.toml", dest / "amc-providers.toml")
    return dest


def search_path(build_bin: Path) -> dict[str, str]:
    """The build's shared libraries reach the staged `amc` through the loader."""
    env = os.environ.copy()
    for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        current = env.get(key, "")
        env[key] = f"{build_bin}{os.pathsep}{current}" if current else str(build_bin)
    return env


def newest(pattern: str) -> Path | None:
    matches = sorted(ROOT.glob(pattern), key=lambda p: p.stat().st_mtime, reverse=True)
    return matches[0] if matches else None


def usage_of(script: Path) -> str:
    """The `Usage:` block of a script, or an empty string."""
    text = script.read_text(encoding="utf-8", errors="replace").splitlines()
    for index, line in enumerate(text):
        if "Usage:" in line:
            block = [line.split("Usage:", 1)[1]]
            for following in text[index + 1 : index + 4]:
                if following.strip() and not following.startswith((" ", "\t")):
                    break
                block.append(following)
            return " ".join(part.strip() for part in block)
    return ""


def cases() -> list[Path]:
    return sorted(PYTHON.rglob("*_test.py"))


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--amc", type=Path, help="directory holding amc (default: newest target/*/bin/cli)")
    parser.add_argument("--build", type=Path, help="build directory (default: newest target/<triple>)")
    parser.add_argument("--suite", action="append", default=[], help="run only these suites; repeatable")
    parser.add_argument("--all", action="store_true", help="include suites that need an external toolchain")
    parser.add_argument("--list", action="store_true", help="list the cases and exit")
    parser.add_argument("--timeout", type=float, default=300.0, help="seconds per case (default: 300)")
    parser.add_argument("--no-stage", action="store_true", help="use --amc as it is instead of staging amc + providers")
    args = parser.parse_args(argv)

    amc = args.amc or newest("target/*/*/bin/cli")
    build = args.build or newest("target/*/*")
    if not args.list and amc is None:
        print("run.py: no target/*/bin/cli; build first or pass --amc", file=sys.stderr)
        return 2

    build_bin = build / "bin" if build else None
    if not args.no_stage and amc and build_bin and (amc / "amc").exists():
        amc = stage(amc, build_bin)
    env = search_path(build_bin) if build_bin else os.environ.copy()

    values = {
        "amc_bin_dir": str(amc) if amc else "",
        "source_root": str(ROOT),
        "build_dir": str(build) if build else "",
    }
    selected = []
    skipped = []
    for script in cases():
        suite = script.relative_to(PYTHON).parts[0]
        if args.suite and suite not in args.suite:
            continue
        relative = script.relative_to(PYTHON).as_posix()
        if relative in NEEDS and not args.all:
            skipped.append((script, f"needs {NEEDS[relative]}"))
            continue
        if suite in EXTERNAL and not args.all:
            skipped.append((script, f"needs {EXTERNAL[suite]}"))
            continue
        usage = usage_of(script)
        tokens = TOKEN.findall(usage)
        if not tokens:
            skipped.append((script, "no machine-readable Usage: line"))
            continue
        selected.append((script, [values[token] for token in tokens]))

    if args.list:
        for script, _ in selected:
            print(f"{script.relative_to(PYTHON)}  [{usage_of(script)}]")
        for script, why in skipped:
            print(f"skip {script.relative_to(PYTHON)}  ({why})")
        return 0

    failures = []
    for script, script_args in selected:
        started = time.monotonic()
        try:
            result = subprocess.run(
                [sys.executable, str(script), *script_args],
                cwd=ROOT,
                timeout=args.timeout,
                capture_output=True,
                text=True,
                env=env,
            )
        except subprocess.TimeoutExpired:
            failures.append((script, f"timeout after {args.timeout:.0f}s"))
            print(f"FAIL {script.relative_to(PYTHON)}  (timeout)")
            continue
        elapsed = time.monotonic() - started
        name = script.relative_to(PYTHON)
        if result.returncode == 0:
            print(f"ok   {name}  ({elapsed:.1f}s)")
        else:
            failures.append((script, result.stdout + result.stderr))
            print(f"FAIL {name}  ({elapsed:.1f}s, exit {result.returncode})")

    for script, why in skipped:
        print(f"skip {script.relative_to(PYTHON)}  ({why})")

    if failures:
        print(f"\n{len(failures)} of {len(selected)} case(s) failed:", file=sys.stderr)
        for script, why in failures:
            print(f"\n--- {script.relative_to(PYTHON)} ---\n{why}", file=sys.stderr)
        return 1
    print(f"\n{len(selected)} case(s) passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
