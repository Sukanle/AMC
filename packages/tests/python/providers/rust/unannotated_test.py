#!/usr/bin/env python3
"""Unannotated Rust crate extraction and complex-type policy (F2).

Usage:
    unannotated_test.py <amc_bin_dir> [source_root]

Documents and exercises the F2 decision for crates without Rust source
annotations: they use the AMC source frontend with an explicit `.abic.toml`
selection (`files` + `symbols`), no nightly rustdoc JSON or rustc driver is
required, and the same source compiles with stable `rustc`. Complex types stay
fail-closed unless an explicit lowering contract is declared.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def library_name(base):
    if sys.platform == "win32":
        return base + ".dll"
    if sys.platform == "darwin":
        return "lib" + base + ".dylib"
    return "lib" + base + ".so"


def runtime_env(work):
    env = dict(os.environ)
    if sys.platform == "win32":
        env["PATH"] = str(work) + os.pathsep + env.get("PATH", "")
    else:
        env["LD_LIBRARY_PATH"] = str(work) + os.pathsep + env.get("LD_LIBRARY_PATH", "")
        env["DYLD_LIBRARY_PATH"] = str(work) + os.pathsep + env.get("DYLD_LIBRARY_PATH", "")
    return env


SOURCE = """#[repr(C)]
pub struct UnannotatedPoint {
    pub x: i32,
    pub y: i32,
}

#[no_mangle]
pub extern "C" fn unannotated_add(a: i32, b: i32) -> i32 {
    a + b
}

#[no_mangle]
pub extern "C" fn unannotated_point_sum(point: UnannotatedPoint) -> i32 {
    point.x + point.y
}
"""

CONFIG = """[package]
name = "unannotated"
version = "0.1"

[[expose]]
output = "unannotated.abix"
language = "rust"
files = ["api.rs"]
symbols = ["UnannotatedPoint", "unannotated_add", "unannotated_point_sum"]
"""


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: unannotated_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(argv[0]).resolve()
    amc = bin_dir / exe("amc")
    rustc = shutil.which("rustc")
    if not rustc:
        print("  [SKIP] rustc is required for the unannotated Rust test")
        return 0
    work = Path(tempfile.mkdtemp(prefix="amc-rust-unannotated."))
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

    def run(args, env=None, cwd=None):
        return subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, cwd=cwd
        )

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    try:
        (work / "api.rs").write_text(SOURCE, encoding="utf-8")
        config = work / "unannotated.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")
        result = run([str(amc), "build", "-c", str(config), "-B", str(work / "out")])
        artifact = work / "out" / "unannotated.abix"
        if not check(
            result.returncode == 0 and artifact.is_file(),
            "an unannotated Rust crate builds with explicit files/symbols selection",
            output(result)[-800:],
        ):
            return 1

        result = run([str(amc), "query", str(artifact), "--type", "UnannotatedPoint", "--format", "json"])
        try:
            type_match = json.loads(result.stdout)["matches"][0]
        except Exception:
            type_match = {}
        check(
            type_match.get("size") == 8 and type_match.get("align") == 4 and type_match.get("field_count") == 2,
            "the unannotated repr(C) record keeps its C layout",
            str(type_match)[-300:],
        )
        result = run([str(amc), "query", str(artifact), "--function", "unannotated_add", "--format", "json"])
        try:
            function_match = json.loads(result.stdout)["matches"][0]
        except Exception:
            function_match = {}
        check(
            function_match.get("return_type_name") == "i32" and len(function_match.get("parameters") or []) == 2,
            "the unannotated extern C function keeps its signature",
            str(function_match)[-300:],
        )

        gen = work / "gen_rust"
        result = run([str(amc), "generate", str(artifact), "-l", "rust", "-o", str(gen)])
        generated = gen / "amc_generated.rs"
        if check(
            result.returncode == 0 and generated.is_file(),
            "the unannotated crate projects with the stable Rust backend",
            output(result)[-500:],
        ):
            projection = generated.read_text(encoding="utf-8")
            check(
                "pub fn unannotated_add" in projection and "pub struct UnannotatedPoint" in projection,
                "the projection carries the selected types and functions without source markers",
            )

        # Stable rustc builds the native crate; no rustdoc JSON or nightly flags.
        native = work / library_name("unannotated")
        result = run([rustc, "--edition", "2021", "--crate-type", "cdylib", str(work / "api.rs"), "-o", str(native)])
        if check(
            result.returncode == 0 and native.is_file(),
            "stable rustc builds the unannotated native library",
            output(result)[-600:],
        ):
            consumer = work / "consumer.rs"
            consumer.write_text(
                '#[path = "gen_rust/amc_generated.rs"]\n'
                "pub mod abix;\n"
                "use abix::*;\n"
                "fn main() {\n"
                "    assert_eq!(unannotated_add(2, 3), 5);\n"
                "    let point = UnannotatedPoint { x: 4, y: 5 };\n"
                "    assert_eq!(unannotated_point_sum(point), 9);\n"
                '    println!("unannotated consumer ok");\n'
                "}\n",
                encoding="utf-8",
            )
            consumer_bin = work / exe("consumer")
            result = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    "-O",
                    str(consumer),
                    "--cfg",
                    "abix_link",
                    "-L",
                    str(work),
                    "-o",
                    str(consumer_bin),
                ]
            )
            if check(result.returncode == 0, "the unannotated projection consumer compiles", output(result)[-700:]):
                result = run([str(consumer_bin)], env=runtime_env(work))
                check(
                    result.returncode == 0 and "unannotated consumer ok" in output(result),
                    "the unannotated projection consumer runs against the stable-built library",
                    output(result)[-400:],
                )

        # Policy boundary: unannotated complex types stay fail-closed until an
        # explicit [[contract]] / [[adapt]] lowering is declared.
        bad = work / "bad"
        bad.mkdir()
        (bad / "bad.rs").write_text(
            '#[no_mangle]\npub extern "C" fn bad(value: String) -> usize { value.len() }\n',
            encoding="utf-8",
        )
        bad_config = bad / "bad.abic.toml"
        bad_config.write_text(
            '[package]\nname = "bad_unannotated"\nversion = "0.1"\n\n'
            '[[expose]]\noutput = "bad.abix"\nlanguage = "rust"\nfiles = ["bad.rs"]\n'
            'symbols = ["bad"]\n',
            encoding="utf-8",
        )
        result = run([str(amc), "build", "-c", str(bad_config), "-B", str(bad / "out")])
        check(
            result.returncode != 0 and "add an explicit [[contract]]" in output(result),
            "an unannotated complex type without explicit lowering fails closed",
            output(result)[-600:],
        )
    finally:
        if keep:
            print("  [KEEP] retained artifacts: " + str(work))
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"=== unannotated Rust: {passed} passed, {failed} failed ===")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
