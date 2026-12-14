#!/usr/bin/env python3
"""AssemblyScript guest SDK smoke (WAMC-10).

Usage:
    wasm_assemblyscript_guest_test.py <amc_bin_dir> [source_root]

Generates the AssemblyScript guest SDK, checks its typed surface, and compiles
the appended `amc_smoke` export when the `asc` compiler is available. Skips the
compile step when `asc` is not installed.
"""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_assemblyscript_guest_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-as-"))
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
                "assemblyscript",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                out,
            ]
        )

        guest_dir = out / "guest" / "assemblyscript"
        source = guest_dir / "amc_wasm.ts"
        check(source.is_file(), "AssemblyScript guest is written")
        check((guest_dir / "asconfig.json").is_file(), "AssemblyScript config is written")
        check((guest_dir / "package.json").is_file(), "AssemblyScript package manifest is written")
        text = source.read_text()
        check('@external("env", "amc_wasm_call")' in text, "AssemblyScript declares the bridge import")
        check("export class WasmPoint" in text, "AssemblyScript defines record classes")
        check("export function wasm_add(" in text, "AssemblyScript defines typed wrappers")
        check("export function on_event(" in text, "AssemblyScript exports the event entry")
        check("export function abix_wasm_on_event_ex(" in text, "AssemblyScript exports the async event entry")
        check("export class AmcWasmSharedSpan" in text, "AssemblyScript defines the shared-span type")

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
                "assemblyscript",
                "--wasm-feature",
                "nested-records",
                "-o",
                records_out,
            ]
        )
        records_source = records_out / "guest" / "assemblyscript" / "amc_wasm.ts"
        records_text = records_source.read_text()
        check("export class Outer" in records_text, "AssemblyScript defines nested record classes")
        check("export class int_3_" in records_text, "AssemblyScript defines fixed-array classes")
        check("abix_optional_i32" in records_text, "AssemblyScript defines optional classes")

        asc = shutil.which("asc")
        if asc is None:
            print("  [SKIP] asc is not installed; compile/run step skipped")
        else:
            smoke_source = work / "amc_wasm_smoke.ts"
            smoke_source.write_text(
                text
                + "\n"
                + "export function amc_smoke(): i32 {\n"
                + "  let failures: i32 = 0;\n"
                + "  let sum = wasm_add(2, 3);\n"
                + "  if (!sum.ok || sum.value != 5) failures |= 1;\n"
                + "  let point = wasm_make_point(4, 7);\n"
                + "  if (!point.ok || point.value.x != 4 || point.value.y != 7) failures |= 2;\n"
                + "  let error = wasm_add(-1, 0);\n"
                + "  if (error.ok || error.error.domain != 0x1003000000000001 || error.error.value != 7) failures |= 4;\n"
                + '  if (!has_capability("world.read")) failures |= 8;\n'
                + "  if (!release_handle(42).ok) failures |= 16;\n"
                + "  return failures;\n"
                + "}\n"
            )
            wasm = work / "as_guest.wasm"
            run([asc, smoke_source, "--outFile", wasm, "--optimize"])
            check(wasm.is_file(), "AssemblyScript guest builds for wasm32")
            records_wasm = work / "as_records.wasm"
            run([asc, records_source, "--outFile", records_wasm, "--optimize"])
            check(records_wasm.is_file(), "AssemblyScript nested-record guest builds for wasm32")

            node = shutil.which("node")
            if node is None:
                print("  [SKIP] node is not installed; runtime smoke skipped")
            else:
                proc = run(
                    [node, source_root / "packages" / "tests" / "python" / "wasm" / "guest_smoke.js", wasm, "amc_smoke"]
                )
                check("guest smoke: ok" in proc.stdout, "AssemblyScript guest calls the bridge and decodes results")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-assemblyscript-guest-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-assemblyscript-guest-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
