#!/usr/bin/env python3
"""TypeScript/JavaScript helper smoke (WAMC-11).

Usage:
    wasm_typescript_guest_test.py <amc_bin_dir> [source_root]

Generates the `.d.ts` + ESM JavaScript helper, checks the typed surface, and
runs the helper under Node with a fake transport. Skips when Node is missing.
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_typescript_guest_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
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

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-ts-"))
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
                "--wasm-guest",
                "typescript",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                out,
            ]
        )

        guest_dir = out / "guest" / "typescript"
        types = guest_dir / "amc_wasm.d.ts"
        runtime = guest_dir / "amc_wasm.js"
        check(types.is_file(), "TypeScript declarations are written")
        check(runtime.is_file(), "JavaScript runtime helper is written")
        check((guest_dir / "package.json").is_file(), "TypeScript package manifest is written")
        text = types.read_text()
        check("export interface AmcWasm" in text, "declarations expose the typed facade")
        check("export interface WasmPoint" in text, "declarations expose record interfaces")
        check("wasm_add(" in text and "wasm_make_point(" in text, "declarations expose typed functions")
        check("AmcResult<" in text, "declarations carry the result type")
        check("AmcWasmEventEx" in text, "declarations carry async event types")
        check("AmcWasmSharedSpan" in text, "declarations carry the shared-span type")

        proc = run([node, source_root / "packages" / "tests" / "python" / "wasm" / "ts_guest_smoke.mjs", runtime])
        check("ts guest smoke: ok" in proc.stdout, "JavaScript helper encodes/decodes and maps EPCD errors")

        # Type-check the generated declarations with the native TypeScript 7
        # compiler when one is available (`AMC_TSC`, `tsc` on PATH, or the xim
        # package's `lib/tsc`). The helper runs on V8; QuickJS-ng 0.18 lacks
        # TextEncoder at module load, so it is not the supported runtime.
        tsc = os.environ.get("AMC_TSC") or shutil.which("tsc")
        if tsc is None:
            candidate = Path.home() / ".mcpp" / "registry" / "data" / "xpkgs" / "xim-x-typescript"
            programs = sorted(candidate.glob("*/lib/tsc"))
            if programs:
                tsc = str(programs[-1])
        if tsc is not None:
            typed = run(
                [
                    tsc,
                    "--noEmit",
                    "--strict",
                    "--target",
                    "ES2020",
                    "--module",
                    "ES2020",
                    "--moduleResolution",
                    "bundler",
                    types,
                ],
                expect=None,
            )
            if typed.returncode != 0:
                print((typed.stdout + typed.stderr)[-400:])
            check(typed.returncode == 0, "TypeScript 7 accepts the generated declarations")
        else:
            print("  [SKIP] tsc is not installed")

        # Span and void wrappers from the same generator.
        spans_work = work / "spans"
        run([amc, "build", "-c", fixtures / "safe_spans.abic.toml", "-B", spans_work])
        spans_abix = next(spans_work.rglob("wasm_spans.abix"))
        spans_out = work / "spans-out"
        run([amc, "generate", spans_abix, "-l", "wasm", "--wasm-guest", "typescript", "-o", spans_out])
        spans_runtime = spans_out / "guest" / "typescript" / "amc_wasm.js"
        proc = run([node, source_root / "packages" / "tests" / "python" / "wasm" / "ts_span_smoke.mjs", spans_runtime])
        check("ts span smoke: ok" in proc.stdout, "JavaScript helper encodes spans and void calls")

        # Shared-span descriptor as a typed record.
        shared_work = work / "shared"
        run([amc, "build", "-c", fixtures / "safe_shared.abic.toml", "-B", shared_work])
        shared_abix = next(shared_work.rglob("wasm_shared.abix"))
        shared_out = work / "shared-out"
        run(
            [
                amc,
                "generate",
                shared_abix,
                "-l",
                "wasm",
                "--wasm-guest",
                "typescript",
                "--wasm-feature",
                "shared-memory",
                "-o",
                shared_out,
            ]
        )
        shared_runtime = shared_out / "guest" / "typescript" / "amc_wasm.js"
        proc = run(
            [node, source_root / "packages" / "tests" / "python" / "wasm" / "ts_shared_smoke.mjs", shared_runtime]
        )
        check("ts shared smoke: ok" in proc.stdout, "JavaScript helper encodes shared-span records")

        # Nested records, fixed arrays and optional fields.
        records_work = work / "records"
        run([amc, "build", "-c", fixtures / "safe_records.abic.toml", "-B", records_work])
        records_abix = next(records_work.rglob("wasm_records.abix"))
        records_out = work / "records-out"
        run(
            [
                amc,
                "generate",
                records_abix,
                "-l",
                "wasm",
                "--wasm-guest",
                "typescript",
                "--wasm-feature",
                "nested-records",
                "-o",
                records_out,
            ]
        )
        records_runtime = records_out / "guest" / "typescript" / "amc_wasm.js"
        proc = run(
            [node, source_root / "packages" / "tests" / "python" / "wasm" / "ts_records_smoke.mjs", records_runtime]
        )
        check("ts records smoke: ok" in proc.stdout, "JavaScript helper encodes nested records and arrays")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-typescript-guest-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-typescript-guest-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
