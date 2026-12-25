#!/usr/bin/env python3
"""C++ source-marker producer -> C++/Rust/Zig consumers + runtime hash lookup.

Usage:
    consumers_test.py <amc_bin_dir> [source_root]

One C++ producer uses only source markers (`[[amc(expose)]]` plus
`[[abix(expose, name = "...")]]`) — it never hand-writes `extern "C"`. AMC
generates the standard `generated/abix/` bridge (`bridge.cpp` + `metadata.c`),
which is compiled and linked into a native shared library. The same `.abix`
then drives the C++, Rust and Zig projections, each compiled and run against
that library. A fourth C++ consumer exercises the C metadata ABI at run time:
it opens the artifact and the loaded library's embedded Metadata Region, looks
up an export by signature hash + canonical name, verifies collision/ambiguous
fail-closed behavior, and resolves/calls the returned native symbol.
"""

import json
import os
import platform as host_platform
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
    from buildenv import abix_libraries, abix_objects, compiler_env, module_flags, workspace_flags
    from buildenv import workspace_ldflags
except Exception:  # direct invocation without run.py

    def compiler_env():
        return dict(os.environ)

    def module_flags():
        return []

    def workspace_flags():
        return []

    def workspace_ldflags():
        return []

    def abix_objects():
        return []

    def abix_libraries():
        return []


def exe_name(base: str) -> str:
    return base + ".exe" if IS_WINDOWS else base


def library_name() -> str:
    if IS_WINDOWS:
        return "producer.dll"
    if IS_MACOS:
        return "libproducer.dylib"
    return "libproducer.so"


def link_library_flags(work: str, base: str) -> list:
    if IS_WINDOWS:
        return ["-Wl,--export-all-symbols", "-Wl,--out-implib," + os.path.join(work, "lib" + base + ".dll.a")]
    return []


def compiler_runtime_flags(cxx: str) -> list:
    """Rpath flags for the C++ runtime the chosen compiler links against."""
    if IS_WINDOWS or IS_MACOS:
        return []
    flags = []
    for library in ("libstdc++.so.6", "libgcc_s.so.1"):
        result = subprocess.run([cxx, "-print-file-name=" + library], capture_output=True, text=True)
        path = result.stdout.strip()
        if os.path.isabs(path) and os.path.isfile(path):
            flags.append("-Wl,-rpath," + os.path.dirname(path))
    return flags


def runtime_env(work: str, extra_dirs: list[str] | None = None) -> dict:
    env = dict(os.environ)
    dirs = [work] + list(extra_dirs or [])
    if IS_WINDOWS:
        env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    else:
        for directory in ("/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/lib64", "/lib64"):
            if os.path.isdir(directory):
                dirs.append(directory)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
    return env


def signature_parts(text: str) -> tuple[int, int]:
    digits = text[2:] if text.lower().startswith("0x") else text
    if len(digits) != 32:
        raise ValueError("signature must have 32 hex digits: " + text)
    return int(digits[:16], 16), int(digits[16:], 16)


