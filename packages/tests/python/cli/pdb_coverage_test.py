#!/usr/bin/env python3
"""Windows PDB coverage: `amc coverage --pdb [--layouts]`.

Usage:
    pdb_coverage_test.py <amc_bin_dir> [source_root]

Cross-compiles a PE/COFF DLL with clang + lld-link, producing a CodeView PDB
next to it. The checks mirror `layout_coverage_test.py`:

  * `--pdb` reads the DLL's public symbols;
  * `--pdb --layouts` compares the declared records with the PDB TPI types;
  * a drifting provider names every size/offset/width/bit-field mismatch;
  * `--layouts` implies the PDB pass and `--pdb-path` selects a PDB explicitly;
  * a DLL without a PDB is unverified, not compatible, and `--strict` fails it.

The test is Windows-only and skips when a windows-msvc clang/lld-link pair is
not available.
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

PROVIDER = """#include <stdint.h>
struct Widget {{ {widget} }};
struct Bits {{ {bits} }};
extern "C" __declspec(dllexport) int32_t use_widget(Widget *w) {{
    return static_cast<int32_t>(w->value + w->tag);
}}
extern "C" __declspec(dllexport) int32_t use_bits(Bits *b) {{
    return static_cast<int32_t>(b->a + b->b + b->c);
}}
"""

MATCH_TYPES = ("int32_t value; int32_t tag;", "uint32_t a : 3; uint32_t b : 5; uint32_t c;")
DRIFT_TYPES = ("int64_t value; int32_t tag;", "uint32_t a : 4; uint32_t b : 5; uint32_t c;")

CONFIG = """[package]
name = "pdb_demo"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["{header}"]
symbols = ["Widget", "Bits", "use_widget", "use_bits"]

