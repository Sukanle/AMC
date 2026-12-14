#!/usr/bin/env python3
"""M2 string-encoding regression: config desugaring and backend mapping.

Two fixtures:

  * `adapt`: a `std::string` method with `encoding = "gbk"`. It checks that the
    configuration desugars into `abix_text_gbk` and that the generated C++
    header carries the encoding comment and the STD include.
  * `typed`: free functions over explicit typed views. It checks the Rust,
    C++ and Zig projections and compiles them when the compiler is available.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

PASSED = 0
FAILED = 0


def check(condition, message, detail=""):
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"  [PASS] {message}")
    else:
        FAILED += 1
        print(f"  [FAIL] {message} :: {detail}")
    return condition


def run(command, cwd):
    return subprocess.run(command, cwd=str(cwd), text=True, capture_output=True)


def write_config(path, flags, files, symbols, extra=""):
    name = path.name.replace(".abic.toml", "")
    path.write_text(
        f"""[package]
name = "{name}"
version = "1.0"

[[import]]
language = "cpp"
flags = {json.dumps(flags)}
files = {json.dumps(files)}
symbols = {json.dumps(symbols)}

{extra}
[[export]]
output = "{name}.abix"
""",
        encoding="utf-8",
    )


def main():
    if len(sys.argv) < 3:
        print("usage: string_encoding_test.py <bin-dir> <source-root>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve()
    abix = source_root / "dependencies" / "ABIX"
    work = Path(tempfile.mkdtemp(prefix="amc-string-encoding-"))
    print(f"work: {work}")

    amc = bin_dir / "amc"
    dump = bin_dir / "amc-dump"
    flags = [
        "-std=c++17",
        "-I",
        str(abix / "include"),
        "-I",
        str(abix / "MICS" / "include"),
        "-I",
        str(abix / "MICS" / "HLMD"),
    ]

    try:
        # --- explicit typed views -----------------------------------------
        (work / "typed.hpp").write_text(
            """#pragma once
#include <stdint.h>
#include "SKL/ABIX/STD/String.h"
extern "C" uint64_t dyn_gbk_len(abix_text_gbk text);
extern "C" uint64_t dyn_utf8_len(abix_text_utf8 text);
extern "C" uint64_t dyn_utf16_len(abix_text_utf16le text);
""",
            encoding="utf-8",
        )
        write_config(work / "typed.abic.toml", flags, ["typed.hpp"], ["dyn_gbk_len", "dyn_utf8_len", "dyn_utf16_len"])

        # --- config sugar: encoding = "gbk" -------------------------------
        (work / "adapt.hpp").write_text(
            """#pragma once
#include <stdint.h>
#include <string>
#include "SKL/ABIX/STD/String.h"
class TextApi {
public:
    uint64_t gbk_len(std::string text) const { return text.size(); }
};
""",
            encoding="utf-8",
        )
        write_config(
            work / "adapt.abic.toml",
            flags,
            ["adapt.hpp"],
            ["TextApi"],
            """[[adapt]]
native = "std::string"
encoding = "gbk"

[[expose]]
type = "TextApi"
methods = ["gbk_len"]
constructor = []

[thunks]
output = "thunks.cpp"

""",
        )

        for name in ("typed", "adapt"):
            r = run([str(amc), "build", f"{name}.abic.toml"], work)
            if not check(r.returncode == 0, f"amc build {name}", r.stderr[-600:]):
                return 1

        # --- encoding-only diff and binary compatibility gate ---------------
        for variant, encoding in (("gbk", "abix_text_gbk"), ("utf8", "abix_text_utf8")):
            (work / f"pair_{variant}.hpp").write_text(
                f"""#pragma once
#include <stdint.h>
#include "SKL/ABIX/STD/String.h"
extern "C" uint64_t len({encoding} text);
""",
                encoding="utf-8",
            )
            (work / f"pair_{variant}.abic.toml").write_text(
                f"""[package]
