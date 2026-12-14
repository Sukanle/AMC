#!/usr/bin/env python3
"""End-to-end check for `skl.mplugin.amc`.

    AMC=/path/to/staged/amc python3 plugins/mcpp/tests/run.py

`AMC` names an `amc` executable whose providers sit beside it (or set
`AMC_PROVIDERS_FILE`). This is deliberately not part of `mcpp test`: the plugin
is a package of its own, and this is its consumer fixture.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURE = HERE / "consumer"
GENERATED = ("amc_generated.hpp", "amc_abi_check.hpp", "amc_generated.rs", "amc_generated.zig", "amc_lua_contract.hpp")


def fail(message: str) -> int:
    print(f"error: {message}", file=sys.stderr)
    return 1


def build(amc: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged["AMC"] = amc
    if env:
        merged.update(env)
    return subprocess.run(["mcpp", "build"], cwd=FIXTURE, env=merged, capture_output=True, text=True)


def find_one(root: Path, pattern: str) -> Path | None:
    return next(iter(sorted(root.rglob(pattern))), None)


def main() -> int:
    amc = os.environ.get("AMC", "")
    if not amc:
        return fail("set AMC to an amc executable with its providers installed beside it")

    shutil.rmtree(FIXTURE / "target", ignore_errors=True)

    print("== first build")
    first = build(amc)
    if first.returncode != 0:
        print(first.stdout + first.stderr, file=sys.stderr)
        return fail("the first build failed")

    out = FIXTURE / "target" / ".build-mcpp" / "out"
    artifact = find_one(out, "*.abix")
    if artifact is None or not artifact.is_file():
        return fail("no .abix artifact under target/.build-mcpp/out")
    for generated in GENERATED:
        if find_one(out, generated) is None:
            return fail(f"missing projection: {generated}")

    print("== the program still builds and runs")
    app = next((p for p in (FIXTURE / "target").rglob("bin/app") if p.is_file() and os.access(p, os.X_OK)), None)
    if app is None:
        return fail("no bin/app under target/")
    subprocess.run([str(app)], check=True)

    print("== a transitive header re-runs amc build")
    marker = Path(tempfile.mkstemp()[1])
    time.sleep(1)
    (FIXTURE / "include" / "amc_demo_detail.hpp").touch()
    if build(amc).returncode != 0:
        return fail("the build after a transitive header change failed")
    if not (artifact.stat().st_mtime > marker.stat().st_mtime):
        return fail("amc build did not re-run after a transitive header changed")
    marker.unlink(missing_ok=True)

    print("== amc verify accepts the frozen contract")
    contract = FIXTURE / "target" / "amc_demo.contract.abix"
    shutil.copy2(artifact, contract)
    if build(amc, {"AMC_DEMO_CONTRACT": str(contract)}).returncode != 0:
        return fail("amc verify rejected the frozen contract")

    print("== amc verify rejects a drifted layout")
    header = FIXTURE / "include" / "amc_demo_detail.hpp"
    saved = contract.with_name(contract.name + ".detail")
    shutil.copy2(header, saved)
    header.write_text(
        header.read_text(encoding="utf-8").replace(
            "using step_type = std::int32_t;", "using step_type = std::int64_t;"
        ),
        encoding="utf-8",
    )
    drifted = build(amc, {"AMC_DEMO_CONTRACT": str(contract)})
    if drifted.returncode == 0:
        return fail("amc verify accepted a drifted layout")
    if "drift" not in drifted.stdout + drifted.stderr:
        print(drifted.stdout + drifted.stderr, file=sys.stderr)
        return fail("the build failed, but not because amc verify reported drift")
    shutil.copy2(saved, header)
    saved.unlink(missing_ok=True)
    contract.unlink(missing_ok=True)

    print("== an unchanged build is a no-op")
    if build(amc).returncode != 0:
        return fail("the unchanged build failed")

    print("ok: skl.mplugin.amc")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
