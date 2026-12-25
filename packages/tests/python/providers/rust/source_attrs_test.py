#!/usr/bin/env python3
"""Rust source attribute markers test.

Usage:
    source_attrs_test.py <amc_bin_dir> [source_root]

Builds a Rust fixture using `#[amc(expose)]` / `#[abix(expose, name = "...")]`
for automatic selection and ABI entry naming, checks the generated wrapper and
`.abix.meta` provenance, compiles the fixture plus its generated `bridge.rs`
with the `amc-rust-macros` proc-macro crate, and calls the exported symbols through
ctypes. Negative cases verify malformed attributes fail closed.
"""

import ctypes
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def module_path(work, name):
    if sys.platform == "darwin":
        return os.path.join(work, "lib" + name + ".dylib")
    if sys.platform == "win32":
        return os.path.join(work, name + ".dll")
    return os.path.join(work, "lib" + name + ".so")


def proc_macro_path(work):
    if sys.platform == "darwin":
        return os.path.join(work, "libamc_macros.dylib")
    if sys.platform == "win32":
        return os.path.join(work, "amc_macros.dll")
    return os.path.join(work, "libamc_macros.so")


def config_sources(path):
    if not os.path.isfile(path):
        return []
    entries = []
    current = None
    for raw in open(path, encoding="utf-8").read().splitlines():
        line = raw.strip()
        if line == "[[config_source]]":
            current = {}
            entries.append(current)
            continue
        if not line or line.startswith("["):
            current = None
            continue
        if current is not None and "=" in line:
            key, value = line.split("=", 1)
            value = value.strip()
            if value.startswith('"') and value.endswith('"'):
                value = value[1:-1]
            current[key.strip()] = value
    return entries


