#!/usr/bin/env python3
"""Zig source -> one artifact -> C++/Rust/Zig consumers.

Usage:
    interop_test.py <amc_bin_dir> <source_root>

Builds a native Zig library and a `.abix` from the same `api.zig`, generates
the C++/Rust/Zig projections, and runs all available consumers against the
same shared library. A missing `zig`, `rustc` or C++ compiler skips only the
matching consumer.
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


def module_path(work, base):
    if sys.platform == "darwin":
        return os.path.join(work, "lib" + base + ".dylib")
    if sys.platform == "win32":
        return os.path.join(work, base + ".dll")
    return os.path.join(work, "lib" + base + ".so")


SOURCE = """const std = @import("std");

pub const Point = extern struct {
    x: i32,
    y: f64,
};

pub const Bits = packed struct {
    a: u3,
    b: u5,
};

pub const Widget = extern struct {
    value: i32,
};

pub export fn widget_make(value: i32) callconv(.c) *Widget {
    const widget = std.heap.page_allocator.create(Widget) catch unreachable;
    widget.value = value;
    return widget;
}

pub export fn widget_destroy(widget: *Widget) callconv(.c) void {
    std.heap.page_allocator.destroy(widget);
}

pub export fn widget_get(widget: *const Widget) callconv(.c) i32 {
    return widget.value;
}

pub export fn zig_add(a: i32, b: i32) callconv(.c) i32 {
    return a + b;
}

pub export fn zig_scale(p: *const Point, factor: f64) callconv(.c) f64 {
    return @as(f64, @floatFromInt(p.x)) * factor;
}

pub const abix_result_i32 = extern struct {
    status: i32,
    reserved: u32,
    value: i32,
};

pub export fn zig_div(a: i32, b: i32) callconv(.c) abix_result_i32 {
    var result = abix_result_i32{ .status = 0, .reserved = 0, .value = 0 };
    if (b == 0) {
        result.status = 1;
    } else {
        result.value = @divTrunc(a, b);
    }
    return result;
}
"""

CONFIG = """[package]
name = "zig_interop"
version = "1.0"

[[owned]]
type = "Widget"
create = "widget_make"
destroy = "widget_destroy"

[[error]]
function = "zig_div"
domain = "0x1003000000000001"

[[import]]
language = "zig"
files = ["api.zig"]
symbols = ["Point", "Bits", "Widget", "widget_make", "widget_destroy", "widget_get", "zig_add", "zig_scale", "abix_result_i32", "zig_div"]

[[export]]
output = "zig_interop.abix"
"""

ZIG_CONSUMER = """const std = @import("std");
const abi = @import("gen_zig/amc_generated.zig");

pub fn main() !void {
    if (abi.zig_add(2, 3) != 5) return error.BadAdd;
    var point = abi.Point{ .x = 3, .y = 2.5 };
    if (abi.zig_scale(&point, 2.0) != 6.0) return error.BadScale;
    std.debug.print("zig source consumer: OK\\n", .{});
}
"""

RUST_CONSUMER = """#[path = "gen_rust/amc_generated.rs"]
mod abi;

fn main() {
    assert_eq!(abi::zig_add(2, 3), 5);
    let point = abi::Point { x: 3, y: 2.5 };
    assert_eq!(unsafe { abi::zig_scale(&point, 2.0) }, 6.0);
    let widget = abi::OwnedWidget::create(7).expect("widget");
    assert_eq!(widget.as_ref().value, 7);
    drop(widget);
    assert_eq!(abi::zig_div_result(10, 2).unwrap(), 5);
    assert!(abi::zig_div_result(10, 0).is_err());
    println!("rust source consumer: OK");
}
"""

CPP_CONSUMER = """#include <cstdint>
#include <cstdio>

// The generated projection references the C ABI declarations, so the public
// header (hand-written here) comes first.
struct Point {
    std::int32_t x;
    double y;
};

struct abix_result_i32 {
    std::int32_t status;
    std::uint32_t reserved;
    std::int32_t value;
};

extern "C" std::int32_t zig_add(std::int32_t a, std::int32_t b);
extern "C" double zig_scale(const Point *point, double factor);
extern "C" abix_result_i32 zig_div(std::int32_t a, std::int32_t b);

#include "gen_cpp/amc_generated.hpp"

