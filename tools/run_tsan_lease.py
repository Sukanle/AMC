#!/usr/bin/env python3
"""Build and run the lease concurrency gate under ThreadSanitizer.

Usage:
    tools/run_tsan_lease.py [--build-dir DIR] [--jobs N]

The normal AMC build is untouched. A separate build directory is configured
with `-DAMC_TSAN=ON`; only the lease targets are instrumented, so this does not
need to build or instrument the Clang/LLVM frontend.

The gate contains:
  * `amc-lease-interleaving-test`: state x event table plus an exhaustive
    cooperative interleaving of a 3-thread x 5-event module program;
  * `amc-lease-host-tsan-test`: the real blocking pin/unpin/unregister/close
    stress test, with LeaseRegistry.cpp compiled into the TSan target.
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
    parser.add_argument("--build-dir", default=str(root / "build" / "Tsan"))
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
        "-DAMC_TSAN=ON",
        "-DAMC_BUILD_TESTS=ON",
        "-DAMC_BUILD_BENCHMARKS=OFF",
        "-DAMC_BUILD_AUE=OFF",
    ]
    configure.extend(compiler_launcher_flags())
    if fresh and shutil.which("ninja"):
        configure[1:1] = ["-G", "Ninja"]

    if not args.skip_configure:
        if run(configure, root) != 0:
            print("configure failed", file=sys.stderr)
            return 1

    build = [
        "cmake",
        "--build",
        str(build_dir),
        "--target",
        "amc-lease-interleaving-test",
        "amc-lease-host-tsan-test",
        "--parallel",
        str(args.jobs),
    ]
    if run(build, root) != 0:
        print("build failed", file=sys.stderr)
        return 1

    test = [
        "ctest",
        "--test-dir",
        str(build_dir),
        "--output-on-failure",
        "-R",
        "amc-lease-(interleaving|host-tsan)-test",
    ]
    return run(test, root)


if __name__ == "__main__":
    sys.exit(main())
