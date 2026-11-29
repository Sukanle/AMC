#!/usr/bin/env python3
"""Generation determinism gate.

Usage:
    generation_determinism_test.py <amc_bin_dir>

Builds the same header twice from two different absolute directories and
checks that:

  * the `.abix` artifact, metadata, semantic sidecar and lowering report are
    byte-identical (no checkout path leaks into source origins);
  * every backend projection is byte-identical;
  * no generated text contains either absolute input directory;
  * generating the same artifact twice into different output directories is
    also byte-identical.

This is the cheap gate from the "generated output must be diffable" review:
a timestamp, absolute path or hash-table iteration order that changes the
output fails here before it reaches a consumer's repository.
"""

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HEADER = """\
struct Point { int x; int y; };
enum Mode { Off = 0, On = 1 };
struct Counter { int value; };

int point_area(const Point *p);
Counter *counter_create(int value);
void counter_destroy(Counter *c);
int counter_add(Counter *c, int delta);
"""

CONFIG = """\
[package]
name = "determinism"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["api.hpp"]
symbols = ["Point", "Mode", "Counter", "point_area", "counter_create", "counter_destroy", "counter_add"]

[[export]]
output = "det.abix"
"""

BACKENDS = ("cpp", "rust", "zig", "lua")


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def tree(root: Path) -> dict[str, str]:
    files = {}
    for path in sorted(root.rglob("*")):
        if path.is_file():
            files[path.relative_to(root).as_posix()] = digest(path)
    return files


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: generation_determinism_test.py <amc_bin_dir>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    if not amc.is_file():
        print(f"  [FAIL] amc not found at {amc}", file=sys.stderr)
        return 1

    passed = failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"  [PASS] {message}")
        else:
            failed += 1
            print(f"  [FAIL] {message}" + (f" :: {detail}" if detail else ""))
        return ok

    def run(args):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace")

    with tempfile.TemporaryDirectory(prefix="amc-determinism-") as temporary:
        work = Path(temporary)
        roots = [work / "checkout-a", work / "checkout-b"]
        artifacts = []
        for root in roots:
            root.mkdir()
            (root / "api.hpp").write_text(HEADER, encoding="utf-8")
            config = root / "api.abic.toml"
            config.write_text(CONFIG, encoding="utf-8")
            build = run([str(amc), "build", "-c", str(config), "-B", str(root / "out")])
            if not check(build.returncode == 0, f"build succeeds in {root.name}", build.stderr[-400:]):
                return 1
            artifacts.append(root / "out" / "det.abix")

        first, second = artifacts
        check(first.is_file() and second.is_file(), "both builds produced the artifact")
        if first.is_file() and second.is_file():
            check(first.read_bytes() == second.read_bytes(), "artifacts are byte-identical")

        for name in ("det.abix.meta", "det.abix.semantic", "det.abix.lowering"):
            a = first.parent / name
            b = second.parent / name
            check(a.is_file() and b.is_file(), f"{name} exists")
            if a.is_file() and b.is_file():
                check(a.read_bytes() == b.read_bytes(), f"{name} is byte-identical")

        generated: dict[str, dict[str, str]] = {}
        for root, artifact in zip(roots, artifacts):
            for language in BACKENDS:
                output = root / f"gen-{language}"
                result = run([str(amc), "generate", str(artifact), "-l", language, "-o", str(output)])
                if not check(result.returncode == 0, f"generate -l {language} succeeds", result.stderr[-400:]):
                    continue
                generated.setdefault(language, {})[root.name] = tree(output)

        for language, trees in generated.items():
            if len(trees) != 2:
                continue
            left, right = trees["checkout-a"], trees["checkout-b"]
            check(set(left) == set(right), f"{language} projection writes the same files")
            for name in sorted(set(left) & set(right)):
                check(left[name] == right[name], f"{language} {name} is byte-identical")

        # The artifact and every generated file must not carry the checkout
        # path. This catches the absolute source origin that made two clean
        # builds differ before the path was normalized relative to the config.
        leaks = []
        for root in roots:
            marker = str(root).encode()
            for path in root.rglob("*"):
                if path.is_file() and marker in path.read_bytes():
                    leaks.append(f"{path.relative_to(work)} contains {root}")
        check(not leaks, "no generated file embeds an absolute checkout path", "; ".join(leaks[:3]))

        # Generation from one artifact into two output directories must also be
        # stable; this isolates the backend from the frontend.
        repeat = work / "repeat"
        repeat.mkdir()
        for index in ("a", "b"):
            output = repeat / f"out-{index}"
            result = run([str(amc), "generate", str(first), "-l", "rust", "-o", str(output)])
            check(result.returncode == 0, f"repeat generation {index} succeeds", result.stderr[-400:])
        a = repeat / "out-a" / "amc_generated.rs"
        b = repeat / "out-b" / "amc_generated.rs"
        check(a.is_file() and b.is_file(), "repeat generation produced both projections")
        if a.is_file() and b.is_file():
            check(a.read_bytes() == b.read_bytes(), "repeat generation is byte-identical")

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
