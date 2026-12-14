#!/usr/bin/env python3
"""zigc `@typeInfo` oracle for the Zig source frontend.

Usage:
    oracle_test.py <amc_bin_dir> <source_root>

The Zig source frontend computes layout from source, not from zigc. This test
compiles a short-lived `@sizeOf`/`@alignOf`/`@offsetOf`/`@bitOffsetOf` probe with
the installed zig and compares it against `amc query --layout`. The oracle is a
test gate only: `amc build` never invokes zigc. When `zig` is unavailable the
test reports a skip and succeeds.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ZIG_SOURCE = """pub const Point = extern struct {
    x: i32,
    y: f64,
};

pub const Pair = extern struct {
    a: u8,
    b: u16,
    c: u8,
};

pub const Bits = packed struct {
    a: u3,
    b: u5,
    c: bool,
    d: u7,
};

pub const BigBits = packed struct {
    a: u100,
    b: u40,
};

pub const PackedU = packed union {
    a: u20,
    b: u20,
};

pub const ExternU = extern union {
    a: u32,
    b: f64,
};

pub const Kind = enum(c_int) { zero, one };

pub const Arr = extern struct {
    values: [3]i32,
    p: *const Point,
};

pub const Aligned = extern struct {
    a: u8 align(8),
    b: u8,
};

extern fn zig_take(p: *const Point, n: usize, k: Kind) callconv(.c) f64;
"""

PROBE_SOURCE = """const std = @import("std");
const o = @import("oracle.zig");

fn line(comptime name: []const u8, comptime size: usize, comptime align_: usize) void {
    std.debug.print("TYPE {s} {d} {d}\\n", .{ name, size, align_ });
}

fn offset(comptime name: []const u8, comptime value: usize) void {
    std.debug.print("OFFSET {s} {d}\\n", .{ name, value });
}

fn bit(comptime name: []const u8, comptime value: usize, comptime width: usize) void {
    std.debug.print("BIT {s} {d} {d}\\n", .{ name, value, width });
}

pub fn main() !void {
    line("Point", @sizeOf(o.Point), @alignOf(o.Point));
    line("Pair", @sizeOf(o.Pair), @alignOf(o.Pair));
    line("Bits", @sizeOf(o.Bits), @alignOf(o.Bits));
    line("BigBits", @sizeOf(o.BigBits), @alignOf(o.BigBits));
    line("PackedU", @sizeOf(o.PackedU), @alignOf(o.PackedU));
    line("ExternU", @sizeOf(o.ExternU), @alignOf(o.ExternU));
    line("Kind", @sizeOf(o.Kind), @alignOf(o.Kind));
    line("Arr", @sizeOf(o.Arr), @alignOf(o.Arr));
    line("Aligned", @sizeOf(o.Aligned), @alignOf(o.Aligned));

    offset("Point.x", @offsetOf(o.Point, "x"));
    offset("Point.y", @offsetOf(o.Point, "y"));
    offset("Pair.a", @offsetOf(o.Pair, "a"));
    offset("Pair.b", @offsetOf(o.Pair, "b"));
    offset("Pair.c", @offsetOf(o.Pair, "c"));
    offset("Arr.values", @offsetOf(o.Arr, "values"));
    offset("Arr.p", @offsetOf(o.Arr, "p"));
    offset("Aligned.a", @offsetOf(o.Aligned, "a"));
    offset("Aligned.b", @offsetOf(o.Aligned, "b"));

    bit("Bits.a", @bitOffsetOf(o.Bits, "a"), @bitSizeOf(@FieldType(o.Bits, "a")));
    bit("Bits.b", @bitOffsetOf(o.Bits, "b"), @bitSizeOf(@FieldType(o.Bits, "b")));
    bit("Bits.c", @bitOffsetOf(o.Bits, "c"), @bitSizeOf(@FieldType(o.Bits, "c")));
    bit("Bits.d", @bitOffsetOf(o.Bits, "d"), @bitSizeOf(@FieldType(o.Bits, "d")));
}
"""

CONFIG = """[package]
name = "zig_oracle"
version = "1.0"

[[import]]
language = "zig"
files = ["oracle.zig"]
symbols = ["Point", "Pair", "Bits", "BigBits", "PackedU", "ExternU", "Kind", "Arr", "Aligned", "zig_take"]