name = "pair"
version = "1.0"

[[import]]
language = "cpp"
flags = {json.dumps(flags)}
files = ["pair_{variant}.hpp"]
symbols = ["len"]

[[export]]
output = "pair_{variant}.abix"
""",
                encoding="utf-8",
            )
            r = run([str(amc), "build", f"pair_{variant}.abic.toml"], work)
            if not check(r.returncode == 0, f"amc build pair_{variant}", r.stderr[-600:]):
                return 1

        r = run([str(amc), "diff", "pair_gbk.abix", "pair_utf8.abix"], work)
        check(r.returncode == 1, "amc diff reports encoding drift", f"rc={r.returncode}")
        check("type_encoding_changed" in r.stdout, "amc diff emits type_encoding_changed")
        check("function_signature_changed" not in r.stdout, "pure encoding change is not a signature change")
        check(
            "type_added" not in r.stdout and "type_removed" not in r.stdout,
            "pure encoding change is not add/remove noise",
        )

        r = run([str(amc), "compatibility", "pair_gbk.abix", "pair_utf8.abix"], work)
        check(r.returncode == 0, "amc compatibility accepts an encoding-only change", f"rc={r.returncode}")
        check("binary=compatible" in r.stdout, "compatibility reports binary=compatible")

        # An unknown validation mode is a configuration error, not a fallback.
        (work / "bad_validation.abic.toml").write_text(
            f"""validation = "strict"
[package]
name = "bad_validation"
version = "1.0"

[[import]]
language = "cpp"
flags = {json.dumps(flags)}
files = ["adapt.hpp"]
symbols = ["TextApi"]

