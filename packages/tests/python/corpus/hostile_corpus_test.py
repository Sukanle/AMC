#!/usr/bin/env python3
"""Hostile-header corpus: publish what AMC accepts, rejects and ignores.

Usage:
    hostile_corpus_test.py <amc_bin_dir>

The corpus is intentionally made of real, public, messy headers rather than
AMC-authored fixtures. Each case records one of three outcomes:

  * supported  — `amc build` succeeds with the declared symbols;
  * rejected   — fail-closed reports an unsupported construct and writes no
                 artifact;
  * ignored    — the same header succeeds only after an explicit `[[ignore]]`.

The test prints a matrix and writes it to `hostile-corpus.json` in the CTest
working directory. Linux system headers are used; a missing header is reported
as SKIP rather than a failure.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class Case:
    name: str
    header: str
    symbols: list[str]
    expectation: str
    ignores: list[str] = field(default_factory=list)
    flags: list[str] = field(default_factory=lambda: ["-std=c++17", "-w"])
    note: str = ""


CASES = [
    Case(
        name="zlib",
        header="/usr/include/zlib.h",
        symbols=["z_stream", "zlibVersion", "inflate", "deflate"],
        expectation="supported",
        note="opaque state pointer, function pointers and 64-bit sizes",
    ),
    Case(
        name="sqlite3",
        header="/usr/include/sqlite3.h",
        symbols=["sqlite3", "sqlite3_open", "sqlite3_close", "sqlite3_exec"],
        expectation="supported",
        note="opaque database handle and callback parameters",
    ),
    Case(
        name="vulkan",
        header="/usr/include/vulkan/vulkan_core.h",
        symbols=["VkInstance", "VkDevice", "VkPhysicalDeviceFeatures", "vkCreateInstance"],
        expectation="supported",
        note="handle typedefs, large plain structs and function pointers",
    ),
    Case(
        name="libpng",
        header="/usr/include/png.h",
        symbols=["png_struct", "png_info", "png_create_read_struct", "png_destroy_read_struct"],
        expectation="supported",
        note="opaque structs, callback pointers and version macros",
    ),
    Case(
        name="openssl",
        header="/usr/include/openssl/ssl.h",
        symbols=["SSL", "SSL_CTX", "SSL_new", "SSL_free"],
        expectation="supported",
        note="opaque handles behind a large macro-heavy header",
    ),
    Case(
        name="linux-uapi-if",
        header="/usr/include/linux/if.h",
        symbols=["ifreq"],
        expectation="ignored",
        ignores=["ifreq", "if_settings"],
        note="anonymous/named unions; accepted only as opaque layout blobs",
    ),
    Case(
        name="linux-uapi-if-reject",
        header="/usr/include/linux/if.h",
        symbols=["ifreq"],
        expectation="rejected",
        note="the same unions without an acknowledgement must stop the build",
    ),
]


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: hostile_corpus_test.py <amc_bin_dir>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    if not amc.is_file():
        print(f"  [FAIL] amc not found at {amc}", file=sys.stderr)
        return 1

    passed = failed = skipped = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"  [PASS] {message}")
        else:
            failed += 1
            print(f"  [FAIL] {message}" + (f" :: {detail}" if detail else ""))
        return ok

    def build(work: Path, case: Case, ignores: list[str] | None):
        root = work / case.name
        root.mkdir(exist_ok=True)
        config = root / "corpus.abic.toml"
        ignore_text = "".join(
            f'\n[[ignore]]\ndeclaration = {json.dumps(name)}\nreason = "hostile corpus"\n' for name in (ignores or [])
        )
        config.write_text(
            f'[package]\nname = "corpus_{case.name}"\nversion = "1.0"\n'
            f'[[expose]]\nlanguage = "cpp"\nflags = {json.dumps(case.flags)}\n'
            f'output = "corpus.abix"\n'
            f"files = [{json.dumps(case.header)}]\nsymbols = {json.dumps(case.symbols)}\n"
            f"{ignore_text}",
            encoding="utf-8",
        )
        result = subprocess.run(
            [str(amc), "build", "-c", str(config), "-B", str(root / "out")],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        return result, root / "out" / "corpus.abix"

    rows = []
    with tempfile.TemporaryDirectory(prefix="amc-hostile-corpus-") as temporary:
        work = Path(temporary)
        for case in CASES:
            if not Path(case.header).is_file():
                print(f"  [SKIP] {case.name}: {case.header} is not installed")
                skipped += 1
                rows.append({"name": case.name, "header": case.header, "status": "skip", "note": case.note})
                continue

            first, artifact = build(work, case, None)
            if case.expectation == "supported":
                check(first.returncode == 0 and artifact.is_file(), f"{case.name}: supported", first.stderr[-400:])
                rows.append({"name": case.name, "header": case.header, "status": "supported", "note": case.note})
            elif case.expectation == "rejected":
                check(
                    first.returncode != 0 and "unsupported ABI construct" in first.stderr,
                    f"{case.name}: rejected by fail-closed",
                    first.stderr[-400:],
                )
                rows.append({"name": case.name, "header": case.header, "status": "rejected", "note": case.note})
            elif case.expectation == "ignored":
                check(
                    first.returncode != 0 and "unsupported ABI construct" in first.stderr,
                    f"{case.name}: rejected without an acknowledgement",
                    first.stderr[-400:],
                )
                declarations = sorted(set(re.findall(r"unsupported ABI construct `([^`]+)`", first.stderr)))
                check(bool(declarations), f"{case.name}: reports the skipped declarations", first.stderr[-400:])
                second, accepted = build(work, case, case.ignores)
                check(
                    second.returncode == 0 and accepted.is_file(),
                    f"{case.name}: accepted with explicit [[ignore]]",
                    second.stderr[-400:],
                )
                rows.append(
                    {
                        "name": case.name,
                        "header": case.header,
                        "status": "ignored",
                        "ignores": case.ignores,
                        "declarations": declarations,
                        "note": case.note,
                    }
                )
            else:
                check(False, f"{case.name}: unknown expectation {case.expectation}")

    # The runner starts every case at the checkout root, so the report is
    # written only where it was asked for; a test run leaves no file behind.
    report = os.environ.get("AMC_CORPUS_REPORT")
    if report:
        Path(report).write_text(json.dumps({"cases": rows}, indent=2), encoding="utf-8")
        print(f"  matrix: {report}")
    for row in rows:
        print(f"  {row['name']:<15} {row['status']:<10} {row['note']}")
    print(f"  {passed} passed, {failed} failed, {skipped} skipped")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
