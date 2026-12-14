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
triple = "{triple}"
flags = ["-std=c++17"]
files = ["api.hpp"]
symbols = ["Point", "point_area"]

[[export]]
output = "arch.abix"
"""

ARCH_TRIPLES = {
    0: "x86_64-unknown-linux-gnu",
    1: "aarch64-unknown-linux-gnu",
    2: "riscv64-unknown-linux-gnu",
}

# The ABIX wire encoding of `TargetArch`: unspecified=0, x86_64=1, aarch64=2,
# riscv64=3. The diagnostic names the artifact's value, not the fixture index.
ARCH_VALUES = {0: 1, 1: 2, 2: 3}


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
            config.write_text(CONFIG.format(triple=ARCH_TRIPLES[arch]), encoding="utf-8")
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
            check(f"arch {ARCH_VALUES[arch]}" in r.stdout, f"arch={arch} diagnostic names the target arch")

            r = run([str(amc), "verify", "--allow-unsupported-call-abi", str(artifact), str(artifact)])
            check(
                r.returncode == 0 and "consistent" in r.stdout,
                f"arch={arch} layout-only opt-out is consistent",
                r.stdout + r.stderr,
            )

            r = run([str(amc), "verify", "--format", "json", str(artifact), str(artifact)])
            try:
                document = json.loads(r.stdout)
                changes = [
                    change.get("kind") for module in document.get("modules", []) for change in module.get("changes", [])
                ]
            except (json.JSONDecodeError, AttributeError):
                document, changes = {}, []
            check(
                r.returncode != 0 and "call_abi_unsupported" in changes,
                f"arch={arch} JSON verify carries call_abi_unsupported",
                r.stdout[-400:],
            )

        # A declared [target] no longer selects the compiler ABI by itself: the
        # import must name the Clang triple, and the two declarations must agree.
        policy = work / "target-policy"
        policy.mkdir()
        (policy / "api.hpp").write_text(HEADER, encoding="utf-8")
        base = CONFIG.format(triple=ARCH_TRIPLES[0])

        removed = base + "\n[target]\narch = 0\n"
        removed_config = policy / "removed-key.abic.toml"
        removed_config.write_text(removed, encoding="utf-8")
        r = run([str(amc), "build", "-c", str(removed_config), "-B", str(policy / "removed_out")])
        check(
            r.returncode != 0 and "[target].arch was removed" in r.stderr,
            "removed [target] keys fail with a migration message",
            r.stderr[-400:],
        )

        narrow = base + "\n[target]\npointer_bits = 32\n"
        narrow_config = policy / "narrow.abic.toml"
        narrow_config.write_text(narrow, encoding="utf-8")
        r = run([str(amc), "build", "-c", str(narrow_config), "-B", str(policy / "narrow_out")])
        check(
            r.returncode != 0 and "64-bit targets only" in r.stderr,
            "a pointer-width assertion cannot select a 32-bit target",
            r.stderr[-400:],
        )

        conflict = base.replace(
            'flags = ["-std=c++17"]', 'flags = ["-std=c++17", "-target", "x86_64-unknown-linux-gnu"]'
        )
        conflict_config = policy / "conflict.abic.toml"
        conflict_config.write_text(conflict, encoding="utf-8")
        r = run([str(amc), "build", "-c", str(conflict_config), "-B", str(policy / "conflict_out")])
        check(
            r.returncode != 0 and "conflicts with a compiler target" in r.stderr,
            "[[import]].triple rejects a second target source",
            r.stderr[-400:],
        )

        # MSVC mangling follows the explicit triple.
        msvc_dir = work / "msvc"
        msvc_dir.mkdir()
        (msvc_dir / "api.hpp").write_text(HEADER, encoding="utf-8")
        msvc_config = msvc_dir / "api.abic.toml"
        msvc_config.write_text(CONFIG.format(triple="x86_64-pc-windows-msvc"), encoding="utf-8")
        msvc_out = msvc_dir / "out"
        r = run([str(amc), "build", "-c", str(msvc_config), "-B", str(msvc_out)])
        if check(r.returncode == 0, "msvc target artifact builds", r.stderr[-400:]):
            artifact = msvc_out / "arch.abix"
            r = run([str(amc), "query", str(artifact), "--function", "point_area", "--format", "json"])
            symbol = ""
            try:
                symbol = json.loads(r.stdout).get("matches", [{}])[0].get("symbol", "")
            except json.JSONDecodeError:
                pass
            check(
                r.returncode == 0 and symbol.startswith("?point_area@@"),
                "the msvc triple produces an msvc-mangled symbol",
                symbol,
            )

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
