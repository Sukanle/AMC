#!/usr/bin/env python3
"""Consumer-side C++ class projection test (PR #82 / F3 follow-up).

Usage:
    class_projection_test.py <amc_bin_dir> [source_root]

Builds a C++ producer class with source markers, standard-library signatures
(`std::string`, `std::string_view`, `std::vector<int32_t>`), owned returns and
exceptions under the fallback exception barrier. The generated
`amc_class_projection.cppm` is precompiled and imported by a consumer whose
code is also compiled against the producer source header: both runs must
exercise the same class shape and produce the same result, including a
re-thrown exception message.
"""

import os
import platform as host_platform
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
    from buildenv import abix_libraries, workspace_flags, workspace_ldflags
    from buildenv import module_flags as abix_module_flags
except Exception:  # direct invocation without run.py

    def abix_libraries():
        return []

    def abix_module_flags():
        return []

    def workspace_flags():
        return []

    def workspace_ldflags():
        return []


def exe_name(base):
    return base + ".exe" if IS_WINDOWS else base


def library_name(base):
    if IS_WINDOWS:
        return base + ".dll"
    if IS_MACOS:
        return "lib" + base + ".dylib"
    return "lib" + base + ".so"


def compiler_runtime_dirs(cxx, workspace):
    dirs = []

    def add(directory):
        normalized = os.path.normpath(str(directory))
        if normalized not in dirs:
            dirs.append(normalized)

    for argument in workspace:
        if argument.startswith(("-I", "-isystem")):
            include_dir = argument[8:] if argument.startswith("-isystem") else argument[2:]
            if include_dir.endswith("/cxx"):
                library_dir = Path(include_dir).parent / "lib"
                if library_dir.is_dir():
                    add(library_dir)
    if sys.platform not in ("win32", "darwin"):
        for library in ("libstdc++.so.6", "libgcc_s.so.1"):
            result = subprocess.run([cxx, "-print-file-name=" + library], capture_output=True, text=True)
            path = result.stdout.strip()
            if os.path.isabs(path) and os.path.isfile(path):
                add(os.path.dirname(path))
    return dirs