[[export]]
output = "zig_oracle.abix"
"""

# Mirrors `field_bitfield`, `field_bit_offset_shift` and `field_bit_width_shift`
# in include/SKL/AMC/Core/Core.h.
FIELD_BITFIELD = 1
FIELD_BIT_OFFSET_SHIFT = 16
FIELD_BIT_WIDTH_SHIFT = 24


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main():
    if len(sys.argv) < 3:
        print("usage: oracle_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    zig = shutil.which("zig")
    if not zig:
        print("  [SKIP] zig not found: layout oracle skipped")
        return 0

    work = Path(tempfile.mkdtemp(prefix="amc-zig-oracle."))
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

    def run(args, **kwargs):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    try:
        (work / "oracle.zig").write_text(ZIG_SOURCE, encoding="utf-8")
        (work / "probe.zig").write_text(PROBE_SOURCE, encoding="utf-8")
        config = work / "oracle.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")

        artifact = work / "out" / "zig_oracle.abix"
        result = run([str(amc), "build", "-c", str(config), "-B", str(work / "out")])
        if not check(
            result.returncode == 0 and artifact.is_file(),
            "Zig source built the oracle artifact",
            output(result)[-1200:],
        ):
            return 1

        probe = work / exe("probe")
        result = run([zig, "build-exe", str(work / "probe.zig"), "-femit-bin=" + str(probe)])
        if not check(result.returncode == 0, "zigc oracle probe built", output(result)[-1200:]):
            return 1
        result = run([str(probe)])
        if not check(result.returncode == 0, "zigc oracle probe ran", output(result)[-1200:]):
            return 1

        oracle_types = {}
        oracle_offsets = {}
        oracle_bits = {}
        for raw in output(result).splitlines():
            parts = raw.split()
            if not parts:
                continue
            if parts[0] == "TYPE" and len(parts) == 4:
                oracle_types[parts[1]] = (int(parts[2]), int(parts[3]))
            elif parts[0] == "OFFSET" and len(parts) == 3:
                oracle_offsets[parts[1]] = int(parts[2])
            elif parts[0] == "BIT" and len(parts) == 4:
                oracle_bits[parts[1]] = (int(parts[2]), int(parts[3]))

        for name in ("Point", "Pair", "Bits", "BigBits", "PackedU", "ExternU", "Kind", "Arr", "Aligned"):
            result = run([str(amc), "query", str(artifact), "--type", name, "--layout", "--format", "json"])
            if not check(result.returncode == 0, f"{name} is queryable", output(result)[-600:]):
                continue
            match = json.loads(result.stdout).get("matches", [{}])[0]
            expected = oracle_types.get(name)
            if not check(expected is not None, f"{name} has a zigc oracle result"):
                continue
            check(
                (match.get("size"), match.get("align")) == expected,
                f"{name} size/align matches zigc",
                f"amc={match.get('size')}/{match.get('align')} zigc={expected}",
            )

            fields = {field["name"]: field for field in match.get("fields", [])}
            for key, value in oracle_offsets.items():
                owner, _, field_name = key.partition(".")
                if owner != name:
                    continue
                field = fields.get(field_name)
                if not check(field is not None, f"{name}.{field_name} is present"):
                    continue
                check(
                    field.get("offset") == value,
                    f"{name}.{field_name} offset matches zigc",
                    f"amc={field.get('offset')} zigc={value}",
                )

            for key, expected_bits in oracle_bits.items():
                owner, _, field_name = key.partition(".")
                if owner != name:
                    continue
                field = fields.get(field_name)
                if not check(field is not None, f"{name}.{field_name} is present"):
                    continue
                flags = field.get("flags", 0)
                if not check((flags & FIELD_BITFIELD) != 0, f"{name}.{field_name} is a bitfield"):
                    continue
                actual = (
                    field.get("offset", 0) * 8 + ((flags >> FIELD_BIT_OFFSET_SHIFT) & 0xFF),
                    (flags >> FIELD_BIT_WIDTH_SHIFT) & 0xFF,
                )
                check(
                    actual == expected_bits,
                    f"{name}.{field_name} bit offset/width matches zigc",
                    f"amc={actual} zigc={expected_bits}",
                )
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print(f"{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
