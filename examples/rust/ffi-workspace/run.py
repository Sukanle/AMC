#!/usr/bin/env python3
"""Run the Rust FFI workspace example end to end.

    python3 examples/rust/ffi-workspace/run.py

`AMC` names the `amc` executable (default: `amc` on `PATH`).
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def run(command: list[str], env: dict[str, str] | None = None) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, cwd=HERE, env=env, check=True)


def main() -> int:
    amc = os.environ.get("AMC", "amc")
    for directory in ("provider/src/generated", "consumer/src/generated", "target/amc"):
        (HERE / directory).mkdir(parents=True, exist_ok=True)

    run([amc, "build", "-c", "amc.abic.toml", "-B", "target/amc"])
    run(["cargo", "build", "-p", "amc_demo_provider", "--release"])
    run([amc, "generate", "target/amc/amc_demo.abix", "-l", "rust", "-o", "consumer/src/generated"])

    provider_dir = HERE / "target" / "release"
    env = os.environ.copy()
    env["AMC_PROVIDER_DIR"] = str(provider_dir)
    for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        current = env.get(key, "")
        env[key] = f"{provider_dir}{os.pathsep}{current}" if current else str(provider_dir)
    run(["cargo", "run", "-p", "amc_demo_consumer", "--release"], env=env)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
