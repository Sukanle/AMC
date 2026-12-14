#!/usr/bin/env python3
"""WASM v0.5.2 host bridge smoke.

Usage:
    wasm_bridge_test.py <amc_bin_dir> [source_root]

Generates the bridge for tests/fixtures/wasm/safe, compiles the generated core
with tests/wasm/bridge_smoke.cpp and checks dispatch, handle generation,
capability gating, EPCD errors and bounds checks.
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
        print("usage: wasm_bridge_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    # The generated bridge is C++23 (AMC's contracts are), and the workspace
    # compiler is the one that can build it.
    compiler = os.environ.get("CXX") or shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    if compiler is None:
        print("  [SKIP] no C++ compiler is installed")
        return 0

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-bridge-"))
    failures: list[str] = []

    def check(condition: bool, message: str) -> None:
        if condition:
            print(f"  [PASS] {message}")
        else:
            failures.append(message)
            print(f"  [FAIL] {message}")

    def run(arguments: list[object], expect: int | None = 0) -> subprocess.CompletedProcess:
        proc = subprocess.run([str(argument) for argument in arguments], cwd=work, capture_output=True, text=True)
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
                "--wasm-capability",
                "world.read",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                out,
            ]
        )

        bridge_dir = out / "bridge"
        check((bridge_dir / "amc_wasm_bridge.h").is_file(), "bridge header is written")
        check((bridge_dir / "amc_wasm_bridge.cpp").is_file(), "bridge source is written")
        check((bridge_dir / "amc_wasm_runtime.h").is_file(), "runtime adapter header is written")
        check((bridge_dir / "amc_wasm_runtime.md").is_file(), "runtime adapter readme is written")
        check(not (bridge_dir / "amc_wasm_wamr.cpp").exists(), "default runtime does not emit WAMR")
        check((bridge_dir / "amc_wasm_manifest.json").is_file(), "manifest is written")

        manifest = json.loads((bridge_dir / "amc_wasm_manifest.json").read_text())
        check(manifest["schema"] == "amc.wasm.bridge/1", "manifest schema")
        check(manifest["runtime"] == "user", "manifest records the runtime-agnostic mode")
        check(
            manifest["features"] == ["copy-in-out", "shared-memory", "async-events"],
            "manifest carries the sorted feature set",
        )
        check(manifest["features_mask"] == 7, "manifest carries the feature mask")
        check(manifest["guest_pointer_bits"] == 32, "manifest carries the guest pointer width")
        check(
            [function["name"] for function in manifest["functions"]] == ["wasm_add", "wasm_make_point"],
            "manifest function ids",
        )
        check(manifest["capabilities"] == ["world.read"], "manifest capabilities")

        wamr_out = work / "wamr_out"
        run([amc, "generate", abix, "-l", "wasm", "--wasm-runtime", "wamr", "-o", wamr_out])
        wamr_bridge = wamr_out / "bridge"
        check((wamr_bridge / "amc_wasm_wamr.cpp").is_file(), "WAMR reference adapter is emitted on request")
        wamr_manifest = json.loads((wamr_bridge / "amc_wasm_manifest.json").read_text())
        check(wamr_manifest["runtime"] == "wamr", "manifest records the WAMR reference runtime")

        binary = work / ("bridge_smoke.exe" if sys.platform == "win32" else "bridge_smoke")
        run(
            [
                compiler,
                "-std=c++23",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{bridge_dir}",
                source_root / "packages" / "tests" / "python" / "wasm" / "bridge_smoke.cpp",
                bridge_dir / "amc_wasm_bridge.cpp",
                "-o",
                binary,
            ]
        )
        proc = run([binary])
        check("bridge smoke: ok" in proc.stdout, "bridge core smoke passes")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-bridge-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-bridge-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
