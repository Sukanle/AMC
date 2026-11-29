#!/usr/bin/env python3
"""`amc-rust` provider conformance run.

Usage:
    conformance_test.py <amc_bin_dir> [source_root]

The generic provider-contract steps live in `conformance/provider_harness.py`;
this file only declares the Rust provider's fixture and expected ABI facts.
"""

import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.normpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "conformance")))

from provider_harness import ProviderCase, ProviderConformance


def rust_compile(tool: str, projection: str, out_dir: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [tool, "--edition", "2021", "--crate-type=lib", "--emit=metadata",
         "--out-dir", out_dir, projection],
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )


def make_case(source_root: str) -> ProviderCase:
    fixtures = os.path.join(source_root, "tests", "fixtures")
    if not os.path.isdir(fixtures):
        fixtures = os.path.join(source_root, "AMC", "tests", "fixtures")
    return ProviderCase(
        language="rust",
        config=os.path.join(fixtures, "rust", "demo", "rust_demo.abic.toml"),
        artifact_name="rust_demo.abix",
        expected_functions=5,
        layout_checks=[
            ("RustRect", "RustRect::origin offset = 0", ["origin", "offset=0"]),
            ("RustRect", "RustRect::width offset = 8", ["width", "offset=8"]),
            ("RustRect", "RustRect::height offset = 16", ["height", "offset=16"]),
            ("RustBuffer", "RustBuffer::data offset = 0", ["data", "offset=0"]),
            ("RustBuffer", "RustBuffer::len follows the target pointer width",
             ["len", "offset=8"]),
            ("RustIntPtrs", "RustIntPtrs::signed offset = 0", ["signed", "offset=0"]),
            ("RustIntPtrs", "RustIntPtrs::unsigned follows the target pointer width",
             ["unsigned", "offset=8"]),
            ("RustArray", "RustArray uses C field alignment", ["size=8", "align=2"]),
            ("RustArray", "RustArray::values offset = 2", ["values", "offset=2"]),
            ("RustTransparent", "repr(transparent) matches its field", ["size=4", "align=4"]),
            ("RustTransparent", "RustTransparent::code offset = 0", ["code", "offset=0"]),
            ("RustHandle", "RustHandle is a target-sized alias", ["size=8", "align=8"]),
            ("RustSmallColor", "repr(u8) enum is one byte", ["size=1", "align=1"]),
            ("RustAligned", "repr(C, align(16)) overrides the alignment",
             ["size=16", "align=16"]),
        ],
        projection_name="amc_generated.rs",
        projection_checks=[
            ("projection uses repr(C)", ["#[repr(C)]"]),
            ("C int projects to core::ffi::c_int", ["core::ffi::c_int"]),
            ("C double projects to core::ffi::c_double", ["core::ffi::c_double"]),
            ("projection emits offset assertions", ["offset_of!(RustRect, width)"]),
            ("pointer-sized aliases keep isize", ["pub signed: isize"]),
            ("pointer-sized aliases keep usize", ["pub unsigned: usize"]),
            ("projection embeds the ABIX metadata region", ["AMC_METADATA_REGION"]),
            ("raw FFI declarations are isolated", ["pub mod raw", "unsafe extern \"C\""]),
            ("unsafe calls go through one macro", ["macro_rules! amc_ffi", "unsafe { raw::"]),
            ("value-only functions get safe wrappers", ["pub fn rust_make_rect("]),
            ("pointer functions stay unsafe", ["pub unsafe fn rust_rect_area("]),
        ],
        compile_tool="rustc",
        compile=rust_compile,
    )


def export_name_probe(bin_dir: str, source_root: str) -> int:
    """A Rust provider exported under a different name must record that symbol."""
    amc = os.path.join(bin_dir, "amc" + (".exe" if os.name == "nt" else ""))
    if not os.path.isfile(amc):
        print("  [FAIL] amc binary is missing", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory(prefix="amc-rust-export.") as work:
        source = os.path.join(work, "lib.rs")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write(
                '#[no_mangle]\n'
                '#[export_name = "real_symbol"]\n'
                'pub extern "C" fn source_name(x: i32) -> i32 { x + 1 }\n'
            )
        config = os.path.join(work, "fixture.abic.toml")
        with open(config, "w", encoding="utf-8") as handle:
            handle.write(
                '[package]\nname = "export_probe"\nversion = "1"\n\n'
                '[[import]]\nlanguage = "rust"\nfiles = ["lib.rs"]\nsymbols = ["source_name"]\n\n'
                '[target]\narch = 0\nos = 0\nabi = 1\npointer_bits = 64\n\n'
                '[[export]]\noutput = "export_probe.abix"\n'
            )
        built = subprocess.run(
            [amc, "build", "-c", config, "-B", work],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
        )
        artifact = os.path.join(work, "export_probe.abix")
        if built.returncode != 0 or not os.path.isfile(artifact):
            print("  [FAIL] Rust export_name fixture did not build", file=sys.stderr)
            print((built.stdout + built.stderr)[-800:], file=sys.stderr)
            return 1
        queried = subprocess.run(
            [amc, "query", artifact, "--function=source_name", "--format=json"],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
        )
        try:
            document = json.loads(queried.stdout)
            symbol = document["matches"][0]["symbol"]
        except (ValueError, KeyError, IndexError):
            print("  [FAIL] amc query did not expose the recorded symbol", file=sys.stderr)
            print((queried.stdout + queried.stderr)[-800:], file=sys.stderr)
            return 1
        if symbol == "real_symbol":
            print("  [PASS] Rust #[export_name] is recorded as Function.symbol")
            return 0
        print(f"  [FAIL] Rust #[export_name] was recorded as {symbol!r}", file=sys.stderr)
        return 1


def main() -> int:
    if "--keep-artifacts" in sys.argv:
        os.environ["KEEP_ARTIFACTS"] = "1"
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    if not argv:
        print(__doc__)
        return 2
    bin_dir = argv[0]
    source_root = argv[1] if len(argv) > 1 else os.path.normpath(
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", ".."))
    status = ProviderConformance(bin_dir, make_case(source_root)).run_all()
    if status != 0:
        return status
    return export_name_probe(bin_dir, source_root)


if __name__ == "__main__":
    sys.exit(main())
