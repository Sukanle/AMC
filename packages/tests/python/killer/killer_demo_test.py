#!/usr/bin/env python3
"""Killer demo: zlib through AMC, four languages, and four failure modes.

Usage:
    killer_demo_test.py <amc_bin_dir> <source_root>

Five-minute story:

  1. a real C++ provider over zlib, one `.abix` artifact, and C++/Rust/Zig/Lua
     consumers that all compress and decompress the same bytes;
  2. a field-width drift that the generated C++ `static_assert` rejects;
  3. a function-signature drift that `amc diff` reports;
  4. a mismatched `.so` whose embedded metadata identity is rejected before
     `dlopen`.

The Lua consumer uses LuaJIT's FFI through the generated binding module
(`amc generate -l lua --lua-ffi`): it loads the cdef, the layout guard and the
span helper from the artifact rather than declaring C types by hand. Missing
LuaJIT/Rust/Zig skips that consumer rather than failing the whole demo.
"""

import contextlib
import ctypes
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from buildenv import (  # noqa: E402
    abix_libraries,
    abix_objects,
    compiler_env,
    find_zlib_library,
    module_flags,
    workspace_flags,
    workspace_ldflags,
    zlib_include,
)


def exe(name):
    return name + ".exe" if sys.platform == "win32" else name


def include_roots(source_root: Path) -> list[Path]:
    configured = os.environ.get("ABIX_INCLUDE_DIRS")
    if configured:
        return [Path(path) for path in configured.split(os.pathsep) if path]
    # ABIX, MICS and EPCD are path packages beside the checkout; their headers
    # live under each package's include/.
    roots: list[Path] = []
    for tree in (source_root.parent / "ABIX", source_root.parent / "EPCD"):
        if (tree / "packages").is_dir():
            roots += sorted((tree / "packages").glob("*/include"))
        if (tree / "MICS" / "packages").is_dir():
            roots += sorted((tree / "MICS" / "packages").glob("*/include"))
    if (source_root.parent / "ABIX" / "MICS" / "macros").is_dir():
        roots.append(source_root.parent / "ABIX" / "MICS" / "macros")
    return roots


def module_path(work: Path, base: str) -> Path:
    if sys.platform == "darwin":
        return work / f"lib{base}.dylib"
    if sys.platform == "win32":
        return work / f"{base}.dll"
    return work / f"lib{base}.so"


def env_for(work: Path) -> dict:
    env = dict(os.environ)
    key = (
        "PATH" if sys.platform == "win32" else ("DYLD_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH")
    )
    env[key] = str(work) + os.pathsep + env.get(key, "")
    return env


