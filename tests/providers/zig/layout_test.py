#!/usr/bin/env python3
"""Zig layout-assertion test.

Usage:
    layout_test.py <amc_bin_dir> [source_root]

Builds a small C++ fixture with an enum, an alias, an array field, a bit-field
record, a union and a packed record, then projects it to Zig. The projection
must assert the enum tag width, alias/array layout, and the byte-blob fallback
for bit-fields, unions and packed records. The generated signature-check module
must qualify module types and assert the C calling convention.
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


HEADER = """#pragma once
#include <stdint.h>

enum class ZigColor : uint8_t {
    Red = 0,
    Green = 1,
};

typedef int32_t ZigHandle;

struct ZigArray {
    uint8_t bytes[8];
};

struct ZigBits {
    uint32_t a : 3;
    uint32_t b : 5;
    int32_t c;
};

union ZigUnion {
    int32_t i;
    float f;
};

struct __attribute__((packed)) ZigPacked {
    uint8_t a;
    int32_t b;
};

int32_t zig_use(ZigHandle handle, ZigColor color, ZigArray array, ZigBits bits);
"""

CONFIG = """[package]
name = "zig_layout"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["layout.hpp"]
symbols = [
  "ZigColor",
  "ZigHandle",
  "ZigArray",
  "ZigBits",
  "ZigUnion",
  "ZigPacked",
  "zig_use",
]

[[ignore]]
declaration = "ZigUnion"
reason = "layout-only fixture; the projection keeps an exact byte blob"

[[ignore]]
declaration = "ZigPacked"
reason = "layout-only fixture; the projection keeps an exact byte blob"

[[export]]
output = "zig_layout.abix"
"""


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: layout_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve() if len(argv) > 1 else bin_dir.parent.parent
    amc = bin_dir / exe("amc")
    zig = shutil.which("zig")

    work = Path(tempfile.mkdtemp(prefix="amc-zig-layout."))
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

    def run(args, cwd=None):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=cwd)

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    try:
        (work / "layout.hpp").write_text(HEADER, encoding="utf-8")
        (work / "zig_layout.abic.toml").write_text(CONFIG, encoding="utf-8")
        out = work / "out"
        result = run([str(amc), "build", "-c", str(work / "zig_layout.abic.toml"), "-B", str(out)])
        artifact = out / "zig_layout.abix"
        if not check(
            result.returncode == 0 and artifact.is_file(),
            "layout fixture artifact built",
            output(result)[-800:],
        ):
            return 1

        gen = work / "gen"
        result = run([str(amc), "generate", str(artifact), "-l", "zig", "-o", str(gen)])
        if not check(result.returncode == 0, "Zig layout projection generated", output(result)[-500:]):
            return 1

        generated = (gen / "amc_generated.zig").read_text(encoding="utf-8")
        check(
            "if (@typeInfo(ZigColor).int.bits != 8)" in generated and "if (@sizeOf(ZigColor) != 1)" in generated,
            "enum tag width and size are asserted",
        )
        check(
            "if (@sizeOf(ZigHandle) != 4)" in generated and "if (@alignOf(ZigHandle) != 4)" in generated,
            "alias layout is asserted",
        )
        check(
            "pub const ZigArray = extern struct" in generated and 'if (@offsetOf(ZigArray, "bytes") != 0)' in generated,
            "array field layout is asserted",
        )
        check(
            "only size and alignment are asserted" in generated
            and "if (@sizeOf(ZigBits) != 8)" in generated
            and "@offsetOf(ZigBits" not in generated,
            "bit-field record falls back to an asserted byte blob",
        )
        check(
            "if (@sizeOf(ZigUnion) != 4)" in generated and "if (@sizeOf(ZigPacked) != 5)" in generated,
            "union and packed records keep their exact size",
        )
        check(
            "ABIX_POINTER_BITS: usize = 64" in generated
            and "pointer width mismatch" in generated
            and "endianness mismatch" in generated,
            "target facts are asserted for the consumer build",
        )

        signature = (gen / "amc_signature_check.zig").read_text(encoding="utf-8")
        check(
            "std.builtin.CallingConvention.c" in signature and 'attrs.@"callconv"' in signature,
            "signature check asserts the C calling convention",
        )
        check(
            "abi.ZigColor" in signature and "abi.ZigArray" in signature and "abi.ZigBits" in signature,
            "signature check qualifies module types with the abi module",
        )

        build_script = (gen / "build.zig").read_text(encoding="utf-8")
        manifest = (gen / "build.zig.zon").read_text(encoding="utf-8")
        check(
            'b.addModule("amc_abi"' in build_script
            and 'b.step("check"' in build_script
            and "amc_generated.zig" in build_script,
            "build.zig exposes the amc_abi module and a check step",
        )
        check(
            ".name = .zig_layout" in manifest
            and '.version = "1.0.0"' in manifest
            and ".fingerprint = 0x" in manifest
            and '"amc_generated.zig"' in manifest,
            "build.zig.zon records the package identity and generated paths",
        )

        # A user build script must survive regeneration; the generated content
        # goes to an amc_build.zig fallback instead.
        custom = work / "custom"
        custom.mkdir()
        (custom / "build.zig").write_text('const std = @import("std");\n// user build\n', encoding="utf-8")
        result = run([str(amc), "generate", str(artifact), "-l", "zig", "-o", str(custom)])
        check(
            result.returncode == 0
            and "// user build" in (custom / "build.zig").read_text(encoding="utf-8")
            and (custom / "amc_build.zig").is_file(),
            "an existing user build.zig is preserved",
            output(result)[-400:],
        )

        if zig:
            for name in ("amc_generated.zig", "amc_signature_check.zig"):
                result = run([zig, "build-obj", str(gen / name), "-fno-emit-bin"])
                check(result.returncode == 0, f"{name} compiles", output(result)[-700:])
            result = run([zig, "build", "check"], cwd=str(gen))
            check(result.returncode == 0, "zig build check compiles the generated package", output(result)[-900:])
            result = run([zig, "build"], cwd=str(gen))
            check(result.returncode == 0, "zig build accepts the generated package", output(result)[-900:])
        else:
            print("  [SKIP] zig not found: skipping compile checks")
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("artifacts kept in " + str(work))

    print(f"{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
