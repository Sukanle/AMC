#!/usr/bin/env python3
"""WASM v0.5.2 guest smoke.

Usage:
    wasm_guest_test.py <amc_bin_dir> [source_root]

Builds the generated Rust guest SDK for `wasm32-unknown-unknown`, then runs it
under Node with a host that implements the three bridge imports. Covers the
canonical encode/decode, the EPCD error mapping, the capability import and the
handle-release import.

Skips when Node, Cargo or the wasm32 target is not available.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_guest_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    node = shutil.which("node")
    if node is None:
        print("  [SKIP] node is not installed")
        return 0
    cargo = shutil.which("cargo")
    if cargo is None:
        print("  [SKIP] cargo is not installed")
        return 0
    rustup = shutil.which("rustup")
    if rustup is None:
        print("  [SKIP] rustup is not installed")
        return 0
    targets = subprocess.run([rustup, "target", "list", "--installed"], capture_output=True, text=True)
    if "wasm32-unknown-unknown" not in targets.stdout:
        print("  [SKIP] wasm32-unknown-unknown is not installed")
        return 0

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-guest-"))
    failures: list[str] = []

    def check(condition: bool, message: str) -> None:
        if condition:
            print(f"  [PASS] {message}")
        else:
            failures.append(message)
            print(f"  [FAIL] {message}")

    def run(arguments: list[object], cwd: Path = work, expect: int | None = 0) -> subprocess.CompletedProcess:
        proc = subprocess.run([str(argument) for argument in arguments], cwd=cwd, capture_output=True, text=True)
        if expect is not None and proc.returncode != expect:
            print(proc.stdout)
            print(proc.stderr)
            raise SystemExit(f"command failed ({proc.returncode}): {arguments}")
        return proc

    try:
        run([amc, "build", "-c", fixtures / "safe.abic.toml", "-B", work])
        abix = next(work.rglob("wasm_safe.abix"))
        out = work / "out"
        run(
            [
                amc,
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                out,
            ]
        )

        guest_dir = out / "guest" / "rust"
        check((guest_dir / "amc_wasm.rs").is_file(), "guest SDK is written")
        check((guest_dir / "Cargo.toml").is_file(), "guest Cargo.toml is written")

        smoke = work / "smoke"
        (smoke / "src").mkdir(parents=True)
        (smoke / "Cargo.toml").write_text(
            "[package]\n"
            'name = "amc_wasm_smoke"\n'
            'version = "0.1.0"\n'
            'edition = "2021"\n\n'
            "[lib]\n"
            'path = "src/lib.rs"\n'
            'crate-type = ["cdylib"]\n'
        )
        lib = (guest_dir / "amc_wasm.rs").read_text()
        lib += """
