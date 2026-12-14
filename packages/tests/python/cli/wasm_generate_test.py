#!/usr/bin/env python3
"""WASM v0.5.x contract-sidecar test.

Usage:
    wasm_generate_test.py <amc_bin_dir> [source_root]

Covers:
  * `amc generate -l wasm --wasm-contract-only` output shape and schema;
  * `wasm_profile_version` / `wasm_contract_version` = 100000;
  * byte-identical runs and sorted entities;
  * `host_abi_id` / `host_image_id` wording and hash spelling;
  * default generation warning vs. `--wasm-contract-only`;
  * unknown profile rejection;
  * fail-closed classification with `file:line:column`;
  * the ABIX fixture when a source checkout is present.
"""

import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_generate_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-"))
    failures: list[str] = []

    def check(condition: bool, message: str) -> None:
        if condition:
            print(f"  [PASS] {message}")
        else:
            failures.append(message)
            print(f"  [FAIL] {message}")

    def run(arguments: list[object], expect: int | None = 0) -> subprocess.CompletedProcess:
        proc = subprocess.run([str(amc), *[str(arg) for arg in arguments]], cwd=work, capture_output=True, text=True)
        if expect is not None and proc.returncode != expect:
            print(proc.stdout)
            print(proc.stderr)
            raise SystemExit(f"command failed ({proc.returncode}): {arguments}")
        return proc

    try:
        run(["build", "-c", fixtures / "safe.abic.toml", "-B", work])
        abix = next(work.rglob("wasm_safe.abix"))

        out = work / "out"
        run(["generate", abix, "-l", "wasm", "--wasm-contract-only", "-o", out])
        contract_path = out / "wasm_safe.wasmcontract.json"
        check(contract_path.is_file(), "writes <stem>.wasmcontract.json")
        data = json.loads(contract_path.read_text())
        check(data["schema"] == "abix.wasmcontract/1", "schema is abix.wasmcontract/1")
        check(data["wasm_profile_version"] == 100000, "profile version is packed 100000")
        check(data["wasm_contract_version"] == 100000, "contract version is packed 100000")
        check(data["features"] == ["copy-in-out"], "features defaults to copy-in-out")
        check(data["guest_pointer_bits"] == 32, "guest pointer bits is 32")
        check(len(data["types"]) == 1 and data["types"][0]["canonical_size"] == 8, "flat POD type is packed")
        check(
            [function["name"] for function in data["functions"]] == ["wasm_add", "wasm_make_point"],
            "functions are sorted by name",
        )
        check(data["interfaces"] == [] and data["events"] == [], "no interfaces or events")
        for key in ("host_abi_id", "host_image_id", "wasm_contract_id"):
            check(re.fullmatch(r"0x[0-9a-f]{16}:0x[0-9a-f]{16}", data[key]) is not None, f"{key} uses lo:hi spelling")
        check(data["host_image_id"] != "0x0000000000000000:0x0000000000000000", "host_image_id comes from .abix.meta")

        out2 = work / "out2"
        run(["generate", abix, "-l", "wasm", "--wasm-contract-only", "-o", out2])
        check(
            contract_path.read_bytes() == (out2 / "wasm_safe.wasmcontract.json").read_bytes(),
            "two runs are byte-identical",
        )

        out3 = work / "out3"
        run(["generate", abix, "-l", "wasm", "-o", out3])
        check((out3 / "wasm_safe.wasmcontract.json").is_file(), "default generate writes the contract")
        check((out3 / "guest" / "rust" / "amc_wasm.rs").is_file(), "default generate writes the guest SDK")
        check((out3 / "bridge" / "amc_wasm_bridge.h").is_file(), "default generate writes the bridge")
        check(not (out / "guest").exists(), "--wasm-contract-only omits the guest")
        check(not (out3 / "guest" / "c").exists(), "default guest selection stays Rust-only")
        check(not (out3 / "guest" / "typescript").exists(), "default guest selection does not emit TypeScript")

        out_features = work / "out-features"
        run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "copy-in-out",
                "-o",
                out_features,
            ]
        )
        feature_contract = json.loads((out_features / "wasm_safe.wasmcontract.json").read_text())
        check(feature_contract["features"] == ["copy-in-out"], "--wasm-feature keeps the canonical feature set")

        shared_out = work / "feature-shared"
        run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "shared-memory",
                "-o",
                shared_out,
            ]
        )
        shared_contract = json.loads((shared_out / "wasm_safe.wasmcontract.json").read_text())
        check(shared_contract["features"] == ["copy-in-out", "shared-memory"], "shared-memory feature is selected")
        check(shared_contract.get("shared_spans") == [], "shared-memory sidecar carries the shared_spans array")
        check(
            shared_contract["wasm_contract_id"] != data["wasm_contract_id"], "feature selection changes the contract id"
        )

        async_out = work / "feature-async"
        run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "async-events",
                "-o",
                async_out,
            ]
        )
        async_contract = json.loads((async_out / "wasm_safe.wasmcontract.json").read_text())
        check(async_contract["features"] == ["copy-in-out", "async-events"], "async-events feature is selected")
        check(async_contract.get("tasks") == [], "async-events sidecar carries the tasks array")

        both_out = work / "feature-both"
        run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "shared-memory",
                "--wasm-feature",
                "async-events",
                "-o",
                both_out,
            ]
        )
        both_contract = json.loads((both_out / "wasm_safe.wasmcontract.json").read_text())
        check(
            both_contract["features"] == ["copy-in-out", "shared-memory", "async-events"],
            "combined features are sorted and keep the base feature",
        )

        nested_out = work / "feature-nested"
        run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "nested-records",
                "-o",
                nested_out,
            ]
        )
        nested_contract = json.loads((nested_out / "wasm_safe.wasmcontract.json").read_text())
        check(nested_contract["features"] == ["copy-in-out", "nested-records"], "nested-records feature is selected")

        records_work = work / "records"
        run(["build", "-c", fixtures / "safe_records.abic.toml", "-B", records_work])
        records_abix = next(records_work.rglob("wasm_records.abix"))
        records_out = work / "records-out"
        run(
            [
                "generate",
                records_abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "nested-records",
                "-o",
                records_out,
            ]
        )
        records_contract = json.loads((records_out / "wasm_records.wasmcontract.json").read_text())
        sizes = {entry["canonical_size"] for entry in records_contract["types"]}
        check({8, 12, 32}.issubset(sizes), "nested record, array and optional canonical sizes")
        outer = next(entry for entry in records_contract["types"] if entry["canonical_size"] == 32)
        check(
            [field["name"] for field in outer["fields"]] == ["inner", "values", "maybe"],
            "nested record fields keep declaration order",
        )

        wasm64_out = work / "feature-wasm64"
        proc = run(
            [
                "generate",
                abix,
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "wasm64",
                "-o",
                wasm64_out,
            ],
            expect=None,
        )
        wasm64_contract = json.loads((wasm64_out / "wasm_safe.wasmcontract.json").read_text())
        check(wasm64_contract["features"] == ["copy-in-out", "wasm64"], "wasm64 feature is selected")
        check(wasm64_contract["guest_pointer_bits"] == 64, "wasm64 sets guest_pointer_bits to 64")
        check(wasm64_contract["wasm_contract_id"] != data["wasm_contract_id"], "wasm64 changes the contract id")
        check("wasm.wasm64.experimental" in proc.stderr, "wasm64 emits the experimental warning")

        proc = run(
            ["generate", abix, "-l", "wasm", "--wasm-contract-only", "--wasm-feature", "bogus", "-o", work / "bad-f2"],
            expect=None,
        )
        check(proc.returncode != 0, "an unknown feature fails closed")
        check("unknown WASM feature" in proc.stderr, "unknown feature diagnostic")

        proc = run(["generate", abix, "-l", "wasm", "--wasm-profile", "999", "-o", work / "bad"], expect=None)
        check(proc.returncode != 0, "unknown profile version fails")
        check("wasm.mismatch.profile_version" in proc.stderr + proc.stdout, "unknown profile diagnostic id")

        c_out = work / "guest-c"
        run(["generate", abix, "-l", "wasm", "--wasm-guest", "c", "-o", c_out])
        check((c_out / "guest" / "c" / "amc_wasm.h").is_file(), "C guest SDK is emitted on request")
        check((c_out / "guest" / "c" / "amc_wasm.c").is_file(), "C guest source is emitted on request")

        all_out = work / "guest-all"
        run(["generate", abix, "-l", "wasm", "--wasm-guest", "all", "-o", all_out])
        for name, file in (
            ("rust", "amc_wasm.rs"),
            ("c", "amc_wasm.h"),
            ("assemblyscript", "amc_wasm.ts"),
            ("typescript", "amc_wasm.d.ts"),
        ):
            check((all_out / "guest" / name / file).is_file(), f"--wasm-guest all emits the {name} SDK")

        proc = run(["generate", abix, "-l", "wasm", "--wasm-guest", "bogus", "-o", work / "bad-c"], expect=None)
        check(proc.returncode != 0, "unknown guest fails closed")
        check("wasm guest" in proc.stderr, "unknown guest diagnostic")
        proc = run(["generate", abix, "-l", "wasm", "--wasm-runtime", "wasmtime", "-o", work / "bad-r"], expect=None)
        check(proc.returncode != 0, "unsupported runtime fails closed")

        run(["build", "-c", fixtures / "unsafe.abic.toml", "-B", work])
        unsafe_abix = next(work.rglob("wasm_unsafe.abix"))
        proc = run(["generate", unsafe_abix, "-l", "wasm", "--wasm-contract-only", "-o", work / "bad2"], expect=None)
        check(proc.returncode != 0, "unsafe module fails in strict mode")
        check("wasm.unsupported.pointer" in proc.stderr, "host pointer diagnostic id")
        check(re.search(r"unsafe\.hpp:\d+:\d+", proc.stderr) is not None, "diagnostic carries file:line:column")

        proc = run(
            ["generate", unsafe_abix, "-l", "wasm", "--wasm-contract-only", "--wasm-no-strict", "-o", work / "lenient"],
            expect=0,
        )
        check("wasm.unsupported.pointer" in proc.stderr, "non-strict emits a warning")
        lenient = json.loads((work / "lenient" / "wasm_unsafe.wasmcontract.json").read_text())
        check(lenient["functions"] == [], "non-strict skips the unsafe function")

        abix_fixture = source_root / "dependencies" / "ABIX" / "test" / "wasm" / "fixtures" / "abix_wasm_fixture.abix"
        if abix_fixture.is_file():
            out4 = work / "out4"
            run(["generate", abix_fixture, "-l", "wasm", "--wasm-contract-only", "-o", out4])
            data4 = json.loads((out4 / "abix_wasm_fixture.wasmcontract.json").read_text())
            check(
                [function["name"] for function in data4["functions"]] == ["abix_wasm_add", "abix_wasm_make_point"],
                "ABIX fixture functions classify",
            )
            check(
                len(data4["types"]) == 1 and data4["types"][0]["canonical_size"] == 8, "ABIX fixture record classifies"
            )
            check(data4["host_abi_id"] == "0x63c346191a96c3a9:0x547f888792e52108", "ABIX fixture host_abi_id is lo:hi")
            check(
                data4["host_image_id"] == "0x281c99cdc73e4301:0xf8f892fa9e71a205", "ABIX fixture host_image_id is lo:hi"
            )
        else:
            print("  [SKIP] ABIX fixture is not present")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-generate-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-generate-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