int main() {
    if (zig_add(2, 3) != 5) return 1;
    Point point{3, 2.5};
    if (zig_scale(&point, 2.0) != 6.0) return 2;
    if (zig_div(10, 2).value != 5 || zig_div(10, 0).status != 1) return 3;
    std::printf("cpp source consumer: OK\\n");
    return 0;
}
"""


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if len(argv) < 2:
        print("usage: interop_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve()
    amc = bin_dir / exe("amc")
    zig = shutil.which("zig")
    rustc = shutil.which("rustc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    work = Path(tempfile.mkdtemp(prefix="amc-zig-source-interop."))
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

    def runtime_env():
        env = dict(os.environ)
        if sys.platform == "win32":
            env["PATH"] = str(work) + os.pathsep + env.get("PATH", "")
        else:
            env["LD_LIBRARY_PATH"] = str(work) + os.pathsep + env.get("LD_LIBRARY_PATH", "")
            env["DYLD_LIBRARY_PATH"] = str(work) + os.pathsep + env.get("DYLD_LIBRARY_PATH", "")
        return env

    try:
        (work / "api.zig").write_text(SOURCE, encoding="utf-8")
        config = work / "api.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")
        out = work / "out"
        result = run([str(amc), "build", "-c", str(config), "-B", str(out)])
        artifact = out / "zig_interop.abix"
        if not check(
            result.returncode == 0 and artifact.is_file(), "Zig source built the shared artifact", output(result)[-800:]
        ):
            return 1

        result = run([str(amc), "query", str(artifact), "--function", "zig_add", "--format", "json"])
        if check(result.returncode == 0, "zig_add is queryable", output(result)[-400:]):
            match = json.loads(result.stdout).get("matches", [{}])[0]
            check(match.get("return_type_name") == "i32", "zig_add keeps its C return type")

        for lang in ("cpp", "rust", "zig"):
            result = run([str(amc), "generate", str(artifact), "-l", lang, "-o", str(work / f"gen_{lang}")])
            check(result.returncode == 0, f"{lang} projection generated", output(result)[-500:])

        if not zig:
            print("  [SKIP] zig not found: native library and consumers skipped")
        else:
            library = module_path(work, "zig_interop")
            result = run(
                [
                    zig,
                    "build-lib",
                    str(work / "api.zig"),
                    "-dynamic",
                    "-O",
                    "ReleaseSafe",
                    "-fsoname=" + os.path.basename(library),
                    "-femit-bin=" + library,
                ]
            )
            if check(
                result.returncode == 0 and os.path.isfile(library), "native Zig library built", output(result)[-800:]
            ):
                (work / "zig_consumer.zig").write_text(ZIG_CONSUMER, encoding="utf-8")
                zig_bin = work / exe("zig_consumer")
                result = run(
                    [
                        zig,
                        "build-exe",
                        str(work / "zig_consumer.zig"),
                        "-lc",
                        "-L",
                        str(work),
                        "-lzig_interop",
                        "-femit-bin=" + str(zig_bin),
                    ]
                )
                if check(result.returncode == 0, "Zig consumer compiled", output(result)[-800:]):
                    result = run([str(zig_bin)], env=runtime_env())
                    check(
                        result.returncode == 0 and "zig source consumer: OK" in output(result),
                        "Zig consumer ran against the same library",
                        output(result)[-600:],
                    )

                if rustc:
                    (work / "rust_consumer.rs").write_text(RUST_CONSUMER, encoding="utf-8")
                    rust_bin = work / exe("rust_consumer")
                    link = ["-L", "native=" + str(work), "-l", "dylib=zig_interop"]
                    if sys.platform != "win32":
                        link += ["-C", "link-arg=-Wl,-rpath," + str(work)]
                    result = run(
                        [rustc, "--edition", "2021", str(work / "rust_consumer.rs"), "-o", str(rust_bin)] + link
                    )
                    if check(result.returncode == 0, "Rust consumer compiled", output(result)[-800:]):
                        result = run([str(rust_bin)], env=runtime_env())
                        check(
                            result.returncode == 0 and "rust source consumer: OK" in output(result),
                            "Rust consumer ran against the same library",
                            output(result)[-600:],
                        )
                else:
                    print("  [SKIP] rustc not found: Rust consumer skipped")

                if cxx and sys.platform != "win32":
                    (work / "cpp_consumer.cpp").write_text(CPP_CONSUMER, encoding="utf-8")
                    cpp_bin = work / exe("cpp_consumer")
                    includes = [
                        "-I" + str(work),
                        "-I" + str(source_root / "include"),
                        "-I" + str(source_root / "dependencies" / "ABIX" / "include"),
                        "-I" + str(source_root / "dependencies" / "ABIX" / "MICS" / "include"),
                        "-I" + str(source_root / "dependencies" / "ABIX" / "MICS" / "HLMD"),
                    ]
                    result = run(
                        [cxx, "-std=c++17", str(work / "cpp_consumer.cpp"), "-o", str(cpp_bin)]
                        + includes
                        + ["-L" + str(work), "-lzig_interop", "-Wl,-rpath," + str(work)]
                    )
                    if check(result.returncode == 0, "C++ consumer compiled", output(result)[-800:]):
                        result = run([str(cpp_bin)], env=runtime_env())
                        check(
                            result.returncode == 0 and "cpp source consumer: OK" in output(result),
                            "C++ consumer ran against the same library",
                            output(result)[-600:],
                        )
                elif sys.platform == "win32":
                    print("  [SKIP] C++ consumer is skipped on Windows")
                else:
                    print("  [SKIP] C++ compiler not found: C++ consumer skipped")
    finally:
        if keep:
            print("artifacts kept in " + str(work))
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
