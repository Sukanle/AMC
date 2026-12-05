#!/usr/bin/env python3
"""Fail-closed frontend test: unsupported constructs must stop `amc build`.

Usage:
    fail_closed_test.py <amc_bin_dir>

The C++ frontend used to skip constructs it could not model (unions, packed
records, anonymous members, flexible arrays) and still write a `.abix`. That is
the dangerous case for an ABI tool: the artifact and its generated checks are
green while the native layout is not described. The frontend now reports every
skipped declaration with file/line/column + reason and refuses to write the
artifact unless the construct is named by an explicit `[[ignore]]`.
"""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

CONFIG = """[package]
name = "fail_closed"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["{header}"]
symbols = {symbols}

[[export]]
output = "out.abix"
{extra}
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: fail_closed_test.py <amc_bin_dir>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    if not amc.is_file():
        print(f"  [FAIL] amc not found at {amc}", file=sys.stderr)
        return 1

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

    def build(root, name, header_text, symbols, extra=""):
        header = root / f"{name}.hpp"
        header.write_text(header_text, encoding="utf-8")
        config = root / f"{name}.abic.toml"
        config.write_text(
            CONFIG.format(header=header.name, symbols="[" + ", ".join(f'"{s}"' for s in symbols) + "]", extra=extra),
            encoding="utf-8",
        )
        built = subprocess.run(
            [str(amc), "build", "-c", str(config), "-B", str(root / "out")],
            capture_output=True,
            text=True,
        )
        return header, config, built

    with tempfile.TemporaryDirectory(prefix="amc_fail_closed_") as temporary:
        root = Path(temporary)

        union = root / "union"
        union.mkdir()
        header, config, result = build(
            union, "union", "union Value { int i; float f; };\nint value_touch(Value *);\n", ["Value", "value_touch"]
        )
        check(result.returncode != 0, "a union in the declared surface fails the build", result.stderr)
        check(f"{header.as_posix()}:1:" in result.stderr, "the union diagnostic carries file:line")
        check("union layout is not modelled" in result.stderr, "the union diagnostic carries a reason")
        check(not (union / "out" / "out.abix").is_file(), "no artifact is written for a fatal union")

        packed = root / "packed"
        packed.mkdir()
        header, config, result = build(
            packed,
            "packed",
            "struct __attribute__((packed)) Packed { char c; int i; };\nint packed_touch(Packed *);\n",
            ["Packed", "packed_touch"],
        )
        check(result.returncode != 0, "a packed record in the declared surface fails the build", result.stderr)
        check("packed record layout is not modelled" in result.stderr, "the packed diagnostic carries a reason")

        anonymous = root / "anonymous"
        anonymous.mkdir()
        header, config, result = build(
            anonymous,
            "anonymous",
            "struct Anon { union { int a; float b; }; int tail; };\nint anon_touch(Anon *);\n",
            ["Anon", "anon_touch"],
        )
        check(result.returncode != 0, "an anonymous union member fails the build", result.stderr)
        check("Anon::(anonymous)" in result.stderr, "the anonymous member is named in the diagnostic")

        ignored = root / "ignored"
        ignored.mkdir()
        header, config, result = build(
            ignored,
            "ignored",
            "union Value { int i; float f; };\nint value_touch(Value *);\n",
            ["Value", "value_touch"],
            extra='\n[[ignore]]\ndeclaration = "Value"\nreason = "layout only fixture"\n',
        )
        check(result.returncode == 0, "an explicit [[ignore]] accepts the construct", result.stderr)
        check((ignored / "out" / "out.abix").is_file(), "the ignored build writes the artifact")

        prefixed = root / "prefixed"
        prefixed.mkdir()
        header, config, result = build(
            prefixed,
            "prefixed",
            "struct Anon { union { int a; float b; }; int tail; };\nint anon_touch(Anon *);\n",
            ["Anon", "anon_touch"],
            extra='\n[[ignore]]\ndeclaration = "Anon"\nreason = "the record covers its members"\n',
        )
        check(result.returncode == 0, "an [[ignore]] on the record also covers its members", result.stderr)

        unmatched = root / "unmatched"
        unmatched.mkdir()
        header, config, result = build(
            unmatched,
            "unmatched",
            "union Value { int i; float f; };\nint value_touch(Value *);\n",
            ["Value", "value_touch"],
            extra='\n[[ignore]]\ndeclaration = "NoSuchType"\n',
        )
        check(result.returncode != 0, "an unmatched [[ignore]] does not silence a real failure", result.stderr)
        check("matched no unsupported construct" in result.stderr, "an unmatched [[ignore]] is reported")

        cached = root / "cached"
        cached.mkdir()
        cache_dir = cached / "cache"
        cache_extra = (
            f'\n[cache]\ndir = "{cache_dir.as_posix()}"\n\n[[ignore]]\ndeclaration = "Value"\nreason = "first pass"\n'
        )
        header, config, result = build(
            cached,
            "cached",
            "union Value { int i; float f; };\nint value_touch(Value *);\n",
            ["Value", "value_touch"],
            extra=cache_extra,
        )
        check(result.returncode == 0, "the cached fixture builds with the acknowledgement", result.stderr)
        config.write_text(
            config.read_text(encoding="utf-8").replace(
                '\n[[ignore]]\ndeclaration = "Value"\nreason = "first pass"\n', ""
            ),
            encoding="utf-8",
        )
        result = subprocess.run(
            [str(amc), "build", "-c", str(config), "-B", str(cached / "out")],
            capture_output=True,
            text=True,
        )
        check(result.returncode != 0, "removing [[ignore]] invalidates the cached artifact", result.stderr)

        scoped = root / "scoped"
        scoped.mkdir()
        header, config, result = build(
            scoped,
            "scoped",
            "template <typename T> union Box { T a; int b; };\nint box_touch(Box<int> *);\n",
            ["box_touch"],
        )
        check(result.returncode == 0, "non-projectable template records stay opaque instead of failing", result.stderr)

        # An explicit symbol is a contract: a typo must fail instead of
        # silently shrinking the artifact to the entries that did resolve.
        typo = root / "typo"
        typo.mkdir()
        header, config, result = build(
            typo,
            "typo",
            "int visible_fn(int);\n",
            ["visible_fn", "typo_not_here"],
        )
        check(result.returncode != 0, "a misspelled import symbol fails the build", result.stderr)
        check("typo_not_here" in result.stderr, "the misspelled symbol is named in the diagnostic")
        check("not found in the imported files" in result.stderr, "the diagnostic states the symbol was not found")
        check(not (typo / "out" / "out.abix").is_file(), "no artifact is written for a misspelled symbol")

        export_typo = root / "export_typo"
        export_typo.mkdir()
        header, config, result = build(
            export_typo,
            "export_typo",
            "int visible_fn(int);\n",
            ["visible_fn"],
            extra='\nsymbols = ["visible_fn", "typo_not_here"]\n',
        )
        check(result.returncode != 0, "a misspelled [[export]].symbols entry fails the build", result.stderr)
        check("typo_not_here" in result.stderr, "the export projection names the misspelled symbol")
        check(not (export_typo / "out" / "out.abix").is_file(), "no artifact is written for a misspelled export symbol")

        cached_symbols = root / "cached_symbols"
        cached_symbols.mkdir()
        symbols_cache = cached_symbols / "cache"
        header, config, result = build(
            cached_symbols,
            "cached_symbols",
            "int visible_fn(int);\nint hidden_fn(int);\n",
            ["visible_fn"],
            extra=f'\n[cache]\ndir = "{symbols_cache.as_posix()}"\n',
        )
        check(result.returncode == 0, "the symbol cache fixture builds", result.stderr)
        config.write_text(
            config.read_text(encoding="utf-8").replace('["visible_fn"]', '["visible_fn", "hidden_fn"]'),
            encoding="utf-8",
        )
        result = subprocess.run(
            [str(amc), "build", "-c", str(config), "-B", str(cached_symbols / "out")],
            capture_output=True,
            text=True,
        )
        check(result.returncode == 0, "changing symbols does not reuse the old frontend artifact", result.stderr)
        inspect = subprocess.run(
            [str(amc), "inspect", str(cached_symbols / "out" / "out.abix")],
            capture_output=True,
            text=True,
        )
        check("functions=2" in inspect.stdout, "the rebuilt artifact contains both selected functions", inspect.stdout)

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
