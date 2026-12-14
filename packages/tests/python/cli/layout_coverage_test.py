#!/usr/bin/env python3
"""Header-vs-binary layout check: `amc coverage --dwarf --layouts`.

Usage:
    layout_coverage_test.py <amc_bin_dir> [source_root]

Builds an artifact from a header, then compiles three providers:

  * a matching provider built from the same header with `-g`;
  * a drifting provider built from a different header (wider field, different
    field offset, different bit-field width) with `-g`;
  * a matching provider built without `-g`.

The check must report the matching layout as OK, name every drift, and treat a
binary without DWARF as unverified rather than compatible. `--strict` turns the
unverified case into a failure.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

API = """#pragma once
#include <stdint.h>
struct Widget { int32_t value; int32_t tag; };
struct Bits { uint32_t a : 3; uint32_t b : 5; uint32_t c; };
int32_t use_widget(Widget *w);
int32_t use_bits(Bits *b);
"""

API_DRIFT = """#pragma once
#include <stdint.h>
struct Widget { int64_t value; int32_t tag; };
struct Bits { uint32_t a : 4; uint32_t b : 5; uint32_t c; };
int32_t use_widget(Widget *w);
int32_t use_bits(Bits *b);
"""

PROVIDER = """#include "{header}"
int32_t use_widget(Widget *w) {{ return static_cast<int32_t>(w->value + w->tag); }}
int32_t use_bits(Bits *b) {{ return static_cast<int32_t>(b->a + b->b + b->c); }}
"""

CONFIG = """[package]
name = "layout_demo"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["{header}"]
symbols = ["Widget", "Bits", "use_widget", "use_bits"]

[[export]]
output = "layout_demo.abix"
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if sys.platform != "linux":
        print("  [SKIP] the layout fixture targets ELF DWARF")
        return 0
    if len(sys.argv) < 2:
        print("usage: layout_coverage_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not amc.is_file():
        print(f"  [FAIL] amc not found at {amc}", file=sys.stderr)
        return 1
    if not cxx:
        print("  [SKIP] a C++ compiler is required")
        return 0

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

    def run(args, **kwargs):
        return subprocess.run(
            [str(arg) for arg in args],
            check=False,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            **kwargs,
        )

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    work = Path(tempfile.mkdtemp(prefix="amc-layout."))
    try:
        (work / "api.hpp").write_text(API, encoding="utf-8")
        (work / "api_drift.hpp").write_text(API_DRIFT, encoding="utf-8")
        (work / "match.cpp").write_text(PROVIDER.format(header="api.hpp"), encoding="utf-8")
        (work / "drift.cpp").write_text(PROVIDER.format(header="api_drift.hpp"), encoding="utf-8")
        (work / "layout.abic.toml").write_text(CONFIG.format(header="api.hpp"), encoding="utf-8")

        built = run([amc, "build", "-c", work / "layout.abic.toml", "-B", work / "out"])
        artifact = work / "out" / "layout_demo.abix"
        if not check(
            built.returncode == 0 and artifact.is_file(), "layout fixture artifact builds", output(built)[-400:]
        ):
            return 1

        compile_flags = [cxx, "-std=c++17", "-shared", "-fPIC"]
        for name, source, debug in (
            ("libmatch.so", "match.cpp", True),
            ("libdrift.so", "drift.cpp", True),
            ("libnodwarf.so", "match.cpp", False),
        ):
            result = run([*compile_flags, *(["-g"] if debug else []), work / source, "-o", work / name])
            if not check(result.returncode == 0, f"{name} builds", output(result)[-400:]):
                return 1

        # 1. A matching `-g` provider reports every declared record as OK.
        result = run([amc, "coverage", artifact, "--binary", work / "libmatch.so", "--dwarf", "--layouts"])
        text = output(result)
        check(result.returncode == 0, "matching layouts pass", text[-500:])
        check(
            "layouts: declared=2 compared=2 matched=2 mismatched=0 missing-debug=0" in text,
            "matching layouts report two compared records",
            text[-500:],
        )
        check(
            "layout: Widget  header=8 dwarf=8  OK" in text and "layout: Bits  header=8 dwarf=8  OK" in text,
            "field sizes and bit-fields match",
            text[-500:],
        )

        # 2. A provider built from a different header must name every drift.
        result = run([amc, "coverage", artifact, "--binary", work / "libdrift.so", "--dwarf", "--layouts"])
        text = output(result)
        check(result.returncode == 1, "layout drift fails the gate", text[-500:])
        check("mismatched=2" in text, "both drifted records are counted", text[-500:])
        check("size: artifact=8 dwarf=16" in text, "record size drift is named")
        check("field value: width artifact=4 dwarf=8" in text, "field width drift is named")
        check("field tag: offset artifact=4 dwarf=8" in text, "field offset drift is named")
        check("field a: bit width artifact=3 dwarf=4" in text, "bit-field width drift is named")

        # 3. The JSON report carries the same findings.
        result = run(
            [amc, "coverage", artifact, "--binary", work / "libdrift.so", "--dwarf", "--layouts", "--format", "json"]
        )
        report = None
        try:
            report = json.loads(result.stdout)
        except json.JSONDecodeError as error:
            check(False, "layout coverage JSON parses", str(error))
        if report is not None:
            check(report.get("schema") == "abix.surface/1", "layout coverage JSON schema")
            check(report.get("consistent") is False, "JSON marks the layout drift")
            layouts = report.get("layouts", {})
            check(layouts.get("compared") == 2 and layouts.get("mismatched") == 2, "JSON carries the layout counts")
            check(
                layouts.get("complete") is True and layouts.get("consistent") is False,
                "JSON separates completeness from consistency",
            )
            statuses = {item["type"]: item["status"] for item in layouts.get("types", [])}
            check(
                statuses.get("Widget") == "mismatch" and statuses.get("Bits") == "mismatch",
                "JSON marks both records as mismatched",
            )

        # 4. A binary without DWARF is unverified, not compatible.
        result = run([amc, "coverage", artifact, "--binary", work / "libnodwarf.so", "--dwarf", "--layouts"])
        text = output(result)
        check(result.returncode == 0, "a stripped binary is not a layout failure by default", text[-500:])
        check("compared=0" in text and "missing-debug=2" in text, "missing debug info is counted", text[-500:])
        check("result: covered (layouts unverified)" in text, "missing debug info stays explicitly unverified")

        # 5. `--strict` makes the unverified case fail.
        result = run(
            [amc, "coverage", artifact, "--binary", work / "libnodwarf.so", "--dwarf", "--layouts", "--strict"]
        )
        check(result.returncode == 1, "--strict fails when DWARF cannot verify a declared record")

        # 6. `--layouts` implies DWARF reading.
        result = run([amc, "coverage", artifact, "--binary", work / "libmatch.so", "--layouts"])
        check(
            result.returncode == 0 and "compared=2" in output(result),
            "--layouts implies the DWARF pass",
            output(result)[-500:],
        )
    finally:
        if os.environ.get("KEEP_ARTIFACTS", "") == "1":
            print(f"  [KEEP] retained artifacts: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"layout coverage checks: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
