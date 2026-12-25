#!/usr/bin/env python3
"""Run the Python integration suites against an mcpp build.

The C++ suite in `../tests/` is what `mcpp test` runs. These scripts drive the
`amc` binary and, in some suites, an external toolchain; each one states its
arguments in its own `Usage:` line, and this runner reads that line instead of
keeping a second table.

    python3 packages/tests/python/run.py --list
    python3 packages/tests/python/run.py                 # every case with no external tool
    python3 packages/tests/python/run.py --suite cli
    python3 packages/tests/python/run.py --all           # including the external toolchains

`<amc_bin_dir>` is the directory holding `amc` (default: the newest
`target/*/*/bin/cli`), `<source_root>` the checkout, `<build_dir>` the newest
`target/<triple>` directory.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PYTHON = ROOT / "packages" / "tests" / "python"

# Suites whose cases need something besides `amc`. `--all` includes them.
EXTERNAL = {
    "providers": "cargo (Rust provider) and the Zig toolchain",
    "wasm": "AssemblyScript / TypeScript guest toolchains",
    "interop": "C, Rust, Zig or LuaJIT depending on the case",
    "cross": "a cross compiler",
    "conformance": "the provider harness fixtures",
    "fixtures": "data only",
}

# Cases whose needs the directory does not state.
NEEDS = {
    "cli/wasm_assemblyscript_guest_test.py": "node and the AssemblyScript compiler",
    "cli/wasm_guest_test.py": "node",
    "cli/wasm_typescript_guest_test.py": "node and the TypeScript compiler",
}

TOKEN = re.compile(r"[<\[](amc_bin_dir|source_root|build_dir)[>\]]")


def stage(amc_dir: Path, build_bin: Path) -> Path:
    """`amc` and its providers in one directory, as `providers.toml` expects."""
    dest = Path(tempfile.mkdtemp(prefix="amc-bin-"))
    shutil.copy2(amc_dir / "amc", dest / "amc")
    for provider in build_bin.glob("provider*"):
        for executable in provider.glob("amc-*"):
            if executable.is_file() and ".mcpp-unit" not in executable.name:
                shutil.copy2(executable, dest / executable.name)
    for helper in ("dump", "mcp"):
        directory = build_bin / helper
        if not directory.is_dir():
            continue
        for executable in directory.glob("amc-*"):
            if executable.is_file() and ".mcpp-unit" not in executable.name:
                shutil.copy2(executable, dest / executable.name)
    shutil.copy2(ROOT / "providers.toml", dest / "amc-providers.toml")
    return dest


def workspace_compiler(build: Path) -> str | None:
    """The compiler the build used: the fixtures compile generated C++ with it."""
    version = ""
    resolution = build / "resolution.json"
    if resolution.is_file():
        spec = json.loads(resolution.read_text(encoding="utf-8")).get("toolchain", {}).get("spec", "")
        found = re.search(r"clang ([0-9.]+)", spec)
        version = found.group(1) if found else ""
    candidates = sorted((Path.home() / ".mcpp" / "registry" / "data" / "xpkgs").glob("xim-x-llvm/*/bin/clang++"))
    for candidate in candidates:
        if version and version in str(candidate):
            return str(candidate)
    return str(candidates[-1]) if candidates else None


def workspace_flags(build: Path) -> list[str]:
    """The compile flags the workspace used for a C++ unit of a path package.

    A consumer of generated code must see the same standard library and system
    headers as the modules it imports; the build already stated them.
    """
    commands = build / "compile_commands.json"
    if not commands.is_file():
        return []
    try:
        entries = json.loads(commands.read_text(encoding="utf-8"))
    except json.JSONDecodeError:
        return []

    def flags_of(entry: dict) -> list[str]:
        arguments = entry.get("arguments") or shlex.split(entry.get("command", ""))
        return [
            argument
            for argument in arguments
            if argument.startswith(
                (
                    "-I",
                    "-isystem",
                    "-nostdinc++",
                    "-nostdlibinc",
                    "-std=",
                    "-stdlib=",
                    "-mmacosx-version-min=",
                    "-target",
                    "--target",
                )
            )
        ]

    # Prefer a unit from this checkout: dependency entries may still carry
    # include paths from where the dependency was first unpacked, while a
    # workspace unit has the exact host/runtime flags of the current build.
    root = str(ROOT)
    for entry in entries:
        source = entry.get("file", "")
        if source.startswith(root + os.sep) and "/packages/" in source and source.endswith((".cpp", ".cppm")):
            flags = flags_of(entry)
            if flags:
                return flags
    for entry in entries:
        source = entry.get("file", "")
        # Registry dependencies unpack as `.../ABIX-<version>/...`, a local
        # checkout as `.../ABIX/...`; both carry the target/runtime flags the
        # generated modules were compiled with (e.g. -mmacosx-version-min).
        if re.search(r"/ABIX(?:-|/)", source) is None or not source.endswith((".cpp", ".cppm")):
            continue
        flags = flags_of(entry)
        if flags:
            return flags
    return []


def workspace_ldflags(flags: list[str]) -> list[str]:
    """The link flags that match those include flags: the same C++ runtime."""
    # macOS links the system libc++ by default; asking for libstdc++ fails.
    if sys.platform == "darwin":
        return [argument for argument in flags if argument.startswith("-mmacosx-version-min=")]
    if sys.platform == "win32":
        return []
    vendor = next(
        (argument[len("-I") :] for argument in flags if argument.startswith("-I") and argument.endswith("/cxx")), ""
    )
    glibc = next(
        (
            argument[len("-isystem") :]
            for argument in flags
            if argument.startswith("-isystem") and "xim-x-glibc" in argument and argument.endswith("/include")
        ),
        "",
    )
    ldflags = ["-stdlib=libstdc++"]
    if vendor:
        ldflags.append(f"-L{Path(vendor).parent / 'lib'}")
    if glibc:
        root = Path(glibc).parent
        ldflags.append(f"-L{root / 'lib64'}")
        ldflags.append(f"-Wl,--dynamic-linker={root / 'lib64' / 'ld-linux-x86-64.so.2'}")
    return ldflags


MODULES_FOR_GENERATED = (
    "skl.abix.model",
    "skl.abix.metadata",
    "skl.abix.runtime",
    "skl.abix.std",
    "skl.abix.interface",
    "skl.mics",
)


def pinned_modules(build: Path) -> list[tuple[str, Path]]:
    """The BMI the build pinned for each module it imported.

    A build writes a `.modmap` per importing unit: one `-fmodule-file=<name>=<path>`
    line per module. That list is the only authoritative answer for a hand-built
    consumer. `pcm.cache` alone is not enough, because the same module name can
    exist more than once there, built against a different standard library, and
    mixing the two corrupts the import.
    """
    cache = build / "pcm.cache"
    if not cache.is_dir():
        return []
    best_entries: dict[str, Path] | None = None
    best_score, best_mtime = -1, -1.0
    for candidate in sorted((build / "modmap").glob("*.modmap")):
        entries: dict[str, Path] = {}
        valid = True
        for line in candidate.read_text(encoding="utf-8").splitlines():
            if not line.startswith("-fmodule-file="):
                continue
            _, name, path = line.split("=", 2)
            pcm = Path(path)
            if not pcm.is_file():
                valid = False
                break
            entries[name] = pcm
        if not valid:
            continue
        score = sum(name in entries for name in MODULES_FOR_GENERATED)
        mtime = candidate.stat().st_mtime
        if score > best_score or (score == best_score and mtime > best_mtime):
            best_entries, best_score, best_mtime = entries, score, mtime
    pinned: dict[str, Path] = dict(best_entries or {})
    for name in ("std", "std.compat"):
        pcm = cache / f"{name}.pcm"
        if name not in pinned and pcm.is_file():
            pinned[name] = pcm
    for name in MODULES_FOR_GENERATED:
        if name in pinned:
            continue
        found = next(iter(sorted(cache.rglob(f"{name}.pcm"))), None)
        if found is not None:
            pinned[name] = found
    return list(pinned.items())


def module_flags(build_bin: Path) -> list[str]:
    """The `-fmodule-file` flags a hand-built consumer of generated code needs."""
    entries = dict(pinned_modules(build_bin.parent))
    # A module's partition PCMs live beside it (`<name>-<partition>.pcm`); the
    # per-unit modmap that supplied the main module may not import every
    # partition another generated consumer re-exports (for example
    # `skl.abix.std:span`). Add all sibling partitions found beside each
    # pinned module.
    for name, pcm in list(entries.items()):
        stem = pcm.name[:-4] if pcm.name.endswith(".pcm") else pcm.name
        for sibling in sorted(pcm.parent.glob(stem + "-*.pcm")):
            partition = sibling.name[len(stem) + 1 : -4]
            if partition:
                entries.setdefault(f"{name}:{partition}", sibling)
    return [f"-fmodule-file={name}={path}" for name, path in entries.items()]


def abix_objects(build: Path) -> list[str]:
    """The module objects a hand-built consumer must link.

    A module compiled into a shared library is reached through that library; one
    that only exists as objects (model, metadata, ...) has to be linked
    directly. Only the package revision the build pinned counts: `obj/` also
    keeps superseded revisions whose symbols would collide.
    """
    build = build.resolve()
    bin_dir = build / "bin"
    directories: set[Path] = set()
    for _, pcm in pinned_modules(build):
        package = pcm.parent.resolve()
        if package.parent.parent != build / "pcm.cache":
            continue
        if (bin_dir / f"lib{package.parent.name}.so").exists():
            continue
        directories.add(build / "obj" / package.parent.name / package.name)
    return [str(path) for directory in sorted(directories) for path in sorted(directory.rglob("*.o"))]


def abix_libraries(build: Path) -> list[str]:
    """The ABIX shared libraries that the module objects reference."""
    bin_dir = build / "bin"
    return [
        str(path)
        for pattern in ("libabix*.so", "libepcd*.so")
        for path in sorted(bin_dir.glob(pattern))
        if path.is_file()
    ]


def search_path(build_bin: Path) -> dict[str, str]:
    """The build's shared libraries reach the staged `amc` through the loader."""
    env = os.environ.copy()
    for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        current = env.get(key, "")
        env[key] = f"{build_bin}{os.pathsep}{current}" if current else str(build_bin)
    return env