[[export]]
output = "pdb_demo.abix"
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if sys.platform != "win32":
        print("  [SKIP] the PDB fixture targets Windows PE/COFF")
        return 0
    if len(sys.argv) < 2:
        print("usage: pdb_coverage_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    clang = os.environ.get("CLANG") or shutil.which("clang")
    lld_link = os.environ.get("LLD_LINK") or shutil.which("lld-link")
    if not amc.is_file():
        print(f"  [FAIL] amc not found at {amc}", file=sys.stderr)
        return 1
    if not clang or not lld_link:
        print("  [SKIP] a windows-msvc clang + lld-link pair is required")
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

    work = Path(tempfile.mkdtemp(prefix="amc-pdb."))
    try:
        (work / "api.hpp").write_text(API, encoding="utf-8")
        (work / "api_drift.hpp").write_text(API_DRIFT, encoding="utf-8")
        (work / "api.abic.toml").write_text(CONFIG.format(header="api.hpp"), encoding="utf-8")
        (work / "match.cpp").write_text(PROVIDER.format(widget=MATCH_TYPES[0], bits=MATCH_TYPES[1]), encoding="utf-8")
        (work / "drift.cpp").write_text(PROVIDER.format(widget=DRIFT_TYPES[0], bits=DRIFT_TYPES[1]), encoding="utf-8")
        (work / "nodebug.cpp").write_text(PROVIDER.format(widget=MATCH_TYPES[0], bits=MATCH_TYPES[1]), encoding="utf-8")

        built = run([amc, "build", "-c", work / "api.abic.toml", "-B", work / "out"], cwd=work)
        artifact = work / "out" / "pdb_demo.abix"
        if not check(built.returncode == 0 and artifact.is_file(), "PDB fixture artifact builds", output(built)[-400:]):
            return 1

        compile_flags = [
            clang,
            "--target=x86_64-pc-windows-msvc",
            "-O0",
            "-fno-exceptions",
            "-fno-rtti",
            "-nostdlib",
            "-shared",
            "-fuse-ld=lld",
            "-Wl,/noentry",
            "-Wl,/nodefaultlib",
        ]
        for name, source, debug in (
            ("provider.dll", "match.cpp", True),
            ("drift.dll", "drift.cpp", True),
            ("nodebug.dll", "nodebug.cpp", False),
        ):
            flags = [*compile_flags, *(["-g", "-Wl,/debug"] if debug else []), source, "-o", name]
            result = run(flags, cwd=work)
            if not check(result.returncode == 0, f"{name} builds", output(result)[-600:]):
                return 1
        if not check((work / "provider.pdb").is_file(), "the provider PDB is written next to the DLL"):
            return 1

        # 1. The PDB public symbols are the function surface.
        result = run([amc, "coverage", artifact, "--binary", work / "provider.dll", "--pdb"])
        text = output(result)
        check(result.returncode == 0, "PDB functions pass", text[-500:])
        check("functions: declared=2 binary=2 covered=2" in text, "the DLL's public symbols are read", text[-500:])

        # 2. A matching PDB reports every declared record as OK.
        result = run([amc, "coverage", artifact, "--binary", work / "provider.dll", "--pdb", "--layouts"])
        text = output(result)
        check(result.returncode == 0, "matching PDB layouts pass", text[-500:])
        check(
            "layouts: declared=2 compared=2 matched=2 mismatched=0 missing-debug=0" in text,
            "matching PDB layouts report two compared records",
            text[-500:],
        )
        check(
            "layout: Widget  header=8 pdb=8  OK" in text and "layout: Bits  header=8 pdb=8  OK" in text,
            "PDB sizes and bit-fields match",
            text[-500:],
        )

        # 3. A provider built from a different header names every drift.
        result = run([amc, "coverage", artifact, "--binary", work / "drift.dll", "--pdb", "--layouts"])
        text = output(result)
        check(result.returncode == 1, "PDB layout drift fails the gate", text[-500:])
        check("mismatched=2" in text, "both drifted records are counted", text[-500:])
        check("size: artifact=8 pdb=16" in text, "record size drift is named")
        check("field value: width artifact=4 pdb=8" in text, "field width drift is named")
        check("field tag: offset artifact=4 pdb=8" in text, "field offset drift is named")
        check("field a: bit width artifact=3 pdb=4" in text, "bit-field width drift is named")

        # 4. The JSON report carries the PDB findings.
        result = run(
            [amc, "coverage", artifact, "--binary", work / "drift.dll", "--pdb", "--layouts", "--format", "json"]
        )
        report = None
        try:
            report = json.loads(result.stdout)
        except json.JSONDecodeError as error:
            check(False, "PDB coverage JSON parses", str(error))
        if report is not None:
            check(report.get("schema") == "abix.surface/1", "PDB coverage JSON schema")
            check(report.get("pdb") is True, "JSON records that the PDB pass ran")
            layouts = report.get("layouts", {})
            check(layouts.get("compared") == 2 and layouts.get("mismatched") == 2, "JSON carries the PDB layout counts")
            types = layouts.get("types", [])
            statuses = {item["type"]: item["status"] for item in types}
            check(
                statuses.get("Widget") == "mismatch" and statuses.get("Bits") == "mismatch",
                "JSON marks both records as mismatched",
            )
            check(all(("pdb" in item) for item in types), "JSON labels the observed layout as pdb")
            sizes = {item["type"]: item["pdb"]["size"] for item in types}
            check(sizes.get("Widget") == 16, "JSON carries the PDB record size")

        # 5. `--layouts` implies the PDB pass, and an explicit path is honoured.
        result = run([amc, "coverage", artifact, "--binary", work / "provider.dll", "--layouts"])
        check(
            result.returncode == 0 and "compared=2" in output(result),
            "--layouts implies the PDB pass",
            output(result)[-500:],
        )
        result = run(
            [amc, "coverage", artifact, "--binary", work / "provider.dll", "--pdb-path", "provider.pdb", "--layouts"],
            cwd=work,
        )
        check(
            result.returncode == 0 and "layout: Widget  header=8 pdb=8  OK" in output(result),
            "--pdb-path loads the named PDB",
            output(result)[-500:],
        )

        # 6. Without a PDB the layout stays unverified instead of compatible.
        result = run(
            [amc, "coverage", artifact, "--binary", work / "nodebug.dll", "--pdb", "--layouts", "--allow-empty"]
        )
        text = output(result)
        check(result.returncode == 0, "a PDB-less DLL is not a layout failure by default", text[-500:])
        check("compared=0" in text and "missing-debug=2" in text, "missing PDB is counted", text[-500:])
        check("result: covered (layouts unverified)" in text, "missing PDB stays explicitly unverified")

        # 7. `--strict` makes the unverified layout fail.
        result = run(
            [
                amc,
                "coverage",
                artifact,
                "--binary",
                work / "nodebug.dll",
                "--pdb",
                "--layouts",
                "--allow-empty",
                "--strict",
            ]
        )
        check(result.returncode == 1, "--strict fails when the PDB cannot verify a declared record")

        # 8. An explicitly named, missing PDB is an I/O error, not "unverified".
        result = run(
            [amc, "coverage", artifact, "--binary", work / "provider.dll", "--pdb-path", "absent.pdb"], cwd=work
        )
        check(
            result.returncode == 1 and "absent.pdb" in output(result),
            "a missing explicit PDB is reported",
            output(result)[-500:],
        )
    finally:
        if os.environ.get("KEEP_ARTIFACTS", "") == "1":
            print(f"  [KEEP] retained artifacts: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"pdb coverage checks: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
