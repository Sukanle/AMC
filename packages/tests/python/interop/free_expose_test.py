#!/usr/bin/env python3
"""Explicit C++ free-function export test.

Usage:
    free_expose_test.py <amc_bin_dir> [source_root]

Proves the `[[cpp.bring]]` loop: a plain C++ namespace function is recorded
through the Clang frontend and AMC generates an `extern "C"` wrapper plus its
ABI function entry, without the producer hand-writing `extern "C"`. A consumer
calls the generated symbols through the shared module, and the Rust projection
carries the same ABI entry points.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
IS_WINDOWS = sys.platform == "win32"
IS_MACOS = sys.platform == "darwin"

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
try:
    from buildenv import abix_libraries, abix_objects, module_flags as abix_module_flags
    from buildenv import workspace_flags, workspace_ldflags
except Exception:  # direct invocation without run.py: keep the non-module checks only

    def abix_module_flags():
        return []

    def abix_objects():
        return []

    def abix_libraries():
        return []

    def workspace_flags():
        return []

    def workspace_ldflags():
        return []


def exe_name(base: str) -> str:
    return base + ".exe" if IS_WINDOWS else base


def module_path(work: str, base: str) -> str:
    if IS_MACOS:
        return os.path.join(work, "lib" + base + ".dylib")
    if IS_WINDOWS:
        return os.path.join(work, base + ".dll")
    return os.path.join(work, "lib" + base + ".so")


def module_flags(work: str, base: str) -> list:
    if IS_WINDOWS:
        return ["-Wl,--export-all-symbols", "-Wl,--out-implib," + os.path.join(work, "lib" + base + ".dll.a")]
    return []


def compiler_runtime_flags(cxx: str) -> list:
    """Rpath flags for the C++ runtime the chosen compiler links against."""
    if IS_WINDOWS or IS_MACOS:
        return []
    flags = []
    for library in ("libstdc++.so.6", "libgcc_s.so.1"):
        result = subprocess.run([cxx, f"-print-file-name={library}"], capture_output=True, text=True)
        path = result.stdout.strip()
        if os.path.isabs(path) and os.path.isfile(path):
            flags.append("-Wl,-rpath," + os.path.dirname(path))
    return flags


def runtime_env(work: str) -> dict:
    env = dict(os.environ)
    if IS_WINDOWS:
        env["PATH"] = os.pathsep.join([work, env.get("PATH", "")])
    else:
        dirs = [work]
        for directory in ("/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/lib64", "/lib64"):
            if os.path.isdir(directory):
                dirs.append(directory)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join([work, env.get("DYLD_LIBRARY_PATH", "")])
    return env


if "--keep-artifacts" in sys.argv:
    os.environ["KEEP_ARTIFACTS"] = "1"
KEEP_ARTIFACTS = os.environ.get("KEEP_ARTIFACTS", "") == "1"


def main() -> int:
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    if not argv:
        print("usage: free_expose_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = os.path.abspath(argv[0])
    amc = os.path.join(bin_dir, exe_name("amc"))
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    missing = []
    if not os.path.isfile(amc):
        missing.append("amc")
    if not cxx:
        missing.append("a C++ compiler")
    if missing:
        print("  [SKIP] explicit free-function export needs: " + ", ".join(missing))
        return 0

    passed = 0
    failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print("  [PASS] " + message)
        else:
            failed += 1
            print("  [FAIL] " + message + ((" :: " + detail) if detail else ""))
        return ok

    def run(args, env=None):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env)

    def config_sources(path):
        """Read `[[config_source]]` entries from an `.abix.meta` sidecar."""
        if not os.path.isfile(path):
            return []
        entries = []
        current = None
        for raw in open(path, encoding="utf-8").read().splitlines():
            line = raw.strip()
            if line == "[[config_source]]":
                current = {}
                entries.append(current)
                continue
            if not line or line.startswith("["):
                current = None
                continue
            if current is not None and "=" in line:
                key, value = line.split("=", 1)
                value = value.strip()
                if value.startswith('"') and value.endswith('"'):
                    value = value[1:-1]
                current[key.strip()] = value
        return entries

    def find_source(entries, table, identity, origin, attribute=None, value=None):
        for entry in entries:
            if entry.get("table") != table or entry.get("identity") != identity:
                continue
            if entry.get("origin") != origin:
                continue
            if attribute is not None and entry.get("attribute") != attribute:
                continue
            if value is not None and entry.get("value") != value:
                continue
            return entry
        return None

    work = os.environ.get("AMC_INTEROP_WORK_DIR") or tempfile.mkdtemp(prefix="amc-free-expose.")
    fixture = os.path.join(SCRIPT_DIR, "expose")
    for name in ("free_api.hpp", "free_api.abic.toml"):
        shutil.copy(os.path.join(fixture, name), os.path.join(work, name))

    r = run([amc, "build", "-c", os.path.join(work, "free_api.abic.toml"), "-B", os.path.join(work, "out")])
    if not check(
        r.returncode == 0, "amc build recorded the free functions and generated wrappers", (r.stdout + r.stderr)[-400:]
    ):
        return 1
    thunks = os.path.join(work, "free_thunks.cpp")
    if not check(os.path.isfile(thunks), "free_thunks.cpp was generated"):
        return 1
    check(
        not os.path.isdir(os.path.join(work, "generated", "abix")),
        "an explicit [thunks] output keeps the legacy path without generating generated/abix",
    )
    text = open(thunks, encoding="utf-8").read()
    check(
        'extern "C"' in text and "abix_math__add(" in text and "::math::add(" in text,
        'a namespace function becomes an extern "C" wrapper calling the source function',
    )
    check("math_weighted(" in text and "::math::weighted(" in text, "an `as` symbol overrides the exported name")
    check(
        "math_pick_i(" in text and "::math::pick(" in text,
        "a params/returns selector picks one overload of a free function",
    )
    check(
        re.search(r"abix_math__pick_[0-9a-f]+\(", text) is not None,
        "an overloaded free function without `as` gets a deterministic identity suffix",
    )
    check("import skl.abix.interface" not in text, "a free-function-only thunk source needs no ABIX import")

    config_text = open(os.path.join(work, "free_api.abic.toml"), encoding="utf-8").read()
    bad_selector = os.path.join(work, "bad_selector.abic.toml")
    open(bad_selector, "w", encoding="utf-8").write(config_text.replace('params = ["int32_t"]', 'params = ["int64_t"]'))
    r = run([amc, "build", "-c", bad_selector, "-B", os.path.join(work, "bad_out")])
    check(
        r.returncode != 0
        and "selector matches no overload" in (r.stdout + r.stderr)
        and "available:" in (r.stdout + r.stderr),
        "a selector that matches no overload fails closed with the candidate list",
        (r.stdout + r.stderr)[-400:],
    )
    no_selector = os.path.join(work, "no_selector.abic.toml")
    open(no_selector, "w", encoding="utf-8").write(
        config_text.replace('params = ["int32_t"]\nreturns = "int32_t"\n', "").replace('params = ["double"]\n', "")
    )
    r = run([amc, "build", "-c", no_selector, "-B", os.path.join(work, "no_sel_out")])
    check(
        r.returncode != 0 and "function is overloaded" in (r.stdout + r.stderr),
        "an overload set without a selector fails closed",
        (r.stdout + r.stderr)[-400:],
    )

    abix = os.path.join(work, "out", "free_api.abix")
    r = run([amc, "query", abix, "--function", "abix_math__add"])
    check(
        r.returncode == 0 and "functions matches=1" in r.stdout,
        "the generated wrapper is an ABI function entry",
        (r.stdout + r.stderr)[-400:],
    )
    r = run([amc, "query", abix, "--function", "math_weighted"])
    check(
        r.returncode == 0 and "functions matches=1" in r.stdout,
        "the custom symbol is an ABI function entry",
        (r.stdout + r.stderr)[-400:],
    )

    match = re.search(r"signature=(0X[0-9A-Fa-f]{32})", r.stdout)
    if not check(match is not None, "amc query reports the wrapper signature", r.stdout[-300:]):
        return 1
    signature = match.group(1)
    r = run([amc, "metadata", abix, "--lookup-export", signature, "--name", "math_weighted"])
    check(
        r.returncode == 0
        and "status=found" in r.stdout
        and "function=math_weighted" in r.stdout
        and "symbol=math_weighted" in r.stdout,
        "the C ABI export table resolves a wrapper by signature hash and canonical name",
        (r.stdout + r.stderr)[-400:],
    )
    r = run([amc, "metadata", abix, "--lookup-export", signature, "--name", "not_a_symbol"])
    check(
        r.returncode == 1
        and "status=not_found" in r.stdout
        and "hash_candidates=1" in r.stdout
        and "full_matches=0" in r.stdout,
        "a hash candidate with a different canonical name is a collision, not a match",
        (r.stdout + r.stderr)[-400:],
    )
    r = run([amc, "metadata", abix, "--no-names", "--lookup-export", signature, "--name", "math_weighted"])
    check(
        r.returncode != 0 and "has no names" in r.stderr,
        "canonical-name verification fails closed when names are stripped",
        (r.stdout + r.stderr)[-400:],
    )

    module = module_path(work, "free_api")
    r = run([cxx, "-std=c++17", "-fPIC", "-shared", "-O2", thunks, "-o", module] + module_flags(work, "free_api"))
    if not check(r.returncode == 0, "the generated wrapper source compiles", r.stderr[-400:]):
        return 1

    consumer_src = os.path.join(work, "free_consumer.cpp")
    open(consumer_src, "w", encoding="utf-8").write(
        '#include "free_api.hpp"\n'
        "#include <cstdint>\n"
        "#include <cstdio>\n"
        'extern "C" int64_t abix_math__add(math::Point a, math::Point b);\n'
        'extern "C" int64_t math_weighted(math::Point point, std::int32_t scale);\n'
        'extern "C" std::int32_t math_pick_i(std::int32_t value);\n'
        "int main() {\n"
        "    math::Point a{1, 2};\n"
        "    math::Point b{3, 4};\n"
        "    if (abix_math__add(a, b) != 10) return 1;\n"
        "    if (math_weighted(a, 7) != 21) return 2;\n"
        "    if (math_pick_i(5) != 5) return 3;\n"
        '    std::printf("free expose: OK\\n");\n'
        "    return 0;\n"
        "}\n"
    )
    consumer = os.path.join(work, exe_name("free_consumer"))
    r = run(
        [cxx, "-std=c++17", consumer_src, "-I" + work, "-L" + work, "-lfree_api", "-o", consumer]
        + ([] if IS_WINDOWS else ["-Wl,-rpath," + work])
    )
    if check(r.returncode == 0, "the C++ consumer compiles against the generated symbols", r.stderr[-400:]):
        r = run([consumer], env=runtime_env(work))
        check(
            r.returncode == 0 and "free expose: OK" in r.stdout,
            "the C++ consumer calls the generated free-function wrappers",
            (r.stdout + r.stderr)[-400:],
        )

    gen = os.path.join(work, "gen_rust")
    os.makedirs(gen, exist_ok=True)
    r = run([amc, "generate", abix, "-l", "rust", "-o", gen])
    if check(r.returncode == 0, "amc generate -l rust for the free functions", (r.stdout + r.stderr)[-400:]):
        generated = open(os.path.join(gen, "amc_generated.rs"), encoding="utf-8").read()
        check(
            "abix_math__add" in generated and "math_weighted" in generated,
            "the Rust projection carries the generated wrapper entry points",
        )

    # C++ projection: consumer-side call wrappers for C ABI export entries.
    gen_cpp = os.path.join(work, "gen_cpp")
    os.makedirs(gen_cpp, exist_ok=True)
    r = run([amc, "generate", abix, "-l", "cpp", "-o", gen_cpp])
    if check(r.returncode == 0, "amc generate -l cpp for the free functions", (r.stdout + r.stderr)[-400:]):
        cpp_header = open(os.path.join(gen_cpp, "amc_generated.hpp"), encoding="utf-8").read()
        cpp_module = open(os.path.join(gen_cpp, "amc_generated.cppm"), encoding="utf-8").read()
        check(
            "namespace _amc_extern {" in cpp_header
            and re.search(r'extern "C" (?:long|long long|__int64) math_weighted\(', cpp_header) is not None
            and "inline int math_pick_i(int value)" in cpp_header,
            "the C++ header projection emits extern-C declarations and typed call wrappers",
        )
        check(
            re.search(r"inline [^\n]* math_weighted\(math::Point point, .* scale\)", cpp_header) is not None,
            "the C++ header projection wraps functions with native record parameters",
        )
        check(
            "export module skl.amc.generated.free_api;" in cpp_module
            and "inline int math_pick_i(int value)" in cpp_module,
            "the C++ module projection exports primitive-signature call wrappers",
        )
        check(
            re.search(r"inline [^\n]* math_weighted\(", cpp_module) is None,
            "the C++ module projection skips native record signatures it cannot declare",
        )
        if abix_module_flags():
            pcm = os.path.join(work, "free_api_generated.pcm")
            r = run(
                [
                    cxx,
                    "-std=c++23",
                    "--precompile",
                    *abix_module_flags(),
                    *workspace_flags(),
                    os.path.join(gen_cpp, "amc_generated.cppm"),
                    "-o",
                    pcm,
                ]
            )
            if check(r.returncode == 0, "the generated C++ projection module precompiles", r.stderr[-800:]):
                consumer_cpp = os.path.join(work, "cpp_projection_consumer.cpp")
                open(consumer_cpp, "w", encoding="utf-8").write(
                    "import skl.amc.generated.free_api;\n"
                    "#include <cstdio>\n"
                    "int main() {\n"
                    "    if (skl::amc::generated::free_api::math_pick_i(7) != 7) return 1;\n"
                    '    std::printf("cpp projection: OK\\n");\n'
                    "    return 0;\n"
                    "}\n"
                )
                consumer = os.path.join(work, exe_name("cpp_projection_consumer"))
                r = run(
                    [
                        cxx,
                        "-std=c++23",
                        *abix_module_flags(),
                        *workspace_flags(),
                        "-fmodule-file=skl.amc.generated.free_api=" + pcm,
                        consumer_cpp,
                        "-L" + work,
                        "-lfree_api",
                        "-o",
                        consumer,
                    ]
                    + ([] if IS_WINDOWS else ["-Wl,-rpath," + work])
                    + workspace_ldflags()
                    + compiler_runtime_flags(cxx)
                )
                if check(
                    r.returncode == 0,
                    "a consumer imports the C++ projection and calls its wrapper",
                    (r.stdout + r.stderr)[-800:],
                ):
                    r = run([consumer], env=runtime_env(work))
                    check(
                        r.returncode == 0 and "cpp projection: OK" in r.stdout,
                        "the C++ projection wrapper calls the C ABI entry at runtime",
                        (r.stdout + r.stderr)[-400:],
                    )
        else:
            print("  [SKIP] C++ projection module compile (AMC_MODULE_FLAGS/AMC_WORKSPACE_FLAGS unset)")

    # `.cppm` end-to-end: a module interface function wrapped with [[cpp.bring]],
    # compiled as a module and linked into a consumer that imports the module.
    cppm_dir = os.path.join(work, "cppm")
    os.makedirs(cppm_dir, exist_ok=True)
    open(os.path.join(cppm_dir, "mathmod.cppm"), "w", encoding="utf-8").write(
        "module;\n"
        "#include <stdint.h>\n"
        "export module mathmod;\n"
        "\n"
        "export struct Point { int32_t x; int32_t y; };\n"
        "export inline int64_t add(Point a, Point b) { return int64_t(a.x) + a.y + b.x + b.y; }\n"
    )
    open(os.path.join(cppm_dir, "mathmod.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "mathmod"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "mathmod.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["mathmod.cppm"]\n'
        'symbols = ["Point", "add"]\n'
        "\n"
        "[[cpp.bring]]\n"
        'function = "add"\n'
        'as = "mathmod_add"\n'
        "\n"
        "[thunks]\n"
        'output = "math_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(cppm_dir, "mathmod.abic.toml"), "-B", os.path.join(cppm_dir, "out")])
    if check(
        r.returncode == 0 and os.path.isfile(os.path.join(cppm_dir, "math_thunks.cpp")),
        ".cppm expose build generates the thunk source",
        (r.stdout + r.stderr)[-400:],
    ):
        cppm_thunks = os.path.join(cppm_dir, "math_thunks.cpp")
        thunk_text = open(cppm_thunks, encoding="utf-8").read()
        check(
            "import mathmod;" in thunk_text and '#include "mathmod.cppm"' not in thunk_text,
            "the generated thunk imports a .cppm module instead of including it",
        )
        cppm_pcm = os.path.join(cppm_dir, "mathmod.pcm")
        cppm_obj = os.path.join(cppm_dir, "mathmod.o")
        thunks_obj = os.path.join(cppm_dir, "math_thunks.o")
        r1 = run(
            [
                cxx,
                "-std=c++23",
                "-x",
                "c++-module",
                "--precompile",
                os.path.join(cppm_dir, "mathmod.cppm"),
                "-o",
                cppm_pcm,
            ]
        )
        r2 = run([cxx, "-std=c++23", "-c", cppm_pcm, "-o", cppm_obj]) if r1.returncode == 0 else r1
        r3 = (
            run(
                [
                    cxx,
                    "-std=c++23",
                    "-fmodule-file=mathmod=" + cppm_pcm,
                    "-c",
                    cppm_thunks,
                    "-o",
                    thunks_obj,
                ]
            )
            if r2.returncode == 0
            else r2
        )
        if check(
            r1.returncode == 0 and r2.returncode == 0 and r3.returncode == 0,
            "the .cppm interface and generated thunk compile with the BMI",
            (r1.stderr + r2.stderr + r3.stderr)[-600:],
        ):
            cppm_consumer_src = os.path.join(cppm_dir, "cppm_consumer.cpp")
            open(cppm_consumer_src, "w", encoding="utf-8").write(
                "import mathmod;\n"
                "#include <cstdint>\n"
                "#include <cstdio>\n"
                'extern "C" std::int64_t mathmod_add(Point a, Point b);\n'
                "int main() {\n"
                "    Point a{1, 2};\n"
                "    Point b{3, 4};\n"
                "    if (mathmod_add(a, b) != 10) return 1;\n"
                '    std::printf("cppm expose: OK\\n");\n'
                "    return 0;\n"
                "}\n"
            )
            cppm_consumer = os.path.join(cppm_dir, exe_name("cppm_consumer"))
            r = run(
                [
                    cxx,
                    "-std=c++23",
                    "-fmodule-file=mathmod=" + cppm_pcm,
                    cppm_consumer_src,
                    cppm_obj,
                    thunks_obj,
                    "-o",
                    cppm_consumer,
                ]
            )
            if check(r.returncode == 0, "the .cppm consumer links the generated wrapper", r.stderr[-600:]):
                r = run([cppm_consumer])
                check(
                    r.returncode == 0 and "cppm expose: OK" in r.stdout,
                    "the .cppm module consumer calls the generated wrapper",
                    (r.stdout + r.stderr)[-400:],
                )

    # C++ source marker `[[amc(expose)]]`: auto-selects marked types/functions
    # without TOML `[[expose]].symbols` or `[[cpp.bring]]`, and overrides a
    # matching TOML `[[cpp.bring]]` declaration.
    marker_dir = os.path.join(work, "marker")
    os.makedirs(marker_dir, exist_ok=True)
    open(os.path.join(marker_dir, "marker_api.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "struct [[amc(expose)]] Point { int32_t x; int32_t y; };\n"
        "[[amc(expose)]]\n"
        "inline int64_t add(Point a, Point b) { return int64_t(a.x) + a.y + b.x + b.y; }\n"
    )
    open(os.path.join(marker_dir, "marker_api.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "marker_api"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "marker_api.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["marker_api.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "marker_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(marker_dir, "marker_api.abic.toml"), "-B", os.path.join(marker_dir, "out")]
    )
    if check(
        r.returncode == 0 and os.path.isfile(os.path.join(marker_dir, "marker_thunks.cpp")),
        "a C++ [[amc(expose)]] marker auto-selects marked types/functions without TOML symbols",
        (r.stdout + r.stderr)[-400:],
    ):
        marker_text = open(os.path.join(marker_dir, "marker_thunks.cpp"), encoding="utf-8").read()
        check(
            "abix_add(" in marker_text and "::add(" in marker_text,
            "a marked function gets a generated C ABI wrapper without [[cpp.bring]]",
        )
        r = run([amc, "inspect", os.path.join(marker_dir, "out", "marker_api.abix")])
        check(
            r.returncode == 0 and "functions=2" in r.stdout and "fields=2" in r.stdout,
            "the marked struct and function are recorded in the artifact",
            r.stdout + r.stderr,
        )
        marker_sources = config_sources(os.path.join(marker_dir, "out", "marker_api.abix.meta"))
        check(
            find_source(marker_sources, "cpp.bring", "add", "source", attribute="amc(expose)") is not None
            and find_source(marker_sources, "expose", "Point", "source", attribute="amc(expose)") is not None,
            ".abix.meta records source provenance for [[amc(expose)]] markers",
            repr(marker_sources)[-500:],
        )
    open(os.path.join(marker_dir, "override.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "marker_api"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "override.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["marker_api.hpp"]\n'
        "\n"
        "[[cpp.bring]]\n"
        'function = "add"\n'
        'as = "toml_add"\n'
        "\n"
        "[thunks]\n"
        'output = "override_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(marker_dir, "override.abic.toml"),
            "-B",
            os.path.join(marker_dir, "override_out"),
        ]
    )
    if check(
        r.returncode == 0 and os.path.isfile(os.path.join(marker_dir, "override_thunks.cpp")),
        "the source marker build with a conflicting TOML declaration succeeds",
        (r.stdout + r.stderr)[-400:],
    ):
        override_text = open(os.path.join(marker_dir, "override_thunks.cpp"), encoding="utf-8").read()
        check(
            "abix_add(" in override_text and "toml_add" not in override_text,
            "a source [[amc(expose)]] marker overrides the matching [[cpp.bring]] TOML entry",
        )

    # C++ source markers on member functions and constructors synthesize an
    # opaque-handle capability without TOML `[[bring]]`, and `as` renames a
    # marked free function.
    handle_dir = os.path.join(work, "marker_handle")
    os.makedirs(handle_dir, exist_ok=True)
    open(os.path.join(handle_dir, "counter.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "struct [[amc(expose)]] Counter {\n"
        "    int32_t value;\n"
        "    [[amc(expose)]] explicit Counter(int32_t start) : value(start) {}\n"
        "    [[amc(expose)]] int32_t get() const { return value; }\n"
        "    [[amc(expose)]] void add(int32_t delta) { value += delta; }\n"
        "    int32_t hidden() const { return value; }\n"
        "};\n"
        '[[abix(expose, name = "counter_sum")]]\n'
        "inline int32_t add_values(int32_t a, int32_t b) { return a + b; }\n"
    )
    open(os.path.join(handle_dir, "handle.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "handle"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "handle.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["counter.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "handle_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(handle_dir, "handle.abic.toml"), "-B", os.path.join(handle_dir, "out")])
    handle_thunks = os.path.join(handle_dir, "handle_thunks.cpp")
    if check(
        r.returncode == 0 and os.path.isfile(handle_thunks),
        "C++ member [[amc(expose)]] markers synthesize an opaque-handle capability without TOML [[bring]]",
        (r.stdout + r.stderr)[-500:],
    ):
        handle_text = open(handle_thunks, encoding="utf-8").read()
        check(
            "abix_Counter_create(" in handle_text
            and "abix_Counter_destroy(" in handle_text
            and "abix_Counter_get(" in handle_text
            and "abix_Counter_add(" in handle_text
            and "new Counter(arg0)" in handle_text
            and "self->get()" in handle_text
            and "self->add(delta)" in handle_text,
            "marked constructor and methods generate create/destroy/method thunks",
        )
        check(
            "hidden" not in handle_text and "abix_Counter_hidden" not in handle_text,
            "an unmarked member function is not exported",
        )
        check(
            "counter_sum(" in handle_text and "::add_values(" in handle_text and "abix_add_values" not in handle_text,
            "[[abix(expose, name = ...)]] sets the C ABI entry name of a free function",
        )
        handle_abix = os.path.join(handle_dir, "out", "handle.abix")
        r = run([amc, "query", handle_abix, "--function", "abix_Counter_get"])
        check(
            r.returncode == 0 and "functions matches=1" in r.stdout,
            "the marked type method thunk is recorded in the artifact",
            (r.stdout + r.stderr)[-400:],
        )
        r = run([amc, "query", handle_abix, "--function", "hidden"])
        check(
            "functions matches=0" in r.stdout,
            "an unmarked member function is absent from the artifact",
            (r.stdout + r.stderr)[-400:],
        )
        r = run([amc, "query", handle_abix, "--function", "counter_sum"])
        check(
            r.returncode == 0 and "functions matches=1" in r.stdout,
            "the [[abix(expose)]] name is recorded in the artifact",
            (r.stdout + r.stderr)[-400:],
        )
        handle_sources = config_sources(os.path.join(handle_dir, "out", "handle.abix.meta"))
        named_source = find_source(
            handle_sources,
            "cpp.bring",
            "add_values",
            "source",
            attribute="abix(expose)",
            value="counter_sum",
        )
        check(
            named_source is not None
            and named_source.get("file", "").endswith("counter.hpp")
            and int(named_source.get("line", "0")) > 0,
            ".abix.meta records the [[abix(expose)]] name and its source location",
            repr(handle_sources)[-500:],
        )
        check(
            find_source(handle_sources, "bring", "Counter", "source", attribute="amc(expose)") is not None,
            ".abix.meta records the member-marker type capability as a source entry",
            repr(handle_sources)[-500:],
        )
        if abix_module_flags():
            thunk_obj = os.path.join(handle_dir, "handle_thunks.o")
            r = run(
                [
                    cxx,
                    "-std=c++23",
                    *abix_module_flags(),
                    *workspace_flags(),
                    "-c",
                    handle_thunks,
                    "-o",
                    thunk_obj,
                ]
            )
            if check(r.returncode == 0, "the type-capability thunk compiles with ABIX module flags", r.stderr[-700:]):
                handle_consumer_src = os.path.join(handle_dir, "handle_consumer.cpp")
                open(handle_consumer_src, "w", encoding="utf-8").write(
                    "#include <cstdint>\n"
                    'extern "C" struct Counter* abix_Counter_create(int start);\n'
                    'extern "C" void abix_Counter_destroy(Counter* self);\n'
                    'extern "C" int abix_Counter_get(Counter* self);\n'
                    'extern "C" void abix_Counter_add(Counter* self, int delta);\n'
                    'extern "C" int counter_sum(int a, int b);\n'
                    "int main() {\n"
                    "    Counter* c = abix_Counter_create(5);\n"
                    "    if (c == nullptr) return 1;\n"
                    "    if (abix_Counter_get(c) != 5) return 2;\n"
                    "    abix_Counter_add(c, 4);\n"
                    "    if (abix_Counter_get(c) != 9) return 3;\n"
                    "    abix_Counter_destroy(c);\n"
                    "    return counter_sum(2, 3) == 5 ? 0 : 4;\n"
                    "}\n"
                )
                handle_consumer = os.path.join(handle_dir, exe_name("handle_consumer"))
                r = run(
                    [
                        cxx,
                        "-std=c++23",
                        handle_consumer_src,
                        thunk_obj,
                        "-o",
                        handle_consumer,
                        *workspace_ldflags(),
                        *abix_libraries(),
                        *compiler_runtime_flags(cxx),
                    ]
                )
                if check(r.returncode == 0, "a consumer links against the marked-type thunks", r.stderr[-700:]):
                    r = run([handle_consumer], env=runtime_env(handle_dir))
                    check(
                        r.returncode == 0,
                        "the marked type's create/get/add/destroy thunks run",
                        r.stderr[-300:],
                    )
    # Source markers override a matching TOML [[bring]] entry for the type.
    open(os.path.join(handle_dir, "handle_override.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "handle"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "handle_override.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["counter.hpp"]\n'
        "\n"
        "[[bring]]\n"
        'type = "Counter"\n'
        'methods = ["missing"]\n'
        "constructor = []\n"
        "\n"
        "[thunks]\n"
        'output = "handle_override_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(handle_dir, "handle_override.abic.toml"),
            "-B",
            os.path.join(handle_dir, "override_out"),
        ]
    )
    override_thunks = os.path.join(handle_dir, "handle_override_thunks.cpp")
    if check(
        r.returncode == 0 and os.path.isfile(override_thunks),
        "source member markers override a conflicting TOML [[bring]] entry",
        (r.stdout + r.stderr)[-500:],
    ):
        override_text = open(override_thunks, encoding="utf-8").read()
        check(
            "missing" not in override_text and "abix_Counter_get(" in override_text,
            "the source-derived methods replace the TOML method list",
        )
    # `as` moved from [[amc(expose)]] to [[abix(expose, name = ...)]]; the old
    # spelling fails closed with a migration hint.
    open(os.path.join(handle_dir, "bad_as.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "struct Counter {\n"
        '    [[amc(expose, as = "renamed")]] int32_t get() const { return 1; }\n'
        "};\n"
    )
    open(os.path.join(handle_dir, "bad_as.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_as"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_as.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_as.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_as_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(handle_dir, "bad_as.abic.toml"), "-B", os.path.join(handle_dir, "bad_as_out")]
    )
    check(
        r.returncode != 0
        and '`as` in [[amc(expose)]] was replaced by [[abix(expose, name = "<symbol>")]]' in (r.stdout + r.stderr),
        "the removed [[amc(expose, as = ...)]] form fails closed with a migration hint",
        (r.stdout + r.stderr)[-500:],
    )
    open(os.path.join(handle_dir, "bad_abix_expose_member.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "struct Counter {\n"
        '    [[abix(expose, name = "renamed")]] int32_t get() const { return 1; }\n'
        "};\n"
    )
    open(os.path.join(handle_dir, "bad_abix_expose_member.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_abix_expose_member"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_abix_expose_member.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_abix_expose_member.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_abix_expose_member_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(handle_dir, "bad_abix_expose_member.abic.toml"),
            "-B",
            os.path.join(handle_dir, "bad_abix_expose_member_out"),
        ]
    )
    check(
        r.returncode != 0 and "[[abix(expose)]] is only supported on free functions" in (r.stdout + r.stderr),
        "[[abix(expose)]] on a member function fails closed",
        (r.stdout + r.stderr)[-500:],
    )

    # [[abix(expose, name = ...)]] names must be C identifiers and unique across
    # exported functions.
    open(os.path.join(handle_dir, "bad_abix_name.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "[[amc(expose)]]\n"
        '[[abix(expose, name = "bad-name")]]\n'
        "inline int32_t named(int32_t x) { return x; }\n"
    )
    open(os.path.join(handle_dir, "bad_abix_name.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_abix_name"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_abix_name.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_abix_name.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_abix_name_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(handle_dir, "bad_abix_name.abic.toml"),
            "-B",
            os.path.join(handle_dir, "bad_abix_name_out"),
        ]
    )
    check(
        r.returncode != 0 and "`name` must be a C identifier: bad-name" in (r.stdout + r.stderr),
        "a malformed [[abix(expose)]] entry name fails closed",
        (r.stdout + r.stderr)[-500:],
    )
    open(os.path.join(handle_dir, "dup_abix_name.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        '[[abix(expose, name = "same_symbol")]]\n'
        "inline int32_t first(int32_t x) { return x; }\n"
        '[[abix(expose, name = "same_symbol")]]\n'
        "inline int32_t second(int32_t x) { return x + 1; }\n"
    )
    open(os.path.join(handle_dir, "dup_abix_name.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "dup_abix_name"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "dup_abix_name.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["dup_abix_name.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "dup_abix_name_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(handle_dir, "dup_abix_name.abic.toml"),
            "-B",
            os.path.join(handle_dir, "dup_abix_name_out"),
        ]
    )
    check(
        r.returncode != 0 and "entry name `same_symbol` is used by both" in (r.stdout + r.stderr),
        "two functions sharing an [[abix(expose)]] entry name fail closed",
        (r.stdout + r.stderr)[-500:],
    )

    # Source `[[amc(ignore)]]` is the in-source equivalent of TOML `[[ignore]]`.
    ignore_dir = os.path.join(work, "marker_ignore")
    os.makedirs(ignore_dir, exist_ok=True)
    open(os.path.join(ignore_dir, "ignore.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'union [[amc(ignore, reason = "union layout is not projected")]] RawBits { int32_t i; float f; };\n'
    )
    open(os.path.join(ignore_dir, "ignore.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "ignore_demo"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "ignore.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++20"]\n'
        'files = ["ignore.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "ignore_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(ignore_dir, "ignore.abic.toml"), "-B", os.path.join(ignore_dir, "out")])
    if check(
        r.returncode == 0 and os.path.isfile(os.path.join(ignore_dir, "out", "ignore.abix")),
        "[[amc(ignore)]] accepts a marked unsupported construct without a TOML [[ignore]]",
        (r.stdout + r.stderr)[-500:],
    ):
        r = run([amc, "query", os.path.join(ignore_dir, "out", "ignore.abix"), "--type", "RawBits"])
        check(
            r.returncode == 0 and "types matches=1" in r.stdout and "fields=0" in r.stdout,
            "the ignored union is recorded as an opaque record without fields",
            (r.stdout + r.stderr)[-400:],
        )
    open(os.path.join(ignore_dir, "bad_ignore.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n#include <stdint.h>\nunion RawBad { int32_t i; float f; };\n"
    )
    open(os.path.join(ignore_dir, "bad_ignore.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_ignore"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_ignore.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++20"]\n'
        'files = ["bad_ignore.hpp"]\n'
        'symbols = ["RawBad"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_ignore_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(ignore_dir, "bad_ignore.abic.toml"),
            "-B",
            os.path.join(ignore_dir, "bad_ignore_out"),
        ]
    )
    check(
        r.returncode != 0
        and "unsupported ABI construct `RawBad`" in (r.stdout + r.stderr)
        and "union layout is not modelled" in (r.stdout + r.stderr),
        "an unmarked unsupported union still fails closed",
        (r.stdout + r.stderr)[-400:],
    )
    open(os.path.join(ignore_dir, "bad_ignore_args.hpp"), "w", encoding="utf-8").write(
        '#pragma once\n#include <stdint.h>\nunion [[amc(ignore, bogus = "x")]] RawArg { int32_t i; float f; };\n'
    )
    open(os.path.join(ignore_dir, "bad_ignore_args.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_ignore_args"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_ignore_args.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++20"]\n'
        'files = ["bad_ignore_args.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_ignore_args_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(ignore_dir, "bad_ignore_args.abic.toml"),
            "-B",
            os.path.join(ignore_dir, "bad_ignore_args_out"),
        ]
    )
    check(
        r.returncode != 0
        and "unsupported arguments for [[amc(ignore)]]" in (r.stdout + r.stderr)
        and "bad_ignore_args.hpp:3:" in (r.stdout + r.stderr),
        "unknown [[amc(ignore)]] arguments fail closed at the attribute location",
        (r.stdout + r.stderr)[-400:],
    )

    # Source `[[amc(adapt)]]` maps individual parameters, overrides the module
    # TOML `[[adapt]]` default for the attached declaration, and leaves other
    # function declarations on the TOML default.
    adapt_dir = os.path.join(work, "source_adapt")
    os.makedirs(adapt_dir, exist_ok=True)
    open(os.path.join(adapt_dir, "adapt.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "#include <string>\n"
        "#include <vector>\n"
        "#include <utility>\n"
        "\n"
        "[[amc(expose)]]\n"
        '[[amc(adapt, param = "text", target = "abix_text_gbk")]]\n'
        "inline int32_t gbk_len(const std::string& text) { return static_cast<int32_t>(text.size()); }\n"
        "\n"
        "[[amc(expose)]]\n"
        "inline int32_t utf8_len(const std::string& text) { return static_cast<int32_t>(text.size()); }\n"
        "\n"
        "[[amc(expose)]]\n"
        '[[amc(adapt, param = 0, target = "abix_span_i32")]]\n'
        "inline int32_t sum_values(const std::vector<int32_t>& values) {\n"
        "    int32_t total = 0;\n"
        "    for (int32_t v : values) total += v;\n"
        "    return total;\n"
        "}\n"
        "\n"
        "[[amc(expose)]]\n"
        '[[amc(adapt, param = "gbk", target = "abix_text_gbk")]]\n'
        '[[amc(adapt, param = "utf8", target = "abix_text_utf8")]]\n'
        "inline int32_t mixed_len(const std::string& gbk, const std::string& utf8) {\n"
        "    return static_cast<int32_t>(gbk.size() + utf8.size());\n"
        "}\n"
        "\n"
        "[[amc(expose)]]\n"
        '[[abix(expose, name = "owned_text")]]\n'
        '[[amc(adapt, returns = "abix_owned_str8")]]\n'
        'inline std::string make_owned_text() { return std::string("hello"); }\n'
        "\n"
        "[[amc(expose)]]\n"
        '[[abix(expose, name = "owned_numbers")]]\n'
        '[[amc(adapt, returns = "abix_owned_span_i32")]]\n'
        "inline std::vector<int32_t> make_owned_numbers() { return {3, 4, 5}; }\n"
        "\n"
        "[[amc(expose)]]\n"
        '[[abix(expose, name = "toml_text")]]\n'
        'inline std::string make_toml_text() { return std::string("toml"); }\n'
        "\n"
        "[[amc(expose)]]\n"
        '[[abix(expose, name = "toml_numbers")]]\n'
        "inline std::vector<int32_t> make_toml_numbers() { return {7, 8}; }\n"
        "\n"
        "struct [[amc(expose)]] Box {\n"
        "    std::string value;\n"
        "    [[amc(expose)]]\n"
        "    Box() = default;\n"
        "    [[amc(expose)]]\n"
        '    [[amc(adapt, param = "s", target = "abix_text_utf8")]]\n'
        "    int32_t set(std::string s) { value = std::move(s); return static_cast<int32_t>(value.size()); }\n"
        "    [[amc(expose)]]\n"
        '    [[amc(adapt, returns = "abix_owned_str8")]]\n'
        "    std::string label() const { return value; }\n"
        "};\n"
    )
    open(os.path.join(adapt_dir, "adapt.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "source_adapt"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "source_adapt.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["adapt.hpp"]\n'
        "\n"
        "[[adapt]]\n"
        'native = "std::string"\n'
        'target = "abix_text_utf8"\n'
        "\n"
        "[[adapt]]\n"
        'native = "std::string"\n'
        'target = "abix_owned_str8"\n'
        "\n"
        "[[adapt]]\n"
        'native = "std::vector"\n'
        'target = "abix_owned_span_i32"\n'
        'element = "int32_t"\n'
        "\n"
        "[thunks]\n"
        'output = "adapt_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(adapt_dir, "adapt.abic.toml"), "-B", os.path.join(adapt_dir, "out")])
    adapt_thunks = os.path.join(adapt_dir, "adapt_thunks.cpp")
    if check(
        r.returncode == 0 and os.path.isfile(adapt_thunks),
        "source [[amc(adapt)]] builds with a module TOML [[adapt]] default",
        (r.stdout + r.stderr)[-500:],
    ):
        adapt_text = open(adapt_thunks, encoding="utf-8").read()
        check(
            "import skl.abix.std;" in adapt_text
            and '#include "SKL/ABIX/CABI/STD/String.h"' in adapt_text
            and '#include "SKL/ABIX/CABI/STD/OwnedString.h"' in adapt_text
            and "abix_gbk_len(abix_text_gbk text)" in adapt_text
            and "abix_utf8_len(abix_text_utf8 text)" in adapt_text
            and "abix_sum_values(abix_span_i32 values)" in adapt_text,
            "source [[amc(adapt)]] overrides the TOML target while unmarked functions keep the default",
        )
        check(
            "abix_mixed_len(abix_text_gbk gbk, abix_text_utf8 utf8)" in adapt_text,
            "two parameters of the same native type can map to different boundary types",
        )
        check(
            "abix_Box_set(Box* self, abix_text_utf8 s)" in adapt_text,
            "a source [[amc(adapt)]] on a member method maps its parameter",
        )
        check(
            'extern "C" abix_owned_str8 owned_text()' in adapt_text
            and 'extern "C" abix_owned_span_i32 owned_numbers()' in adapt_text
            and 'extern "C" abix_owned_str8 abix_Box_label(Box* self)' in adapt_text,
            "source [[amc(adapt, returns = ...)]] emits consumer-released owned return thunks",
        )
        check(
            'extern "C" abix_owned_str8 toml_text()' in adapt_text
            and 'extern "C" abix_owned_span_i32 toml_numbers()' in adapt_text
            and "abix_gbk_len(abix_text_gbk text)" in adapt_text,
            "TOML [[adapt]] owned targets map returns while borrowed targets keep mapping parameters",
        )
        if abix_module_flags():
            adapt_obj = os.path.join(adapt_dir, "adapt_thunks.o")
            # xim's Linux LLVM package carries a clang++.cfg that prepends its
            # bundled libc++ headers; the workspace standard modules are built
            # with libstdc++, so disable the default config for this hand build.
            extra = (
                ["--no-default-config"] if sys.platform.startswith("linux") and "clang" in os.path.basename(cxx) else []
            )
            r = run(
                [
                    cxx,
                    "-std=c++23",
                    *extra,
                    *abix_module_flags(),
                    *workspace_flags(),
                    "-c",
                    adapt_thunks,
                    "-o",
                    adapt_obj,
                ]
            )
            if check(
                r.returncode == 0,
                "the source-adapted thunk compiles with ABIX-STD boundary types",
                r.stderr[-700:],
            ):
                adapt_consumer_src = os.path.join(adapt_dir, "adapt_consumer.cpp")
                open(adapt_consumer_src, "w", encoding="utf-8").write(
                    "import skl.abix.std;\n"
                    '#include "SKL/ABIX/CABI/STD/OwnedString.h"\n'
                    "#include <cstdint>\n"
                    "#include <cstring>\n"
                    'extern "C" int abix_gbk_len(abix_text_gbk text);\n'
                    'extern "C" abix_owned_str8 owned_text();\n'
                    'extern "C" abix_owned_span_i32 owned_numbers();\n'
                    'extern "C" abix_owned_str8 toml_text();\n'
                    'extern "C" abix_owned_span_i32 toml_numbers();\n'
                    "struct Box;\n"
                    'extern "C" Box *abix_Box_create();\n'
                    'extern "C" void abix_Box_destroy(Box *self);\n'
                    'extern "C" int32_t abix_Box_set(Box *self, abix_text_utf8 s);\n'
                    'extern "C" abix_owned_str8 abix_Box_label(Box *self);\n'
                    "int main() {\n"
                    "    const char bytes[] = {'a', 'b', 'c'};\n"
                    "    abix_text_gbk view{bytes, 3, 7, 0};\n"
                    "    if (abix_gbk_len(view) != 3) return 1;\n"
                    "    auto text = owned_text();\n"
                    "    if (text.view.len != 5 || text.view.encoding != 0 || !text.view.data\n"
                    '        || std::memcmp(text.view.data, "hello", 5) != 0\n'
                    "        || text.owner.mode != ABIX_OWNER_OWNED || !text.owner.object || !text.owner.destroy)\n"
                    "        return 2;\n"
                    "    text.owner.destroy(text.owner.object);\n"
                    "    auto numbers = owned_numbers();\n"
                    "    if (numbers.view.len != 3 || !numbers.view.data || numbers.view.data[0] != 3\n"
                    "        || numbers.view.data[1] != 4 || numbers.view.data[2] != 5\n"
                    "        || numbers.owner.mode != ABIX_OWNER_OWNED || !numbers.owner.object\n"
                    "        || !numbers.owner.destroy) return 3;\n"
                    "    numbers.owner.destroy(numbers.owner.object);\n"
                    "    auto toml_text_value = toml_text();\n"
                    "    if (toml_text_value.view.len != 4\n"
                    '        || std::memcmp(toml_text_value.view.data, "toml", 4) != 0) return 4;\n'
                    "    toml_text_value.owner.destroy(toml_text_value.owner.object);\n"
                    "    auto toml_numbers_value = toml_numbers();\n"
                    "    if (toml_numbers_value.view.len != 2 || toml_numbers_value.view.data[0] != 7\n"
                    "        || toml_numbers_value.view.data[1] != 8) return 5;\n"
                    "    toml_numbers_value.owner.destroy(toml_numbers_value.owner.object);\n"
                    "    Box *box = abix_Box_create();\n"
                    "    if (!box) return 6;\n"
                    "    const char label_bytes[] = {'b', 'o', 'x'};\n"
                    "    if (abix_Box_set(box, abix_text_utf8{label_bytes, 3, 0, 0}) != 3) return 7;\n"
                    "    auto label = abix_Box_label(box);\n"
                    '    if (label.view.len != 3 || std::memcmp(label.view.data, "box", 3) != 0) return 8;\n'
                    "    label.owner.destroy(label.owner.object);\n"
                    "    abix_Box_destroy(box);\n"
                    "    return 0;\n"
                    "}\n"
                )
                adapt_consumer = os.path.join(adapt_dir, exe_name("adapt_consumer"))
                r = run(
                    [
                        cxx,
                        "-std=c++23",
                        *extra,
                        *abix_module_flags(),
                        *workspace_flags(),
                        adapt_consumer_src,
                        adapt_obj,
                        "-o",
                        adapt_consumer,
                        *workspace_ldflags(),
                        *abix_libraries(),
                        *compiler_runtime_flags(cxx),
                    ]
                )
                if check(
                    r.returncode == 0,
                    "a consumer links against the source-adapted wrapper",
                    r.stderr[-700:],
                ):
                    r = run([adapt_consumer], env=runtime_env(adapt_dir))
                    check(
                        r.returncode == 0,
                        "the source-adapted wrapper marshals GBK strings and consumer-released owned returns",
                        r.stderr[-300:],
                    )
    # Negative: source adapt diagnostics fail closed with the attribute location.
    open(os.path.join(adapt_dir, "bad_param.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <string>\n"
        '[[amc(adapt, param = "missing", target = "abix_text_gbk")]]\n'
        "inline int32_t bad(const std::string& text) { return 1; }\n"
    )
    open(os.path.join(adapt_dir, "bad_param.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_param"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_param.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_param.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_param_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(adapt_dir, "bad_param.abic.toml"),
            "-B",
            os.path.join(adapt_dir, "bad_param_out"),
        ]
    )
    check(
        r.returncode != 0
        and "references an unknown parameter `missing`" in (r.stdout + r.stderr)
        and "bad_param.hpp:3:" in (r.stdout + r.stderr),
        "an unknown [[amc(adapt)]] parameter fails closed at the attribute location",
        (r.stdout + r.stderr)[-500:],
    )
    open(os.path.join(adapt_dir, "bad_returns.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <string>\n"
        '[[amc(adapt, returns = "abix_owned_utf8")]]\n'
        'inline std::string bad() { return std::string("x"); }\n'
    )
    open(os.path.join(adapt_dir, "bad_returns.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_returns"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_returns.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_returns.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_returns_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(adapt_dir, "bad_returns.abic.toml"),
            "-B",
            os.path.join(adapt_dir, "bad_returns_out"),
        ]
    )
    check(
        r.returncode != 0
        and "is invalid: a string return must map to a consumer-released owned copy" in (r.stdout + r.stderr)
        and "bad_returns.hpp:3:" in (r.stdout + r.stderr),
        "source [[amc(adapt, returns = ...)]] rejects an invalid owned return target at its location",
        (r.stdout + r.stderr)[-500:],
    )
    open(os.path.join(adapt_dir, "bad_target.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <string>\n"
        '[[amc(adapt, param = 0, target = "abix_span_i32")]]\n'
        "inline int32_t bad_target(const std::string& text) { return 1; }\n"
    )
    open(os.path.join(adapt_dir, "bad_target.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_target"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_target.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_target.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_target_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(adapt_dir, "bad_target.abic.toml"),
            "-B",
            os.path.join(adapt_dir, "bad_target_out"),
        ]
    )
    check(
        r.returncode != 0
        and "is invalid: a string parameter must map to a borrowed string view" in (r.stdout + r.stderr),
        "an incompatible [[amc(adapt)]] target/native combination fails closed",
        (r.stdout + r.stderr)[-500:],
    )

    # C++ `[[abix(...)]]` contract attributes: owned/interface/implements/error
    # are emitted as a TOML sidecar and merged with source precedence.
    abix_dir = os.path.join(work, "abix_attrs")
    os.makedirs(abix_dir, exist_ok=True)
    open(os.path.join(abix_dir, "attrs.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(owned, create = "make_handle", destroy = "drop_handle")]] Handle { int32_t value; };\n'
        "[[amc(expose)]]\n"
        '[[abix(contract, returns = "owned", release = "drop_handle")]]\n'
        "inline Handle* make_handle(int32_t value) { return new Handle{value}; }\n"
        "[[amc(expose)]]\n"
        "inline void drop_handle(Handle* handle) { delete handle; }\n"
        'struct [[abix(interface, name = "Shape", version = 1, methods = ["shape_area"])]] ShapeIface '
        "{ int32_t marker; };\n"
        'struct [[abix(implements, interface = "Shape", methods = ["shape_area"])]] Square '
        "{ int32_t side; };\n"
        "[[amc(expose)]]\n"
        "inline int32_t shape_area(int32_t side) { return side * side; }\n"
        'struct [[abix(error-set, name = "IoSet", domain = "0x1003000000000001", '
        'condition = "invalid_argument", codes = [{ name = "open_failed", value = 1, '
        'condition = "invalid_argument" }, { name = "denied", value = 2 }])]] IoSetTag '
        "{ int32_t marker; };\n"
        '[[abix(error, domain = "0x1003000000000001", error_set = "IoSet", condition = "invalid_argument", '
        'status = "return", success = 0, value = -1)]]\n'
        "inline int32_t compute(int32_t x) { return x; }\n"
    )
    open(os.path.join(abix_dir, "attrs.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "attrs"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "attrs.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["attrs.hpp"]\n'
        "\n"
        "[[contract]]\n"
        'function = "shape_area"\n'
        'params = ["borrowed"]\n'
        "\n"
        "[thunks]\n"
        'output = "attrs_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(abix_dir, "attrs.abic.toml"), "-B", os.path.join(abix_dir, "out")])
    if check(
        r.returncode == 0
        and os.path.isfile(os.path.join(abix_dir, "attrs.abix")) is False
        and os.path.isfile(os.path.join(abix_dir, "out", "attrs.abix")),
        "C++ [[abix(owned/contract/interface/implements/error-set/error)]] attributes build from source only",
        (r.stdout + r.stderr)[-600:],
    ):
        abix_artifact = os.path.join(abix_dir, "out", "attrs.abix")
        gen_attrs = os.path.join(abix_dir, "gen")
        r = run([amc, "generate", abix_artifact, "-l", "cpp", "-o", gen_attrs])
        if check(
            r.returncode == 0, "C++ projection of source contract attributes generates", (r.stdout + r.stderr)[-400:]
        ):
            attrs_header = open(os.path.join(gen_attrs, "amc_generated.hpp"), encoding="utf-8").read()
            check(
                "ShapeTraits" in attrs_header,
                "source [[abix(interface)]] + [[abix(implements)]] produce the interface contract",
            )
        attrs_sources = config_sources(os.path.join(abix_dir, "out", "attrs.abix.meta"))
        owned_source = find_source(attrs_sources, "owned", "Handle", "source", attribute="abix(owned)")
        check(
            owned_source is not None
            and owned_source.get("file", "").endswith("attrs.hpp")
            and int(owned_source.get("line", "0")) > 0
            and int(owned_source.get("column", "0")) > 0,
            ".abix.meta records [[abix(owned)]] provenance with its source location",
            repr(attrs_sources)[-600:],
        )
        check(
            all(
                find_source(attrs_sources, table, identity, "source", attribute=attribute) is not None
                for table, identity, attribute in (
                    ("contract", "make_handle", "abix(contract)"),
                    ("interface", "Shape", "abix(interface)"),
                    ("implements", "Square#Shape", "abix(implements)"),
                    ("error-set", "IoSet", "abix(error-set)"),
                    ("error", "compute", "abix(error)"),
                )
            ),
            ".abix.meta records source provenance for every [[abix(...)]] contract attribute",
            repr(attrs_sources)[-600:],
        )
        check(
            find_source(attrs_sources, "contract", "shape_area", "toml") is not None,
            ".abix.meta records untouched .abic.toml entries with origin = toml",
            repr(attrs_sources)[-600:],
        )
    # Source attrs override matching TOML declarations: the TOML entries are
    # deliberately invalid (missing function/domain/interface) and must be replaced.
    open(os.path.join(abix_dir, "override.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "attrs"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "override.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["attrs.hpp"]\n'
        "\n"
        "[[interface]]\n"
        'name = "Shape"\n'
        'methods = ["missing_method"]\n'
        "\n"
        "[[owned]]\n"
        'type = "Handle"\n'
        'create = "missing_create"\n'
        'destroy = "missing_destroy"\n'
        "\n"
        "[[error]]\n"
        'function = "compute"\n'
        "\n"
        "[[contract]]\n"
        'function = "shape_area"\n'
        'params = ["borrowed"]\n'
        "\n"
        "[thunks]\n"
        'output = "override_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(abix_dir, "override.abic.toml"), "-B", os.path.join(abix_dir, "override_out")]
    )
    check(
        r.returncode == 0 and os.path.isfile(os.path.join(abix_dir, "override_out", "override.abix")),
        "source [[abix(...)]] attributes override conflicting TOML interface/owned/error entries",
        (r.stdout + r.stderr)[-600:],
    )
    override_sources = config_sources(os.path.join(abix_dir, "override_out", "override.abix.meta"))
    check(
        find_source(override_sources, "owned", "Handle", "source", attribute="abix(owned)") is not None
        and find_source(override_sources, "interface", "Shape", "source", attribute="abix(interface)") is not None
        and find_source(override_sources, "error", "compute", "source", attribute="abix(error)") is not None
        and find_source(override_sources, "owned", "Handle", "toml") is None,
        "overridden TOML entries are recorded as source, not duplicated as toml",
        repr(override_sources)[-600:],
    )
    check(
        find_source(override_sources, "contract", "shape_area", "toml") is not None,
        "unrelated TOML entries remain visible in provenance after a source override",
        repr(override_sources)[-600:],
    )
    open(os.path.join(abix_dir, "bad.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(interface, name = "Bad", version = "x", methods = ["f"])]] Bad { int32_t x; };\n'
        "[[amc(expose)]]\n"
        "inline int32_t f(int32_t x) { return x; }\n"
    )
    open(os.path.join(abix_dir, "bad.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_thunks.cpp"\n'
        "\n"
    )
    r = run([amc, "build", "-c", os.path.join(abix_dir, "bad.abic.toml"), "-B", os.path.join(abix_dir, "bad_out")])
    check(
        r.returncode != 0 and "argument `version` must be an integer" in (r.stdout + r.stderr),
        "a malformed [[abix(...)]] argument fails closed with file/line diagnostics",
        (r.stdout + r.stderr)[-400:],
    )

    open(os.path.join(abix_dir, "contract.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(owned, create = "make_item", destroy = "drop_item")]] Item { int32_t value; };\n'
        "[[amc(expose)]]\n"
        "inline Item* make_item(int32_t value) { return new Item{value}; }\n"
        "[[amc(expose)]]\n"
        "inline void drop_item(Item* item) { delete item; }\n"
        '[[abix(contract, function = "make_item", returns = "owned", release = "missing_release")]]\n'
        "inline int32_t marker(int32_t x) { return x; }\n"
    )
    open(os.path.join(abix_dir, "contract.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "contract"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "contract.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["contract.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "contract_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(abix_dir, "contract.abic.toml"), "-B", os.path.join(abix_dir, "contract_out")]
    )
    check(
        r.returncode != 0
        and "[[contract]] release references unknown function: missing_release" in (r.stdout + r.stderr),
        "a source [[abix(contract)]] declaration is resolved by the contract resolver",
        (r.stdout + r.stderr)[-400:],
    )

    # Signature cross-validation runs on the effective config after source
    # precedence is applied: invalid create/destroy/release signatures and
    # unknown ownership modes fail closed even if TOML had a valid entry.
    open(os.path.join(abix_dir, "owned_bad_create.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(owned, create = "make_wrong", destroy = "drop_wrong")]] H { int32_t v; };\n'
        "[[amc(expose)]]\n"
        "inline int32_t make_wrong(int32_t v) { return v; }\n"
        "[[amc(expose)]]\n"
        "inline void drop_wrong(H* h) { delete h; }\n"
    )
    open(os.path.join(abix_dir, "owned_bad_create.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "owned_bad_create"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "owned_bad_create.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["owned_bad_create.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "owned_bad_create_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "owned_bad_create.abic.toml"),
            "-B",
            os.path.join(abix_dir, "owned_bad_create_out"),
        ]
    )
    check(
        r.returncode != 0
        and "[[owned]] create signature does not return a H handle: make_wrong" in (r.stdout + r.stderr),
        "an [[owned]] create signature is cross-checked against the owned type",
        (r.stdout + r.stderr)[-500:],
    )

    open(os.path.join(abix_dir, "owned_bad_destroy.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(owned, create = "make_ok", destroy = "drop_wrong")]] H { int32_t v; };\n'
        "[[amc(expose)]]\n"
        "inline H* make_ok(int32_t v) { return new H{v}; }\n"
        "[[amc(expose)]]\n"
        "inline void drop_wrong(int32_t v) { (void)v; }\n"
    )
    open(os.path.join(abix_dir, "owned_bad_destroy.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "owned_bad_destroy"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "owned_bad_destroy.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["owned_bad_destroy.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "owned_bad_destroy_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "owned_bad_destroy.abic.toml"),
            "-B",
            os.path.join(abix_dir, "owned_bad_destroy_out"),
        ]
    )
    check(
        r.returncode != 0 and "[[owned]] destroy signature must take one H handle: drop_wrong" in (r.stdout + r.stderr),
        "an [[owned]] destroy signature is cross-checked against the owned type",
        (r.stdout + r.stderr)[-500:],
    )

    open(os.path.join(abix_dir, "override_release.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(owned, create = "make_box", destroy = "drop_box")]] Box { int32_t v; };\n'
        "[[amc(expose)]]\n"
        '[[abix(contract, returns = "owned", release = "wrong_release")]]\n'
        "inline Box* make_box(int32_t v) { return new Box{v}; }\n"
        "[[amc(expose)]]\n"
        "inline void drop_box(Box* b) { delete b; }\n"
        "[[amc(expose)]]\n"
        "inline void wrong_release(int32_t v) { (void)v; }\n"
    )
    open(os.path.join(abix_dir, "override_release.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "override_release"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "override_release.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["override_release.hpp"]\n'
        "\n"
        "[[contract]]\n"
        'function = "make_box"\n'
        'returns = "owned"\n'
        'release = "drop_box"\n'
        "\n"
        "[thunks]\n"
        'output = "override_release_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "override_release.abic.toml"),
            "-B",
            os.path.join(abix_dir, "override_release_out"),
        ]
    )
    check(
        r.returncode != 0
        and "[[contract]] release signature does not match the owned return type: wrong_release"
        in (r.stdout + r.stderr),
        "a source override is still cross-checked after replacing a valid TOML contract",
        (r.stdout + r.stderr)[-500:],
    )

    open(os.path.join(abix_dir, "bad_mode.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "[[amc(expose)]]\n"
        '[[abix(contract, returns = "weird")]]\n'
        "inline int32_t mode_fn(int32_t x) { return x; }\n"
    )
    open(os.path.join(abix_dir, "bad_mode.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad_mode"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_mode.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_mode.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_mode_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(abix_dir, "bad_mode.abic.toml"), "-B", os.path.join(abix_dir, "bad_mode_out")]
    )
    check(
        r.returncode != 0 and "unknown ownership mode `weird`" in (r.stdout + r.stderr),
        "an unknown [[contract]] ownership mode fails closed",
        (r.stdout + r.stderr)[-500:],
    )

    # Local interface bindings are signature-checked, but a concrete pointer
    # adapter may narrow a generic `void*` handle method; a mismatch fails.
    open(os.path.join(abix_dir, "iface_adapter.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(interface, name = "IHandle", methods = ["iface_take"])]] IHandleTag { int32_t marker; };\n'
        'struct [[abix(implements, interface = "IHandle", methods = ["square_take"])]] SquareBox { int32_t x; };\n'
        "[[amc(expose)]]\n"
        "inline int32_t iface_take(const void* self) { return self != nullptr; }\n"
        "[[amc(expose)]]\n"
        "inline int32_t square_take(const SquareBox* self) { return self != nullptr; }\n"
    )
    open(os.path.join(abix_dir, "iface_adapter.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "iface_adapter"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "iface_adapter.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["iface_adapter.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "iface_adapter_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "iface_adapter.abic.toml"),
            "-B",
            os.path.join(abix_dir, "iface_adapter_out"),
        ]
    )
    check(
        r.returncode == 0,
        "a local interface adapter may narrow a generic void* handle parameter",
        (r.stdout + r.stderr)[-500:],
    )
    open(os.path.join(abix_dir, "iface_mismatch.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(interface, name = "IMismatch", methods = ["iface_one"])]] IMismatchTag { int32_t marker; };\n'
        'struct [[abix(implements, interface = "IMismatch", methods = ["iface_two"])]] MismatchBox { int32_t x; };\n'
        "[[amc(expose)]]\n"
        "inline int32_t iface_one(int32_t x) { return x; }\n"
        "[[amc(expose)]]\n"
        "inline int32_t iface_two(int32_t a, int32_t b) { return a + b; }\n"
    )
    open(os.path.join(abix_dir, "iface_mismatch.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "iface_mismatch"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "iface_mismatch.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["iface_mismatch.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "iface_mismatch_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "iface_mismatch.abic.toml"),
            "-B",
            os.path.join(abix_dir, "iface_mismatch_out"),
        ]
    )
    check(
        r.returncode != 0
        and "[[implements]] adapter signature does not match interface method iface_one: iface_two"
        in (r.stdout + r.stderr),
        "a local [[implements]] binding with a mismatched adapter signature fails closed",
        (r.stdout + r.stderr)[-500:],
    )

    open(os.path.join(abix_dir, "bad_codes.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        'struct [[abix(error-set, name = "BadCodes", domain = "0x1003000000000001",\n'
        '               codes = [{ name = "zero", value = 0 }])]] BadCodesTag { int32_t marker; };\n'
    )
    open(os.path.join(abix_dir, "bad_codes.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bad"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bad_codes.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["bad_codes.hpp"]\n'
        "\n"
        "[thunks]\n"
        'output = "bad_codes_thunks.cpp"\n'
        "\n"
    )
    r = run(
        [
            amc,
            "build",
            "-c",
            os.path.join(abix_dir, "bad_codes.abic.toml"),
            "-B",
            os.path.join(abix_dir, "bad_codes_out"),
        ]
    )
    check(
        r.returncode != 0
        and "`codes` value must be a positive i32" in (r.stdout + r.stderr)
        and "bad_codes.hpp:3:" in (r.stdout + r.stderr),
        "a source [[abix(error-set)]] inline code table is validated at the attribute location",
        (r.stdout + r.stderr)[-400:],
    )

    # Standard bridge layout: omitting [thunks] writes bridge.cpp, metadata.c,
    # manifest.json and the exported .abix copy under generated/abix/.
    layout_dir = os.path.join(work, "bridge_layout")
    os.makedirs(layout_dir, exist_ok=True)
    open(os.path.join(layout_dir, "layout.hpp"), "w", encoding="utf-8").write(
        "#pragma once\n"
        "#include <stdint.h>\n"
        "[[amc(expose)]]\n"
        "inline int32_t amc_layout_add(int32_t a, int32_t b) { return a + b; }\n"
    )
    open(os.path.join(layout_dir, "bridge_layout.abic.toml"), "w", encoding="utf-8").write(
        "[package]\n"
        'name = "bridgelayout"\n'
        'version = "1.0"\n'
        "\n"
        "[[expose]]\n"
        'output = "bridgelayout.abix"\n'
        'language = "cpp"\n'
        'flags = ["-std=c++23"]\n'
        'files = ["layout.hpp"]\n'
        "\n"
    )
    r = run(
        [amc, "build", "-c", os.path.join(layout_dir, "bridge_layout.abic.toml"), "-B", os.path.join(layout_dir, "out")]
    )
    generated_dir = os.path.join(layout_dir, "generated", "abix")
    bridge_src = os.path.join(generated_dir, "bridge.cpp")
    metadata_src = os.path.join(generated_dir, "metadata.c")
    manifest_path = os.path.join(generated_dir, "manifest.json")
    artifact_copy = os.path.join(generated_dir, "bridgelayout.abix")
    if check(
        r.returncode == 0
        and os.path.isfile(bridge_src)
        and os.path.isfile(metadata_src)
        and os.path.isfile(manifest_path)
        and os.path.isfile(artifact_copy),
        "omitting [thunks] uses the standard generated/abix bridge layout",
        (r.stdout + r.stderr)[-500:],
    ):
        bridge_text = open(bridge_src, encoding="utf-8").read()
        check(
            '#include "../../layout.hpp"' in bridge_text
            and 'extern "C"' in bridge_text
            and "abix_amc_layout_add(" in bridge_text,
            "the standard bridge.cpp resolves its header relative to generated/abix",
        )
        metadata_text = open(metadata_src, encoding="utf-8").read()
        check(
            ".abix.metadata" in metadata_text
            and "AMC_METADATA_SECTION" in metadata_text
            and "amc_metadata_region" in metadata_text,
            "generated/abix/metadata.c embeds the ABIX metadata region in its section",
        )
        manifest = None
        try:
            manifest = json.loads(open(manifest_path, encoding="utf-8").read())
        except (ValueError, OSError):
            manifest = None
        check(
            isinstance(manifest, dict)
            and manifest.get("schema") == "amc.bridge/1"
            and manifest.get("package") == "bridgelayout"
            and manifest.get("language") == "cpp"
            and manifest.get("bridge") == "generated/abix/bridge.cpp"
            and manifest.get("exports")
            and manifest["exports"][0].get("artifact") == "bridgelayout.abix"
            and manifest["exports"][0].get("metadata") == "metadata.c"
            and manifest["exports"][0].get("metadata_symbol") == "amc_metadata_region",
            "generated/abix/manifest.json indexes the bridge, metadata and exported artifact",
            repr(manifest)[-400:],
        )
        check(
            open(artifact_copy, "rb").read() == open(os.path.join(layout_dir, "out", "bridgelayout.abix"), "rb").read(),
            "generated/abix keeps a byte-identical copy of the exported .abix",
        )
        bridge_obj = os.path.join(layout_dir, "bridge.o")
        metadata_obj = os.path.join(layout_dir, "metadata_table.o")
        r1 = run([cxx, "-std=c++17", "-fPIC", "-c", bridge_src, "-o", bridge_obj])
        r2 = run([cxx, "-x", "c", "-std=c11", "-fPIC", "-c", metadata_src, "-o", metadata_obj])
        if check(
            r1.returncode == 0 and r2.returncode == 0,
            "generated bridge.cpp and metadata.c compile as C++ and C",
            (r1.stderr + r2.stderr)[-500:],
        ):
            module = module_path(layout_dir, "bridgelayout")
            r = run([cxx, "-shared", bridge_obj, metadata_obj, "-o", module] + module_flags(layout_dir, "bridgelayout"))
            check(r.returncode == 0, "generated bridge objects link into a module", r.stderr[-400:])
            r = run([amc, "query", module, "--function", "abix_amc_layout_add"])
            check(
                r.returncode == 0 and "functions matches=1" in r.stdout,
                "the embedded metadata region resolves the bridge function from the binary",
                (r.stdout + r.stderr)[-400:],
            )
            r = run([amc, "metadata", "--from-elf", module, "--format", "json"])
            check(
                r.returncode == 0 and '"schema":"abix.metadata/1"' in r.stdout,
                "amc metadata --from-elf verifies the generated metadata.c section",
                (r.stdout + r.stderr)[-400:],
            )
            consumer_src = os.path.join(layout_dir, "layout_consumer.cpp")
            open(consumer_src, "w", encoding="utf-8").write(
                "#include <cstdint>\n"
                'extern "C" std::int32_t abix_amc_layout_add(std::int32_t a, std::int32_t b);\n'
                "int main() { return abix_amc_layout_add(3, 4) == 7 ? 0 : 1; }\n"
            )
            consumer = os.path.join(layout_dir, exe_name("layout_consumer"))
            r = run([cxx, "-std=c++17", consumer_src, bridge_obj, metadata_obj, "-o", consumer])
            if check(r.returncode == 0, "a consumer links against the standard bridge objects", r.stderr[-400:]):
                r = run([consumer])
                check(r.returncode == 0, "the standard layout bridge calls the exposed function")

    if KEEP_ARTIFACTS:
        print("  [KEEP] retained artifacts: " + work)
    else:
        shutil.rmtree(work, ignore_errors=True)
    print("=== explicit free-function export: %d passed, %d failed ===" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
