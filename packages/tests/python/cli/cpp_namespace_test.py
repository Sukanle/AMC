#!/usr/bin/env python3
"""C++ projection namespace isolation.

Usage:
    cpp_namespace_test.py <amc_bin_dir> [source_root]

Two artifacts can declare the same source type and function names. Their C++
projections must live under `skl::amc::generated::<package>` so a translation
unit can include both headers without an ODR/unqualified-name collision. The
package namespace is sanitized from the `.abic.toml` package name.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from buildenv import (  # noqa: E402
    abix_libraries,
    abix_objects,
    compiler_env,
    module_flags,
    workspace_flags,
    workspace_ldflags,
)

HEADER = """\
struct Shared { int value; };
int shared_value(const Shared *value);
"""

CONFIG = """\
[package]
name = "{package}"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++17"]
files = ["api.hpp"]
symbols = ["Shared", "shared_value"]

[[export]]
output = "ns.abix"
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


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: cpp_namespace_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not amc.is_file() or not cxx:
        print("  [SKIP] amc or a C++ compiler is unavailable")
        return 0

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

    with tempfile.TemporaryDirectory(prefix="amc-cpp-namespace-") as temporary:
        work = Path(temporary)
        outputs = {}
        for package, namespace in (("pkg_a", "pkg_a"), ("my-lib", "my_lib")):
            root = work / package
            root.mkdir()
            (root / "api.hpp").write_text(HEADER, encoding="utf-8")
            config = root / "api.abic.toml"
            config.write_text(CONFIG.format(package=package), encoding="utf-8")
            built = run([str(amc), "build", "-c", str(config), "-B", str(root / "out")])
            if not check(built.returncode == 0, f"{package}: artifact builds", built.stderr[-400:]):
                return 1
            generated = root / "gen"
            result = run([str(amc), "generate", str(root / "out" / "ns.abix"), "-l", "cpp", "-o", str(generated)])
            if not check(result.returncode == 0, f"{package}: C++ projection generates", result.stderr[-400:]):
                return 1
            text = (generated / "amc_generated.hpp").read_text(encoding="utf-8")
            check(f"inline namespace {namespace}" in text, f"{package}: package namespace is {namespace}")
            outputs[package] = generated

            lua = root / "lua"
            result = run([str(amc), "generate", str(root / "out" / "ns.abix"), "-l", "lua", "-o", str(lua)])
            if check(result.returncode == 0, f"{package}: Lua contract generates", result.stderr[-400:]):
                lua_text = (lua / "amc_lua_contract.hpp").read_text(encoding="utf-8")
                check(
                    f"inline namespace {namespace}" in lua_text and "lua_contract" in lua_text,
                    f"{package}: Lua contract carries the package namespace",
                )

        consumer = work / "consumer.cpp"
        imports = (
            "// The projection's descriptors are ABIX module types.\n"
            "import skl.abix.model;\n"
            "import skl.abix.metadata;\n"
            "import skl.abix.runtime;\n"
        )
        consumer.write_text(
            imports + '#include "pkg_a/gen/amc_generated.hpp"\n'
            '#include "my-lib/gen/amc_generated.hpp"\n'
            "static_assert(skl::amc::generated::pkg_a::Shared_ABIX::size == 4);\n"
            "static_assert(skl::amc::generated::my_lib::Shared_ABIX::size == 4);\n"
            "int main() { return 0; }\n",
            encoding="utf-8",
        )
        flags = [f"-I{root}" for root in include_roots(source_root)]
        compiled = run(
            [
                cxx,
                "-std=c++23",
                "-fsyntax-only",
                *module_flags(),
                *workspace_flags(),
                str(consumer),
                f"-I{work}",
                *flags,
            ]
        )
        check(
            compiled.returncode == 0,
            "two artifacts with the same type name compile in one TU",
            (compiled.stdout + compiled.stderr)[-600:],
        )

        # A single-artifact TU keeps the historical `generated::Name` spelling:
        # the package namespace is inline.
        legacy = work / "legacy.cpp"
        legacy.write_text(
            imports + '#include "pkg_a/gen/amc_generated.hpp"\n'
            "static_assert(skl::amc::generated::Shared_ABIX::size == 4);\n"
            "int main() { return 0; }\n",
            encoding="utf-8",
        )
        compiled = run(
            [cxx, "-std=c++23", "-fsyntax-only", *module_flags(), *workspace_flags(), str(legacy), f"-I{work}", *flags]
        )
        check(
            compiled.returncode == 0,
            "the single-artifact historical namespace remains valid",
            (compiled.stdout + compiled.stderr)[-600:],
        )

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
