#!/usr/bin/env python3
"""Generated C++ under the ABIX C/freestanding runtime profile.

Usage:
    freestanding_generated_test.py <build_dir> <source_root>

Builds a small ABI artifact, generates its C++ projection, then compiles a
consumer with `-ffreestanding -fno-exceptions -fno-rtti -nostdlib++` against an
ABIX runtime built with `ABIX_RUNTIME_PROFILE=c`. The smoke exercises both the
generated layout constants and the C-profile lease/module synchronization.

A normal (default-profile) build does not register this test.
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


HEADER = """\
struct Point { int x; int y; };
int point_sum(const Point *p);
"""

CONFIG = """\
[package]
name = "freestanding"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["api.hpp"]
symbols = ["Point", "point_sum"]

[[export]]
output = "fs.abix"
"""

SMOKE = """\
#include "amc_generated.hpp"

#include "SKL/ABIX/Interface/Lease.h"
#include "SKL/ABIX/Interface/ModuleTable.h"

#include <stddef.h>

int main() {
    using namespace skl::abix::poly;

    if (skl::amc::generated::Point_ABIX::size != 8) return 10;
    if (skl::amc::generated::Point_ABIX::align != 4) return 11;
    if (skl::amc::generated::Point_ABIX::x_offset != 0) return 12;
    if (skl::amc::generated::Point_ABIX::y_offset != 4) return 13;

    ModuleControl control;
    control.name = "freestanding-generated";
    if (!activate_module(control)) return 20;
    {
        ModuleLease lease = acquire_lease(control);
        if (!lease.valid()) return 21;
        if (module_lease_count(control) != 1) return 22;
    }
    if (module_lease_count(control) != 0) return 23;
    if (!wait_for_idle_ms(control, 0)) return 24;
    if (!begin_unload(control)) return 25;
    mark_unloaded(control);
    if (module_state(control) != ModuleState::unloaded) return 26;

    ModuleTable table;
    ModuleControl second;
    second.name = "freestanding-table";
    if (table.register_module(second) != ModuleStatus::ok) return 30;
    {
        auto reservation = table.reserve(second.id);
        if (!reservation) return 31;
        if (table.unregister_module(second.id) != ModuleStatus::busy) return 32;
    }
    if (table.unregister_module(second.id) != ModuleStatus::ok) return 33;
    if (table.module_count() != 0) return 34;
    return 0;
}
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def include_roots(source_root: Path) -> list[Path]:
    configured = os.environ.get("ABIX_INCLUDE_DIRS")
    if configured:
        return [Path(path) for path in configured.split(os.pathsep) if path]
    return [
        source_root / "include",
        source_root / "dependencies" / "ABIX" / "include",
        source_root / "dependencies" / "ABIX" / "MICS" / "include",
        source_root / "dependencies" / "ABIX" / "MICS" / "HLMD",
    ]


def find_runtime_libraries(build_dir: Path) -> list[Path]:
    for suffix in (".so", ".dylib", ".a", ".lib"):
        candidates = [
            build_dir / "lib" / f"libabix-runtime-rcu{suffix}",
            build_dir / "lib" / f"libabix-runtime-pool{suffix}",
        ]
        if sys.platform == "win32":
            candidates = [
                build_dir / "lib" / f"abix-runtime-rcu{suffix}",
                build_dir / "lib" / f"abix-runtime-pool{suffix}",
            ]
        if all(path.is_file() for path in candidates):
            return candidates
    return []


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: freestanding_generated_test.py <build_dir> <source_root>", file=sys.stderr)
        return 2
    build_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve()
    amc = build_dir / "bin" / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not amc.is_file() or not cxx:
        print("  [SKIP] amc or a C++ compiler is unavailable")
        return 0
    if sys.platform == "win32":
        print("  [SKIP] the freestanding -nostdlib++ probe is POSIX-only")
        return 0

    libraries = find_runtime_libraries(build_dir)
    if not libraries:
        print(f"  [FAIL] ABIX runtime libraries not found under {build_dir / 'lib'}", file=sys.stderr)
        return 1

    passed = failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"  [PASS] {message}")
        else:
            failed += 1
            print(f"  [FAIL] {message}" + (f" :: {detail}" if detail else ""))
        return ok

    def run(args, **kwargs):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)

    with tempfile.TemporaryDirectory(prefix="amc-freestanding-") as temporary:
        work = Path(temporary)
        (work / "api.hpp").write_text(HEADER, encoding="utf-8")
        config = work / "api.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")

        build = run([str(amc), "build", "-c", str(config), "-B", str(work / "out")])
        if not check(build.returncode == 0, "fixture artifact builds", build.stderr[-400:]):
            return 1
        artifact = work / "out" / "fs.abix"
        generated = work / "gen"
        generate = run([str(amc), "generate", str(artifact), "-l", "cpp", "-o", str(generated)])
        if not check(generate.returncode == 0, "C++ projection generates", generate.stderr[-400:]):
            return 1

        (work / "smoke.cpp").write_text(SMOKE, encoding="utf-8")
        includes = [f"-I{generated}"] + [f"-I{root}" for root in include_roots(source_root)]
        link_dir = build_dir / "lib"
        smoke = work / "smoke"
        command = [
            cxx,
            "-std=c++17",
            "-ffreestanding",
            "-fno-exceptions",
            "-fno-rtti",
            "-fno-threadsafe-statics",
            "-nostdlib++",
            "-DSKL_ABIX_PROFILE_C=1",
            "-pthread",
            *includes,
            str(work / "smoke.cpp"),
            f"-L{link_dir}",
            "-labix-runtime-rcu",
            "-labix-runtime-pool",
            f"-Wl,-rpath,{link_dir}",
            "-o",
            str(smoke),
        ]
        compile_result = run(command)
        if not check(
            compile_result.returncode == 0, "generated C++ compiles without libstdc++", compile_result.stderr[-800:]
        ):
            return 1

        run_result = run([str(smoke)])
        check(run_result.returncode == 0, "freestanding generated smoke runs", run_result.stderr[-400:])

        size_tool = shutil.which("llvm-size") or shutil.which("size")
        if size_tool:
            size = run([size_tool, str(smoke)])
            check(size.returncode == 0, "size report is available", size.stderr[-200:])
            if size.returncode == 0:
                print("  size:")
                for line in size.stdout.splitlines():
                    print(f"    {line}")

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
