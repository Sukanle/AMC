#!/usr/bin/env python3
"""Build AMC against the ABIX C/freestanding runtime profile and run the gate.

Usage:
    tools/run_c_profile.py [--build-dir DIR] [--jobs N] [--skip-configure]

The profile removes `std::mutex`, `std::condition_variable` and
`std::unordered_map` from the ABIX runtime headers. AMC compiles its own code
with `SKL_ABIX_PROFILE_C=1` so every TU that touches a `ModuleControl` agrees
on the wait-state layout, then `amc-freestanding-generated-test` compiles an
AMC-generated C++ projection and a lease/module smoke with
`-ffreestanding -fno-exceptions -fno-rtti -nostdlib++`.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


def run(command: list[str], cwd: Path) -> int:
    print("+", " ".join(str(part) for part in command), flush=True)
    return subprocess.call(command, cwd=str(cwd))


def compiler_launcher_flags() -> list[str]:
    ccache = shutil.which("ccache")
    if not ccache:
        return []
    return [
        f"-DCMAKE_C_COMPILER_LAUNCHER={ccache}",
        f"-DCMAKE_CXX_COMPILER_LAUNCHER={ccache}",
    ]


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default=str(root / "build" / "CProfile"))
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    parser.add_argument("--skip-configure", action="store_true")
    args = parser.parse_args()

    build_dir = Path(args.build_dir).resolve()
    fresh = not build_dir.exists()
    configure = [
        "cmake",
        "-S",
        str(root),
        "-B",
        str(build_dir),
        "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
        "-DAMC_ABIX_RUNTIME_PROFILE=c",
        "-DAMC_BUILD_TESTS=ON",
        "-DAMC_BUILD_BENCHMARKS=OFF",
        "-DAMC_BUILD_AUE=OFF",
    ]
    configure.extend(compiler_launcher_flags())
    if fresh and shutil.which("ninja"):
        configure[1:1] = ["-G", "Ninja"]

    if not args.skip_configure and run(configure, root) != 0:
        print("configure failed", file=sys.stderr)
        return 1

    build = ["cmake", "--build", str(build_dir), "--target", "amc", "amc-cpp", "--parallel", str(args.jobs)]
    if run(build, root) != 0:
        print("build failed", file=sys.stderr)
        return 1

    test = ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "-R", "amc-freestanding-generated-test"]
    return run(test, root)


if __name__ == "__main__":
    sys.exit(main())
