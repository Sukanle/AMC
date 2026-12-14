#!/usr/bin/env python3
"""M7 / L3 interop fixture.

Builds one native library and one .abix, then drives the same contract through
C++, Rust and Zig consumers. Also checks target and stale-lowering rejection.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def roots(source_root):
    configured = os.environ.get("ABIX_INCLUDE_DIRS")
    if configured:
        return tuple(p for p in configured.split(os.pathsep) if p)
    return (
        os.path.join(source_root, "include"),
        os.path.join(source_root, "dependencies", "ABIX", "include"),
        os.path.join(source_root, "dependencies", "ABIX", "MICS", "include"),
        os.path.join(source_root, "dependencies", "ABIX", "MICS", "HLMD"),
    )


def include_flags(source_root):
    return ["-I" + p for p in roots(source_root)]


def module_path(work, base):
    if sys.platform == "darwin":
        return os.path.join(work, "lib" + base + ".dylib")
    if sys.platform == "win32":
        return os.path.join(work, base + ".dll")
    return os.path.join(work, "lib" + base + ".so")


def import_lib(work, base):
    """Import library emitted next to the Windows shared module `base`."""
    return os.path.join(work, "lib" + base + ".dll.a")


def module_flags(work, base):
    """Extra linker flags used to build the shared module `base`.

    A MinGW DLL exports every global symbol by default, but GNU ld (used by
    clang++) cannot link against a DLL directly, so Windows builds also emit the
    `lib<base>.dll.a` import library that both rustc and ld consume.
    """
    if sys.platform == "win32":
        return ["-Wl,--export-all-symbols", "-Wl,--out-implib," + import_lib(work, base)]
    return []


def rust_link(work, base):
    args = ["-L", "native=" + work, "-l", "dylib=" + base]
    if sys.platform != "win32":
        args += ["-C", "link-arg=-Wl,-rpath," + work]
    return args


def env_for(work, *extra):
    env = dict(os.environ)
    dirs = [str(work), *(str(directory) for directory in extra)]
    if sys.platform == "win32":
        env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    else:
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
    return env


def abix_runtime_link(bin_dir: Path) -> list:
    """Link the split ABIX runtime state libraries for manual fixtures."""
    lib_dir = bin_dir.parent / "lib"
    names = ("abix-runtime-rcu", "abix-runtime-pool", "abix-runtime-search")
    for suffix in (".so", ".dylib", ".dll.a", ".a", ".lib"):
        if all((lib_dir / (("lib" + n + suffix) if suffix != ".lib" else (n + suffix))).is_file() for n in names):
            args = ["-L" + str(lib_dir)] + ["-l" + n for n in names]
            if suffix in (".so", ".dylib"):
                args.append("-Wl,-rpath," + str(lib_dir))
            return args
    return []


def main():
    argv = [a for a in sys.argv[1:] if a != "--keep-artifacts"]
    if len(argv) < 2:
        print("usage: m7_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
        return 2
    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve()
    amc = str(bin_dir / exe("amc"))
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    rustc = shutil.which("rustc")
    zig = shutil.which("zig")
    if not cxx or not rustc:
        print("  [SKIP] m7 interop needs a C++ compiler and rustc")
        return 0

    work = tempfile.mkdtemp(prefix="amc-m7.")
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

    def run(args, **kwargs):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)

    def output(r):
        # A decoding failure in the reader thread leaves stdout/stderr as None.
        return (r.stdout or "") + (r.stderr or "")

    def failure_detail(r):
        return (r.stderr or "")[-400:]

    try:
        fixture = os.path.dirname(os.path.abspath(__file__))
        for name in (
            "api.hpp",
            "api.cpp",
            "api.abic.toml",
            "layout_bad.hpp",
            "lease_bridge.hpp",
            "lease_bridge.cpp",
            "rust_consumer.rs",
            "cpp_consumer.cpp",
            "zig_consumer.zig",
        ):
            shutil.copyfile(os.path.join(fixture, name), os.path.join(work, name))
        lib = module_path(work, "m7")
        zig_src_path = os.path.join(work, "zig_consumer.zig")
        zig_text = open(zig_src_path, encoding="utf-8").read().replace("M7_MODULE_PATH", lib.replace("\\", "/"))
        open(zig_src_path, "w", encoding="utf-8").write(zig_text)
        r = run(
            [cxx, "-std=c++17", "-shared", "-fPIC", "-O2", os.path.join(work, "api.cpp"), "-o", lib]
            + module_flags(work, "m7")
        )
        check(r.returncode == 0, "native M7 library built", failure_detail(r))
        bridge = module_path(work, "m7bridge")
        bridge_link = [] if sys.platform != "linux" else ["-ldl"]
        r = run(
            [
                cxx,
                "-std=c++17",
                "-shared",
                "-fPIC",
                "-O2",
                os.path.join(work, "lease_bridge.cpp"),
                "-I",
                work,
                *include_flags(str(source_root)),
                "-o",
                bridge,
                *bridge_link,
                *module_flags(work, "m7bridge"),
                *abix_runtime_link(bin_dir),
            ]
        )
        check(r.returncode == 0, "ABIX lease bridge built", failure_detail(r))

        config = os.path.join(work, "api.abic.toml")
        text = (
            open(config, encoding="utf-8")
            .read()
            .replace(
                '"-std=c++17"',
                '"-std=c++17", '
                + ", ".join('"%s"' % flag.replace("\\", "/") for flag in include_flags(str(source_root))),
            )
        )
        open(config, "w", encoding="utf-8").write(text)
        out = os.path.join(work, "abix")
        r = run([amc, "build", "-c", config, "-B", out])
        artifact = os.path.join(out, "m7.abix")
        check(r.returncode == 0 and os.path.isfile(artifact), "M7 artifact built", output(r)[-400:])

        # Cross-artifact version compatibility: the same contract at interface
        # version 2 must be reported as interface drift by `amc verify`.
        v2_config = os.path.join(work, "api_v2.abic.toml")
        v2_text = (
            open(config, encoding="utf-8")
            .read()
            .replace('name = "L3SessionOps"\nversion = 1', 'name = "L3SessionOps"\nversion = 2', 1)
        )
        v2_text = v2_text.replace('output = "m7.abix"', 'output = "m7_v2.abix"', 1)
        open(v2_config, "w", encoding="utf-8").write(v2_text)
        v2_out = os.path.join(work, "abix_v2")
        r = run([amc, "build", "-c", v2_config, "-B", v2_out])
        v2_artifact = os.path.join(v2_out, "m7_v2.abix")
        if check(r.returncode == 0 and os.path.isfile(v2_artifact), "M7 v2 artifact built", output(r)[-400:]):
            r = run([amc, "verify", artifact, v2_artifact])
            text = output(r)
            check(
                r.returncode != 0 and "interface_changed" in text,
                "M7 cross-artifact interface version drift is rejected",
                text[-400:],
            )
        r = run([amc, "verify", artifact, artifact])
        check(
            r.returncode == 0 and "consistent" in output(r),
            "M7 same-artifact verification is consistent",
            output(r)[-400:],
        )

        # A target without a call-ABI classifier must be reported instead of
        # assumed compatible. Build a separate artifact for that target; the
        # main artifact above describes the host library used by the consumers
        # below and must therefore use the host target.
        # A cross-target artifact does not need a target sysroot for this
        # fixture: api.hpp only needs the fixed-width integer typedefs. Give
        # Clang a tiny stdint.h so the unsupported-call-ABI artifact can be
        # built without an AArch64 libc installation.
        cross_include = os.path.join(work, "cross_include")
        os.makedirs(cross_include, exist_ok=True)
        with open(os.path.join(cross_include, "stdint.h"), "w", encoding="utf-8") as handle:
            handle.write(
                "#pragma once\n"
                "typedef signed char int8_t;\n"
                "typedef unsigned char uint8_t;\n"
                "typedef signed short int16_t;\n"
                "typedef unsigned short uint16_t;\n"
                "typedef signed int int32_t;\n"
                "typedef unsigned int uint32_t;\n"
                "typedef signed long long int64_t;\n"
                "typedef unsigned long long uint64_t;\n"
                "typedef signed long long intmax_t;\n"
                "typedef unsigned long long uintmax_t;\n"
                "typedef signed long intptr_t;\n"
                "typedef unsigned long uintptr_t;\n"
                "typedef unsigned long size_t;\n"
            )

        unsupported_config = os.path.join(work, "unsupported.abic.toml")
        unsupported_text = (
            open(config, encoding="utf-8").read().replace('output = "m7.abix"', 'output = "m7_unsupported.abix"', 1)
        )
        unsupported_text = unsupported_text.replace(
            'language = "cpp"', 'language = "cpp"\ntriple = "aarch64-unknown-linux-gnu"', 1
        )
        unsupported_text = unsupported_text.replace(
            '"-std=c++17"', '"-std=c++17", "-ffreestanding", "-I' + cross_include.replace("\\", "/") + '"', 1
        )
        open(unsupported_config, "w", encoding="utf-8").write(unsupported_text)
        unsupported_out = os.path.join(work, "abix_unsupported")
        r = run([amc, "build", "-c", unsupported_config, "-B", unsupported_out])
        unsupported_artifact = os.path.join(unsupported_out, "m7_unsupported.abix")
        if check(
            r.returncode == 0 and os.path.isfile(unsupported_artifact),
            "M7 unsupported-call-ABI artifact built",
            output(r)[-400:],
        ):
            r = run([amc, "verify", unsupported_artifact, unsupported_artifact])
            check(
                r.returncode != 0 and "call_abi_unsupported" in output(r),
                "M7 default verify rejects an unmodeled call ABI",
                output(r)[-400:],
            )
            r = run([amc, "verify", "--allow-unsupported-call-abi", unsupported_artifact, unsupported_artifact])
            check(
                r.returncode == 0 and "consistent" in output(r),
                "M7 layout verification works with the explicit opt-out",
                output(r)[-400:],
            )

        gen_rust = os.path.join(work, "gen")
        r = run([amc, "generate", artifact, "-l", "rust", "-o", gen_rust])
        check(r.returncode == 0, "M7 Rust projection generated", output(r)[-400:])
        rust_src = os.path.join(work, "rust_consumer.rs")
        rust_bin = os.path.join(work, exe("rust_consumer"))
        r = run(
            [rustc, "--edition", "2021", rust_src, "-o", rust_bin]
            + rust_link(work, "m7")
            + ["-L", "native=" + work, "-l", "dylib=m7bridge"]
        )
        if check(r.returncode == 0, "M7 Rust consumer compiled", failure_detail(r)):
            r = run([rust_bin, lib], env=env_for(work, bin_dir))
            check(r.returncode == 0 and "m7 rust: OK" in output(r), "M7 Rust consumer ran", output(r)[-400:])

        gen_cpp = os.path.join(work, "gen_cpp")
        r = run([amc, "generate", artifact, "-l", "cpp", "-o", gen_cpp])
        if check(r.returncode == 0, "M7 C++ projection generated", output(r)[-400:]):
            # Compile-time layout mismatch: the generated ABI check must reject
            # a native header whose layout differs from the artifact.
            bad_src = os.path.join(work, "layout_mismatch.cpp")
            open(bad_src, "w", encoding="utf-8").write(
                '#include "layout_bad.hpp"\n#include "amc_abi_check.hpp"\nint main() { return 0; }\n'
            )
            r = run(
                [
                    cxx,
                    "-std=c++17",
                    "-fsyntax-only",
                    bad_src,
                    "-I",
                    work,
                    "-I",
                    gen_cpp,
                    *include_flags(str(source_root)),
                ]
            )
            text = output(r)
            check(
                r.returncode != 0 and ("size mismatch" in text or "offset mismatch" in text),
                "M7 compile-time layout mismatch is rejected",
                text[-400:],
            )

        cpp_bin = os.path.join(work, exe("cpp_consumer"))
        link = ["-L", work, "-l", "m7"]
        if sys.platform != "win32":
            link.append("-Wl,-rpath," + work)
        r = run(
            [
                cxx,
                "-std=c++17",
                "-O2",
                os.path.join(work, "cpp_consumer.cpp"),
                "-I",
                work,
                "-I",
                gen_cpp,
                *include_flags(str(source_root)),
                *link,
                "-o",
                cpp_bin,
            ]
        )
        if check(r.returncode == 0, "M7 C++ consumer compiled", failure_detail(r)):
            r = run([cpp_bin], env=env_for(work, bin_dir))
            check(r.returncode == 0 and "m7 cpp: OK" in output(r), "M7 C++ consumer ran", output(r)[-400:])

        if zig:
            gen_zig = os.path.join(work, "gen_zig")
            r = run([amc, "generate", artifact, "-l", "zig", "-o", gen_zig])
            check(r.returncode == 0, "M7 Zig projection generated", output(r)[-400:])
            zig_text = open(os.path.join(gen_zig, "amc_generated.zig"), encoding="utf-8").read()
            check(
                not re.search(r'@"[^"\n]*[*()][^"\n]*"', zig_text),
                "M7 Zig projection has no quoted C pointer spellings",
            )
            check("pub const OwnerOfL3Session" in zig_text, "M7 Zig projection emits the [[owned]] RAII wrapper")
            check("callconv(.c)" in zig_text, "M7 Zig extern functions declare the C calling convention")
            signature_check = os.path.join(gen_zig, "amc_signature_check.zig")
            check(os.path.exists(signature_check), "M7 Zig projection emits the optional signature-check module")
            r = run([zig, "build-obj", "gen_zig/amc_signature_check.zig", "-fno-emit-bin"], cwd=work)
            check(r.returncode == 0, "M7 Zig signature checks compile", failure_detail(r))
            zig_bin = os.path.join(work, exe("zig_consumer"))
            r = run(
                [
                    zig,
                    "build-exe",
                    "zig_consumer.zig",
                    "-lc",
                    "-L",
                    work,
                    "-lm7",
                    "-lm7bridge",
                    "-rpath",
                    work,
                    "-femit-bin=" + zig_bin,
                ],
                cwd=work,
            )
            if check(r.returncode == 0, "M7 Zig consumer compiled", failure_detail(r)):
                r = run([zig_bin, lib], env=env_for(work, bin_dir))
                check(r.returncode == 0 and "m7 zig: OK" in output(r), "M7 Zig consumer ran", output(r)[-400:])
        else:
            print("  [SKIP] Zig consumer (zig not available)")

        # Negative: target mismatch must be rejected by the artifact check.
        r = run([amc, "target", artifact, "--format", "json"])
        target = {}
        try:
            target = json.loads(r.stdout)
        except json.JSONDecodeError:
            pass
        expect = ",".join(
            f"{key}={target.get(key, 0)}"
            for key in ("arch", "os", "abi", "pointer_bits", "endianness", "calling_convention")
        )
        # arch=0 is also the "unknown" sentinel, so use the pointer width to
        # force a deterministic incompatibility on every host.
        expect = expect.replace("pointer_bits=64", "pointer_bits=32", 1)
        r = run([amc, "target", artifact, "--expect", expect])
        check(
            r.returncode != 0 and "platform: incompatible" in output(r),
            "M7 target mismatch is rejected",
            output(r)[-400:],
        )

        # Negative: a lowering sidecar from another build must not be projected.
        stale_abix = os.path.join(work, "stale.abix")
        shutil.copyfile(artifact, stale_abix)
        lowering_path = Path(artifact + ".lowering")
        if lowering_path.is_file():
            data = json.loads(lowering_path.read_text(encoding="utf-8"))
            if data.get("types"):
                data["types"][0]["abi"] = "0" * 32
                Path(str(stale_abix) + ".lowering").write_text(json.dumps(data), encoding="utf-8")
                r = run([amc, "generate", stale_abix, "-l", "rust", "-o", os.path.join(work, "stale_gen")])
                check(
                    r.returncode != 0 and "lowering sidecar references" in output(r),
                    "M7 stale lowering is rejected",
                    output(r)[-400:],
                )
            else:
                print("  [SKIP] stale lowering (artifact has no lowered types)")

        print(f"=== M7 / L3 interop: {passed} passed, {failed} failed ===")
        return 1 if failed else 0
    finally:
        if os.environ.get("KEEP_ARTIFACTS", "") == "1" or "--keep-artifacts" in sys.argv:
            print("  [KEEP] " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