def find_source(entries, table, identity, origin, attribute=None, value=None):
    for entry in entries:
        if entry.get("table") != table or entry.get("identity") != identity:
            continue
        if entry.get("origin") != origin:
            continue
        if attribute is not None and entry.get("attribute") != attribute:
            continue
        if value is not None and entry.get("value") != value:
            continue
        return entry
    return None


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: source_attrs_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve() if len(argv) > 1 else bin_dir.parent.parent
    fixtures = source_root / "packages" / "tests" / "python" / "fixtures"
    if not fixtures.is_dir():
        fixtures = source_root / "AMC" / "packages" / "tests" / "python" / "fixtures"
    amc = bin_dir / exe("amc")
    rustc = shutil.which("rustc")
    if not rustc:
        print("  [SKIP] rustc is required for the Rust source attributes test")
        return 0

    work = tempfile.mkdtemp(prefix="amc-rust-attrs.")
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

    def output(r):
        return (r.stdout or "") + (r.stderr or "")

    def write_case(name, source, config=None):
        case = os.path.join(work, name)
        os.makedirs(case, exist_ok=True)
        open(os.path.join(case, name + ".rs"), "w", encoding="utf-8").write(source)
        if config is None:
            config = (
                "[package]\n"
                f'name = "{name}"\n'
                'version = "0.1"\n'
                "\n"
                "[[expose]]\n"
                'language = "rust"\n'
                f'files = ["{name}.rs"]\n'
                "\n"
                f'output = "{name}.abix"\n'
            )
        open(os.path.join(case, name + ".abic.toml"), "w", encoding="utf-8").write(config)
        return case

    try:
        fixture_dir = fixtures / "rust" / "attrs"
        for name in ("rust_attrs.rs", "rust_attrs.abic.toml"):
            shutil.copyfile(fixture_dir / name, os.path.join(work, name))
        config = os.path.join(work, "rust_attrs.abic.toml")
        out = os.path.join(work, "out")
        artifact = os.path.join(out, "rust_attrs.abix")

        r = run([str(amc), "build", "-c", config, "-B", out])
        if not check(
            r.returncode == 0 and os.path.isfile(artifact),
            "Rust source attributes build without TOML exposes/symbols",
            output(r)[-500:],
        ):
            return 1

        bridge = os.path.join(work, "generated", "abix", "bridge.rs")
        text = open(bridge, encoding="utf-8").read() if os.path.isfile(bridge) else ""
        check(os.path.isfile(bridge), "omitting [thunks] writes generated/abix/bridge.rs")
        check(
            '#[export_name = "rust_attrs_add"]' in text
            and 'pub extern "C" fn __amc_export_rust_attrs_add(p0: i32, p1: i32) -> i32' in text,
            "a #[amc(expose)] function gets a generated C ABI wrapper",
        )
        check(
            '#[export_name = "rust_attrs_renamed"]' in text and "crate::rust_attrs_scale(p0)" in text,
            "#[abix(expose, name = ...)] sets the exported wrapper symbol",
        )
        check("toml_add" not in text, "a source marker overrides the conflicting TOML rust.expose entry")
        check("unsafe { crate::rust_attrs_unsafe(p0) }" in text, "an unsafe marked function wraps in unsafe")
        check(
            '#[export_name = "rust_attrs_point_sum"]' in text and "p0: RustAttrsPoint" in text,
            "a marked function taking a marked repr(C) record is wrapped",
        )
        check(
            '#[export_name = "rust_attrs_only_toml_exported"]' in text,
            "an unmarked function still uses the TOML rust.expose entry",
        )
        check(
            "pub const AMC_EXPECTED_TYPES: &[AmcTypeLayout]" in text
            and "pub const AMC_REFLECTED_TYPES: &[AmcTypeLayout]" in text
            and "pub const AMC_FUNCTIONS: &[AmcFunctionMetadata]" in text
            and 'name: "rust_attrs_add", symbol: "rust_attrs_add", param_count: 2, return_type: "i32"' in text,
            "bridge.rs contains the source-attribute type/function metadata tables",
        )
        check(
            "const _: () = assert!(core::mem::size_of::<crate::RustAttrsPoint>() == 8," in text
            and "core::mem::offset_of!(crate::RustAttrsPoint, x) == 0" in text
            and "AMC layout mismatch: RustAttrsPoint.size" in text,
            "bridge.rs emits per-type size/align/offset layout assertions from the .abix facts",
        )

        r = run([str(amc), "query", artifact, "--function", "rust_attrs_add"])
        check(r.returncode == 0 and "functions matches=1" in r.stdout, "the marked wrapper is in the artifact")
        r = run([str(amc), "query", artifact, "--function", "toml_add"])
        check("functions matches=0" in output(r), "the overridden TOML symbol is absent", output(r)[-300:])
        r = run([str(amc), "query", artifact, "--type", "RustAttrsPoint"])
        check(
            r.returncode == 0 and "types matches=1" in r.stdout and "fields=2" in r.stdout,
            "a #[amc(expose)] struct is selected without [[expose]].symbols",
            output(r)[-400:],
        )
        r = run([str(amc), "query", artifact, "--function", "rust_attrs_renamed"])
        check(r.returncode == 0 and "functions matches=1" in r.stdout, "the renamed entry name is recorded")

        sources = config_sources(os.path.join(out, "rust_attrs.abix.meta"))
        check(
            find_source(sources, "rust.bring", "rust_attrs_add", "source", attribute="amc(expose)") is not None
            and find_source(
                sources,
                "rust.bring",
                "rust_attrs_scale",
                "source",
                attribute="abix(expose)",
                value="rust_attrs_renamed",
            )
            is not None,
            ".abix.meta records source provenance for Rust source attributes",
            repr(sources)[-600:],
        )
        check(
            find_source(sources, "rust.bring", "rust_attrs_only_toml", "toml") is not None
            and find_source(sources, "rust.bring", "rust_attrs_add", "toml") is None,
            "overridden TOML entries are recorded as source, untouched entries as toml",
            repr(sources)[-600:],
        )
        check(
            find_source(sources, "expose", "RustAttrsPoint", "source", attribute="amc(expose)") is not None,
            ".abix.meta records the source-selected record as an expose source entry",
            repr(sources)[-600:],
        )
        check(
            all(
                find_source(sources, table, identity, "source", attribute=attribute) is not None
                for table, identity, attribute in (
                    ("owned", "RustAttrsOwned", "abix(owned)"),
                    ("contract", "rust_attrs_owned_make", "abix(contract)"),
                    ("interface", "RustAttrsShape", "abix(interface)"),
                    ("implements", "RustAttrsSquare#RustAttrsShape", "abix(implements)"),
                    ("error-set", "RustAttrsIoSet", "abix(error-set)"),
                    ("error", "rust_attrs_compute", "abix(error)"),
                )
            ),
            ".abix.meta records source provenance for every Rust #[abix(...)] contract attribute",
            repr(sources)[-800:],
        )
        check(
            find_source(sources, "owned", "RustAttrsOwned", "toml") is None
            and find_source(sources, "interface", "RustAttrsShape", "toml") is None
            and find_source(sources, "error", "rust_attrs_compute", "toml") is None,
            "Rust #[abix(...)] attributes override conflicting TOML contract entries",
            repr(sources)[-600:],
        )
        gen_dir = os.path.join(work, "gen")
        r = run([str(amc), "generate", "-l", "rust", artifact, "-o", gen_dir])
        if check(r.returncode == 0, "the Rust projection of source contracts generates", output(r)[-500:]):
            generated = open(os.path.join(gen_dir, "amc_generated.rs"), encoding="utf-8").read()
            check(
                "pub struct OwnedRustAttrsOwned" in generated and "impl Drop for OwnedRustAttrsOwned" in generated,
                "a source #[abix(owned)] produces the RAII owner wrapper",
            )
            check(
                "pub struct RustAttrsShapeProxy" in generated,
                "source #[abix(interface)] + #[abix(implements)] produce the interface proxy",
            )
            check(
                "pub struct RustAttrsIoSet" in generated and "impl core::error::Error for RustAttrsIoSet" in generated,
                "source #[abix(error-set)] + #[abix(error)] produce the typed error wrapper",
            )

        macro_src = source_root / "tools" / "amc-rust-macros" / "src" / "lib.rs"
        macro_lib = proc_macro_path(work)
        r = run(
            [
                rustc,
                "--edition",
                "2021",
                "--crate-type",
                "proc-macro",
                "--crate-name",
                "amc_macros",
                str(macro_src),
                "-o",
                macro_lib,
            ]
        )
        if check(r.returncode == 0, "the amc-rust-macros proc-macro crate compiles with rustc", output(r)[-400:]):
            lib_rs = os.path.join(work, "lib.rs")
            open(lib_rs, "w", encoding="utf-8").write(
                'include!("rust_attrs.rs");\ninclude!("generated/abix/bridge.rs");\n'
            )
            library = module_path(work, "rust_attrs")
            r = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    "--crate-type",
                    "cdylib",
                    "--extern",
                    "amc_macros=" + macro_lib,
                    lib_rs,
                    "-o",
                    library,
                ]
            )
            if check(r.returncode == 0, "the fixture and generated bridge.rs compile with rustc", output(r)[-500:]):
                lib = ctypes.CDLL(library)
                lib.rust_attrs_add.argtypes = [ctypes.c_int32, ctypes.c_int32]
                lib.rust_attrs_add.restype = ctypes.c_int32
                check(lib.rust_attrs_add(2, 3) == 5, "the marked function wrapper runs")

                lib.rust_attrs_renamed.argtypes = [ctypes.c_int32]
                lib.rust_attrs_renamed.restype = ctypes.c_int32
                check(lib.rust_attrs_renamed(6) == 12, "the #[abix(expose, name = ...)] wrapper runs")

                lib.rust_attrs_unsafe.argtypes = [ctypes.c_int32]
                lib.rust_attrs_unsafe.restype = ctypes.c_int32
                check(lib.rust_attrs_unsafe(9) == 9, "the unsafe marked function wrapper runs")

                lib.rust_attrs_only_toml_exported.argtypes = [ctypes.c_int32]
                lib.rust_attrs_only_toml_exported.restype = ctypes.c_int32
                check(lib.rust_attrs_only_toml_exported(10) == 11, "the TOML-only wrapper still runs")

                class Point(ctypes.Structure):
                    _fields_ = [("x", ctypes.c_int32), ("y", ctypes.c_int32)]

                lib.rust_attrs_point_sum.argtypes = [Point]
                lib.rust_attrs_point_sum.restype = ctypes.c_int32
                check(
                    lib.rust_attrs_point_sum(Point(4, 5)) == 9,
                    "the proc-macro adds #[repr(C)] so the marked record crosses the C ABI",
                )

            # Layout drift: the bridge embeds the `.abix` layout facts. Changing
            # the Rust struct after generation must fail the crate compile.
            drift_dir = os.path.join(work, "drift")
            os.makedirs(drift_dir, exist_ok=True)
            source_text = open(os.path.join(work, "rust_attrs.rs"), encoding="utf-8").read()
            drifted = source_text.replace(
                "pub struct RustAttrsShape {\n    pub side: i32,\n}",
                "pub struct RustAttrsShape {\n    pub side: i64,\n}",
                1,
            )
            if drifted == source_text:
                drifted = source_text.replace("pub x: i32,", "pub x: i64,", 1)
            open(os.path.join(drift_dir, "rust_attrs.rs"), "w", encoding="utf-8").write(drifted)
            shutil.copyfile(bridge, os.path.join(drift_dir, "bridge.rs"))
            drift_lib = os.path.join(drift_dir, "lib.rs")
            open(drift_lib, "w", encoding="utf-8").write('include!("rust_attrs.rs");\ninclude!("bridge.rs");\n')
            r = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    "--crate-type",
                    "lib",
                    "--extern",
                    "amc_macros=" + macro_lib,
                    drift_lib,
                    "-o",
                    os.path.join(drift_dir, "libdrift.rlib"),
                ]
            )
            check(
                r.returncode != 0 and "AMC layout mismatch" in output(r),
                "Rust layout drift between the source and the .abix fails compilation",
                output(r)[-800:],
            )

        # Complex type lowering stays explicit: a source-marked function with a
        # container needs a declared [[adapt]]/[[contract]] contract.
        complex_bad = write_case(
            "complex_bad",
            "use amc_macros::amc;\n#[amc(expose)]\npub fn bad(value: String) -> usize { value.len() }\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(complex_bad, "complex_bad.abic.toml"),
                "-B",
                os.path.join(complex_bad, "out"),
            ]
        )
        check(
            r.returncode != 0 and "add an explicit [[contract]]" in output(r),
            "a source-marked container type without a declared lowering fails closed",
            output(r)[-500:],
        )

        complex_ok = write_case(
            "complex_ok",
            "use amc_macros::amc;\n"
            "#[amc(expose)]\n"
            "pub fn str_len(value: &str) -> usize { value.len() }\n"
            "#[amc(expose)]\n"
            "pub fn vec_sum(value: Vec<i32>) -> i32 { value.iter().sum() }\n",
            "[package]\n"
            'name = "complex_ok"\n'
            'version = "0.1"\n'
            "[[expose]]\n"
            'output = "complex_ok.abix"\n'
            'language = "rust"\n'
            'files = ["complex_ok.rs"]\n'
            "[[adapt]]\n"
            'native = "&str"\n'
            'target = "abix_str8"\n'
            "[[adapt]]\n"
            'native = "Vec"\n'
            'target = "abix_span_i32"\n'
            'element = "i32"\n',
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(complex_ok, "complex_ok.abic.toml"),
                "-B",
                os.path.join(complex_ok, "out"),
            ]
        )
        complex_bridge = os.path.join(complex_ok, "generated", "abix", "bridge.rs")
        if check(
            r.returncode == 0 and os.path.isfile(complex_bridge),
            "source-marked &str/Vec functions lower through explicit [[adapt]] contracts",
            output(r)[-700:],
        ):
            complex_text = open(complex_bridge, encoding="utf-8").read()
            check(
                'pub extern "C" fn __amc_export_str_len(p0: abix_str8)' in complex_text
                and 'pub extern "C" fn __amc_export_vec_sum(p0: abix_span_i32)' in complex_text,
                "the generated bridge marshals ABIX-STD string/span views for source-marked functions",
            )

        # Negative cases: malformed source attributes fail closed with location.
        bad_name = write_case(
            "bad_name",
            "use amc_macros::{abix, amc};\n"
            "\n"
            "#[amc(expose)]\n"
            '#[abix(expose, name = "bad-name")]\n'
            "pub fn bad_name_fn(value: i32) -> i32 { value }\n",
        )
        r = run(
            [str(amc), "build", "-c", os.path.join(bad_name, "bad_name.abic.toml"), "-B", os.path.join(bad_name, "out")]
        )
        check(
            r.returncode != 0
            and "#[abix(expose)] `name` must be a C identifier: bad-name" in output(r)
            and "bad_name.rs:4:" in output(r),
            "a malformed #[abix(expose)] entry name fails closed with a source location",
            output(r)[-400:],
        )

        duplicate = write_case(
            "duplicate",
            "use amc_macros::abix;\n"
            '#[abix(expose, name = "same_symbol")]\n'
            "pub fn first(value: i32) -> i32 { value }\n"
            '#[abix(expose, name = "same_symbol")]\n'
            "pub fn second(value: i32) -> i32 { value + 1 }\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(duplicate, "duplicate.abic.toml"),
                "-B",
                os.path.join(duplicate, "out"),
            ]
        )
        check(
            r.returncode != 0 and "entry name `same_symbol` is used by both" in output(r),
            "two functions sharing a #[abix(expose)] name fail closed",
            output(r)[-400:],
        )

        record_name = write_case(
            "record_name",
            "use amc_macros::{abix, amc};\n#[amc(expose)]\n#[abix(expose)]\npub struct BadRecord { pub x: i32 }\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(record_name, "record_name.abic.toml"),
                "-B",
                os.path.join(record_name, "out"),
            ]
        )
        check(
            r.returncode != 0 and "#[abix(expose)] is only supported on free functions" in output(r),
            "#[abix(expose)] on a Rust record fails closed",
            output(r)[-400:],
        )

        amc_args = write_case(
            "amc_args",
            'use amc_macros::amc;\n#[amc(expose, as = "renamed")]\npub fn amc_args_fn(value: i32) -> i32 { value }\n',
        )
        r = run(
            [str(amc), "build", "-c", os.path.join(amc_args, "amc_args.abic.toml"), "-B", os.path.join(amc_args, "out")]
        )
        check(
            r.returncode != 0 and "#[amc(expose)] takes no arguments" in output(r),
            "#[amc(expose, ...)] arguments fail closed; naming uses #[abix(expose, name = ...)]",
            output(r)[-400:],
        )

        field_marker = write_case(
            "field_marker",
            "use amc_macros::amc;\n#[repr(C)]\npub struct BadField {\n    #[amc(expose)]\n    pub x: i32,\n}\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(field_marker, "field_marker.abic.toml"),
                "-B",
                os.path.join(field_marker, "out"),
            ]
        )
        check(
            r.returncode != 0 and "is not supported on a struct field" in output(r),
            "a source marker on a Rust field fails closed",
            output(r)[-400:],
        )

        bad_contract_type = write_case(
            "bad_contract_type",
            "use amc_macros::{abix, amc};\n"
            "#[amc(expose)]\n"
            "#[abix(owned, create = 1)]\n"
            "pub struct BadOwned { pub value: i32 }\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(bad_contract_type, "bad_contract_type.abic.toml"),
                "-B",
                os.path.join(bad_contract_type, "out"),
            ]
        )
        check(
            r.returncode != 0
            and "argument `create` must be a string" in output(r)
            and "bad_contract_type.rs:3:1:" in output(r),
            "a contract attribute with a mistyped argument fails closed with a source location",
            output(r)[-500:],
        )

        bad_contract_arg = write_case(
            "bad_contract_arg",
            "use amc_macros::{abix, amc};\n"
            "#[amc(expose)]\n"
            '#[abix(owned, bogus = "x")]\n'
            "pub struct BadArg { pub value: i32 }\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(bad_contract_arg, "bad_contract_arg.abic.toml"),
                "-B",
                os.path.join(bad_contract_arg, "out"),
            ]
        )
        check(
            r.returncode != 0
            and "unknown argument `bogus` in [[abix(owned)]]" in output(r)
            and "bad_contract_arg.rs:3:1:" in output(r),
            "a contract attribute with an unknown argument fails closed with a source location",
            output(r)[-500:],
        )

        field_contract = write_case(
            "field_contract",
            "use amc_macros::abix;\n"
            "#[repr(C)]\n"
            "pub struct BadContractField {\n"
            '    #[abix(owned, type = "BadContractField")]\n'
            "    pub x: i32,\n"
            "}\n",
        )
        r = run(
            [
                str(amc),
                "build",
                "-c",
                os.path.join(field_contract, "field_contract.abic.toml"),
                "-B",
                os.path.join(field_contract, "out"),
            ]
        )
        check(
            r.returncode != 0 and "#[abix(owned)] is not supported on a struct field" in output(r),
            "a contract attribute on a Rust struct field fails closed",
            output(r)[-400:],
        )

        if keep:
            print("  kept artifacts in " + work)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)

    print("  %d passed, %d failed" % (passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