[[export]]
output = "bad_validation.abix"
""",
            encoding="utf-8",
        )
        r = run([str(amc), "build", "bad_validation.abic.toml"], work)
        check(r.returncode != 0, "unknown validation mode is rejected")
        check("validation must be" in r.stderr, "unknown validation mode has a targeted diagnostic", r.stderr[-300:])

        # --- global validation policy --------------------------------------
        for mode in ("none", "boundary", "debug"):
            (work / f"val_{mode}.abic.toml").write_text(
                f'''validation = "{mode}"
[package]
name = "val_{mode}"
version = "1.0"

[[import]]
language = "cpp"
flags = {json.dumps(flags)}
files = ["adapt.hpp"]
symbols = ["TextApi"]

[[adapt]]
native = "std::string"
encoding = "gbk"

[[expose]]
type = "TextApi"
methods = ["gbk_len"]
constructor = []

[thunks]
output = "val_{mode}.thunks.cpp"

[[export]]
output = "val_{mode}.abix"
''',
                encoding="utf-8",
            )
            r = run([str(amc), "build", f"val_{mode}.abic.toml"], work)
            if not check(r.returncode == 0, f"amc build validation={mode}", r.stderr[-600:]):
                return 1
            r = run([str(dump), f"val_{mode}.abix", "--json", f"val_{mode}.json"], work)
            if not check(r.returncode == 0, f"amc-dump validation={mode}", r.stderr[-300:]):
                return 1
            data = json.loads((work / f"val_{mode}.json").read_text(encoding="utf-8"))
            check(data["artifact"]["validation"] == mode, f"artifact records validation={mode}")

            thunk = (work / f"val_{mode}.thunks.cpp").read_text(encoding="utf-8")
            if mode == "none":
                check("amc_boundary_validate_text" not in thunk, "validation=none emits no boundary check")
            else:
                check("amc_boundary_validate_text" in thunk, f"validation={mode} emits a boundary check")
                if mode == "debug":
                    check("#ifndef NDEBUG" in thunk, "validation=debug gates the check on NDEBUG")

            out = work / f"gen_zig_val_{mode}"
            out.mkdir()
            r = run([str(amc), "generate", f"val_{mode}.abix", "-l", "zig", "-o", str(out)], work)
            if not check(r.returncode == 0, f"generate zig validation={mode}", r.stderr[-400:]):
                return 1
            zig_val = (out / "amc_generated.zig").read_text(encoding="utf-8")
            if mode == "none":
                check("unknown string encoding" not in zig_val, "Zig validation=none emits no check")
            else:
                check("unknown string encoding" in zig_val, f"Zig validation={mode} emits a check")
                if mode == "debug":
                    check('@import("builtin").mode == .Debug' in zig_val, "Zig validation=debug gates the check")

            rust_out = work / f"gen_rust_val_{mode}"
            rust_out.mkdir()
            r = run([str(amc), "generate", f"val_{mode}.abix", "-l", "rust", "-o", str(rust_out)], work)
            if not check(r.returncode == 0, f"generate rust validation={mode}", r.stderr[-400:]):
                return 1
            rust_val = (rust_out / "amc_generated.rs").read_text(encoding="utf-8")
            check(f'pub const AMC_VALIDATION: &str = "{mode}"' in rust_val, f"Rust records validation={mode}")

            cpp_out = work / f"gen_cpp_val_{mode}"
            cpp_out.mkdir()
            r = run([str(amc), "generate", f"val_{mode}.abix", "-l", "cpp", "-o", str(cpp_out)], work)
            if not check(r.returncode == 0, f"generate cpp validation={mode}", r.stderr[-400:]):
                return 1
            cpp_val = (cpp_out / "amc_generated.hpp").read_text(encoding="utf-8")
            check(f"// AMC boundary validation: {mode}" in cpp_val, f"C++ records validation={mode}")

        # The validation policy is a contract-level codegen change, not a
        # machine-ABI break: diff reports it, compatibility does not.
        r = run([str(amc), "diff", "val_none.abix", "val_boundary.abix"], work)
        check(r.returncode == 1, "amc diff reports validation drift")
        check("validation_changed" in r.stdout, "amc diff emits validation_changed")
        r = run([str(amc), "compatibility", "val_none.abix", "val_boundary.abix"], work)
        check(r.returncode == 0, "amc compatibility accepts a validation-policy change", f"rc={r.returncode}")

        r = run([str(dump), "adapt.abix", "--json", "adapt.json"], work)
        if not check(r.returncode == 0, "amc-dump adapt JSON", r.stderr[-300:]):
            return 1
        artifact = json.loads((work / "adapt.json").read_text(encoding="utf-8"))
        typed = [t for t in artifact["types"] if t["name"] == "abix_text_gbk"]
        check(len(typed) == 1, "encoding = gbk desugars to abix_text_gbk")
        if typed:
            check(typed[0].get("string_encoding") == 7, "artifact records string_encoding = 7")
        check(artifact["artifact"]["format_version"] == 400000, "artifact format is 0.4.0")

        for lang in ("rust", "cpp", "zig"):
            out = work / f"gen_{lang}"
            out.mkdir()
            r = run([str(amc), "generate", "typed.abix", "-l", lang, "-o", str(out)], work)
            if not check(r.returncode == 0, f"generate {lang}", r.stderr[-500:]):
                return 1
        cpp_out = work / "gen_cpp_adapt"
        cpp_out.mkdir()
        r = run([str(amc), "generate", "adapt.abix", "-l", "cpp", "-o", str(cpp_out)], work)
        if not check(r.returncode == 0, "generate cpp adapt", r.stderr[-500:]):
            return 1

        rust = (work / "gen_rust" / "amc_generated.rs").read_text(encoding="utf-8")
        check("pub fn dyn_gbk_len(text: &[u8])" in rust, "Rust gbk -> &[u8]")
        check("pub fn dyn_gbk_len(text: &str)" not in rust, "Rust gbk never becomes &str")
        check("pub fn dyn_utf8_len(text: &str)" in rust, "Rust utf8 -> &str")
        check("pub fn dyn_utf16_len(text: &[u16])" in rust, "Rust utf16le -> &[u16]")
        check("encoding: 7, flags: 0" in rust, "Rust safe facade writes the gbk tag")

        cpp = (work / "gen_cpp" / "amc_generated.hpp").read_text(encoding="utf-8")
        check("#include <SKL/ABIX/STD/String.h>" in cpp, "C++ header includes the STD string header")
        check("// abix_text_gbk: string encoding 7 (gbk)" in cpp, "C++ header documents the typed encoding")
        cpp_adapt = (work / "gen_cpp_adapt" / "amc_generated.hpp").read_text(encoding="utf-8")
        check("/* encoding: gbk */" in cpp_adapt, "C++ adapted method carries the gbk comment")
        check("abix_text_gbk /* encoding: gbk */" in cpp_adapt, "C++ adapted method uses the typed view")

        zig = (work / "gen_zig" / "amc_generated.zig").read_text(encoding="utf-8")
        check(
            "pub fn abix_text_gbk_slice(value: abix_text_gbk) []const u8" in zig, "Zig exposes a gbk []const u8 slice"
        )
        check("string encoding 7 (gbk)" in zig, "Zig record documents the encoding")

        cxx = shutil.which(os.environ.get("CXX", "c++"))
        if cxx:
            (work / "consumer.cpp").write_text(
                '#include "typed.hpp"\n#include "gen_cpp/amc_generated.hpp"\nint main() { return 0; }\n',
                encoding="utf-8",
            )
            r = run(
                [
                    cxx,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(abix / "include"),
                    "-I",
                    str(work),
                    "-c",
                    "consumer.cpp",
                    "-o",
                    "consumer.o",
                ],
                work,
            )
            check(r.returncode == 0, "generated C++ projection compiles", r.stderr[-800:])

            (work / "consumer_adapt.cpp").write_text(
                '#include "adapt.hpp"\n#include "gen_cpp_adapt/amc_generated.hpp"\nint main() { return 0; }\n',
                encoding="utf-8",
            )
            r = run(
                [
                    cxx,
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(abix / "include"),
                    "-I",
                    str(work),
                    "-c",
                    "consumer_adapt.cpp",
                    "-o",
                    "consumer_adapt.o",
                ],
                work,
            )
            check(r.returncode == 0, "generated adapted C++ projection compiles", r.stderr[-800:])

            for mode in ("none", "boundary", "debug"):
                r = run(
                    [
                        cxx,
                        "-std=c++17",
                        "-Wall",
                        "-Wextra",
                        "-Werror",
                        "-I",
                        str(abix / "include"),
                        "-I",
                        str(abix / "MICS" / "include"),
                        "-I",
                        str(abix / "MICS" / "HLMD"),
                        "-I",
                        str(work),
                        "-c",
                        f"val_{mode}.thunks.cpp",
                        "-o",
                        f"val_{mode}.thunks.o",
                    ],
                    work,
                )
                check(r.returncode == 0, f"generated thunk compiles with validation={mode}", r.stderr[-800:])

        rustc = shutil.which("rustc")
        if rustc:
            r = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    "--crate-type",
                    "lib",
                    "gen_rust/amc_generated.rs",
                    "-o",
                    "libstring_encoding.rlib",
                ],
                work,
            )
            check(r.returncode == 0, "generated Rust projection compiles", r.stderr[-800:])

        zigc = shutil.which("zig")
        if zigc:
            r = run([zigc, "build-obj", "gen_zig/amc_generated.zig", "-fno-emit-bin"], work)
            check(r.returncode == 0, "generated Zig projection compiles", r.stderr[-800:])

        print(f"\n=== string encoding: {PASSED} passed, {FAILED} failed ===")
        return 0 if FAILED == 0 else 1
    finally:
        if os.environ.get("KEEP_ARTIFACTS") != "1":
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
