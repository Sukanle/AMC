#!/usr/bin/env python3
"""C guest SDK smoke (WAMC-10).

Usage:
    wasm_c_guest_test.py <amc_bin_dir> [source_root]

Generates the C guest SDK, compiles it for wasm32 with the system Clang, then
runs the generated smoke export through the shared Node host. Skips when Clang
or the wasm32 target is unavailable.
"""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_c_guest_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    clang = shutil.which("clang")
    if clang is None:
        print("  [SKIP] clang is not installed")
        return 0
    targets = subprocess.run([clang, "--print-targets"], capture_output=True, text=True)
    if "wasm32" not in targets.stdout:
        print("  [SKIP] clang does not provide the wasm32 target")
        return 0
    node = shutil.which("node")
    if node is None:
        print("  [SKIP] node is not installed")
        return 0

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-c-"))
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
                "c",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                out,
            ]
        )

        guest_dir = out / "guest" / "c"
        check((guest_dir / "amc_wasm.h").is_file(), "C guest header is written")
        check((guest_dir / "amc_wasm.c").is_file(), "C guest source is written")
        header = (guest_dir / "amc_wasm.h").read_text()
        check("AMC_WASM_CONTRACT_ID" in header, "C header carries the contract id")
        check("wasm_add" in header and "wasm_make_point" in header, "C header carries typed wrappers")
        check("amc_wasm_WasmPoint" in header, "C header carries record types")

        smoke = guest_dir / "smoke.c"
        smoke.write_text(
            '#include "amc_wasm.h"\n\n'
            '__attribute__((export_name("amc_c_smoke")))\n'
            "int32_t amc_c_smoke(void) {\n"
            "    int32_t failures = 0;\n"
            "    int32_t value = 0;\n"
            "    amc_wasm_status status = wasm_add(2, 3, &value);\n"
            "    if (status.code != 0 || value != 5) failures |= 1;\n"
            "    amc_wasm_WasmPoint point;\n"
            "    status = wasm_make_point(4, 7, &point);\n"
            "    if (status.code != 0 || point.x != 4 || point.y != 7) failures |= 2;\n"
            "    status = wasm_add(-1, 0, &value);\n"
            "    if (status.code == 0 || status.error.domain != 0x1003000000000001ull || status.error.value != 7)\n"
            "        failures |= 4;\n"
            '    if (!amc_wasm_has_capability("world.read", 10)) failures |= 8;\n'
            "    if (amc_wasm_release_handle(42).code != 0) failures |= 16;\n"
            "    return failures;\n"
            "}\n"
        )

        wasm = work / "c_guest.wasm"
        run(
            [
                clang,
                "--target=wasm32-unknown-unknown",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export=on_event",
                "-Wl,--export=amc_c_smoke",
                f"-I{guest_dir}",
                guest_dir / "amc_wasm.c",
                smoke,
                "-o",
                wasm,
            ]
        )
        check(wasm.is_file(), "C guest builds for wasm32-unknown-unknown")

        proc = run(
            [node, source_root / "packages" / "tests" / "python" / "wasm" / "guest_smoke.js", wasm, "amc_c_smoke"]
        )
        check("guest smoke: ok" in proc.stdout, "C guest calls the bridge imports and decodes results")

        # Span and void wrappers from the same generator.
        spans_work = work / "spans"
        run([amc, "build", "-c", fixtures / "safe_spans.abic.toml", "-B", spans_work])
        spans_abix = next(spans_work.rglob("wasm_spans.abix"))
        spans_out = work / "spans-out"
        run([amc, "generate", spans_abix, "-l", "wasm", "--wasm-guest", "c", "-o", spans_out])
        spans_dir = spans_out / "guest" / "c"
        spans_smoke = spans_dir / "spans_smoke.c"
        spans_smoke.write_text(
            '#include "amc_wasm.h"\n\n'
            '__attribute__((export_name("amc_c_spans_smoke")))\n'
            "int32_t amc_c_spans_smoke(void) {\n"
            "    int32_t values[3] = {1, 2, 3};\n"
            "    amc_wasm_span_i32 span = {values, 3};\n"
            "    int32_t sum = 0;\n"
            "    amc_wasm_status status = wasm_sum(span, &sum);\n"
            "    if (status.code != 0 || sum != 6) return 1;\n"
            "    return wasm_reset().code;\n"
            "}\n"
        )
        spans_wasm = work / "c_spans_guest.wasm"
        run(
            [
                clang,
                "--target=wasm32-unknown-unknown",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export=on_event",
                "-Wl,--export=amc_c_spans_smoke",
                f"-I{spans_dir}",
                spans_dir / "amc_wasm.c",
                spans_smoke,
                "-o",
                spans_wasm,
            ]
        )
        check(spans_wasm.is_file(), "C span/void wrappers build for wasm32")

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
                "c",
                "--wasm-feature",
                "shared-memory",
                "-o",
                shared_out,
            ]
        )
        shared_dir = shared_out / "guest" / "c"
        shared_smoke = shared_dir / "shared_smoke.c"
        shared_smoke.write_text(
            '#include "amc_wasm.h"\n\n'
            '__attribute__((export_name("amc_c_shared_smoke")))\n'
            "int32_t amc_c_shared_smoke(void) {\n"
            "    amc_wasm_shared_span span = {0, 4, AMC_WASM_SHARED_SPAN_FLAG_SHARED, 1};\n"
            "    int32_t sum = 0;\n"
            "    amc_wasm_status status = wasm_shared_sum(span, &sum);\n"
            "    return status.code == 0 && sum == 4 ? 0 : 1;\n"
            "}\n"
        )
        shared_wasm = work / "c_shared_guest.wasm"
        run(
            [
                clang,
                "--target=wasm32-unknown-unknown",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export=on_event",
                "-Wl,--export=amc_c_shared_smoke",
                f"-I{shared_dir}",
                shared_dir / "amc_wasm.c",
                shared_smoke,
                "-o",
                shared_wasm,
            ]
        )
        check(shared_wasm.is_file(), "C shared-span record builds for wasm32")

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
                "c",
                "--wasm-feature",
                "nested-records",
                "-o",
                records_out,
            ]
        )
        records_dir = records_out / "guest" / "c"
        records_wasm = work / "c_records_guest.wasm"
        run(
            [
                clang,
                "--target=wasm32-unknown-unknown",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export=on_event",
                f"-I{records_dir}",
                records_dir / "amc_wasm.c",
                "-o",
                records_wasm,
            ]
        )
        check(records_wasm.is_file(), "C nested-record/array/optional SDK builds for wasm32")

        # wasm64 is a feature, not a target: the same C SDK builds for wasm64
        # when the toolchain provides the target.
        wasm64_out = work / "wasm64-out"
        run([amc, "generate", abix, "-l", "wasm", "--wasm-guest", "c", "--wasm-feature", "wasm64", "-o", wasm64_out])
        wasm64_dir = wasm64_out / "guest" / "c"
        wasm64_wasm = work / "c_wasm64_guest.wasm"
        run(
            [
                clang,
                "--target=wasm64-unknown-unknown",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-nostdlib",
                "-Wl,--no-entry",
                "-Wl,--export=on_event",
                f"-I{wasm64_dir}",
                wasm64_dir / "amc_wasm.c",
                "-o",
                wasm64_wasm,
            ]
        )
        check(wasm64_wasm.is_file(), "C wasm64 guest SDK builds for wasm64-unknown-unknown")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-c-guest-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-c-guest-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
