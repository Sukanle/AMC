#!/usr/bin/env python3
"""Brownfield demo: a binary you did not write, consumed without its source.

Usage:
    brownfield_demo_test.py <amc_bin_dir> <source_root>

Two stages, and the test enforces the split:

  stage 1 (producer): /usr/include/zlib.h --amc build--> zlib.abix
  stage 2 (consumer): zlib.abix + system libz.so --> C++ / Rust / Zig / Lua

After stage 1 the producer config and the header are removed from the
workspace. No `api.hpp`, `api.cpp`, shim or provider build exists at any point:
the C++ consumer includes the system `<zlib.h>`, and Rust/Zig/Lua use only the
generated projection. The coverage gate then compares the declared surface
with what the system library actually exports.

This is the counterpart to `tests/killer`: that demo starts from provider
source, this one starts from an asset that is already shipped.
"""

import contextlib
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


def env_for(*directories: Path) -> dict:
    env = dict(os.environ)
    key = (
        "PATH" if sys.platform == "win32" else ("DYLD_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH")
    )
    prefixes = [str(directory) for directory in directories if directory]
    env[key] = os.pathsep.join(prefixes + [env.get(key, "")])
    return env


@contextlib.contextmanager
def persistent_workspace(path: Path):
    """Create a fixed workspace and keep it after the run for inspection."""
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True)
    yield path


