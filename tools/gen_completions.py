#!/usr/bin/env python3
"""Write the shell completion adapters under `scripts/`.

The programs answer their own completions: `scripts/<shell>/<program>.<ext>` is
an adapter of a few lines that passes the words to `<program> __complete` and
lists the answer (the protocol is `mcpplibs.cmdline`'s, version 1). The
adapters depend only on the program name, so they are checked in and this tool
keeps them in step with the binaries.

    python3 tools/gen_completions.py            # write
    python3 tools/gen_completions.py --check    # fail on drift (CI)
"""

from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / "scripts"

# (program, the package directory its binary is published in)
PROGRAMS = (("amc", "cli"), ("amc-dump", "dump"), ("amc-mcp", "mcp"))

# shell name passed to `completions <shell>`, directory, extension
SHELLS = (("bash", "bash", "sh"), ("zsh", "zsh", "zsh"), ("fish", "fish", "fish"), ("powershell", "pwsh", "ps1"))


def fail(message: str) -> "NoReturn":  # type: ignore[name-defined]
    print(f"gen_completions: error: {message}", file=sys.stderr)
    raise SystemExit(1)


def newest_bin() -> pathlib.Path:
    candidates = [path for path in ROOT.glob("target/*/*/bin") if path.is_dir()]
    if not candidates:
        fail("no target/*/*/bin; run `mcpp build` first")
    candidates.sort(key=lambda path: path.stat().st_mtime, reverse=True)
    return candidates[0]


def render(bin_dir: pathlib.Path, program: str, package: str, shell: str) -> str:
    executable = bin_dir / package / program
    if not executable.is_file():
        fail(f"missing {executable.relative_to(ROOT)}; run `mcpp build` first")
    result = subprocess.run([str(executable), "completions", shell], capture_output=True, text=True)
    if result.returncode != 0:
        fail(f"{program} completions {shell} failed: {result.stderr.strip()}")
    return result.stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="report drift instead of writing")
    args = parser.parse_args()

    bin_dir = newest_bin()
    drift = []
    for shell, directory, extension in SHELLS:
        for program, package in PROGRAMS:
            text = render(bin_dir, program, package, shell)
            path = SCRIPTS / directory / f"{program}.{extension}"
            if args.check:
                current = path.read_text(encoding="utf-8") if path.is_file() else None
                if current != text:
                    drift.append(path.relative_to(ROOT))
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
            print(f"wrote {path.relative_to(ROOT)}")

    if drift:
        for path in drift:
            print(f"gen_completions: {path} is stale", file=sys.stderr)
        return 1
    if args.check:
        print(f"gen_completions: {len(SHELLS) * len(PROGRAMS)} adapter(s) up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
