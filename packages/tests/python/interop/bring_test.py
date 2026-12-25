#!/usr/bin/env python3
"""C++ consumer `bring` import test.

Usage:
    bring_test.py <amc_bin_dir> [source_root]

Exercises the `[[amc(bring)]]` / `[[abix(bring, ...)]]` consumer import loop:
source annotations are validated against a target `.abix`, import wrappers are
generated in `generated/abix/` (header/source or module interface), and the
consumer calls the generated function directly. Also covers conflict options,
layout/signature cross-checks, `.cppm` modules and `amc generate -p iwyu`.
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

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
try:
    from buildenv import abix_libraries, abix_module_flags, workspace_flags
except Exception:  # direct invocation without run.py

    def abix_module_flags():
        return []

    def abix_libraries():
        return []

    def workspace_flags():
        return []


def exe_name(base: str) -> str:
    return base + ".exe" if sys.platform == "win32" else base


def main() -> int:
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: bring_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(argv[0]).resolve()
    amc = str(bin_dir / exe_name("amc"))
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not os.path.isfile(amc) or not cxx:
        print("  [SKIP] bring test needs amc and a C++ compiler")
        return 0
    work = tempfile.mkdtemp(prefix="amc-bring.")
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

    def run(args, cwd=None, env=None):
        return subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8", errors="replace", cwd=cwd, env=env
        )

    def output(r):
        return (r.stdout or "") + (r.stderr or "")

    def write(directory, name, text):
        path = os.path.join(directory, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "w", encoding="utf-8").write(text)
        return path

    def make_dir(name):
        path = os.path.join(work, name)
        os.makedirs(path, exist_ok=True)
        return path

    try:
        # --- Producer: a normal C++ library with source expose markers ---------
        producer = make_dir("producer")
        write(
            producer,
            "producer.hpp",
            "#include <stdint.h>\n"
            "struct [[amc(expose)]] Point { int64_t x; int64_t y; };\n"
            "[[amc(expose)]]\n"
            "inline int64_t math_add(Point a, Point b) { return a.x + a.y + b.x + b.y; }\n"
            "[[amc(expose)]]\n"
            "inline int64_t math_other(int64_t value) { return value * 2; }\n",
        )
        producer_config = write(
            producer,
            "producer.abic.toml",
            "[package]\n"
            'name = "producer"\n'
            'version = "1.0"\n'
            "\n"
            "[[expose]]\n"
            'language = "cpp"\n'
            'files = ["producer.hpp"]\n'
            'flags = ["-std=c++23"]\n'
            'output = "producer.abix"\n'
            "\n"
            "[thunks]\n"
            'output = "producer_thunks.cpp"\n',
        )
        r = run([amc, "build", "-c", producer_config, "-B", os.path.join(producer, "out")])
        if not check(
            r.returncode == 0 and os.path.isfile(os.path.join(producer, "out", "producer.abix")),
            "producer with source expose markers builds its target .abix",
            output(r)[-600:],
        ):
            return 1
        producer_abix = os.path.join(producer, "out", "producer.abix")
        producer_thunks = os.path.join(producer, "producer_thunks.cpp")
        r = run([amc, "query", producer_abix, "--function", "abix_math_add"])
        check(r.returncode == 0 and "matches=1" in output(r), "target exposes abix_math_add", output(r)[-300:])
        r = run([amc, "query", producer_abix, "--function", "abix_math_other"])
        check(r.returncode == 0 and "matches=1" in output(r), "target exposes abix_math_other", output(r)[-300:])
        r = run([amc, "query", producer_abix, "--function", "abix_toml_named"])
        check("matches=0" in output(r), "target does not expose unrelated names", output(r)[-300:])

        def consumer_config(directory, files, artifacts=None, extra=""):
            artifact = artifacts if artifacts is not None else [producer_abix]
            entries = "".join('artifact = "' + path.replace("\\", "/") + '"\n\n[[bring]]\n' for path in artifact)
            # The first artifact opens the [[bring]] table; remove the trailing separator.
            brings = ""
            for path in artifact:
                brings += '[[bring]]\nartifact = "' + path.replace("\\", "/") + '"\n\n'
            return write(
                directory,
                "consumer.abic.toml",
                "[package]\n"
                'name = "consumer"\n'
                'version = "0.1"\n'
                "\n"
                "[[expose]]\n"
                'language = "cpp"\n'
                "files = [" + ", ".join('"' + item + '"' for item in files) + "]\n"
                'flags = ["-std=c++23"]\n'
                "\n" + brings + extra,
            )

        # --- Consumer: attached bring declaration + generated wrapper ----------
        consumer = make_dir("consumer")
        write(
            consumer,
            "a.cpp",
            "#include <stdint.h>\n"
            "struct [[amc(bring)]] Point { int64_t x; int64_t y; };\n"
            "[[amc(bring)]]\n"
            '[[abix(bring, name = "abix_math_add")]]\n'
            "int64_t add(Point a, Point b);\n",
        )
        config = consumer_config(consumer, ["a.cpp"])
        r = run([amc, "build", "-c", config, "-B", os.path.join(consumer, "cout")])
        bring_hpp = os.path.join(consumer, "generated", "abix", "bring.hpp")
        bring_cpp = os.path.join(consumer, "generated", "abix", "bring.cpp")
        if check(
            r.returncode == 0 and os.path.isfile(bring_hpp) and os.path.isfile(bring_cpp),
            "consumer bring build generates generated/abix/bring.hpp and bring.cpp",
            output(r)[-800:],
        ):
            hpp = open(bring_hpp, encoding="utf-8").read()
            cpp = open(bring_cpp, encoding="utf-8").read()
            check(
                "int64_t add(Point, Point);" in hpp and '#include "../../a.cpp"' in hpp,
                "bring.hpp pairs the consumer declaration with its source include",
            )
            check(
                'extern "C" int64_t abix_math_add(Point, Point);' in cpp and "return abix_math_add(a0, a1);" in cpp,
                "bring.cpp calls the target native symbol and defines the consumer wrapper",
            )
            check(
                "static_assert(sizeof(Point) == 16" in cpp and "static_assert(alignof(Point) == 8" in cpp,
                "bring.cpp emits layout static assertions from the target .abix",
            )
            main = write(
                consumer,
                "main.cpp",
                '#include "generated/abix/bring.hpp"\n'
                "int main() { Point a{1, 2}, b{3, 4}; return add(a, b) == 10 ? 0 : 1; }\n",
            )
            objs = []
            ok = True
            for source, name in (
                (bring_cpp, "bring.o"),
                (producer_thunks, "producer_thunks.o"),
                (main, "main.o"),
            ):
                obj = os.path.join(consumer, name)
                objs.append(obj)
                compile_run = run([cxx, "-std=c++23", "-Wno-unknown-attributes", "-c", source, "-o", obj])
                if compile_run.returncode != 0:
                    ok = False
                    check(False, "bring fixture compiles " + os.path.basename(source), output(compile_run)[-800:])
                    break
            if ok:
                exe = os.path.join(consumer, exe_name("bring_consumer"))
                link = run([cxx, "-std=c++23", *objs, "-o", exe])
                if check(link.returncode == 0, "bring wrapper links into a consumer", output(link)[-600:]):
                    executed = run([exe])
                    check(executed.returncode == 0, "the consumer calls add directly through the bring wrapper")

        # --- Attribute-only declaration form -----------------------------------
        standalone = make_dir("standalone")
        write(
            standalone,
            "only_attr.cpp",
            "#include <stdint.h>\n"
            "struct Point { int64_t x; int64_t y; };\n"
            '[[abix(bring, name = "abix_math_add", params = ["Point", "Point"], returns = "int64_t")]];\n',
        )
        config = consumer_config(standalone, ["only_attr.cpp"])
        r = run([amc, "build", "-c", config, "-B", os.path.join(standalone, "cout")])
        if check(
            r.returncode == 0 and os.path.isfile(os.path.join(standalone, "generated", "abix", "bring.cpp")),
            "[[abix(bring, ...)]]; declares a standalone import",
            output(r)[-800:],
        ):
            cpp = open(os.path.join(standalone, "generated", "abix", "bring.cpp"), encoding="utf-8").read()
            check(
                '__asm__("abix_math_add")' in cpp
                and '__asm__("_abix_math_add")' in cpp
                and "abix_math_add(Point a0, Point a1)" in cpp,
                "a standalone bring declaration whose symbol matches its name uses an asm label",
            )
            main = write(
                standalone,
                "main.cpp",
                '#include "generated/abix/bring.hpp"\n'
                "int main() { Point a{2, 3}, b{4, 5}; return abix_math_add(a, b) == 14 ? 0 : 1; }\n",
            )
            objs = []
            ok = True
            for source, name in (
                (os.path.join(standalone, "generated", "abix", "bring.cpp"), "bring.o"),
                (producer_thunks, "producer_thunks.o"),
                (main, "main.o"),
            ):
                obj = os.path.join(standalone, name)
                objs.append(obj)
                compile_run = run([cxx, "-std=c++23", "-Wno-unknown-attributes", "-c", source, "-o", obj])
                if compile_run.returncode != 0:
                    ok = False
                    check(
                        False,
                        "standalone bring fixture compiles " + os.path.basename(source),
                        output(compile_run)[-800:],
                    )
                    break
            if ok:
                exe = os.path.join(standalone, exe_name("standalone_consumer"))
                link = run([cxx, "-std=c++23", *objs, "-o", exe])
                if check(link.returncode == 0, "standalone bring wrapper links", output(link)[-600:]):
                    executed = run([exe])
                    check(executed.returncode == 0, "the consumer calls the standalone bring wrapper")

        # --- String and span boundary adaptations ------------------------------
        adapt_producer = make_dir("adapt_producer")
        write(
            adapt_producer,
            "producer.hpp",
            "#include <stdint.h>\n"
            "struct [[amc(expose)]] abix_text_gbk { const char *data; uint64_t len; uint32_t encoding; uint32_t flags; };\n"
            "struct [[amc(expose)]] abix_str8 { const char *data; uint64_t len; uint32_t encoding; uint32_t flags; };\n"
            "struct [[amc(expose)]] abix_span_i32 { const int32_t *data; uint64_t len; };\n"
            '[[amc(expose)]]\n[[abix(expose, name = "abix_adapt_gbk_len")]]\n'
            "inline int64_t gbk_len(abix_text_gbk text) { return text.encoding == 7 ? static_cast<int64_t>(text.len) : -1; }\n"
            '[[amc(expose)]]\n[[abix(expose, name = "abix_adapt_str8_len")]]\n'
            "inline int64_t str8_len(abix_str8 text) { return text.encoding == 7 ? static_cast<int64_t>(text.len) : -1; }\n"
            '[[amc(expose)]]\n[[abix(expose, name = "abix_adapt_sum")]]\n'
            "inline int64_t sum_values(abix_span_i32 values) {\n"
            "    int64_t total = 0;\n"
            "    for (uint64_t i = 0; i < values.len; ++i) total += values.data[i];\n"
            "    return total;\n"
            "}\n",
        )
        adapt_producer_config = write(
            adapt_producer,
            "adapt_producer.abic.toml",
            "[package]\n"
            'name = "adapt_producer"\n'
            'version = "1.0"\n'
            "\n"
            "[[expose]]\n"
            'output = "adapt_producer.abix"\n'
            'language = "cpp"\n'
            'flags = ["-std=c++23"]\n'
            'files = ["producer.hpp"]\n'
            "\n"
            "[thunks]\n"
            'output = "adapt_producer_thunks.cpp"\n',
        )
        r = run([amc, "build", "-c", adapt_producer_config, "-B", os.path.join(adapt_producer, "out")])
        adapt_producer_abix = os.path.join(adapt_producer, "out", "adapt_producer.abix")
        adapt_producer_thunks = os.path.join(adapt_producer, "adapt_producer_thunks.cpp")
        if check(
            r.returncode == 0 and os.path.isfile(adapt_producer_abix) and os.path.isfile(adapt_producer_thunks),
            "producer with ABIX-STD boundary types builds its target .abix and thunks",
            output(r)[-800:],
        ):
            adapt_consumer = make_dir("adapt_consumer")
            write(
                adapt_consumer,
                "adapt.cpp",
                "#include <stdint.h>\n"
                "#include <string>\n"
                "#include <string_view>\n"
                "#include <vector>\n"
                "#include <span>\n"
                "[[amc(bring)]]\n"
                '[[abix(bring, name = "abix_adapt_gbk_len")]]\n'
                "int64_t gbk_len(std::string_view text);\n"
                "[[amc(bring)]]\n"
                '[[abix(bring, name = "abix_adapt_str8_len")]]\n'
                "int64_t str8_len(std::string text);\n"
                "[[amc(bring)]]\n"
                '[[abix(bring, name = "abix_adapt_sum")]]\n'
                "int64_t sum_values(std::vector<int32_t> values);\n"
                "[[amc(bring)]]\n"
                '[[abix(bring, name = "abix_adapt_sum")]]\n'
                "int64_t span_sum(std::span<const int32_t> values);\n",
            )
            config = consumer_config(
                adapt_consumer,
                ["adapt.cpp"],
                artifacts=[adapt_producer_abix],
                extra='\n[default]\nencoding = "gbk"\n',
            )
            r = run([amc, "build", "-c", config, "-B", os.path.join(adapt_consumer, "cout")])
            if check(
                r.returncode == 0 and os.path.isfile(os.path.join(adapt_consumer, "generated", "abix", "bring.cpp")),
                "consumer with std::string/string_view/vector/span parameters builds bring wrappers",
                output(r)[-800:],
            ):
                cpp = open(os.path.join(adapt_consumer, "generated", "abix", "bring.cpp"), encoding="utf-8").read()
                check(
                    "struct __amc_bring_str_view { const void *data; unsigned long len; unsigned int encoding; "
                    "unsigned int flags; };"
                    in cpp
                    and "struct __amc_bring_span { const void *data; unsigned long len; };" in cpp,
                    "string and span boundary adapters generate canonical ABIX layouts",
                )
                check(
                    'extern "C" int64_t abix_adapt_gbk_len(__amc_bring_str_view);' in cpp
                    and 'extern "C" int64_t abix_adapt_sum(__amc_bring_span);' in cpp,
                    "adapted target declarations use the ABIX boundary record types",
                )
                check(
                    "int64_t gbk_len(std::string_view a0)" in cpp
                    and "static_cast<unsigned long>(a0.size()), 7u, 0u" in cpp,
                    "std::string_view maps to abix_text_gbk with the typed encoding",
                )
                check(
                    "int64_t str8_len(std::string a0)" in cpp
                    and cpp.count("static_cast<unsigned long>(a0.size()), 7u, 0u") == 2,
                    "[default].encoding selects the boundary encoding for untyped abix_str8",
                )
                check(
                    "int64_t sum_values(std::vector<int32_t> a0)" in cpp
                    and "int64_t span_sum(std::span<const int32_t> a0)" in cpp
                    and cpp.count("__amc_bring_span __amc_p0{ a0.data(), static_cast<unsigned long>(a0.size()) };")
                    == 2,
                    "std::vector and std::span map to abix_span_* data/length views",
                )
                main = write(
                    adapt_consumer,
                    "main.cpp",
                    '#include "generated/abix/bring.hpp"\n'
                    "int main() {\n"
                    '    if (gbk_len(std::string_view("abc")) != 3) return 1;\n'
                    '    if (str8_len(std::string("abcd")) != 4) return 2;\n'
                    "    std::vector<int32_t> values{1, 2, 3, 4};\n"
                    "    if (sum_values(values) != 10) return 3;\n"
                    "    int32_t array[3] = {5, 6, 7};\n"
                    "    if (span_sum(std::span<const int32_t>(array)) != 18) return 4;\n"
                    "    return 0;\n"
                    "}\n",
                )
                objs = []
                ok = True
                for source, name in (
                    (os.path.join(adapt_consumer, "generated", "abix", "bring.cpp"), "bring.o"),
                    (adapt_producer_thunks, "adapt_producer_thunks.o"),
                    (main, "main.o"),
                ):
                    obj = os.path.join(adapt_consumer, name)
                    objs.append(obj)
                    compile_run = run([cxx, "-std=c++23", "-Wno-unknown-attributes", "-c", source, "-o", obj])
                    if compile_run.returncode != 0:
                        ok = False
                        check(False, "adapt fixture compiles " + os.path.basename(source), output(compile_run)[-800:])
                        break
                if ok:
                    exe = os.path.join(adapt_consumer, exe_name("adapt_consumer"))
                    link = run([cxx, "-std=c++23", *objs, "-o", exe])
                    if check(
                        link.returncode == 0, "string/span bring wrapper links into a consumer", output(link)[-600:]
                    ):
                        executed = run([exe])
                        check(
                            executed.returncode == 0,
                            "adapted string encoding and vector/span parameters run against the native thunks",
                            executed.stderr[-300:],
                        )

        # --- Forward declaration resolves its layout from the target .abix ----
        forward = make_dir("forward")
        write(
            forward,
            "forward.cpp",
            "#include <stdint.h>\n"
            "struct [[amc(bring)]] Point;\n"
            "[[amc(bring)]]\n"
            '[[abix(bring, name = "abix_math_add")]]\n'
            "int64_t add(Point a, Point b);\n",
        )
        config = consumer_config(forward, ["forward.cpp"])
        r = run([amc, "build", "-c", config, "-B", os.path.join(forward, "cout")])
        if check(
            r.returncode == 0 and os.path.isfile(os.path.join(forward, "generated", "abix", "bring.cpp")),
            "a forward-declared bring type resolves layout from the target .abix",
            output(r)[-800:],
        ):
            cpp = open(os.path.join(forward, "generated", "abix", "bring.cpp"), encoding="utf-8").read()
            check("static_assert(sizeof(Point) == 16" in cpp, "forward type generates target layout assertions")

        # --- Conflict handling -------------------------------------------------
        conflict_src = (
            "#include <stdint.h>\n"
            "[[amc(expose)]]\n"
            "[[amc(bring)]]\n"
            "inline int64_t conflict_fn(int64_t value) { return value; }\n"
        )
        conflict = make_dir("conflict")
        write(conflict, "conflict.cpp", conflict_src)
        config = consumer_config(conflict, ["conflict.cpp"])
        r = run([amc, "build", "-c", config, "-B", os.path.join(conflict, "cout")])
        check(
            r.returncode != 0 and "conflicting bring and expose attributes on conflict_fn" in output(r),
            "bring and expose on the same declaration fail closed by default",
            output(r)[-600:],
        )
        allowed = make_dir("conflict_allowed")
        write(allowed, "conflict.cpp", conflict_src)
        config = consumer_config(allowed, ["conflict.cpp"], extra="[options]\nallow_bring_expose_conflict = true\n")
        r = run([amc, "build", "-c", config, "-B", os.path.join(allowed, "cout")])
        check(
            r.returncode == 0 and "warning:" in output(r) and "using expose" in output(r),
            "[options].allow_bring_expose_conflict downgrades the conflict to a warning and keeps expose",
            output(r)[-600:],
        )

        # --- Negative cross-checks --------------------------------------------
        def expect_fail(name, source, config_text, needle, message):
            directory = make_dir(name)
            write(directory, "bad.cpp", source)
            path = write(directory, "bad.abic.toml", config_text)
            result = run([amc, "build", "-c", path, "-B", os.path.join(directory, "out")])
            check(result.returncode != 0 and needle in output(result), message, output(result)[-700:])

        base_config = (
            "[package]\n"
            'name = "bad"\n'
            'version = "0.1"\n'
            "\n"
            "[[expose]]\n"
            'language = "cpp"\n'
            'files = ["bad.cpp"]\n'
            'flags = ["-std=c++23"]\n'
            "\n"
            "[[bring]]\n"
            f'artifact = "{producer_abix}"\n'
        )
        expect_fail(
            "bad_return",
            "#include <stdint.h>\n"
            "struct [[amc(bring)]] Point { int64_t x; int64_t y; };\n"
            "[[amc(bring)]]\n"
            '[[abix(bring, name = "abix_math_add")]]\n'
            "int32_t add(Point a, Point b);\n",
            base_config,
            "return type `int32_t` does not match target type `",
            "a bring function with a mismatched return type fails closed",
        )
        expect_fail(
            "bad_params",
            "#include <stdint.h>\n"
            "struct [[amc(bring)]] Point { int64_t x; int64_t y; };\n"
            "[[amc(bring)]]\n"
            '[[abix(bring, name = "abix_math_add")]]\n'
            "int64_t add(Point a);\n",
            base_config,
            "parameter count 1 does not match target 2",
            "a bring function with a mismatched parameter count fails closed",
        )
        expect_fail(
            "missing_fn",
            "#include <stdint.h>\n"
            "[[amc(bring)]]\n"
            '[[abix(bring, name = "no_such_function")]]\n'
            "int64_t missing(int64_t value);\n",
            base_config,
            "bring function `missing` was not found in the target .abix",
            "a bring function missing from the target .abix fails closed",
        )
        expect_fail(
            "missing_type",
            "#include <stdint.h>\nstruct [[amc(bring)]] Missing;\n",
            base_config,
            "bring type `Missing` was not found in the target .abix",
            "a forward-declared bring type missing from the target .abix fails closed",
        )
        expect_fail(
            "bad_layout",
            "#include <stdint.h>\nstruct [[amc(bring)]] Point { int64_t x; };\n",
            base_config,
            "local layout 8/8 does not match target 16/8",
            "a bring type whose local layout differs from the target .abix fails closed",
        )
        expect_fail(
            "bad_size",
            "#include <stdint.h>\n"
            'struct [[amc(bring)]] [[abix(bring, name = "Point", size = 24)]] Point { int64_t x; int64_t y; };\n',
            base_config,
            "size 24 does not match target 16",
            "an explicit [[abix(bring)]] type size constraint is cross-checked",
        )
        expect_fail(
            "bad_standalone",
            '#include <stdint.h>\n[[abix(bring, params = ["int64_t"])]];\n',
            base_config,
            "standalone [[abix(bring, ...)]] requires `name`",
            "a standalone [[abix(bring)]] without name fails closed with a location",
        )
        expect_fail(
            "missing_artifact",
            "#include <stdint.h>\n[[amc(bring)]] int64_t add(int64_t value);\n",
            "[package]\n"
            'name = "missing_artifact"\n'
            'version = "0.1"\n'
            "[[expose]]\n"
            'language = "cpp"\n'
            'files = ["bad.cpp"]\n'
            "[[bring]]\n"
            'artifact = "does_not_exist.abix"\n',
            "bring artifact not found",
            "a missing [[bring]].artifact fails closed",
        )
        expect_fail(
            "bad_encoding",
            "#include <stdint.h>\n[[amc(bring)]] int64_t add(int64_t value);\n",
            base_config + '\n[default]\nencoding = "not-an-encoding"\n',
            "unknown [default].encoding",
            "an unknown [default].encoding fails closed",
        )

        # --- TOML schema migration diagnostics --------------------------------
        expect_fail(
            "old_import",
            "#include <stdint.h>\n[[amc(bring)]] int64_t add(int64_t value);\n",
            '[package]\nname = "old"\nversion = "0.1"\n[[import]]\nlanguage = "cpp"\nfiles = ["bad.cpp"]\n',
            "[[import]] was renamed to [[expose]]",
            "the removed [[import]] table reports a migration diagnostic",
        )
        expect_fail(
            "old_cpp_expose",
            "#include <stdint.h>\nint value(int x) { return x; }\n",
            '[package]\nname = "old"\nversion = "0.1"\n'
            '[[expose]]\nlanguage = "cpp"\nfiles = ["bad.cpp"]\n'
            '[[cpp.expose]]\nfunction = "value"\n',
            "[[cpp.expose]] was renamed to [[cpp.bring]]",
            "the removed [[cpp.expose]] table reports a migration diagnostic",
        )

        # --- .cppm module input ------------------------------------------------
        module_consumer = make_dir("module_consumer")
        write(
            module_consumer,
            "consumer_decl.cppm",
            "module;\n"
            "#include <stdint.h>\n"
            "export module consumer_decl;\n"
            "export [[amc(bring)]]\n"
            '[[abix(bring, name = "abix_math_other")]]\n'
            "int64_t twice(int64_t value);\n",
        )
        config = consumer_config(module_consumer, ["consumer_decl.cppm"])
        r = run([amc, "build", "-c", config, "-B", os.path.join(module_consumer, "cout")])
        bring_cppm = os.path.join(module_consumer, "generated", "abix", "bring.cppm")
        if check(
            r.returncode == 0 and os.path.isfile(bring_cppm),
            "a .cppm consumer input generates generated/abix/bring.cppm",
            output(r)[-800:],
        ):
            module_text = open(bring_cppm, encoding="utf-8").read()
            check(
                "export module skl.amc.generated.consumer_decl;" in module_text
                and "export int64_t twice(int64_t a0)" in module_text,
                "bring.cppm uses the input module name and exports the wrapper",
            )
            pcm = os.path.join(module_consumer, "bring.pcm")
            compile_run = run(
                [
                    cxx,
                    "-std=c++23",
                    "-Wno-unknown-attributes",
                    "--precompile",
                    "-x",
                    "c++-module",
                    bring_cppm,
                    "-o",
                    pcm,
                ]
            )
            check(
                compile_run.returncode == 0, "generated bring.cppm precompiles with clang++", output(compile_run)[-700:]
            )

        # --- amc generate -p/--provider ----------------------------------------
        gen_full = os.path.join(work, "gen_full")
        r = run([amc, "generate", "-l", "cpp", "-p", "full", producer_abix, "-o", gen_full])
        if check(r.returncode == 0, "generate -p full keeps the full projection", output(r)[-500:]):
            full_hpp = open(os.path.join(gen_full, "amc_generated.hpp"), encoding="utf-8").read()
            check(
                "abix_math_add" in full_hpp and "abix_math_other" in full_hpp,
                "the full projection includes every exported function",
            )
        gen_iwyu = os.path.join(work, "gen_iwyu")
        r = run([amc, "generate", "-l", "cpp", "-p", "iwyu", "-c", config, "-o", gen_iwyu])
        if check(r.returncode == 0, "generate -p iwyu projects the bring-marked slice", output(r)[-700:]):
            iwyu_hpp = open(os.path.join(gen_iwyu, "amc_generated.hpp"), encoding="utf-8").read()
            check(
                "abix_math_other" in iwyu_hpp and "abix_math_add" not in iwyu_hpp,
                "the iwyu projection contains only the explicitly brought function",
            )
        for language in ("rust", "zig"):
            r = run(
                [
                    amc,
                    "generate",
                    "-l",
                    language,
                    "-p",
                    "iwyu",
                    "-c",
                    config,
                    "-o",
                    os.path.join(work, "gen_" + language),
                ]
            )
            check(
                r.returncode != 0 and "supports only -l cpp" in output(r),
                f"generate -l {language} -p iwyu fails closed as unsupported",
                output(r)[-500:],
            )
        r = run([amc, "generate", "-l", "cpp", "-p", "iwyu", "-o", os.path.join(work, "gen_no_config")])
        check(
            r.returncode != 0 and "expects -c" in output(r),
            "generate -p iwyu requires -c <consumer.abic.toml>",
            output(r)[-400:],
        )

        # --- [[expose]].output array -------------------------------------------
        multi = make_dir("multi_output")
        write(
            multi,
            "multi.hpp",
            "#include <stdint.h>\n[[amc(expose)]] inline int32_t multi_fn(int32_t v) { return v; }\n",
        )
        multi_config = write(
            multi,
            "multi.abic.toml",
            '[package]\nname = "multi"\nversion = "1.0"\n'
            '[[expose]]\nlanguage = "cpp"\nfiles = ["multi.hpp"]\n'
            'output = ["public.abix", "internal.abix"]\n',
        )
        r = run([amc, "build", "-c", multi_config, "-B", os.path.join(multi, "out")])
        check(
            r.returncode == 0
            and os.path.isfile(os.path.join(multi, "out", "public.abix"))
            and os.path.isfile(os.path.join(multi, "out", "internal.abix")),
            "[[expose]].output accepts an array of output artifacts",
            output(r)[-600:],
        )

        if keep:
            print("  kept artifacts in " + work)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)

    print("=== bring import: %d passed, %d failed ===" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
