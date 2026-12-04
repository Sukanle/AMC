#!/usr/bin/env python3
"""amc-zig-helper smoke test.

Usage:
    helper_test.py <amc_bin_dir> [source_root]

Builds a tiny Zig fixture, runs `amc-zig-helper`, and verifies the
`amc.zig.semantic/1` document produced by the `@typeInfo` probe. The test
skips when `zig` or the helper binary is unavailable.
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


def run(args, cwd=None):
    return subprocess.run(args, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")


def main():
    if len(sys.argv) < 2:
        print("usage: helper_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    helper = bin_dir / exe("amc-zig-helper")
    zig = shutil.which("zig")
    if not helper.is_file():
        print("  [SKIP] amc-zig-helper is not built")
        return 0
    if not zig:
        print("  [SKIP] zig is not available")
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

    work = tempfile.mkdtemp(prefix="amc-zig-helper.")
    try:
        source = Path(work) / "api.zig"
        source.write_text(
            "pub const Point = extern struct { x: i32, y: i32 };\n"
            "pub const Color = enum(c_int) { red = 1, green = 2 };\n"
            "pub const Opaque = opaque {};\n"
            "pub export fn add(a: i32, b: i32) i32 { return a + b; }\n",
            encoding="utf-8",
        )
        output = Path(work) / "api.json"
        result = run(
            [
                str(helper),
                "--source",
                str(source),
                "--output",
                str(output),
                "--types",
                "Point,Color,Opaque",
                "--opaque-types",
                "Opaque",
                "--functions",
                "add",
                "--zig",
                zig,
            ],
            cwd=work,
        )
        if not check(
            result.returncode == 0, "helper emits a semantic document", (result.stdout + result.stderr)[-800:]
        ):
            return 1

        document = json.loads(output.read_text(encoding="utf-8"))
        check(document.get("schema") == "amc.zig.semantic/1", "schema id")
        check(document.get("producer", {}).get("kind") == "zig-helper", "producer kind")
        types = {item.get("name"): item for item in document.get("types", [])}
        point = types.get("Point", {})
        check(point.get("size") == 8 and point.get("align") == 4, "extern struct layout")
        fields = {field.get("name"): field for field in point.get("fields", [])}
        check(
            fields.get("x", {}).get("offset") == 0 and fields.get("y", {}).get("offset") == 4,
            "extern struct field offsets",
        )
        color = types.get("Color", {})
        check(color.get("kind") == "enum", "enum kind")
        check(
            any(field.get("name") == "red" and field.get("value") == 1 for field in color.get("fields", [])),
            "enum tags",
        )
        opaque = types.get("Opaque", {})
        check(opaque.get("kind") == "opaque" and opaque.get("size") == 0, "opaque type")
        functions = {item.get("name"): item for item in document.get("functions", [])}
        add = functions.get("add", {})
        check(add.get("param_count") == 2 and add.get("return_type") == "i32", "function signature")

        bad = run(
            [
                str(helper),
                "--source",
                str(source),
                "--output",
                str(Path(work) / "bad.json"),
                "--types",
                "Missing",
                "--zig",
                zig,
            ],
            cwd=work,
        )
        check(bad.returncode != 0, "unknown type fails closed")

        invalid = run(
            [
                str(helper),
                "--source",
                str(source),
                "--output",
                str(Path(work) / "invalid.json"),
                "--types",
                "not-a-name",
                "--zig",
                zig,
            ],
            cwd=work,
        )
        check(invalid.returncode != 0, "invalid Zig identifier is rejected")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
