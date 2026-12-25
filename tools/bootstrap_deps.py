#!/usr/bin/env python3
"""Materialize the host dependency links the `skl.amc.extern` adapter points at.

The adapter exposes LLVM/Clang and toml++ through symlinks in
`packages/extern/{include,lib}`, and the C++ ABI provider points at the
toolchain's libstdc++ from `vendor/libstdcxx`. All of it is gitignored: this
script is what recreates it on a fresh checkout or on CI.

    python3 tools/bootstrap_deps.py

ABIX, MICS and EPCD are resolved from the mcpp index by default (root
`[workspace.dependencies]`); a local checkout is selected explicitly there.
Their headers and libraries are not linked here: an old header copy beside
the module would make the same declarations belong to the global module and
to the module at once.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

from check_llvm import check

ROOT = Path(__file__).resolve().parent.parent

# Host libraries the adapter aliases next to its RUNPATH entries.
HOST_LIBRARIES = (
    "libffi.so.8",
    "libxml2.so.16",
    "libzstd.so.1",
    "libz.so.1",
    "libedit.so.0",
    "libncursesw.so.6",
    "libicuuc.so.78",
    "libicudata.so.78",
)

# MSYS2/UCRT64 runtime DLLs imported by libclang-cpp.dll and libLLVM-*.dll.
# mcpp copies the imported DLLs beside Windows programs from runtime_search_dirs;
# keeping the closure here makes the adapter self-contained.
WINDOWS_RUNTIME_DLLS = (
    "libffi-8.dll",
    "libwinpthread-1.dll",
    "libz-1.dll",
    "libzstd.dll",
    "libxml2-16.dll",
    "libstdc++-6.dll",
    "zlib1.dll",
    "libiconv-2.dll",
    "libgcc_s_seh-1.dll",
)


def _is_junction(path: Path) -> bool:
    check = getattr(os.path, "isjunction", None)
    return bool(check and check(path))


def _remove_existing(destination: Path) -> None:
    if _is_junction(destination):
        os.rmdir(destination)
    elif destination.is_symlink() or destination.is_file():
        destination.unlink()
    elif destination.is_dir():
        shutil.rmtree(destination)


def link(target: Path, destination: Path) -> None:
    """Point `destination` at `target`, replacing whatever is there."""
    _remove_existing(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if os.name == "nt" and target.is_dir():
        # A directory junction needs no symlink privilege and works across
        # local volumes; Python's directory symlink needs Developer Mode.
        made = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(destination), str(target)],
            capture_output=True,
            text=True,
        )
        if made.returncode == 0:
            return
    try:
        destination.symlink_to(target)
    except OSError as error:
        # Windows needs developer mode or an elevated shell for symlinks; a
        # copy keeps the build working where a link cannot be made.
        if target.is_dir():
            shutil.copytree(target, destination, symlinks=True)
        else:
            shutil.copy2(target, destination)
        print(f"bootstrap: copied {destination} ({error.strerror})", file=sys.stderr)


def alias(destination: Path, target: Path) -> None:
    """A hard link when the file system allows one, else a copy."""
    _remove_existing(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(target, destination)
    except OSError:
        shutil.copy2(target, destination)


def windows_llvm_prefix() -> Path | None:
    """The MSYS2/UCRT64 development kit that ships libclang-cpp.dll."""
    candidates: list[Path] = []
    env = os.environ.get("AMC_LLVM_DEV_PREFIX", "")
    if env:
        candidates.append(Path(env))
    for program in ("clang++", "clang"):
        found = shutil.which(program)
        if found:
            candidates.append(Path(found).resolve().parent.parent)
    candidates += [
        Path(r"C:\msys64\ucrt64"),
        Path(r"G:\msys2-data\ucrt64"),
        Path(r"E:\Devs\msys64\ucrt64"),
        Path(r"D:\msys64\ucrt64"),
    ]
    for candidate in candidates:
        if (candidate / "include" / "llvm" / "Config" / "llvm-config.h").is_file():
            return candidate
    return None


def windows_alias_libraries(prefix: Path, library: Path) -> None:
    """Create `-lclang-cpp` / `-lLLVM` import names and copy the DLL closure."""
    lib_dir = prefix / "lib"
    bin_dir = prefix / "bin"
    clang_import = lib_dir / "libclang-cpp.dll.a"
    if clang_import.is_file():
        alias(library / "libclang-cpp.dll.a", clang_import)
    llvm_imports = sorted(lib_dir.glob("libLLVM*.dll.a"))
    if llvm_imports:
        alias(library / "libLLVM.dll.a", llvm_imports[-1])

    clang_dll = bin_dir / "libclang-cpp.dll"
    if clang_dll.is_file():
        alias(library / "libclang-cpp.dll", clang_dll)
    llvm_dlls = sorted(bin_dir.glob("libLLVM-*.dll"))
    for source in llvm_dlls:
        alias(library / source.name, source)
    for name in WINDOWS_RUNTIME_DLLS:
        source = bin_dir / name
        if source.is_file():
            alias(library / name, source)


def toolchain_libstdcxx(name: str) -> Path | None:
    """`g++ -print-file-name=<name>`, when the compiler knows it."""
    try:
        found = subprocess.run(["g++", f"-print-file-name={name}"], capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    path = Path(found.stdout.strip())
    return path.resolve() if path.is_file() else None


def brew_prefix(formula: str) -> Path | None:
    """The Homebrew prefix of `formula`, when brew knows it."""
    try:
        found = subprocess.run(["brew", "--prefix", formula], capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    path = Path(found.stdout.strip())
    return path if path.is_dir() else None


def main() -> int:
    is_macos = sys.platform == "darwin"
    is_windows = os.name == "nt"
    include = ROOT / "packages" / "extern" / "include"
    library = ROOT / "packages" / "extern" / "lib"
    include.mkdir(parents=True, exist_ok=True)
    library.mkdir(parents=True, exist_ok=True)

    # LLVM/Clang: a payload prefix when one is given (AMC_LLVM_DEV_PREFIX,
    # e.g. an llvm-dev tarball), else the host install. On macOS Homebrew is
    # the usual owner of the LLVM/Clang headers and dylibs; on Windows the
    # MSYS2/UCRT64 clang package is the one that ships libclang-cpp.dll.
    llvm_prefix = os.environ.get("AMC_LLVM_DEV_PREFIX", "")
    if llvm_prefix:
        prefix = Path(llvm_prefix)
    elif is_macos:
        prefix = brew_prefix("llvm@23") or brew_prefix("llvm") or Path("/opt/homebrew/opt/llvm@23")
    elif is_windows:
        prefix = windows_llvm_prefix() or Path(r"C:\msys64\ucrt64")
    else:
        prefix = Path("/usr")
    status = check(prefix)
    if status != 0:
        return status
    for header in ("llvm", "llvm-c", "clang", "clang-c"):
        link(prefix / "include" / header, include / header)

    toml_prefix_value = os.environ.get("AMC_TOML_PREFIX", "")
    if toml_prefix_value:
        toml_prefix = Path(toml_prefix_value)
    elif is_macos:
        toml_prefix = brew_prefix("tomlplusplus") or Path("/opt/homebrew/opt/tomlplusplus")
    elif is_windows and (prefix / "include" / "toml++").is_dir():
        toml_prefix = prefix
    else:
        toml_prefix = Path("/usr")
    link(toml_prefix / "include" / "toml++", include / "toml++")

    if is_macos:
        # macOS' LLVM is a libc++ build (the toolchain default), so no
        # libstdc++ provider is needed: only alias the two shared libraries
        # the skl.amc.llvm adapter links against.
        for stem in ("libLLVM", "libclang-cpp"):
            source = prefix / "lib" / f"{stem}.dylib"
            if not source.exists():
                candidates = sorted((prefix / "lib").glob(f"{stem}*.dylib"))
                source = candidates[0] if candidates else source
            link(source, library / f"{stem}.dylib")
        print("bootstrap: adapter ready (packages/extern/include, packages/extern/lib)")
        return 0

    if is_windows:
        windows_alias_libraries(prefix, library)
        print("bootstrap: adapter ready (packages/extern/include, packages/extern/lib)")
        return 0

    # The C++ ABI provider points at the toolchain's libstdc++ headers and
    # libraries; both are host artefacts, so they are linked rather than
    # committed.
    gcc_prefix = os.environ.get("AMC_GCC_PREFIX", "")
    if not gcc_prefix:
        candidates = sorted(Path.home().glob(".mcpp/registry/data/xpkgs/xim-x-gcc/*/"))
        for candidate in candidates:
            if (candidate / "include" / "c++").is_dir():
                gcc_prefix = str(candidate)
    if gcc_prefix and (Path(gcc_prefix) / "include" / "c++").is_dir():
        versions = sorted((Path(gcc_prefix) / "include" / "c++").glob("*/"))
        if versions:
            link(versions[0], ROOT / "vendor" / "libstdcxx" / "cxx")
        for directory in ("lib64", "lib"):
            if (Path(gcc_prefix) / directory).is_dir():
                link(Path(gcc_prefix) / directory, ROOT / "vendor" / "libstdcxx" / "lib")
                break
    else:
        print("warning: no libstdc++ prefix found; set AMC_GCC_PREFIX for vendor/libstdcxx", file=sys.stderr)

    # Host libraries: the adapter aliases the linker name and the SONAME to one
    # file, which is what mcpp's runtime closure check expects.
    llvm_soname = (prefix / "lib" / "libLLVM.so").resolve().name if (prefix / "lib" / "libLLVM.so").exists() else ""
    clang_soname = (
        (prefix / "lib" / "libclang-cpp.so").resolve().name if (prefix / "lib" / "libclang-cpp.so").exists() else ""
    )

    if prefix == Path("/usr"):
        # Drop the files a previous payload bootstrap left behind: they would
        # shadow the host libraries for the adapter's RUNPATH lookups.
        for stale in ("libstdc++.so.6", "libgcc_s.so.1"):
            (library / stale).unlink(missing_ok=True)
        if llvm_soname:
            link(prefix / "lib" / llvm_soname, library / llvm_soname)
        if clang_soname:
            link(prefix / "lib" / clang_soname, library / clang_soname)
    else:
        # A payload's shared libraries carry RUNPATH=$ORIGIN/../lib, and both
        # glibc and mcpp's closure check resolve $ORIGIN from the real path. A
        # symlink into the payload would make the RUNPATH point at the payload
        # directory, so the payload files are linked into the adapter instead.
        for soname, source in (
            (llvm_soname, prefix / "lib" / "libLLVM.so"),
            (clang_soname, prefix / "lib" / "libclang-cpp.so"),
        ):
            if soname and source.exists():
                alias(library / soname, source.resolve())
        for dependency in ("libstdc++.so.6", "libgcc_s.so.1"):
            source = toolchain_libstdcxx(dependency)
            if source:
                alias(library / dependency, source)

    if llvm_soname:
        link(library / llvm_soname, library / "libLLVM.so")
    if clang_soname:
        link(library / clang_soname, library / "libclang-cpp.so")

    for dependency in HOST_LIBRARIES:
        source = Path("/usr/lib") / dependency
        if source.exists():
            link(source, library / dependency)

    print("bootstrap: adapter ready (packages/extern/include, packages/extern/lib)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