def find_zlib_header() -> Path | None:
    configured = os.environ.get("BROWNFIELD_ZLIB_HEADER")
    candidates = [Path(configured)] if configured else []
    pkg_config = shutil.which("pkg-config")
    if pkg_config:
        result = subprocess.run(
            [pkg_config, "--variable=includedir", "zlib"],
            check=False,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if result.returncode == 0 and result.stdout.strip():
            candidates.append(Path(result.stdout.strip()) / "zlib.h")
    candidates.extend(
        [
            Path("/usr/include/zlib.h"),
            Path("/usr/local/include/zlib.h"),
            Path("/opt/homebrew/include/zlib.h"),
            Path("/opt/local/include/zlib.h"),
        ]
    )
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    return None


def find_zlib_library(compiler: str | None) -> Path | None:
    configured = os.environ.get("BROWNFIELD_ZLIB_LIBRARY")
    candidates = [Path(configured)] if configured else []
    if compiler:
        # Ask the compiler where the linker would find the library. Prefer the
        # runtime soname: it is present without the -dev package and is the
        # file `amc coverage` and the Lua loader should inspect.
        for name in ("libz.so.1", "libz.so", "libz.dylib", "libz.1.dylib"):
            result = subprocess.run(
                [compiler, f"-print-file-name={name}"],
                check=False,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            if result.returncode == 0:
                candidate = Path(result.stdout.strip())
                if candidate.is_absolute() and candidate.is_file():
                    candidates.append(candidate)
    if shutil.which("ldconfig"):
        result = subprocess.run(
            ["ldconfig", "-p"], check=False, capture_output=True, text=True, encoding="utf-8", errors="replace"
        )
        for line in result.stdout.splitlines():
            if "libz.so.1" in line and "=>" in line:
                candidate = Path(line.rsplit("=>", 1)[1].strip())
                if candidate.is_file():
                    candidates.append(candidate)
                    break
    candidates.extend(
        [
            Path("/usr/lib/libz.so.1"),
            Path("/usr/lib/x86_64-linux-gnu/libz.so.1"),
            Path("/lib/x86_64-linux-gnu/libz.so.1"),
            Path("/usr/lib/aarch64-linux-gnu/libz.so.1"),
            Path("/lib/aarch64-linux-gnu/libz.so.1"),
        ]
    )
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    return None


def main() -> int:
    if sys.platform != "linux":
        print("  [SKIP] the brownfield zlib fixture targets a system ELF zlib")
        return 0
    if len(sys.argv) < 3:
        print("usage: brownfield_demo_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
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
    header = find_zlib_header()
    library = find_zlib_library(cxx)
    if header is None or library is None:
        print("  [SKIP] no system zlib.h / libz was found")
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
        return subprocess.run(
            [str(arg) for arg in args],
            check=False,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            **kwargs,
        )

    def failure(result):
        return ((result.stdout or "") + (result.stderr or ""))[-800:]

    fixture = Path(__file__).resolve().parent
    configured_workspace = os.environ.get("BROWNFIELD_DEMO_DIR")
    if configured_workspace:
        workspace = Path(configured_workspace).resolve()
    else:
        base = Path(os.environ.get("AMC_ARTIFACT_DIR") or (bin_dir.parent / "tmp"))
        workspace = (base / "brownfield-demo").resolve()
    print(f"  header: {header}")
    print(f"  library: {library}")
    print(f"  workspace: {workspace} (kept after the run)")

    with persistent_workspace(workspace) as work:
        # ---- stage 1: producer. The only inputs are a system header and amc.
        stage1 = work / "stage1"
        stage1.mkdir()
        config = stage1 / "zlib.abic.toml"
        config_text = (fixture / "zlib.abic.toml").read_text(encoding="utf-8")
        placeholder = 'files = ["/usr/include/zlib.h"]'
        if not check(placeholder in config_text, "contract template carries the system-header placeholder"):
            return 1
        config_text = config_text.replace(placeholder, f'files = ["{header.as_posix()}"]', 1)
        config.write_text(config_text, encoding="utf-8")
        out = work / "out"
        build = run([amc, "build", "-c", config, "-B", out])
        artifact = out / "zlib.abix"
        if not check(
            build.returncode == 0 and artifact.is_file(), "contract builds from the system header", failure(build)
        ):
            return 1

        # ---- stage boundary: the consumer never sees the producer input.
        stage1_inputs = sorted(path.name for path in stage1.iterdir())
        check(stage1_inputs == ["zlib.abic.toml"], "stage 1 has exactly one producer input: the contract")
        shutil.rmtree(stage1)
        check(not (work / "stage1").exists(), "stage-1 input is removed before consumption")
        provider_sources = [path for path in work.rglob("*") if path.name in ("api.hpp", "api.cpp")]
        check(not provider_sources, "no provider source exists in the consumer workspace")
        check(not list(work.rglob("zlib.h")), "the system header is not copied into the workspace")

        # ---- stage 2: consumers. Only the artifact and the system binary.
        gen = work / "gen"
        for language in ("cpp", "rust", "zig"):
            result = run([amc, "generate", artifact, "-l", language, "-o", gen / language])
            if not check(result.returncode == 0, f"{language} projection generates", failure(result)):
                return 1
        lua_gen = gen / "lua"
        ffi_result = run([amc, "generate", artifact, "-l", "lua", "--lua-ffi", "-o", lua_gen])
        ffi_module = lua_gen / "amc_lua_ffi.lua"
        if not check(
            ffi_result.returncode == 0 and ffi_module.is_file(), "LuaJIT FFI projection generates", failure(ffi_result)
        ):
            return 1

        query = run([amc, "query", artifact, "--type", "z_stream_s", "--layout"])
        check(
            query.returncode == 0 and "fields=14" in query.stdout,
            "the contract captures the real 14-field z_stream_s",
            failure(query),
        )
        alias_query = run([amc, "query", artifact, "--type", "z_stream", "--layout"])
        check(
            alias_query.returncode == 0 and "kind=alias" in alias_query.stdout,
            "the contract also records the z_stream typedef alias",
            failure(alias_query),
        )

        for name in ("cpp_consumer.cpp", "rust_consumer.rs", "zig_consumer.zig", "lua_consumer.lua"):
            shutil.copyfile(fixture / name, work / name)

        # A stable -L directory so `-lz` works even when only libz.so.1 is
        # installed (no zlib -dev symlink).
        link_dir = work / "link"
        link_dir.mkdir()
        (link_dir / "libz.so").symlink_to(library)

        includes = [f"-I{root}" for root in include_roots(source_root)]
        # The workspace compiler targets the mcpp sysroot, which ships no zlib.
        includes += zlib_include(work, header)
        run_env = env_for(work, link_dir, library.parent)

        # 1. C++ includes the system header; the generated check asserts its
        #    layout against the contract.
        cpp_bin = work / exe("cpp_consumer")
        compile_cpp = run(
            [
                cxx,
                "-std=c++23",
                "-O2",
                *module_flags(),
                *workspace_flags(),
                work / "cpp_consumer.cpp",
                *includes,
                f"-I{gen / 'cpp'}",
                f"-L{link_dir}",
                "-lz",
                f"-Wl,-rpath,{link_dir}",
                f"-Wl,-rpath,{library.parent}",
                *workspace_ldflags(),
                *abix_objects(),
                *abix_libraries(),
                "-o",
                cpp_bin,
            ]
        )
        if check(
            compile_cpp.returncode == 0,
            "C++ consumer compiles against the system header and the contract",
            failure(compile_cpp),
        ):
            result = run([cpp_bin], env=run_env)
            check(
                result.returncode == 0 and "brownfield cpp: OK" in result.stdout, "C++ consumer runs", failure(result)
            )

        # 2. Rust has no header at all: the projection is the only declaration.
        if rustc:
            rust_bin = work / exe("rust_consumer")
            rust = run(
                [
                    rustc,
                    "--edition",
                    "2021",
                    work / "rust_consumer.rs",
                    "-o",
                    rust_bin,
                    "-L",
                    f"native={link_dir}",
                    "-l",
                    "dylib=z",
                    "-C",
                    f"link-arg=-Wl,-rpath,{link_dir}",
                    "-C",
                    f"link-arg=-Wl,-rpath,{library.parent}",
                ],
                env=run_env,
            )
            if check(rust.returncode == 0, "Rust consumer compiles from the projection alone", failure(rust)):
                result = run([rust_bin], env=run_env)
                check(
                    result.returncode == 0 and "brownfield rust: OK" in (result.stdout + result.stderr),
                    "Rust consumer runs",
                    failure(result),
                )
        else:
            print("  [SKIP] Rust consumer (rustc not available)")
            skipped += 1

        # 3. Zig has no header at all either.
        if zig:
            zig_bin = work / exe("zig_consumer")
            result = run(
                [
                    zig,
                    "build-exe",
                    "zig_consumer.zig",
                    "-lc",
                    "-L",
                    link_dir,
                    "-lz",
                    "-rpath",
                    link_dir,
                    "-rpath",
                    library.parent,
                    "-femit-bin=" + str(zig_bin),
                ],
                cwd=work,
                # Zig probes the host libc while linking; a loader path meant
                # for `amc` makes that probe read the wrong glibc and abort.
                env=compiler_env(),
            )
            if check(result.returncode == 0, "Zig consumer compiles from the projection alone", failure(result)):
                result = run([zig_bin], env=run_env, cwd=work)
                check(
                    result.returncode == 0 and "brownfield zig: OK" in (result.stdout + result.stderr),
                    "Zig consumer runs",
                    failure(result),
                )
        else:
            print("  [SKIP] Zig consumer (zig not available)")
            skipped += 1

        # 4. LuaJIT loads the system library through the generated FFI module.
        if luajit:
            result = run([luajit, work / "lua_consumer.lua", ffi_module, library], cwd=work, env=run_env)
            check(
                result.returncode == 0 and "brownfield lua: OK" in result.stdout, "Lua consumer runs", failure(result)
            )
        else:
            print("  [SKIP] Lua consumer (luajit not available)")
            skipped += 1

        # ---- the coverage gate: declared surface vs the real exports.
        coverage = run([amc, "coverage", artifact, "--binary", library])
        text = (coverage.stdout or "") + (coverage.stderr or "")
        check(coverage.returncode == 1, "the system library exports more than the contract (exit 1)", text[-500:])
        check(
            "declared=5" in text and "covered=5" in text,
            "every declared function is observed in the binary",
            text[-500:],
        )
        check("undeclared" in text and "deflate" in text, "undeclared exports are named", text[-500:])

        coverage_json = run([amc, "coverage", artifact, "--binary", library, "--format", "json"])
        try:
            report = json.loads(coverage_json.stdout)
        except json.JSONDecodeError as error:
            report = None
            check(False, "coverage JSON parses", str(error))
        if report is not None:
            functions = report.get("functions", {})
            check(report.get("schema") == "abix.surface/1", "coverage JSON schema")
            check(report.get("consistent") is False, "coverage JSON marks the expected drift")
            check(
                functions.get("declared") == functions.get("covered") and len(functions.get("undeclared", [])) > 0,
                "JSON separates covered declarations from undeclared exports",
            )

    print(f"  workspace: {workspace}")
    print(f"  {passed} passed, {failed} failed, {skipped} skipped")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