#[no_mangle]
pub extern "C" fn amc_smoke() -> i32 {
    let mut failures = 0;
    match wasm_add(2, 3) { Ok(5) => {}, _ => failures |= 1 }
    match wasm_make_point(4, 7) { Ok(p) if p.x == 4 && p.y == 7 => {}, _ => failures |= 2 }
    match wasm_add(-1, 0) {
        Err(e) if e.domain == 0x1003000000000001 && e.value == 7 => {},
        _ => failures |= 4,
    }
    if !has_capability("world.read") { failures |= 8; }
    if release_handle(42).is_err() { failures |= 16; }
    failures
}
"""
        (smoke / "src" / "lib.rs").write_text(lib)
        run([cargo, "build", "--target", "wasm32-unknown-unknown", "--quiet"], cwd=smoke)

        wasm = smoke / "target" / "wasm32-unknown-unknown" / "debug" / "amc_wasm_smoke.wasm"
        check(wasm.is_file(), "guest crate builds for wasm32-unknown-unknown")
        if wasm.is_file():
            proc = run([node, source_root / "packages" / "tests" / "python" / "wasm" / "guest_smoke.js", wasm])
            check("guest smoke: ok" in proc.stdout, "guest calls host imports and decodes results")

        # Native counterpart: same semantic table, plain C++ implementation.
        compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if compiler is None:
            print("  [SKIP] native conformance (no C++ compiler)")
        else:
            native = work / ("native_conformance.exe" if sys.platform == "win32" else "native_conformance")
            run(
                [
                    compiler,
                    "-std=c++17",
                    source_root / "packages" / "tests" / "python" / "wasm" / "native_conformance.cpp",
                    "-o",
                    native,
                ]
            )
            proc = run([native], expect=0)
            check(proc.returncode == 0, "native C++ result/error identity matches the guest")

        # Borrowed text: build the string fixture and compile the generated
        # `&str` wrapper. The include roots come from the test environment or
        # the repository dependency checkout.
        configured = os.environ.get("ABIX_INCLUDE_DIRS")
        if configured:
            include_roots = [path for path in configured.split(os.pathsep) if path]
        else:
            abix = source_root / "dependencies" / "ABIX"
            include_roots = [
                str(source_root / "include"),
                str(abix / "include"),
                str(abix / "MICS" / "include"),
                str(abix / "MICS" / "HLMD"),
            ]
        flags = '["-std=c++17", ' + ", ".join(f'"-I{root}"' for root in include_roots) + "]"
        strings_config = work / "safe_strings.abic.toml"
        strings_config.write_text(
            (fixtures / "safe_strings.abic.toml").read_text().replace('flags = ["-std=c++17"]', f"flags = {flags}")
        )
        shutil.copy(fixtures / "safe_strings.hpp", work)
        run([amc, "build", "-c", strings_config, "-B", work])
        strings_abix = next(work.rglob("wasm_strings.abix"))
        strings_out = work / "strings_out"
        run([amc, "generate", strings_abix, "-l", "wasm", "-o", strings_out])
        strings_guest = strings_out / "guest" / "rust" / "amc_wasm.rs"
        check(strings_guest.is_file(), "string guest SDK is written")
        if strings_guest.is_file():
            string_smoke = work / "string_smoke"
            (string_smoke / "src").mkdir(parents=True)
            (string_smoke / "Cargo.toml").write_text(
                "[package]\n"
                'name = "amc_wasm_strings"\n'
                'version = "0.1.0"\n'
                'edition = "2021"\n\n'
                "[lib]\n"
                'path = "src/lib.rs"\n'
                'crate-type = ["cdylib"]\n'
            )
            (string_smoke / "src" / "lib.rs").write_text(strings_guest.read_text())
            run([cargo, "build", "--target", "wasm32-unknown-unknown", "--quiet"], cwd=string_smoke)
            string_wasm = string_smoke / "target" / "wasm32-unknown-unknown" / "debug" / "amc_wasm_strings.wasm"
            check(string_wasm.is_file(), "string SDK builds for wasm32-unknown-unknown")
        wasm64_out = work / "wasm64_out"
        run([amc, "generate", abix, "-l", "wasm", "--wasm-guest", "rust", "--wasm-feature", "wasm64", "-o", wasm64_out])
        wasm64_guest = wasm64_out / "guest" / "rust" / "amc_wasm.rs"
        check(wasm64_guest.is_file(), "wasm64 Rust guest SDK is written")
        if wasm64_guest.is_file():
            check(
                "WASM_GUEST_POINTER_BITS: u32 = 64" in wasm64_guest.read_text(),
                "wasm64 guest advertises 64-bit pointers",
            )

        # Nested records, fixed arrays and optional fields.
        records_work = work / "records"
        run([amc, "build", "-c", fixtures / "safe_records.abic.toml", "-B", records_work])
        records_abix = next(records_work.rglob("wasm_records.abix"))
        records_out = work / "records_out"
        run(
            [
                amc,
                "generate",
                records_abix,
                "-l",
                "wasm",
                "--wasm-guest",
                "rust",
                "--wasm-feature",
                "nested-records",
                "-o",
                records_out,
            ]
        )
        records_guest = records_out / "guest" / "rust" / "amc_wasm.rs"
        check(records_guest.is_file(), "nested-record Rust guest SDK is written")
        if records_guest.is_file():
            records_smoke = work / "records_smoke"
            records_smoke.mkdir()
            (records_smoke / "Cargo.toml").write_text(
                "[package]\n"
                'name = "amc_wasm_records"\n'
                'version = "0.1.0"\n'
                'edition = "2021"\n\n'
                "[lib]\n"
                'path = "amc_wasm.rs"\n'
                'crate-type = ["cdylib"]\n'
            )
            shutil.copy(records_guest, records_smoke / "amc_wasm.rs")
            run([cargo, "build", "--target", "wasm32-unknown-unknown", "--quiet"], cwd=records_smoke)
            records_wasm = records_smoke / "target" / "wasm32-unknown-unknown" / "debug" / "amc_wasm_records.wasm"
            check(records_wasm.is_file(), "nested-record Rust guest builds for wasm32")

    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-guest-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-guest-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
