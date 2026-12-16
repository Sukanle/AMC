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
    # BMIs consumed by AMC's embedded Clang must come from the host Clang the
    # provider links; a workspace compiler of another build branch is only
    # suitable for compiling the generated code against the workspace.
    amc_cxx = os.environ.get("AMC_MODULE_CXX") or shutil.which("clang++") or cxx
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

        # Multi-file C++ module inputs: a `.cppm` that re-exports another
        # module plus module partitions. Imported interfaces come from a
        # precompiled BMI in `[[import]].flags`, as a real module build does.
        modules = work / "modules"
        modules.mkdir()
        (modules / "base.cppm").write_text(
            "export module demo.base;\n"
            "export namespace base { struct Pair { int a; int b; }; int pair_sum(Pair p); }\n",
            encoding="utf-8",
        )
        (modules / "main.cppm").write_text(
            "export module demo.main;\n"
            "export import demo.base;\n"
            "export namespace demo { struct Holder { base::Pair p; int extra; }; int holder_extra(Holder h); }\n",
            encoding="utf-8",
        )
        base_bmi = modules / "base.pcm"
        precompiled = run(
            [amc_cxx, "-std=c++23", "--precompile", "-x", "c++-module", "base.cppm", "-o", str(base_bmi)],
            cwd=modules,
        )
        if not check(precompiled.returncode == 0, "base module interface precompiles", precompiled.stderr[-400:]):
            return 1
        (modules / "multi.abic.toml").write_text(
            '[package]\nname = "demo_multi"\nversion = "1.0"\n'
            '[[import]]\nlanguage = "cpp"\n'
            'flags = ["-std=c++23", "-fmodule-file=demo.base=base.pcm"]\n'
            'files = ["base.cppm", "main.cppm"]\n'
            'symbols = ["base::Pair", "base::pair_sum", "demo::Holder", "demo::holder_extra"]\n'
            '[[export]]\noutput = "multi.abix"\n',
            encoding="utf-8",
        )
        multi_build = run([str(amc), "build", "-c", str(modules / "multi.abic.toml"), "-B", str(modules / "out")])
        if check(
            multi_build.returncode == 0,
            "multi-file .cppm input with re-export builds",
            (multi_build.stdout + multi_build.stderr)[-600:],
        ):
            multi = run([str(amc), "inspect", str(modules / "out" / "multi.abix")])
            check(
                "types=5 fields=4 functions=2" in multi.stdout,
                "re-exported module surface is merged without duplicate ids",
                multi.stdout + multi.stderr,
            )

        (modules / "reexp.cppm").write_text(
            "export module demo.reexp;\nexport import demo.base;\nexport namespace local { int local_x(); }\n",
            encoding="utf-8",
        )
        (modules / "reexp.abic.toml").write_text(
            '[package]\nname = "demo_reexp"\nversion = "1.0"\n'
            '[[import]]\nlanguage = "cpp"\n'
            'flags = ["-std=c++23", "-fmodule-file=demo.base=base.pcm"]\n'
            'files = ["reexp.cppm"]\n'
            'symbols = ["base::Pair", "base::pair_sum", "local::local_x"]\n'
            '[[export]]\noutput = "reexp.abix"\n',
            encoding="utf-8",
        )
        reexp_build = run([str(amc), "build", "-c", str(modules / "reexp.abic.toml"), "-B", str(modules / "reexp-out")])
        if check(
            reexp_build.returncode == 0,
            "a re-exporting .cppm extracts re-exported declarations",
            (reexp_build.stdout + reexp_build.stderr)[-600:],
        ):
            reexp = run([str(amc), "inspect", str(modules / "reexp-out" / "reexp.abix")])
            check(
                "types=3 fields=2 functions=2" in reexp.stdout,
                "re-exported declarations are part of the artifact",
                reexp.stdout + reexp.stderr,
            )

        (modules / "pp.cppm").write_text(
            "export module pkg:part;\nexport namespace part { struct Part { int v; }; int part_get(Part p); }\n",
            encoding="utf-8",
        )
        (modules / "pm.cppm").write_text(
            "export module pkg;\n"
            "export import :part;\n"
            "export namespace whole { struct Wrap { part::Part p; int extra; }; int wrap_extra(Wrap w); }\n",
            encoding="utf-8",
        )
        part_bmi = modules / "pp.pcm"
        precompiled_part = run(
            [amc_cxx, "-std=c++23", "--precompile", "-x", "c++-module", "pp.cppm", "-o", str(part_bmi)],
            cwd=modules,
        )
        if not check(precompiled_part.returncode == 0, "module partition precompiles", precompiled_part.stderr[-400:]):
            return 1
        (modules / "partition.abic.toml").write_text(
            '[package]\nname = "demo_partition"\nversion = "1.0"\n'
            '[[import]]\nlanguage = "cpp"\n'
            'flags = ["-std=c++23", "-fmodule-file=pkg:part=pp.pcm"]\n'
            'files = ["pp.cppm", "pm.cppm"]\n'
            'symbols = ["part::Part", "part::part_get", "whole::Wrap", "whole::wrap_extra"]\n'
            '[[export]]\noutput = "partition.abix"\n',
            encoding="utf-8",
        )
        partition_build = run(
            [str(amc), "build", "-c", str(modules / "partition.abic.toml"), "-B", str(modules / "partition-out")]
        )
        if check(
            partition_build.returncode == 0,
            "module partition input plus its primary interface builds",
            (partition_build.stdout + partition_build.stderr)[-600:],
        ):
            part_context = run([str(amc), "context", str(modules / "partition-out" / "partition.abix")])
            check(
                "whole::Wrap" in part_context.stdout and "part::Part" in part_context.stdout,
                "partitioned declarations join one artifact",
                part_context.stdout + part_context.stderr,
            )

        # A mixed header + `.cppm` import list keeps header declarations
        # selectable even though another file in the list is a module interface.
        (modules / "a.cppm").write_text("export module demo.a;\nexport struct A { int x; };\n", encoding="utf-8")
        (modules / "b.cppm").write_text("export module demo.b;\nexport struct B { int y; };\n", encoding="utf-8")
        (modules / "ab.h").write_text("struct HeaderT { int z; };\n", encoding="utf-8")
        (modules / "mixed.abic.toml").write_text(
            '[package]\nname = "demo_mixed"\nversion = "1.0"\n'
            '[[import]]\nlanguage = "cpp"\nflags = ["-std=c++23"]\n'
            'files = ["a.cppm", "b.cppm", "ab.h"]\n'
            'symbols = ["A", "B", "HeaderT"]\n'
            '[[export]]\noutput = "mixed.abix"\n',
            encoding="utf-8",
        )
        mixed_build = run([str(amc), "build", "-c", str(modules / "mixed.abic.toml"), "-B", str(modules / "mixed-out")])
        if check(
            mixed_build.returncode == 0,
            "mixed header and .cppm input list builds",
            (mixed_build.stdout + mixed_build.stderr)[-600:],
        ):
            mixed = run([str(amc), "inspect", str(modules / "mixed-out" / "mixed.abix")])
            check(
                "types=4 fields=3 functions=0" in mixed.stdout,
                "header declarations stay selectable beside a .cppm input",
                mixed.stdout + mixed.stderr,
            )

    print(f"  {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