def runtime_env(work, extra_dirs=()):
    env = dict(os.environ)
    dirs = [str(work), *[str(d) for d in extra_dirs]]
    if IS_WINDOWS:
        env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    else:
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
    return env


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: class_projection_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = os.path.abspath(argv[0])
    source_root = os.path.abspath(argv[1]) if len(argv) > 1 else str(Path(SCRIPT_DIR).resolve().parents[3])
    amc = os.path.join(bin_dir, exe_name("amc"))
    build_bin = os.environ.get("AMC_BUILD_BIN_DIR") or os.path.dirname(bin_dir)
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not os.path.isfile(amc) or not cxx:
        print("  [SKIP] class projection test needs amc and a C++ compiler")
        return 0
    if IS_WINDOWS:
        print("  [SKIP] class projection test is not enabled on Windows yet")
        return 0
    if not abix_module_flags() or not workspace_flags():
        print("  [SKIP] class projection test needs AMC_MODULE_FLAGS/AMC_WORKSPACE_FLAGS")
        return 0

    work = os.environ.get("AMC_CLASS_PROJECTION_WORK_DIR") or tempfile.mkdtemp(prefix="amc-class-proj.")
    passed = failed = 0

    def check(ok, message, detail=""):
        nonlocal passed, failed
        if ok:
            passed += 1
            print("  [PASS] " + message)
        else:
            failed += 1
            print("  [FAIL] " + message + ((" :: " + detail) if detail else ""))
        return ok

    def run(args, env=None, cwd=None):
        return subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, cwd=cwd
        )

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    def write(path, text):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as handle:
            handle.write(text)
        return path

    try:
        producer = os.path.join(work, "producer")
        write(
            os.path.join(producer, "corpus.hpp"),
            "#pragma once\n"
            "#include <stdint.h>\n"
            "#include <stdexcept>\n"
            "#include <string>\n"
            "#include <string_view>\n"
            "#include <vector>\n"
            "\n"
            "struct [[amc(expose)]] Corpus {\n"
            "    int32_t seed;\n"
            "    [[amc(expose)]]\n"
            "    explicit Corpus(int32_t initial) : seed(initial) {}\n"
            "\n"
            "    [[amc(expose)]]\n"
            '    [[amc(adapt, returns = "abix_owned_str8")]]\n'
            '    std::string title() const { return "title:" + std::to_string(seed); }\n'
            "\n"
            "    [[amc(expose)]]\n"
            '    [[amc(adapt, param = "prefix", target = "abix_str8")]]\n'
            '    [[amc(adapt, returns = "abix_owned_str8")]]\n'
            "    std::string echo(std::string_view prefix) const {\n"
            '        return std::string(prefix) + ":" + std::to_string(seed);\n'
            "    }\n"
            "\n"
            "    [[amc(expose)]]\n"
            '    [[amc(adapt, param = "input", target = "abix_span_i32")]]\n'
            '    [[amc(adapt, returns = "abix_owned_span_i32")]]\n'
            "    std::vector<int32_t> values(std::vector<int32_t> input) const {\n"
            "        for (auto &value : input) value += seed;\n"
            "        return input;\n"
            "    }\n"
            "\n"
            "    [[amc(expose)]]\n"
            '    [[amc(adapt, param = "input", target = "abix_span_i64")]]\n'
            '    [[amc(adapt, returns = "abix_owned_span_i64")]]\n'
            "    std::vector<int64_t> scaled(std::vector<int64_t> input) const {\n"
            "        for (auto &value : input) value *= seed;\n"
            "        return input;\n"
            "    }\n"
            "\n"
            "    [[amc(expose)]]\n"
            "    int32_t get() const { return seed; }\n"
            "\n"
            "    [[amc(expose)]]\n"
            '    void fail() const { throw std::runtime_error("boom"); }\n'
            "};\n",
        )
        config = write(
            os.path.join(producer, "corpus.abic.toml"),
            "[package]\n"
            'name = "corpus"\n'
            'version = "1.0"\n'
            "\n"
            "[options]\n"
            'exception_barrier = "fallback"\n'
            "\n"
            "[[expose]]\n"
            'output = "corpus.abix"\n'
            'language = "cpp"\n'
            'flags = ["-std=c++23"]\n'
            'files = ["corpus.hpp"]\n',
        )
        out_dir = os.path.join(producer, "out")
        r = run([amc, "build", "-c", config, "-B", out_dir], cwd=producer)
        abix = os.path.join(out_dir, "corpus.abix")
        bridge = os.path.join(producer, "generated", "abix", "bridge.cpp")
        metadata = os.path.join(producer, "generated", "abix", "metadata.c")
        if not check(
            r.returncode == 0 and os.path.isfile(abix) and os.path.isfile(bridge) and os.path.isfile(metadata),
            "the producer builds its artifact with the fallback exception barrier",
            output(r)[-900:],
        ):
            return 1
        bridge_text = open(bridge, encoding="utf-8").read()
        check(
            "try {" in bridge_text
            and "catch (const std::exception &exception)" in bridge_text
            and "amc_fallback_set_error" in bridge_text
            and 'extern "C" int abix_Corpus_title(Corpus* self, abix_owned_str8 *out, abix_str8 *error)' in bridge_text,
            "fallback thunks catch exceptions and report status + message through out/error",
        )

        extra = ["--no-default-config"] if sys.platform.startswith("linux") and "clang" in os.path.basename(cxx) else []
        module_flags = abix_module_flags()
        workspace = workspace_flags()
        runtime_dirs = compiler_runtime_dirs(cxx, workspace)

        bridge_obj = os.path.join(producer, "bridge.o")
        metadata_obj = os.path.join(producer, "metadata.o")
        r1 = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "-fPIC",
                "-I",
                producer,
                "-c",
                bridge,
                "-o",
                bridge_obj,
            ]
        )
        r2 = run([cxx, "-x", "c", "-std=c11", "-fPIC", "-c", metadata, "-o", metadata_obj])
        lib = os.path.join(producer, library_name("corpus"))
        link_flags = ["-dynamiclib"] if IS_MACOS else ["-shared"]
        r3 = (
            run([cxx, *link_flags, bridge_obj, metadata_obj, "-o", lib, *workspace_ldflags()])
            if r1.returncode == 0 and r2.returncode == 0
            else r1
        )
        if not check(
            r1.returncode == 0 and r2.returncode == 0 and r3.returncode == 0 and os.path.isfile(lib),
            "the producer bridge and metadata compile into a shared library",
            (r1.stderr + r2.stderr + r3.stderr)[-1000:],
        ):
            return 1

        gen_dir = os.path.join(work, "gen")
        r = run([amc, "generate", "-l", "cpp", abix, "-o", gen_dir])
        class_cppm = os.path.join(gen_dir, "amc_class_projection.cppm")
        if not check(
            r.returncode == 0 and os.path.isfile(class_cppm),
            "amc generate -l cpp emits a consumer-side class projection module",
            output(r)[-800:],
        ):
            return 1
        class_text = open(class_cppm, encoding="utf-8").read()
        check(
            "export module skl.amc.generated.corpus.classes;" in class_text
            and "export class Corpus" in class_text
            and "std::string title() const" in class_text
            and "std::string echo(std::string_view prefix) const" in class_text
            and "std::vector<int> values(" in class_text
            and "scaled(const std::vector<" in class_text
            and "> &input) const" in class_text
            and "int get() const" in class_text
            and "void fail() const" in class_text,
            "the class projection preserves the producer class shape and standard types",
            class_text[:900],
        )
        check(
            "std::runtime_error" in class_text
            and "abix_Corpus_title" in class_text
            and "abix_Corpus_echo" in class_text
            and "abix_Corpus_values" in class_text
            and "abix_Corpus_destroy" in class_text,
            "the projected class binds the C ABI thunks and rethrows fallback errors",
        )
        check(
            "using abix_span_i64 = ::skl::abix::std::abix_span<" in class_text
            and "using abix_owned_span_i64 = ::skl::abix::std::abix_owned_span<" in class_text,
            "non-int32 span instances are declared from the ABI record in the projection module",
        )

        pcm = os.path.join(gen_dir, "classes.pcm")
        r = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "--precompile",
                "-x",
                "c++-module",
                class_cppm,
                "-o",
                pcm,
            ]
        )
        if not check(
            r.returncode == 0 and os.path.isfile(pcm), "the class projection module precompiles", output(r)[-1200:]
        ):
            return 1
        module_obj = os.path.join(gen_dir, "classes.o")
        r = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "-fmodule-file=skl.amc.generated.corpus.classes=" + pcm,
                "-c",
                "-x",
                "c++-module",
                class_cppm,
                "-o",
                module_obj,
            ]
        )
        if not check(
            r.returncode == 0 and os.path.isfile(module_obj),
            "the class projection module compiled to an object file",
            output(r)[-1200:],
        ):
            return 1

        body = (
            "    Corpus c(7);\n"
            "    if (c.get() != 7) return 1;\n"
            '    if (c.title() != "title:7") return 2;\n'
            '    if (c.echo("pre") != "pre:7") return 3;\n'
            "    auto values = c.values({1, 2, 3});\n"
            "    if (values.size() != 3 || values[0] != 8 || values[1] != 9 || values[2] != 10) return 4;\n"
            "    auto scaled = c.scaled({2, 3, 4});\n"
            "    if (scaled.size() != 3 || scaled[0] != 14 || scaled[1] != 21 || scaled[2] != 28) return 6;\n"
            "    bool threw = false;\n"
            "    try { c.fail(); } catch (const std::runtime_error &error) {\n"
            '        threw = std::string(error.what()) == "boom";\n'
            "    }\n"
            "    if (!threw) return 5;\n"
            '    std::printf("class projection ok\\n");\n'
            "    return 0;\n"
        )
        binary_consumer = write(
            os.path.join(work, "consumer_binary.cpp"),
            "import skl.amc.generated.corpus.classes;\n"
            "#include <cstdio>\n"
            "#include <stdexcept>\n"
            "#include <string>\n"
            "#include <vector>\n"
            "int main() {\n" + body + "}\n",
        )
        binary_exe = os.path.join(work, exe_name("consumer_binary"))
        r = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "-fmodule-file=skl.amc.generated.corpus.classes=" + pcm,
                binary_consumer,
                module_obj,
                "-o",
                binary_exe,
                "-L",
                producer,
                "-lcorpus",
                "-Wl,-rpath," + producer,
                *workspace_ldflags(),
                *["-Wl,-rpath," + d for d in runtime_dirs],
            ]
        )
        if not check(
            r.returncode == 0,
            "the binary-mode consumer compiles against the class projection module",
            output(r)[-1200:],
        ):
            return 1
        r = run([binary_exe], env=runtime_env(work, [producer, build_bin, *runtime_dirs]))
        check(
            r.returncode == 0 and "class projection ok" in output(r),
            "the binary-mode consumer runs the projected class, standard types and rethrown exception",
            output(r)[-600:] + " (exit %d)" % r.returncode,
        )

        source_consumer = write(
            os.path.join(work, "consumer_source.cpp"),
            '#include "corpus.hpp"\n'
            "#include <cstdio>\n"
            "#include <stdexcept>\n"
            "#include <string>\n"
            "#include <vector>\n"
            "int main() {\n" + body + "}\n",
        )
        source_exe = os.path.join(work, exe_name("consumer_source"))
        r = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *workspace,
                "-I",
                producer,
                source_consumer,
                "-o",
                source_exe,
                *workspace_ldflags(),
                *["-Wl,-rpath," + d for d in runtime_dirs],
            ]
        )
        if not check(
            r.returncode == 0, "the same consumer code compiles against the producer source header", output(r)[-1200:]
        ):
            return 1
        r = run([source_exe], env=runtime_env(work, [build_bin, *runtime_dirs]))
        check(
            r.returncode == 0 and "class projection ok" in output(r),
            "source-mode and binary-mode consumers behave identically",
            output(r)[-600:] + " (exit %d)" % r.returncode,
        )

        # Misspelled/adversarial fallback out parameter is rejected at run time.
        r = run([amc, "query", abix, "--function", "abix_Corpus_title", "--format", "json"])
        check(
            r.returncode == 0
            and '"name":"out"' in r.stdout
            and '"name":"error"' in r.stdout
            and '"type_name":"abix_owned_str8*"' in r.stdout,
            "the artifact records the fallback out/error signature and owned return boundary",
            output(r)[-500:],
        )

        # The default (`exception_barrier = "none"`) shape must project too:
        # plain C ABI thunks (void* create, direct returns, throw nothing).
        quick = os.path.join(work, "quick")
        write(
            os.path.join(quick, "quick.hpp"),
            "#pragma once\n"
            "#include <stdint.h>\n"
            "#include <string>\n"
            "struct [[amc(expose)]] Quick {\n"
            "    int32_t value;\n"
            "    [[amc(expose)]]\n"
            "    explicit Quick(int32_t initial) : value(initial) {}\n"
            "    [[amc(expose)]]\n"
            "    int32_t add(int32_t other) const { return value + other; }\n"
            "    [[amc(expose)]]\n"
            '    [[amc(adapt, returns = "abix_owned_str8")]]\n'
            '    std::string label() const { return "q" + std::to_string(value); }\n'
            "};\n",
        )
        quick_config = write(
            os.path.join(quick, "quick.abic.toml"),
            "[package]\n"
            'name = "quick"\n'
            'version = "1.0"\n'
            "[[expose]]\n"
            'output = "quick.abix"\n'
            'language = "cpp"\n'
            'flags = ["-std=c++23"]\n'
            'files = ["quick.hpp"]\n',
        )
        quick_out = os.path.join(quick, "out")
        r = run([amc, "build", "-c", quick_config, "-B", quick_out], cwd=quick)
        quick_abix = os.path.join(quick_out, "quick.abix")
        quick_bridge = os.path.join(quick, "generated", "abix", "bridge.cpp")
        quick_metadata = os.path.join(quick, "generated", "abix", "metadata.c")
        if not check(
            r.returncode == 0 and os.path.isfile(quick_abix) and os.path.isfile(quick_bridge),
            "the default-barrier producer builds its artifact",
            output(r)[-900:],
        ):
            return 1
        quick_bridge_obj = os.path.join(quick, "bridge.o")
        quick_metadata_obj = os.path.join(quick, "metadata.o")
        q1 = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "-fPIC",
                "-I",
                quick,
                "-c",
                quick_bridge,
                "-o",
                quick_bridge_obj,
            ]
        )
        q2 = run([cxx, "-x", "c", "-std=c11", "-fPIC", "-c", quick_metadata, "-o", quick_metadata_obj])
        quick_lib = os.path.join(quick, library_name("quick"))
        q3 = (
            run([cxx, *link_flags, quick_bridge_obj, quick_metadata_obj, "-o", quick_lib, *workspace_ldflags()])
            if q1.returncode == 0 and q2.returncode == 0
            else q1
        )
        if not check(
            q1.returncode == 0 and q2.returncode == 0 and q3.returncode == 0 and os.path.isfile(quick_lib),
            "the default-barrier producer bridge compiles into a shared library",
            (q1.stderr + q2.stderr + q3.stderr)[-1000:],
        ):
            return 1
        quick_gen = os.path.join(work, "gen_quick")
        r = run([amc, "generate", "-l", "cpp", quick_abix, "-o", quick_gen])
        quick_cppm = os.path.join(quick_gen, "amc_class_projection.cppm")
        if not check(
            r.returncode == 0 and os.path.isfile(quick_cppm),
            "amc generate -l cpp emits a class projection for the default barrier",
            output(r)[-800:],
        ):
            return 1
        quick_text = open(quick_cppm, encoding="utf-8").read()
        check(
            'extern "C" void *abix_Quick_create(int a0);' in quick_text
            and 'extern "C" void abix_Quick_destroy(void *self);' in quick_text
            and 'extern "C" abix_owned_str8 abix_Quick_label(void *self);' in quick_text
            and "abix_str8 error" not in quick_text,
            "the projection uses the plain C ABI signatures when the fallback barrier is off",
            quick_text[:900],
        )
        quick_pcm = os.path.join(quick_gen, "classes.pcm")
        quick_module_obj = os.path.join(quick_gen, "classes.o")
        q4 = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "--precompile",
                "-x",
                "c++-module",
                quick_cppm,
                "-o",
                quick_pcm,
            ]
        )
        q5 = (
            run(
                [
                    cxx,
                    "-std=c++23",
                    *extra,
                    *module_flags,
                    *workspace,
                    "-fmodule-file=skl.amc.generated.quick.classes=" + quick_pcm,
                    "-c",
                    "-x",
                    "c++-module",
                    quick_cppm,
                    "-o",
                    quick_module_obj,
                ]
            )
            if q4.returncode == 0
            else q4
        )
        if not check(
            q4.returncode == 0 and q5.returncode == 0 and os.path.isfile(quick_module_obj),
            "the default-barrier class projection module compiles",
            (q4.stderr + q5.stderr)[-1200:],
        ):
            return 1
        quick_consumer = write(
            os.path.join(work, "consumer_quick.cpp"),
            "import skl.amc.generated.quick.classes;\n"
            "#include <cstdio>\n"
            "#include <string>\n"
            "int main() {\n"
            "    Quick q(5);\n"
            "    if (q.add(3) != 8) return 1;\n"
            '    if (q.label() != "q5") return 2;\n'
            "    Quick moved(static_cast<Quick &&>(q));\n"
            "    if (moved.add(1) != 6) return 3;\n"
            '    std::printf("default barrier projection ok\\n");\n'
            "    return 0;\n"
            "}\n",
        )
        quick_exe = os.path.join(work, exe_name("consumer_quick"))
        q6 = run(
            [
                cxx,
                "-std=c++23",
                *extra,
                *module_flags,
                *workspace,
                "-fmodule-file=skl.amc.generated.quick.classes=" + quick_pcm,
                quick_consumer,
                quick_module_obj,
                "-o",
                quick_exe,
                "-L",
                quick,
                "-lquick",
                "-Wl,-rpath," + quick,
                *workspace_ldflags(),
                *["-Wl,-rpath," + d for d in runtime_dirs],
            ]
        )
        if not check(
            q6.returncode == 0, "the default-barrier consumer compiles against the projection", output(q6)[-1200:]
        ):
            return 1
        q7 = run([quick_exe], env=runtime_env(work, [quick, build_bin, *runtime_dirs]))
        check(
            q7.returncode == 0 and "default barrier projection ok" in output(q7),
            "the default-barrier projection runs, moves and releases the handle",
            output(q7)[-600:] + " (exit %d)" % q7.returncode,
        )
    finally:
        if keep:
            print("  [KEEP] retained artifacts: " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)

    print("=== class projection: %d passed, %d failed ===" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
