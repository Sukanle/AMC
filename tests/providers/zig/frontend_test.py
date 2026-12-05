#!/usr/bin/env python3
"""Zig source frontend provider test.

Usage:
    frontend_test.py <amc_bin_dir> [source_root]

Runs `amc build` with `[[import]] language = "zig"` and checks the produced
artifact, then verifies that unsupported declarations and missing symbols fail
closed. The Zig toolchain is not required: this exercises the AMC parser,
layout and ABI builder only.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


SOURCE = """pub const Point = extern struct {
    x: i32,
    y: f64,
};

pub const Handle = opaque {};

pub const Bits = packed struct {
    a: u3,
    b: u5,
};

pub const BitsUnion = packed union {
    a: u20,
    b: u20,
};

pub extern fn zig_add(a: i32, b: i32) callconv(.c) i32;

pub export fn zig_scale(p: *const Point, factor: f64) f64 {
    return @as(f64, @floatFromInt(p.x)) * factor;
}
"""

CONFIG = """[package]
name = "zig_source"
version = "1.0"

[[import]]
language = "zig"
files = ["api.zig"]
symbols = ["Point", "Handle", "Bits", "BitsUnion", "zig_add", "zig_scale"]

[[export]]
output = "zig_source.abix"
"""


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: frontend_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    amc = bin_dir / exe("amc")
    work = Path(tempfile.mkdtemp(prefix="amc-zig-source."))
    passed = failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print("  [PASS] " + message)
        else:
            failed += 1
            print("  [FAIL] " + message + ((" :: " + detail) if detail else ""))
        return ok

    def run(args):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace")

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    try:
        (work / "api.zig").write_text(SOURCE, encoding="utf-8")
        config = work / "api.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")
        out = work / "out"
        result = run([str(amc), "build", "-c", str(config), "-B", str(out)])
        artifact = out / "zig_source.abix"
        if not check(
            result.returncode == 0 and artifact.is_file(),
            "Zig source build produced an artifact",
            output(result)[-800:],
        ):
            return 1

        result = run([str(amc), "query", str(artifact), "--function", "zig_add", "--format", "json"])
        if check(result.returncode == 0, "zig_add is queryable", output(result)[-400:]):
            match = json.loads(result.stdout).get("matches", [{}])[0]
            check(
                match.get("return_type_name") == "i32" and len(match.get("parameters") or []) == 2,
                "zig_add keeps its C signature",
            )

        result = run([str(amc), "query", str(artifact), "--type", "Point", "--format", "json"])
        if check(result.returncode == 0, "Point is queryable", output(result)[-400:]):
            match = json.loads(result.stdout).get("matches", [{}])[0]
            check(match.get("size") == 16 and match.get("align") == 8, "Point keeps its C layout")

        result = run([str(amc), "query", str(artifact), "--type", "Bits", "--format", "json"])
        if check(result.returncode == 0, "packed Bits is queryable", output(result)[-400:]):
            match = json.loads(result.stdout).get("matches", [{}])[0]
            check(match.get("size") == 1 and match.get("align") == 1, "packed Bits keeps its backing size")

        result = run([str(amc), "generate", str(artifact), "-l", "zig", "-o", str(work / "gen")])
        if check(result.returncode == 0, "Zig projection generated", output(result)[-500:]):
            generated = (work / "gen" / "amc_generated.zig").read_text(encoding="utf-8")
            check(
                "pub extern fn zig_scale(p: [*c]const Point, factor: f64)" in generated
                and "pub const Point = extern struct" in generated,
                "Zig projection carries the parsed signature and record",
            )

        negative = work / "negative.abic.toml"
        negative.write_text(
            CONFIG.replace(
                'symbols = ["Point", "Handle", "Bits", "BitsUnion", "zig_add", "zig_scale"]',
                'symbols = ["Point", "Missing"]',
            ),
            encoding="utf-8",
        )
        result = run([str(amc), "build", "-c", str(negative), "-B", str(work / "negative")])
        check(
            result.returncode != 0 and "Missing" in output(result),
            "a missing symbol fails the build",
            output(result)[-600:],
        )

        (work / "tagged.zig").write_text("pub const Bad = union { i: i32 };\n", encoding="utf-8")
        tagged = work / "tagged.abic.toml"
        tagged.write_text(
            CONFIG.replace('files = ["api.zig"]', 'files = ["tagged.zig"]').replace(
                'symbols = ["Point", "Handle", "Bits", "BitsUnion", "zig_add", "zig_scale"]', 'symbols = ["Bad"]'
            ),
            encoding="utf-8",
        )
        result = run([str(amc), "build", "-c", str(tagged), "-B", str(work / "tagged")])
        check(
            result.returncode != 0 and "tagged union" in output(result).lower(),
            "tagged unions fail closed",
            output(result)[-600:],
        )
    finally:
        if keep:
            print("artifacts kept in " + str(work))
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
