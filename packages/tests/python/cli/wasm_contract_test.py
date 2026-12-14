#!/usr/bin/env python3
"""WASM contract gate (WAMC-07).

Usage:
    wasm_contract_test.py <amc_bin_dir> [source_root]

Checks `amc diff` / `amc verify --wasm-contract` over `.wasmcontract.json`:
same WASM-safe subset with a different host package is identical; an added
function is reported; tampered files fail closed.
"""

import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: wasm_contract_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / ("amc.exe" if sys.platform == "win32" else "amc")
    if not amc.is_file():
        print(f"amc binary not found: {amc}", file=sys.stderr)
        return 2

    fixtures = source_root / "packages" / "tests" / "python" / "fixtures" / "wasm"
    work = Path(tempfile.mkdtemp(prefix="amc-wasm-contract-"))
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
        shutil.copy(fixtures / "safe.hpp", work)
        shutil.copy(fixtures / "safe_diff.hpp", work)
        for config_name in ("safe.abic.toml", "safe_renamed.abic.toml", "safe_diff.abic.toml"):
            shutil.copy(fixtures / config_name, work)
            run([amc, "build", "-c", work / config_name, "-B", work])

        for artifact, output in (
            ("wasm_safe.abix", "a"),
            ("wasm_safe_renamed.abix", "a2"),
            ("wasm_diff.abix", "b"),
        ):
            run([amc, "generate", work / artifact, "-l", "wasm", "--wasm-contract-only", "-o", work / output])

        a = work / "a" / "wasm_safe.wasmcontract.json"
        a2 = work / "a2" / "wasm_safe_renamed.wasmcontract.json"
        b = work / "b" / "wasm_diff.wasmcontract.json"

        featured_out = work / "a-featured"
        run(
            [
                amc,
                "generate",
                work / "wasm_safe.abix",
                "-l",
                "wasm",
                "--wasm-contract-only",
                "--wasm-feature",
                "shared-memory",
                "-o",
                featured_out,
            ]
        )
        featured = featured_out / "wasm_safe.wasmcontract.json"

        proc = run([amc, "diff", a, a2])
        check("wasm_contract: identical" in proc.stdout, "unrelated host package change is identical")
        check(proc.returncode == 0, "identical contract diff exits 0")

        proc = run([amc, "diff", a, featured], expect=None)
        check(proc.returncode == 1, "feature change diff exits 1")
        check("wasm_feature_changed" in proc.stdout, "feature change reports wasm_feature_changed")

        proc = run([amc, "diff", a, b], expect=None)
        check(proc.returncode == 1, "changed contract diff exits 1")
        check("wasm_contract_changed" in proc.stdout, "diff reports wasm_contract_changed")
        check("wasm_function_added" in proc.stdout and "wasm_extra" in proc.stdout, "diff reports the added function")
        check("wasm.mismatch.contract_id" in proc.stderr, "diff reports the contract id mismatch")

        proc = run([amc, "diff", "--format", "json", a, b], expect=None)
        check(proc.returncode == 1, "json diff exits 1")
        data = json.loads(proc.stdout)
        check(data["schema"] == "abix.wasmdiff/1", "json diff schema")
        codes = {change["code"] for change in data["changes"]}
        check("wasm_contract_changed" in codes and "wasm_function_added" in codes, "json diff carries stable codes")

        proc = run([amc, "verify", "--wasm-contract", a, a2])
        check(proc.returncode == 0, "verify accepts the same WASM-safe subset")
        proc = run([amc, "verify", "--wasm-contract", a, b], expect=None)
        check(proc.returncode == 1, "verify rejects a changed WASM-safe subset")
        check("wasm.mismatch.contract_id" in proc.stderr, "verify reports the contract id mismatch")

        tampered = work / "tampered.wasmcontract.json"
        document = json.loads(a.read_text())
        document["wasm_contract_id"] = "0x0000000000000000:0x0000000000000001"
        tampered.write_text(json.dumps(document))
        proc = run([amc, "diff", tampered, a], expect=None)
        check(proc.returncode != 0, "tampered contract id is rejected")
        check("does not match the canonical body" in proc.stderr, "tampered id diagnostic")

        legacy = work / "legacy.wasmcontract.json"
        legacy_document = json.loads(a.read_text())
        legacy_document.pop("features", None)
        legacy.write_text(json.dumps(legacy_document))
        proc = run([amc, "diff", legacy, a], expect=None)
        check(proc.returncode != 0, "legacy sidecar without features is rejected")
        check("legacy .wasmcontract without 'features'" in proc.stderr, "legacy feature diagnostic")
        check("regenerate" in proc.stderr, "legacy diagnostic requests regeneration")

        # A v0.5.1/v0.5.2 sidecar has no features and an id computed without the
        # feature/pointer prefix. Patching features back in must still fail
        # closed on the old id instead of silently accepting it.
        legacy_old_id = work / "legacy_old_id.wasmcontract.json"
        legacy_document = json.loads(a.read_text())
        legacy_document["wasm_contract_id"] = "0x0cfa9fe2f83f9f20:0x7ac68e909199c140"
        legacy_old_id.write_text(json.dumps(legacy_document))
        proc = run([amc, "verify", "--wasm-contract", legacy_old_id, a], expect=None)
        check(proc.returncode == 1, "legacy contract id is rejected by the load gate")
        check("wasm.contract.mismatch" in proc.stderr, "legacy contract id diagnostic")
        check("pre-feature id" in proc.stderr, "legacy contract id names the ABIX 0.6.0 change")

        unsorted = work / "unsorted.wasmcontract.json"
        unsorted_document = json.loads(a.read_text())
        unsorted_document["features"] = ["shared-memory", "copy-in-out"]
        unsorted.write_text(json.dumps(unsorted_document))
        proc = run([amc, "diff", unsorted, a], expect=None)
        check(proc.returncode != 0, "unsorted features are rejected")
        check("canonical feature-bit order" in proc.stderr, "unsorted feature diagnostic")

        context = run([amc, "context", "--format", "json", work / "wasm_safe.abix"])
        context_json = json.loads(context.stdout)
        check("wasm" in context_json, "context carries a wasm section")
        check(
            context_json["wasm"]["wasm_contract_id"] == json.loads(a.read_text())["wasm_contract_id"],
            "context wasm_contract_id matches the generated contract",
        )
        check(
            [item["name"] for item in context_json["wasm"]["functions"]] == ["wasm_add", "wasm_make_point"],
            "context lists the WASM-safe functions",
        )
        context_llm = run([amc, "context", work / "wasm_safe.abix"])
        check("## WASM projection" in context_llm.stdout, "llm context includes the WASM projection")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"amc-wasm-contract-test: {len(failures)} failure(s)")
        return 1
    print("amc-wasm-contract-test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
