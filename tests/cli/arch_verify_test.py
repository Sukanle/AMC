#!/usr/bin/env python3
"""Architecture / call-ABI matrix gate.

Usage:
    arch_verify_test.py <amc_bin_dir>

`call_abi_target_for_module` only classifies x86-64 (SysV and Win64). A target
without a classifier must not be reported as compatible: `amc verify` adds a
`call_abi_unsupported` change and exits non-zero. Layout-only verification is
still available with `--allow-unsupported-call-abi`.
"""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HEADER = """\
struct Point { int x; int y; };
int point_area(const Point *p);
"""

CONFIG = """\
[package]
name = "arch"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["api.hpp"]
symbols = ["Point", "point_area"]

[[export]]
output = "arch.abix"

[target]
arch = {arch}
os = 1
abi = 1
pointer_bits = 64
endianness = "little"
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: arch_verify_test.py <amc_bin_dir>", file=sys.stderr)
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

    with tempfile.TemporaryDirectory(prefix="amc-arch-") as temporary:
        work = Path(temporary)

        def build(arch):
            root = work / f"arch-{arch}"
            root.mkdir()
            (root / "api.hpp").write_text(HEADER, encoding="utf-8")
            config = root / "api.abic.toml"
            config.write_text(CONFIG.format(arch=arch), encoding="utf-8")
            result = run([str(amc), "build", "-c", str(config), "-B", str(root / "out")])
            if not check(result.returncode == 0, f"arch={arch} artifact builds", result.stderr[-400:]):
                return root / "out" / "arch.abix"
            return root / "out" / "arch.abix"

        x86 = build(0)
        r = run([str(amc), "verify", str(x86), str(x86)])
        check(r.returncode == 0 and "consistent" in r.stdout, "x86-64 verify stays consistent", r.stdout + r.stderr)
        check("call_abi_unsupported" not in r.stdout, "x86-64 verify does not report unsupported")

        for arch in (1, 2):
            artifact = build(arch)
            r = run([str(amc), "verify", str(artifact), str(artifact)])
            check(r.returncode != 0, f"arch={arch} verify fails by default")
            check("call_abi_unsupported" in r.stdout, f"arch={arch} verify reports call_abi_unsupported", r.stdout)
            check(f"arch {arch}" in r.stdout, f"arch={arch} diagnostic names the target arch")

            r = run([str(amc), "verify", "--allow-unsupported-call-abi", str(artifact), str(artifact)])
            check(r.returncode == 0 and "consistent" in r.stdout,
                  f"arch={arch} layout-only opt-out is consistent", r.stdout + r.stderr)

            r = run([str(amc), "verify", "--format", "json", str(artifact), str(artifact)])
            try:
                document = json.loads(r.stdout)
                changes = [
                    change.get("kind")
                    for module in document.get("modules", [])
                    for change in module.get("changes", [])
                ]
            except (json.JSONDecodeError, AttributeError):
                document, changes = {}, []
            check(r.returncode != 0 and "call_abi_unsupported" in changes,
                  f"arch={arch} JSON verify carries call_abi_unsupported", r.stdout[-400:])

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
