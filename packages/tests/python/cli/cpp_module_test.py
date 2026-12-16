#!/usr/bin/env python3
"""C++ module interface input and projection.

Usage:
    cpp_module_test.py <amc_bin_dir>

Covers the two C++23 module directions:

  * a `.cppm` input only exposes declarations in an exported context; selecting
    a non-exported declaration fails instead of silently recording it;
  * `amc generate -l cpp` writes `amc_generated.cppm`, which a C++23 consumer
    can import as `skl.amc.generated.<package>` without including the header.
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from buildenv import module_flags, workspace_flags  # noqa: E402

MODULE_SOURCE = """\
export module demo.api;

namespace demo {
struct Hidden { int secret; };
int internal_value(int value);

export struct Point {
    int x;
    int y;
};
export int add(Point a, Point b) noexcept;
}
"""

EXPORTED_CONFIG = """\
[package]
name = "demo_api"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++23"]
files = ["api.cppm"]
symbols = ["demo::Point", "demo::add"]

[[export]]
output = "demo.abix"
"""

HIDDEN_CONFIG = """\
[package]
name = "demo_api"
version = "1.0"

[[import]]
language = "cpp"
flags = ["-std=c++23"]
files = ["api.cppm"]
symbols = ["demo::Point", "demo::Hidden"]

[[export]]
output = "hidden.abix"
"""


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: cpp_module_test.py <amc_bin_dir>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    amc = bin_dir / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not amc.is_file():
        print(f"amc not found at {amc}", file=sys.stderr)
        return 2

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

    with tempfile.TemporaryDirectory(prefix="amc-cpp-module-") as temporary:
        work = Path(temporary)
        root = work / "input"
        root.mkdir()
        (root / "api.cppm").write_text(MODULE_SOURCE, encoding="utf-8")
        exported_config = root / "api.abic.toml"
        exported_config.write_text(EXPORTED_CONFIG, encoding="utf-8")
        hidden_config = root / "hidden.abic.toml"
        hidden_config.write_text(HIDDEN_CONFIG, encoding="utf-8")

        built = run([str(amc), "build", "-c", str(exported_config), "-B", str(root / "out")])
        if not check(built.returncode == 0, ".cppm exported interface builds", (built.stdout + built.stderr)[-600:]):
            return 1
        artifact = root / "out" / "demo.abix"
        inspected = run([str(amc), "inspect", str(artifact)])
        check(
            inspected.returncode == 0 and "types=3 fields=2 functions=1" in inspected.stdout,
            ".cppm artifact records only the exported surface",
            inspected.stdout + inspected.stderr,
        )

        rejected = run([str(amc), "build", "-c", str(hidden_config), "-B", str(root / "hidden-out")])
        check(
            rejected.returncode != 0 and "demo::Hidden" in (rejected.stdout + rejected.stderr),
            "selecting a non-exported .cppm declaration fails",
            (rejected.stdout + rejected.stderr)[-600:],
        )

        generated = root / "gen"
        result = run([str(amc), "generate", str(artifact), "-l", "cpp", "-o", str(generated)])
        if not check(result.returncode == 0, "C++ projection generates", (result.stdout + result.stderr)[-600:]):
            return 1
        module_path = generated / "amc_generated.cppm"
        if not check(module_path.is_file(), "C++ projection writes amc_generated.cppm"):
            return 1
        module_text = module_path.read_text(encoding="utf-8")
        check(
            "export module skl.amc.generated.demo_api;" in module_text,
            "generated module declares skl.amc.generated.<package>",
        )
        check(
            "export import skl.abix.model;" in module_text and "export import skl.abix.runtime;" in module_text,
            "generated module re-exports the ABIX modules its projection uses",
        )
        check(
            "export namespace skl::amc::generated {" in module_text,
            "generated module exports the projection namespace",
        )

        if not cxx:
            check(False, "a C++ compiler is needed to import the generated module")
            return 1
        precompile = work / "generated.pcm"
        compiled = run(
            [
                cxx,
                "-std=c++23",
                "--precompile",
                *module_flags(),
                *workspace_flags(),
                str(module_path),
                "-o",
                str(precompile),
            ]
        )
        if not check(
            compiled.returncode == 0, "generated .cppm precompiles", (compiled.stdout + compiled.stderr)[-800:]
        ):
            return 1
        consumer = work / "consumer.cppm"
        consumer.write_text(
            "export module demo.consumer;\n"
            "import skl.amc.generated.demo_api;\n"
            "export int size_of_point() {\n"
            "    return int(skl::amc::generated::demo_api::demo_Point_ABIX::size);\n"
            "}\n",
            encoding="utf-8",
        )
        checked = run(
            [
                cxx,
                "-std=c++23",
                "-fsyntax-only",
                *module_flags(),
                *workspace_flags(),
                f"-fmodule-file=skl.amc.generated.demo_api={precompile}",
                str(consumer),
            ]
        )
        check(
            checked.returncode == 0,
            "a consumer imports the generated module without the header",
            (checked.stdout + checked.stderr)[-800:],
        )

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