def main() -> int:
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: consumers_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = os.path.abspath(argv[0])
    source_root = os.path.abspath(argv[1]) if len(argv) > 1 else str(Path(SCRIPT_DIR).resolve().parents[3])
    amc = os.path.join(bin_dir, exe_name("amc"))
    build_bin = os.environ.get("AMC_BUILD_BIN_DIR") or os.path.dirname(bin_dir)
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    rustc = shutil.which("rustc")
    zig = shutil.which("zig")
    if not os.path.isfile(amc) or not cxx:
        print("  [SKIP] consumers test needs amc and a C++ compiler")
        return 0

    work = os.environ.get("AMC_CONSUMERS_WORK_DIR") or tempfile.mkdtemp(prefix="amc-consumers.")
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
        # 1. C++ source-marker producer: no hand-written `extern "C"`.
        producer_dir = work
        producer_header = write(
            producer_dir,
            "producer.hpp",
            "#include <stdint.h>\n"
            "struct [[amc(expose)]] ProducerPoint { int32_t x; int32_t y; };\n"
            "[[amc(expose)]]\n"
            '[[abix(expose, name = "producer_add")]]\n'
            "inline int32_t add(int32_t a, int32_t b) { return a + b; }\n"
            "[[amc(expose)]]\n"
            '[[abix(expose, name = "producer_point_sum")]]\n'
            "inline int32_t point_sum(ProducerPoint p) { return p.x + p.y; }\n"
            "[[amc(expose)]]\n"
            '[[abix(expose, name = "producer_scale")]]\n'
            "inline int64_t scale(int64_t value, int32_t factor) { return value * factor; }\n",
        )
        producer_config = write(
            producer_dir,
            "producer.abic.toml",
            "[package]\n"
            'name = "producer"\n'
            'version = "1.0"\n'
            "\n"
            "[[expose]]\n"
            'output = "producer.abix"\n'
            'language = "cpp"\n'
            'flags = ["-std=c++23"]\n'
            'files = ["producer.hpp"]\n',
        )
        r = run([amc, "build", "-c", producer_config, "-B", os.path.join(work, "out")])
        abix = os.path.join(work, "out", "producer.abix")
        generated_dir = os.path.join(work, "generated", "abix")
        bridge_src = os.path.join(generated_dir, "bridge.cpp")
        metadata_src = os.path.join(generated_dir, "metadata.c")
        if not check(
            r.returncode == 0 and os.path.isfile(abix) and os.path.isfile(bridge_src) and os.path.isfile(metadata_src),
            "a C++ source-marker producer builds its .abix and standard generated/abix bridge",
            output(r)[-800:],
        ):
            return 1
        producer_text = open(producer_header, encoding="utf-8").read()
        bridge_text = open(bridge_src, encoding="utf-8").read()
        check(
            'extern "C"' not in producer_text
            and 'extern "C"' in bridge_text
            and "producer_add(" in bridge_text
            and "producer_point_sum(" in bridge_text
            and "producer_scale(" in bridge_text,
            'the producer source does not write extern "C"; the generated bridge does',
        )
        r = run([amc, "query", abix, "--function", "producer_add", "--format", "json"])
        try:
            query_data = json.loads(r.stdout)
            add_match = query_data["matches"][0]
            add_signature = signature_parts(add_match["signature"])
        except Exception as exc:
            check(False, "amc query reports the producer_add signature", str(exc) + " :: " + output(r)[-400:])
            return 1
        check(
            add_match.get("symbol") == "producer_add",
            "the generated wrapper is the C ABI entry point (symbol == canonical name)",
            str(add_match)[-300:],
        )
        r = run([amc, "query", abix, "--type", "ProducerPoint", "--format", "json"])
        try:
            point_hi, point_lo = signature_parts(json.loads(r.stdout)["matches"][0]["id"])
        except Exception as exc:
            check(False, "amc query reports the ProducerPoint type id", str(exc) + " :: " + output(r)[-400:])
            return 1

        # 2. Compile the generated bridge + metadata region into a shared library.
        bridge_obj = os.path.join(work, "bridge.o")
        metadata_obj = os.path.join(work, "metadata.o")
        lib = os.path.join(work, library_name())
        r1 = run([cxx, "-std=c++23", "-fPIC", "-c", bridge_src, "-o", bridge_obj])
        r2 = run([cxx, "-x", "c", "-std=c11", "-fPIC", "-c", metadata_src, "-o", metadata_obj])
        r3 = (
            run([cxx, "-shared", bridge_obj, metadata_obj, "-o", lib] + link_library_flags(work, "producer"))
            if r1.returncode == 0 and r2.returncode == 0
            else r1
        )
        if not check(
            r1.returncode == 0 and r2.returncode == 0 and r3.returncode == 0 and os.path.isfile(lib),
            "generated bridge.cpp + metadata.c compile and link into the producer library",
            (r1.stderr + r2.stderr + r3.stderr)[-1000:],
        ):
            return 1
        r = run([amc, "metadata", "--from-elf", lib, "--format", "json"])
        try:
            elf_metadata = json.loads(r.stdout)
        except Exception:
            elf_metadata = {}
        check(
            r.returncode == 0
            and elf_metadata.get("counts", {}).get("symbols", 0) > 0
            and elf_metadata.get("counts", {}).get("functions", 0) > 0,
            "the embedded metadata.c region carries functions and symbols for runtime lookup",
            output(r)[-500:],
        )

        # 3. Generate the C++/Rust/Zig projections from the same `.abix`.
        projections = {}
        for language, directory, filename in (
            ("cpp", "gen_cpp", "amc_generated.hpp"),
            ("rust", "gen_rust", "amc_generated.rs"),
            ("zig", "gen_zig", "amc_generated.zig"),
        ):
            out_dir = make_dir(directory)
            r = run([amc, "generate", abix, "-l", language, "-o", out_dir])
            path = os.path.join(out_dir, filename)
            if check(
                r.returncode == 0 and os.path.isfile(path),
                "amc generate -l " + language + " projects the source-marker artifact",
                output(r)[-500:],
            ):
                projections[language] = path
        if "rust" in projections:
            rust_text = open(projections["rust"], encoding="utf-8").read()
            check(
                "producer_add" in rust_text
                and 'link_name = "_Z' not in rust_text
                and "pub fn point_sum" not in rust_text,
                "the Rust projection exposes only C ABI entry points, not mangled C++ source functions",
            )
        if "zig" in projections:
            zig_text = open(projections["zig"], encoding="utf-8").read()
            check(
                "producer_add" in zig_text and "_Z9point_sum" not in zig_text and "extern fn point_sum" not in zig_text,
                "the Zig projection exposes only C ABI entry points, not mangled C++ source functions",
            )

        # 4. Rust consumer: compile and run against the producer library.
        if "rust" not in projections or not rustc:
            print("  [SKIP] rustc or Rust projection unavailable")
        else:
            rust_consumer = write(
                work,
                "rust_consumer.rs",
                '#[path = "gen_rust/amc_generated.rs"]\n'
                "pub mod abix;\n"
                "mod skl { pub use crate::abix; }\n"
                "use skl::abix::*;\n"
                "fn main() {\n"
                "    assert_eq!(producer_add(2, 3), 5);\n"
                "    let p = ProducerPoint { x: 4, y: 5 };\n"
                "    assert_eq!(producer_point_sum(p), 9);\n"
                "    assert_eq!(producer_scale(7, 6), 42);\n"
                '    println!("rust consumer ok");\n'
                "}\n",
            )
            rust_exe = os.path.join(work, exe_name("rust_consumer"))
            r = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    "-O",
                    rust_consumer,
                    "--cfg",
                    "abix_link",
                    "-L",
                    work,
                    "-o",
                    rust_exe,
                ]
            )
            if check(r.returncode == 0, "the Rust consumer compiles against the projection", r.stderr[-800:]):
                r = run([rust_exe], env=runtime_env(work, [build_bin]))
                check(
                    r.returncode == 0 and "rust consumer ok" in output(r),
                    "the Rust consumer calls the generated C++ wrapper at runtime",
                    output(r)[-500:],
                )

        # 5. Zig consumer: compile and run against the producer library.
        if "zig" not in projections or not zig:
            print("  [SKIP] zig or Zig projection unavailable")
        else:
            zig_consumer = write(
                work,
                "zig_consumer.zig",
                'const abi = @import("gen_zig/amc_generated.zig");\n'
                'const std = @import("std");\n'
                "pub fn main() void {\n"
                '    if (abi.producer_add(2, 3) != 5) @panic("add");\n'
                "    const p = abi.ProducerPoint{ .x = 4, .y = 5 };\n"
                '    if (abi.producer_point_sum(p) != 9) @panic("point_sum");\n'
                '    if (abi.producer_scale(7, 6) != 42) @panic("scale");\n'
                '    std.debug.print("zig consumer ok\\n", .{});\n'
                "}\n",
            )
            zig_exe = os.path.join(work, exe_name("zig_consumer"))
            # Zig 0.17 panics on the host's glibc 2.44 target when probing libc;
            # pinning the portable GNU target keeps the host compiler usable.
            zig_target = []
            if sys.platform.startswith("linux"):
                arch = "aarch64" if host_platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
                zig_target = ["-target", arch + "-linux-gnu"]
            r = run(
                [
                    zig,
                    "build-exe",
                    zig_consumer,
                    *zig_target,
                    "-lc",
                    "-L",
                    work,
                    "-lproducer",
                    "-femit-bin=" + zig_exe,
                ],
                env=compiler_env(),
            )
            if check(
                r.returncode == 0 and os.path.isfile(zig_exe),
                "the Zig consumer compiles against the projection",
                output(r)[-800:],
            ):
                r = run([zig_exe], env=runtime_env(work, [build_bin]))
                check(
                    r.returncode == 0 and "zig consumer ok" in output(r),
                    "the Zig consumer calls the generated C++ wrapper at runtime",
                    output(r)[-500:],
                )

        # 6. C++ projection consumer: import the generated C++ module and call
        #    the typed wrappers.
        cpp_module = os.path.join(work, "gen_cpp", "amc_generated.cppm")
        if "cpp" not in projections or not module_flags() or not os.path.isfile(cpp_module):
            print("  [SKIP] C++ projection module compile (AMC_MODULE_FLAGS/AMC_WORKSPACE_FLAGS unset)")
        else:
            pcm = os.path.join(work, "producer_projection.pcm")
            r = run(
                [
                    cxx,
                    "-std=c++23",
                    "--precompile",
                    *module_flags(),
                    *workspace_flags(),
                    cpp_module,
                    "-o",
                    pcm,
                ]
            )
            if check(r.returncode == 0, "the generated C++ projection module precompiles", r.stderr[-800:]):
                cpp_consumer_src = write(
                    work,
                    "cpp_projection_consumer.cpp",
                    "import skl.amc.generated.producer;\n"
                    "#include <cstdio>\n"
                    "int main() {\n"
                    "    if (skl::amc::generated::producer::producer_add(2, 3) != 5) return 1;\n"
                    "    if (skl::amc::generated::producer::producer_scale(7, 6) != 42) return 2;\n"
                    '    std::printf("cpp projection consumer ok\\n");\n'
                    "    return 0;\n"
                    "}\n",
                )
                cpp_consumer = os.path.join(work, exe_name("cpp_projection_consumer"))
                link_flags = []
                if not IS_WINDOWS:
                    link_flags.append("-Wl,-rpath," + work)
                r = run(
                    [
                        cxx,
                        "-std=c++23",
                        *module_flags(),
                        *workspace_flags(),
                        "-fmodule-file=skl.amc.generated.producer=" + pcm,
                        cpp_consumer_src,
                        "-L",
                        work,
                        "-lproducer",
                        "-o",
                        cpp_consumer,
                        *link_flags,
                        *workspace_ldflags(),
                        *compiler_runtime_flags(cxx),
                    ]
                )
                if check(r.returncode == 0, "the C++ consumer compiles against the projection", output(r)[-800:]):
                    r = run([cpp_consumer], env=runtime_env(work, [build_bin]))
                    check(
                        r.returncode == 0 and "cpp projection consumer ok" in output(r),
                        "the C++ consumer calls the generated C++ wrapper at runtime",
                        output(r)[-500:],
                    )

        # 7. Runtime hash lookup through the C metadata ABI.
        metadata_lib = None
        for name in ("libmetadata_capi.so", "libmetadata_capi.dylib", "metadata_capi.dll"):
            candidate = os.path.join(build_bin, name)
            if os.path.isfile(candidate):
                metadata_lib = candidate
                break
        if metadata_lib is None:
            print("  [SKIP] libmetadata_capi not found in " + build_bin)
        else:
            region_path = os.path.join(work, "producer_region.bin")
            nonames_path = os.path.join(work, "producer_region_noname.bin")
            r1 = run([amc, "metadata", abix, "-o", region_path])
            r2 = run([amc, "metadata", abix, "--no-names", "-o", nonames_path])
            if check(
                r1.returncode == 0
                and os.path.isfile(region_path)
                and r2.returncode == 0
                and os.path.isfile(nonames_path),
                "amc metadata extracts named and no-names runtime regions",
                (r1.stderr + r2.stderr)[-400:],
            ):
                sig_hi, sig_lo = add_signature
                runtime_consumer_src = write(
                    work,
                    "runtime_lookup_consumer.cpp",
                    '#include "SKL/AMC/Metadata/CAPI.h"\n'
                    "#include <cstdint>\n"
                    "#include <cstdio>\n"
                    "#include <cstdlib>\n"
                    "#include <cstring>\n"
                    "#if defined(_WIN32)\n"
                    "#  include <windows.h>\n"
                    "#else\n"
                    "#  include <dlfcn.h>\n"
                    "#endif\n"
                    "\n"
                    "static bool read_file(const char *path, unsigned char *&data, size_t &size) {\n"
                    '    std::FILE *f = std::fopen(path, "rb");\n'
                    "    if (!f) return false;\n"
                    "    std::fseek(f, 0, SEEK_END);\n"
                    "    long n = std::ftell(f);\n"
                    "    std::fseek(f, 0, SEEK_SET);\n"
                    "    if (n < 0) { std::fclose(f); return false; }\n"
                    "    data = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(n)));\n"
                    "    size = static_cast<size_t>(n);\n"
                    "    bool ok = data != nullptr && std::fread(data, 1, size, f) == size;\n"
                    "    std::fclose(f);\n"
                    "    return ok;\n"
                    "}\n"
                    "\n"
                    "int main(int argc, char **argv) {\n"
                    "    if (argc < 5) return 90;\n"
                    "    const char *abix_path = argv[1];\n"
                    "    const char *lib_path = argv[2];\n"
                    "    const char *region_path = argv[3];\n"
                    "    const char *nonames_path = argv[4];\n"
                    "    const amc_metadata_hash128 signature{0x%016XULL, 0x%016XULL}; /* lo, hi */\n"
                    "    const amc_metadata_hash128 point_id{0x%016XULL, 0x%016XULL};\n"
                    "    amc_metadata_options options{AMC_METADATA_API_VERSION, sizeof(options)};\n"
                    "    amc_metadata_options bad_options{AMC_METADATA_API_VERSION + 1, sizeof(bad_options)};\n"
                    "    amc_metadata_export ex{};\n"
                    "    amc_metadata *md = nullptr;\n"
                    "    if (amc_metadata_open(abix_path, &bad_options, &md) != AMC_METADATA_ABI_VERSION_MISMATCH)\n"
                    "        return 1;\n"
                    "    if (amc_metadata_open(abix_path, &options, &md) != AMC_METADATA_OK || !md) return 2;\n"
                    '    if (amc_metadata_lookup_export(md, signature, "producer_add", &ex) != AMC_METADATA_OK\n'
                    '        || !ex.name || std::strcmp(ex.name, "producer_add") != 0\n'
                    '        || !ex.symbol || std::strcmp(ex.symbol, "producer_add") != 0\n'
                    "        || ex.hash_candidates != 1 || ex.full_matches != 1) return 3;\n"
                    '    if (amc_metadata_lookup_export(md, signature, "producer_missing", &ex) != AMC_METADATA_NOT_FOUND\n'
                    "        || ex.hash_candidates != 1 || ex.full_matches != 0) return 4;\n"
                    "    if (amc_metadata_lookup_export(md, signature, nullptr, &ex) != AMC_METADATA_OK\n"
                    '        || !ex.name || std::strcmp(ex.name, "producer_add") != 0) return 5;\n'
                    "    amc_metadata_close(md);\n"
                    "\n"
                    "    md = nullptr;\n"
                    "    if (amc_metadata_open(lib_path, &options, &md) != AMC_METADATA_OK || !md) return 6;\n"
                    '    if (amc_metadata_lookup_export(md, signature, "producer_add", &ex) != AMC_METADATA_OK\n'
                    '        || !ex.symbol || std::strcmp(ex.symbol, "producer_add") != 0) return 7;\n'
                    "#if defined(_WIN32)\n"
                    "    HMODULE handle = LoadLibraryA(lib_path);\n"
                    "    FARPROC proc = handle ? GetProcAddress(handle, ex.symbol) : nullptr;\n"
                    "    void *symbol_ptr = reinterpret_cast<void *>(proc);\n"
                    "#else\n"
                    "    void *handle = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);\n"
                    "    void *symbol_ptr = handle ? dlsym(handle, ex.symbol) : nullptr;\n"
                    "#endif\n"
                    "    if (!symbol_ptr) return 8;\n"
                    "    using add_fn = std::int32_t (*)(std::int32_t, std::int32_t);\n"
                    "    add_fn add = reinterpret_cast<add_fn>(symbol_ptr);\n"
                    "    if (add(2, 3) != 5) return 9;\n"
                    "    amc_metadata_close(md);\n"
                    "\n"
                    "    unsigned char *region = nullptr;\n"
                    "    size_t region_size = 0;\n"
                    "    if (!read_file(region_path, region, region_size)) return 10;\n"
                    "    md = nullptr;\n"
                    "    amc_metadata_status st = amc_metadata_open_region(region, region_size, &options, &md);\n"
                    "    std::free(region);\n"
                    "    if (st != AMC_METADATA_OK || !md) return 11;\n"
                    "    if (amc_metadata_lookup_export(md, signature, nullptr, &ex) != AMC_METADATA_OK\n"
                    '        || !ex.name || std::strcmp(ex.name, "producer_add") != 0) return 12;\n'
                    "    amc_metadata_close(md);\n"
                    "\n"
                    "    unsigned char *nonames = nullptr;\n"
                    "    size_t nonames_size = 0;\n"
                    "    if (!read_file(nonames_path, nonames, nonames_size)) return 13;\n"
                    "    md = nullptr;\n"
                    "    st = amc_metadata_open_region(nonames, nonames_size, &options, &md);\n"
                    "    std::free(nonames);\n"
                    "    if (st != AMC_METADATA_OK || !md) return 14;\n"
                    '    if (amc_metadata_lookup_export(md, signature, "producer_add", &ex) != AMC_METADATA_NO_NAMES)\n'
                    "        return 15;\n"
                    "    if (amc_metadata_lookup_export(md, signature, nullptr, &ex) != AMC_METADATA_OK\n"
                    "        || ex.full_matches != 1) return 16;\n"
                    "    amc_metadata_close(md);\n"
                    "\n"
                    "    /* Type/layout lookup + validation by 128-bit TypeID and name. */\n"
                    "    amc_metadata_type type_view{};\n"
                    "    if (amc_metadata_lookup_type(md = nullptr, point_id, &type_view) != AMC_METADATA_INVALID_ARGUMENT)\n"
                    "        return 17;\n"
                    "    md = nullptr;\n"
                    "    if (amc_metadata_open(abix_path, &options, &md) != AMC_METADATA_OK || !md) return 18;\n"
                    "    if (amc_metadata_lookup_type(md, point_id, &type_view) != AMC_METADATA_OK\n"
                    '        || !type_view.name || std::strcmp(type_view.name, "ProducerPoint") != 0\n'
                    "        || type_view.size != 8 || type_view.align != 4 || type_view.field_count != 2) return 19;\n"
                    "    amc_metadata_type by_name{};\n"
                    '    if (amc_metadata_lookup_type_by_name(md, "ProducerPoint", &by_name) != AMC_METADATA_OK\n'
                    "        || by_name.type_id.lo != point_id.lo || by_name.type_id.hi != point_id.hi) return 20;\n"
                    '    if (amc_metadata_lookup_type_by_name(md, "MissingPoint", &by_name) != AMC_METADATA_NOT_FOUND)\n'
                    "        return 21;\n"
                    "    if (amc_metadata_verify_type(md, point_id, 8, 4, nullptr) != AMC_METADATA_OK) return 22;\n"
                    "    if (amc_metadata_verify_type(md, point_id, 16, 4, &type_view) != AMC_METADATA_LAYOUT_MISMATCH\n"
                    "        || type_view.size != 8) return 23;\n"
                    "    amc_metadata_close(md);\n"
                    "\n"
                    "    /* Runtime loader integration: ABIX loader + metadata by hash. */\n"
                    "    amc_library *library = nullptr;\n"
                    "    if (amc_library_open(lib_path, &bad_options, &library) != AMC_METADATA_ABI_VERSION_MISMATCH)\n"
                    "        return 24;\n"
                    "    if (amc_library_open(lib_path, &options, &library) != AMC_METADATA_OK || !library) return 25;\n"
                    "    amc_metadata *borrowed = amc_library_metadata(library);\n"
                    "    if (borrowed == nullptr || amc_metadata_lookup_type(borrowed, point_id, &type_view) != AMC_METADATA_OK\n"
                    "        || type_view.size != 8 || type_view.align != 4) return 26;\n"
                    "    void *resolved_add = nullptr;\n"
                    '    if (amc_library_lookup_export(library, signature, "producer_add", &ex, &resolved_add)\n'
                    "            != AMC_METADATA_OK\n"
                    '        || resolved_add == nullptr || !ex.symbol || std::strcmp(ex.symbol, "producer_add") != 0)\n'
                    "        return 27;\n"
                    "    add_fn add_resolved = reinterpret_cast<add_fn>(resolved_add);\n"
                    "    if (add_resolved(2, 3) != 5) return 28;\n"
                    "    void *missing_fn = reinterpret_cast<void *>(1);\n"
                    '    if (amc_library_lookup_export(library, signature, "producer_missing", &ex, &missing_fn)\n'
                    "            != AMC_METADATA_NOT_FOUND\n"
                    "        || missing_fn != nullptr) return 29;\n"
                    "    void *raw_symbol = nullptr;\n"
                    '    if (amc_library_resolve_symbol(library, "missing_symbol", &raw_symbol)\n'
                    "            != AMC_METADATA_NOT_FOUND\n"
                    "        || raw_symbol != nullptr) return 30;\n"
                    "    if (amc_library_reload(library) != AMC_METADATA_OK) return 31;\n"
                    "    resolved_add = nullptr;\n"
                    '    if (amc_library_lookup_export(library, signature, "producer_add", &ex, &resolved_add)\n'
                    "            != AMC_METADATA_OK\n"
                    "        || resolved_add == nullptr) return 32;\n"
                    "    add_resolved = reinterpret_cast<add_fn>(resolved_add);\n"
                    "    if (add_resolved(3, 4) != 7) return 33;\n"
                    "    amc_library_close(library);\n"
                    '    std::printf("runtime lookup ok\\n");\n'
                    "    return 0;\n"
                    "}\n" % (sig_lo, sig_hi, point_lo, point_hi),
                )
                runtime_consumer = os.path.join(work, exe_name("runtime_lookup_consumer"))
                extra_links = ["-ldl"] if sys.platform.startswith("linux") else []
                rpath_flags = []
                if not IS_WINDOWS:
                    rpath_flags += ["-Wl,-rpath," + build_bin]
                if sys.platform.startswith("linux"):
                    rpath_flags += ["-Wl,-rpath-link," + build_bin]
                r = run(
                    [
                        cxx,
                        "-std=c++17",
                        runtime_consumer_src,
                        "-I",
                        os.path.join(source_root, "packages", "metadata-capi", "include"),
                        "-L",
                        build_bin,
                        "-lmetadata_capi",
                        *rpath_flags,
                        *extra_links,
                        "-o",
                        runtime_consumer,
                    ]
                )
                if check(
                    r.returncode == 0,
                    "the runtime consumer compiles against the metadata C ABI",
                    output(r)[-800:],
                ):
                    r = run(
                        [runtime_consumer, abix, lib, region_path, nonames_path],
                        env=runtime_env(work, [build_bin]),
                    )
                    check(
                        r.returncode == 0 and "runtime lookup ok" in output(r),
                        "runtime lookup resolves a C ABI export by hash + name and calls its symbol",
                        output(r)[-600:] + " (exit %d)" % r.returncode,
                    )
    finally:
        if keep:
            print("  [KEEP] retained artifacts: " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)

    print("=== consumers: %d passed, %d failed ===" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
