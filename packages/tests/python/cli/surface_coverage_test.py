#!/usr/bin/env python3
"""Surface coverage gate: `amc coverage` must report exports an artifact omits.

Usage:
    surface_coverage_test.py <amc_bin_dir> [source_root]

Builds a small shared library whose header declares more than the `.abic.toml`
symbol list, then checks that:
  * the binary-only exports and vtable/typeinfo evidence are reported and the
    command exits 1;
  * a declared type covers its own members;
  * the JSON report parses and carries the same entries;
  * a fully declared artifact exits 0;
  * `--dwarf` finds a hidden-visibility export the dynamic symbol table misses;
  * `--ignore` and `--strict` behave as documented.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

API = """#pragma once
struct Widget {
    virtual ~Widget();
    virtual int area() const;
};
struct Hidden {
    virtual ~Hidden();
};
int foo_public(int x);
int foo_optional(int x);
"""

API_VISIBILITY = """#pragma once
#if defined(_MSC_VER)
#  define API __declspec(dllexport)
#else
#  define API __attribute__((visibility("default")))
#endif
struct Widget {
    virtual ~Widget();
    virtual int area() const;
};
API int foo_public(int x);
int foo_optional(int x);
"""

PROVIDER = """#include "api.hpp"
Widget::~Widget() = default;
int Widget::area() const { return 1; }
Hidden::~Hidden() = default;
int foo_public(int x) { return x + 1; }
int foo_optional(int x) { return x + 2; }
"""

PROVIDER_VISIBILITY = """#include "api_vis.hpp"
Widget::~Widget() = default;
int Widget::area() const { return 1; }
int foo_public(int x) { return x + 1; }
int foo_optional(int x) { return x + 2; }
"""

C_API = """int all_hidden(int x);
"""

C_PROVIDER = """#include "c_api.h"
int all_hidden(int x) { return x + 1; }
"""

CONFIG = """[package]
name = "coverage"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["{header}"]
symbols = [{symbols}]

[[export]]
output = "{output}"
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def config_text(header, symbols, output):
    quoted = ", ".join(f'"{name}"' for name in symbols)
    return CONFIG.format(header=header, symbols=quoted, output=output)