def newest(pattern: str) -> Path | None:
    """The newest directory matching `pattern`; `target/*/*` also has files."""
    matches = [path for path in ROOT.glob(pattern) if path.is_dir()]
    matches.sort(key=lambda path: path.stat().st_mtime, reverse=True)
    return matches[0] if matches else None


def usage_of(script: Path) -> str:
    """The `Usage:` block of a script, or an empty string."""
    text = script.read_text(encoding="utf-8", errors="replace").splitlines()
    for index, line in enumerate(text):
        if "Usage:" in line:
            block = [line.split("Usage:", 1)[1]]
            for following in text[index + 1 : index + 4]:
                if following.strip() and not following.startswith((" ", "\t")):
                    break
                block.append(following)
            return " ".join(part.strip() for part in block)
    return ""


def cases() -> list[Path]:
    return sorted(PYTHON.rglob("*_test.py"))


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--amc", type=Path, help="directory holding amc (default: newest target/*/bin/cli)")
    parser.add_argument("--build", type=Path, help="build directory (default: newest target/<triple>)")
    parser.add_argument("--suite", action="append", default=[], help="run only these suites; repeatable")
    parser.add_argument(
        "--only", action="append", default=[], help="run only cases whose relative path contains this text; repeatable"
    )
    parser.add_argument("--all", action="store_true", help="include suites that need an external toolchain")
    parser.add_argument("--list", action="store_true", help="list the cases and exit")
    parser.add_argument("--timeout", type=float, default=300.0, help="seconds per case (default: 300)")
    parser.add_argument("--no-stage", action="store_true", help="use --amc as it is instead of staging amc + providers")
    args = parser.parse_args(argv)

    amc = args.amc or newest("target/*/*/bin/cli")
    build = args.build or (amc.parent.parent if amc else None)
    if not args.list and amc is None:
        print("run.py: no target/*/bin/cli; build first or pass --amc", file=sys.stderr)
        return 2

    build_bin = build / "bin" if build else (amc.parent if amc else None)
    if not args.no_stage and amc and build_bin and (amc / "amc").exists():
        amc = stage(amc, build_bin)
    env = search_path(build_bin) if build_bin else os.environ.copy()
    # Cases import `buildenv` for the flags the build exported.
    env["PYTHONPATH"] = os.pathsep.join(filter(None, [str(PYTHON), env.get("PYTHONPATH", "")]))
    if build_bin:
        env["AMC_BUILD_BIN_DIR"] = str(build_bin)
        modules = module_flags(build_bin)
        if modules:
            env["AMC_MODULE_FLAGS"] = json.dumps(modules)
        compiler = workspace_compiler(build_bin.parent)
        if compiler:
            env["CXX"] = compiler
        flags = workspace_flags(build_bin.parent)
        if flags:
            env["AMC_WORKSPACE_FLAGS"] = json.dumps(flags)
            env["AMC_WORKSPACE_LDFLAGS"] = json.dumps(workspace_ldflags(flags))
        objects = abix_objects(build_bin.parent)
        if objects:
            env["AMC_ABIX_OBJECTS"] = json.dumps(objects)
            env["AMC_ABIX_LIBS"] = json.dumps(abix_libraries(build_bin.parent))

    values = {
        "amc_bin_dir": str(amc) if amc else "",
        "source_root": str(ROOT),
        "build_dir": str(build) if build else "",
    }
    selected = []
    skipped = []
    for script in cases():
        suite = script.relative_to(PYTHON).parts[0]
        if args.suite and suite not in args.suite:
            continue
        relative = script.relative_to(PYTHON).as_posix()
        if args.only and not any(pattern in relative for pattern in args.only):
            continue
        if relative in NEEDS and not args.all:
            skipped.append((script, f"needs {NEEDS[relative]}"))
            continue
        if suite in EXTERNAL and not args.all:
            skipped.append((script, f"needs {EXTERNAL[suite]}"))
            continue
        usage = usage_of(script)
        tokens = TOKEN.findall(usage)
        if not tokens:
            skipped.append((script, "no machine-readable Usage: line"))
            continue
        selected.append((script, [values[token] for token in tokens]))

    if args.list:
        for script, _ in selected:
            print(f"{script.relative_to(PYTHON)}  [{usage_of(script)}]")
        for script, why in skipped:
            print(f"skip {script.relative_to(PYTHON)}  ({why})")
        return 0

    failures = []
    for script, script_args in selected:
        started = time.monotonic()
        try:
            result = subprocess.run(
                [sys.executable, str(script), *script_args],
                cwd=ROOT,
                timeout=args.timeout,
                capture_output=True,
                text=True,
                env=env,
            )
        except subprocess.TimeoutExpired:
            failures.append((script, f"timeout after {args.timeout:.0f}s"))
            print(f"FAIL {script.relative_to(PYTHON)}  (timeout)")
            continue
        elapsed = time.monotonic() - started
        name = script.relative_to(PYTHON)
        if result.returncode == 0:
            print(f"ok   {name}  ({elapsed:.1f}s)")
        else:
            failures.append((script, result.stdout + result.stderr))
            print(f"FAIL {name}  ({elapsed:.1f}s, exit {result.returncode})")

    for script, why in skipped:
        print(f"skip {script.relative_to(PYTHON)}  ({why})")

    if failures:
        print(f"\n{len(failures)} of {len(selected)} case(s) failed:", file=sys.stderr)
        for script, why in failures:
            print(f"\n--- {script.relative_to(PYTHON)} ---\n{why}", file=sys.stderr)
        return 1
    print(f"\n{len(selected)} case(s) passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