@contextlib.contextmanager
def persistent_workspace(path: Path):
    """Create a fixed workspace and keep it after the test finishes.

    The killer demo is a teaching artifact: generated C/C++/Rust/Zig/Lua
    wrappers, the provider, the artifacts and the negative fixtures should be
    inspectable after the run. Set KILLER_DEMO_DIR to choose a location; the
    default is <build>/tmp/killer-demo (or AMC_ARTIFACT_DIR when the harness set
    it).
    """
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True)
    yield path


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: killer_demo_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve()
    amc = bin_dir / exe("amc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    rustc = shutil.which("rustc")
    # Resolve `zig` in the environment the compiler runs in: a toolchain
    # manager's shim may shadow the system binary and abort on a libc probe.
    zig = shutil.which("zig", path=compiler_env()["PATH"])
    luajit = shutil.which("luajit")
    if not amc.is_file() or not cxx:
        print("  [SKIP] amc or a C++ compiler is unavailable")
        return 0

    passed = failed = skipped = 0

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

    def failure(result):
        return ((result.stdout or "") + (result.stderr or ""))[-800:]

    fixture = Path(__file__).resolve().parent
    configured = os.environ.get("KILLER_DEMO_DIR")
    if configured:
        workspace = Path(configured).resolve()
    else:
        base = Path(os.environ.get("AMC_ARTIFACT_DIR") or (bin_dir.parent / "tmp"))
        workspace = (base / "killer-demo").resolve()
    print(f"  workspace: {workspace} (kept after the run)")

    with persistent_workspace(workspace) as work:
        for name in (
            "api.hpp",
            "api.cpp",
            "api_bad_sig.hpp",
            "api_bad.cpp",
            "api_bad_layout.hpp",
            "api.abic.toml",
            "metadata.cpp",
            "cpp_consumer.cpp",
            "rust_consumer.rs",
            "zig_consumer.zig",
            "lua_consumer.lua",
        ):
            shutil.copyfile(fixture / name, work / name)

        includes = [f"-I{root}" for root in include_roots(source_root)]
        includes.append(f"-I{work}")
        # The workspace compiler targets the mcpp sysroot, which ships no zlib.
        includes += zlib_include(work)
        zlib_library = find_zlib_library(cxx)
        zlib_rpath = [f"-Wl,-rpath,{zlib_library.parent}"] if zlib_library else []
        config = work / "api.abic.toml"
        config_text = config.read_text(encoding="utf-8")
        toml_flags = ", ".join(json.dumps(flag.replace("\\", "/")) for flag in includes)
        config_text = config_text.replace('flags = ["-std=c++17"]', f'flags = ["-std=c++17", {toml_flags}]', 1)
        config.write_text(config_text, encoding="utf-8")
        out = work / "out"
        build = run([str(amc), "build", "-c", str(config), "-B", str(out)])
        artifact = out / "killer.abix"
        if not check(build.returncode == 0 and artifact.is_file(), "zlib provider artifact builds", failure(build)):
            return 1

        gen = work / "gen"
        for language in ("cpp", "zig", "lua"):
            result = run([str(amc), "generate", str(artifact), "-l", language, "-o", str(gen)])
            if not check(result.returncode == 0, f"{language} projection generates", failure(result)):
                return 1
        lua_contract = gen / "amc_lua_contract.hpp"
        check(
            lua_contract.is_file() and "killer_crc32" in lua_contract.read_text(encoding="utf-8"),
            "Lua contract carries the same entry points",
        )

        # Same artifact, a second Lua shape: the LuaJIT FFI binding the consumer
        # actually loads. The cdef, the layout guard and the span helper are all
        # generated, so the consumer declares no C types by hand.
        ffi_module = gen / "amc_lua_ffi.lua"
        ffi_result = run([str(amc), "generate", str(artifact), "-l", "lua", "--lua-ffi", "-o", str(gen)])
        ffi_text = ""
        if check(
            ffi_result.returncode == 0 and ffi_module.is_file(), "LuaJIT FFI projection generates", failure(ffi_result)
        ):
            ffi_text = ffi_module.read_text(encoding="utf-8")
            check(
                "M.cdef = [==[" in ffi_text
                and "function M.span_u8" in ffi_text
                and "ffi.offsetof" in ffi_text
                and '"killer_crc32"' in ffi_text,
                "FFI projection carries the cdef, span helper and layout guard",
            )

        # The demo's default Rust consumer uses the shared metadata crate, the
        # smallest ecosystem path that still exposes the full metadata module.
        # The self-contained (embedded) and metadata-free forms are generated
        # too, so the hidden cost and the lean binding are both inspectable.
        shared = run([str(amc), "generate", str(artifact), "-l", "rust", "--rust-shared-metadata", "-o", str(gen)])
        if not check(shared.returncode == 0, "shared Rust projection generates", failure(shared)):
            return 1
        embedded_gen = work / "gen-embedded"
        embedded = run(
            [str(amc), "generate", str(artifact), "-l", "rust", "--rust-embedded-metadata", "-o", str(embedded_gen)]
        )
        if not check(embedded.returncode == 0, "self-contained Rust projection generates", failure(embedded)):
            return 1
        lean_gen = work / "gen-lite"
        lean = run([str(amc), "generate", str(artifact), "-l", "rust", "--rust-no-metadata", "-o", str(lean_gen)])
        if check(lean.returncode == 0, "lean Rust projection generates", failure(lean)):
            full_text = (embedded_gen / "amc_generated.rs").read_text(encoding="utf-8")
            shared_text = (gen / "amc_generated.rs").read_text(encoding="utf-8")
            lean_text = (lean_gen / "amc_generated.rs").read_text(encoding="utf-8")
            full_lines = full_text.count("\n") + 1
            shared_lines = shared_text.count("\n") + 1
            lean_lines = lean_text.count("\n") + 1
            print(
                f"  rust projection: embedded={full_lines} lines / {len(full_text)} bytes, "
                f"shared={shared_lines} lines / {len(shared_text)} bytes, "
                f"lean={lean_lines} lines / {len(lean_text)} bytes"
            )
            check(
                shared_lines < full_lines and lean_lines < shared_lines and lean_lines < 250,
                "shared metadata removes the parser and --rust-no-metadata removes the payload",
            )

        lib = module_path(work, "killer")
        compile_provider = run(
            [
                cxx,
                "-std=c++23",
                *module_flags(),
                "-shared",
                "-fPIC",
                "-O2",
                str(work / "api.cpp"),
                str(work / "metadata.cpp"),
                *includes,
                f"-I{gen}",
                *workspace_ldflags(),
                *abix_objects(),
                *abix_libraries(),
                "-lz",
                *zlib_rpath,
                "-o",
                str(lib),
            ]
        )
        if not check(
            compile_provider.returncode == 0, "C++ provider builds with embedded metadata", failure(compile_provider)
        ):
            return 1

        # 1a. C++
        cpp_bin = work / exe("cpp_consumer")
        compile_cpp = run(
            [
                cxx,
                "-std=c++23",
                *module_flags(),
                "-O2",
                str(work / "cpp_consumer.cpp"),
                *includes,
                f"-I{gen}",
                "-L",
                str(work),
                "-lkiller",
                "-lz",
                f"-Wl,-rpath,{work}",
                *workspace_ldflags(),
                *abix_objects(),
                *abix_libraries(),
                *zlib_rpath,
                "-o",
                str(cpp_bin),
            ]
        )
        if check(compile_cpp.returncode == 0, "C++ consumer compiles", failure(compile_cpp)):
            result = run([str(cpp_bin)], env=env_for(work))
            check(result.returncode == 0 and "killer cpp: OK" in result.stdout, "C++ consumer runs", failure(result))

        # 1b. Rust, using the shared metadata crate by default.
        cargo = shutil.which("cargo")
        crate = source_root / "tools" / "skl-abix-metadata"
        rlib = work / "cargo-target" / "debug" / "libskl_abix_metadata.rlib"
        if rustc and cargo and (crate / "Cargo.toml").is_file():
            cargo_env = dict(env_for(work))
            cargo_env["CARGO_TARGET_DIR"] = str(work / "cargo-target")
            cargo_env["CARGO_NET_OFFLINE"] = "true"
            built = run([cargo, "build", "--manifest-path", str(crate / "Cargo.toml")], env=cargo_env)
            if not check(built.returncode == 0, "shared metadata crate builds", failure(built)):
                return 1
            rust_bin = work / exe("rust_consumer")
            rust = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    str(work / "rust_consumer.rs"),
                    "-o",
                    str(rust_bin),
                    "--extern",
                    f"skl_abix_metadata={rlib}",
                    "-L",
                    f"dependency={work / 'cargo-target' / 'debug' / 'deps'}",
                    "-L",
                    f"native={work}",
                    "-l",
                    "dylib=killer",
                    "-C",
                    f"link-arg=-Wl,-rpath,{work}",
                    *(["-C", f"link-arg=-Wl,-rpath,{zlib_library.parent}"] if zlib_library else []),
                ],
                env=cargo_env,
            )
            if check(rust.returncode == 0, "Rust consumer compiles with the shared metadata crate", failure(rust)):
                result = run([str(rust_bin)], env=cargo_env, cwd=work)
                check(
                    result.returncode == 0 and "killer rust: OK" in (result.stdout + result.stderr),
                    "Rust consumer runs",
                    failure(result),
                )
        else:
            print("  [SKIP] Rust consumer (rustc, cargo or the shared metadata crate is unavailable)")
            skipped += 1

        # 1c. Zig
        if zig:
            zig_bin = work / exe("zig_consumer")
            result = run(
                [
                    zig,
                    "build-exe",
                    "zig_consumer.zig",
                    "-lc",
                    "-L",
                    str(work),
                    "-lkiller",
                    "-rpath",
                    str(work),
                    *(["-rpath", str(zlib_library.parent)] if zlib_library else []),
                    "-femit-bin=" + str(zig_bin),
                ],
                cwd=work,
                env=compiler_env(),
            )
            if check(result.returncode == 0, "Zig consumer compiles", failure(result)):
                result = run([str(zig_bin)], env=env_for(work), cwd=work)
                check(
                    result.returncode == 0 and "killer zig: OK" in (result.stdout + result.stderr),
                    "Zig consumer runs",
                    failure(result),
                )
        else:
            print("  [SKIP] Zig consumer (zig not available)")
            skipped += 1

        # 1d. LuaJIT FFI, driven entirely by the generated binding module.
        if luajit:
            result = run(
                [luajit, str(work / "lua_consumer.lua"), str(ffi_module), str(lib)], cwd=work, env=env_for(work)
            )
            check(result.returncode == 0 and "killer lua: OK" in result.stdout, "Lua consumer runs", failure(result))

            # The generated layout guard runs before the first call: a stale or
            # hand-edited module must fail loudly instead of reading the wrong
            # offset.
            if ffi_text:
                stale = work / "stale_ffi.lua"
                stale.write_text(
                    ffi_text.replace('name = "KillerStats", size = 16', 'name = "KillerStats", size = 24'),
                    encoding="utf-8",
                )
                guard = run([luajit, "-e", f"dofile([[{stale.as_posix()}]])"])
                check(
                    guard.returncode != 0 and "KillerStats" in failure(guard),
                    "FFI layout drift is rejected when the module loads",
                    failure(guard),
                )
        else:
            print("  [SKIP] Lua consumer (luajit not available)")
            skipped += 1

        # 2. Field width drift must fail the generated C++ check.
        bad_layout_src = work / "bad_layout.cpp"
        bad_layout_src.write_text(
            '#include "api_bad_layout.hpp"\n#include "amc_abi_check.hpp"\nint main() { return 0; }\n',
            encoding="utf-8",
        )
        result = run(
            [
                cxx,
                "-std=c++23",
                *module_flags(),
                "-fsyntax-only",
                str(bad_layout_src),
                *includes,
                f"-I{gen}",
            ]
        )
        text = failure(result)
        check(
            result.returncode != 0
            and ("size mismatch" in text or "offset mismatch" in text or "field width mismatch" in text),
            "field-width drift is rejected at compile time",
            text[-500:],
        )

        # 3. Function signature drift must be reported by `amc diff`.
        bad_config = work / "api_bad_sig.abic.toml"
        bad_config.write_text(
            (work / "api.abic.toml")
            .read_text(encoding="utf-8")
            .replace('files = ["api.hpp"]', 'files = ["api_bad_sig.hpp"]')
            .replace('output = "killer.abix"', 'output = "killer_bad.abix"'),
            encoding="utf-8",
        )
        bad_out = work / "bad_out"
        bad_build = run([str(amc), "build", "-c", str(bad_config), "-B", str(bad_out)])
        bad_artifact = bad_out / "killer_bad.abix"
        if check(
            bad_build.returncode == 0 and bad_artifact.is_file(),
            "changed-signature artifact builds",
            failure(bad_build),
        ):
            diff = run([str(amc), "diff", str(artifact), str(bad_artifact)])
            diff_text = failure(diff)
            check(
                diff.returncode != 0 and "function_signature_changed" in diff_text,
                "function signature drift is reported by amc diff",
                diff_text[-500:],
            )

        # 4. A mismatched `.so` is rejected by its embedded metadata identity
        # before the dynamic loader is allowed to map it.
        def metadata_id(path: Path) -> str:
            result = run([str(amc), "metadata", "--from-elf", "--format", "json", str(path)])
            if result.returncode != 0:
                return ""
            try:
                return json.loads(result.stdout).get("metadata_id", "")
            except json.JSONDecodeError:
                return ""

        bad_gen = work / "gen_bad"
        bad_gen_result = run([str(amc), "generate", str(bad_artifact), "-l", "cpp", "-o", str(bad_gen)])
        bad_lib = module_path(work, "killer_bad")
        bad_compile = run(
            [
                cxx,
                "-std=c++23",
                *module_flags(),
                "-shared",
                "-fPIC",
                "-O2",
                str(work / "api_bad.cpp"),
                str(work / "metadata.cpp"),
                *includes,
                f"-I{bad_gen}",
                "-lz",
                "-o",
                str(bad_lib),
            ]
        )
        if check(
            bad_gen_result.returncode == 0 and bad_compile.returncode == 0,
            "mismatched provider builds",
            failure(bad_compile),
        ):
            expected = metadata_id(lib)
            actual = metadata_id(bad_lib)
            check(
                bool(expected) and bool(actual) and expected != actual,
                "provider metadata identities differ",
                f"expected={expected} actual={actual}",
            )

            loaded = False
            if actual == expected:
                ctypes.CDLL(str(bad_lib))
                loaded = True
            check(not loaded, "mismatched .so is rejected before dlopen")

    print(f"  workspace: {workspace}")
    print(f"  {passed} passed, {failed} failed, {skipped} skipped")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