def main() -> int:
    if sys.platform != "linux":
        print("  [SKIP] the surface coverage fixture targets ELF dynamic symbols")
        return 0
    if len(sys.argv) < 2:
        print("usage: surface_coverage_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("c++") or shutil.which("g++")
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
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
            [str(a) for a in args], capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs
        )

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    work = Path(tempfile.mkdtemp(prefix="amc-coverage."))
    try:
        (work / "api.hpp").write_text(API, encoding="utf-8")
        (work / "api_vis.hpp").write_text(API_VISIBILITY, encoding="utf-8")
        (work / "provider.cpp").write_text(PROVIDER, encoding="utf-8")
        (work / "provider_vis.cpp").write_text(PROVIDER_VISIBILITY, encoding="utf-8")

        result = run([cxx, "-std=c++17", "-shared", "-fPIC", "provider.cpp", "-o", "libprovider.so", "-g"], cwd=work)
        if not check(result.returncode == 0, "provider shared library built", output(result)[-400:]):
            return 1
        result = run(
            [
                cxx,
                "-std=c++17",
                "-shared",
                "-fPIC",
                "-fvisibility=hidden",
                "-g",
                "provider_vis.cpp",
                "-o",
                "libprovider_vis.so",
            ],
            cwd=work,
        )
        if not check(result.returncode == 0, "hidden-visibility provider built", output(result)[-400:]):
            return 1

        narrow = work / "narrow.abic.toml"
        narrow.write_text(config_text("api.hpp", ["Widget", "foo_public"], "narrow.abix"), encoding="utf-8")
        result = run([amc, "build", "-c", narrow, "-B", work / "narrow_out"])
        narrow_artifact = work / "narrow_out" / "narrow.abix"
        if not check(
            result.returncode == 0 and narrow_artifact.is_file(), "narrow artifact built", output(result)[-400:]
        ):
            return 1

        wide = work / "wide.abic.toml"
        wide.write_text(
            config_text("api.hpp", ["Widget", "Hidden", "foo_public", "foo_optional"], "wide.abix"), encoding="utf-8"
        )
        result = run([amc, "build", "-c", wide, "-B", work / "wide_out"])
        wide_artifact = work / "wide_out" / "wide.abix"
        if not check(
            result.returncode == 0 and wide_artifact.is_file(), "fully declared artifact built", output(result)[-400:]
        ):
            return 1

        # 1. The gate: undeclared exports and type evidence make it fail.
        result = run([amc, "coverage", narrow_artifact, "--binary", work / "libprovider.so"])
        text = output(result)
        check(result.returncode == 1, "undeclared exports fail the gate", text[-400:])
        check("foo_optional" in text, "undeclared free function reported")
        check("Hidden" in text, "undeclared polymorphic type reported")
        check("Widget::area" not in text, "a declared type covers its own members")

        # 2. JSON report.
        result = run([amc, "coverage", narrow_artifact, "--binary", work / "libprovider.so", "--format", "json"])
        report = None
        try:
            report = json.loads(result.stdout)
        except json.JSONDecodeError as error:
            check(False, "coverage JSON parses", str(error))
        if report is not None:
            check(report.get("schema") == "abix.surface/1", "coverage JSON schema")
            check(report.get("consistent") is False, "coverage JSON marks drift")
            names = {item["name"] for item in report["functions"]["undeclared"]}
            check("foo_optional" in names, "JSON lists the undeclared function")
            types = {item["name"] for item in report["types"]["undeclared"]}
            check("Hidden" in types, "JSON lists the undeclared type")

        # 3. Fully declared surface passes.
        result = run([amc, "coverage", wide_artifact, "--binary", work / "libprovider.so"])
        check(result.returncode == 0, "fully declared surface is covered", output(result)[-400:])
        check("result: covered" in output(result), "text report says covered")

        # 4. A hidden-visibility export is invisible to .dynsym; --dwarf finds it.
        result = run([amc, "coverage", narrow_artifact, "--binary", work / "libprovider_vis.so"])
        check(
            result.returncode == 0, "dynsym alone misses a hidden export (documented blind spot)", output(result)[-400:]
        )
        result = run([amc, "coverage", narrow_artifact, "--binary", work / "libprovider_vis.so", "--dwarf"])
        check(result.returncode == 1, "--dwarf finds the hidden export", output(result)[-400:])
        check("foo_optional" in output(result), "--dwarf reports the hidden function")

        # 5. --ignore suppresses a known symbol.
        result = run(
            [
                amc,
                "coverage",
                narrow_artifact,
                "--binary",
                work / "libprovider.so",
                "--ignore",
                "foo_optional",
                "--ignore",
                "Hidden",
            ]
        )
        check(result.returncode == 0, "--ignore clears the reported drift", output(result)[-400:])

        # 6. --strict also fails on declared-but-not-observed functions.
        result = run([amc, "coverage", wide_artifact, "--binary", work / "libprovider_vis.so"])
        check(result.returncode == 0, "missing declaration is informational by default", output(result)[-400:])
        check("declared but not observed" in output(result), "missing declaration is reported")
        result = run([amc, "coverage", wide_artifact, "--binary", work / "libprovider_vis.so", "--strict"])
        check(result.returncode == 1, "--strict fails on a missing declaration", output(result)[-400:])
        check("result: drift" in output(result), "--strict reports drift in the text")

        # 7. C has no linkage name in DWARF; `--dwarf` must fall back to
        #    DW_AT_name. A binary with no observable function at all is
        #    `no-evidence`, not `covered`, unless `--allow-empty` is passed.
        if cc:
            (work / "c_api.h").write_text(C_API, encoding="utf-8")
            (work / "c_provider.c").write_text(C_PROVIDER, encoding="utf-8")
            result = run(
                [
                    cc,
                    "-x",
                    "c",
                    "-shared",
                    "-fPIC",
                    "-fvisibility=hidden",
                    "-g",
                    "c_provider.c",
                    "-o",
                    "libc_hidden.so",
                ],
                cwd=work,
            )
            if check(result.returncode == 0, "C hidden-visibility provider built", output(result)[-400:]):
                c_config = work / "c_api.abic.toml"
                c_config.write_text(config_text("c_api.h", ["all_hidden"], "c_api.abix"), encoding="utf-8")
                result = run([amc, "build", "-c", c_config, "-B", work / "c_out"])
                c_artifact = work / "c_out" / "c_api.abix"
                if check(result.returncode == 0 and c_artifact.is_file(), "C artifact built", output(result)[-400:]):
                    result = run([amc, "coverage", c_artifact, "--binary", work / "libc_hidden.so"])
                    text = output(result)
                    check(result.returncode == 2, "a binary with no observable functions exits 2", text[-400:])
                    check("result: no-evidence" in text, "no evidence is named", text[-400:])
                    check("covered=n/a" in text, "type evidence reports n/a when unavailable")
                    result = run([amc, "coverage", c_artifact, "--binary", work / "libc_hidden.so", "--allow-empty"])
                    check(
                        result.returncode == 0 and "result: covered" in output(result),
                        "--allow-empty accepts the no-evidence case",
                    )
                    result = run([amc, "coverage", c_artifact, "--binary", work / "libc_hidden.so", "--dwarf"])
                    text = output(result)
                    check(
                        result.returncode == 0 and "binary=1" in text and "covered=1" in text,
                        "--dwarf finds a C function through DW_AT_name",
                        text[-400:],
                    )
        else:
            print("  [SKIP] C DWARF fixture (no C compiler)")
    finally:
        if os.environ.get("KEEP_ARTIFACTS", "") == "1":
            print(f"  [KEEP] retained artifacts: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"coverage checks: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
