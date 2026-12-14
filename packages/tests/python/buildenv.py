#!/usr/bin/env python3
"""What the staged workspace tells an external tool about the build.

`run.py` builds the workspace, then exports the compiler, the module files and
the link inputs it used. A case that compiles generated code by hand has to use
exactly the same ones; this module is the single place that reads them.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


def _flags(name: str) -> list:
    return json.loads(os.environ.get(name, "[]"))


def module_flags() -> list:
    """`-fmodule-file` flags: the BMIs the build pinned for the ABIX modules."""
    return _flags("AMC_MODULE_FLAGS")


def workspace_flags() -> list:
    """The include and standard flags the workspace compiled its units with."""
    return _flags("AMC_WORKSPACE_FLAGS")


def workspace_ldflags() -> list:
    """The link flags that match those includes: the same C++ runtime."""
    return _flags("AMC_WORKSPACE_LDFLAGS")


def abix_objects() -> list:
    """The ABIX module objects a hand-built consumer has to link."""
    return _flags("AMC_ABIX_OBJECTS")


def abix_libraries() -> list:
    """The ABIX shared libraries those objects reference."""
    return _flags("AMC_ABIX_LIBS")


def compiler_env() -> dict:
    """The host environment as a foreign compiler expects it.

    Zig probes the host libc with `ldd`/`cc` from `PATH`; a toolchain manager's
    shims answer with a glibc Zig does not know and it aborts. Prefer the
    system's own tools, and drop the loader path that exists for `amc`.
    """
    env = dict(os.environ)
    for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        env.pop(key, None)
    if sys.platform != "win32":
        system = [directory for directory in ("/usr/bin", "/bin") if Path(directory).is_dir()]
        rest = [
            directory for directory in env.get("PATH", "").split(os.pathsep) if directory and directory not in system
        ]
        env["PATH"] = os.pathsep.join(system + rest)
    return env


def find_zlib_header() -> Path | None:
    """The system zlib header the brownfield/killer fixtures build contracts from."""
    pkg_config = shutil.which("pkg-config")
    if pkg_config:
        result = subprocess.run(
            [pkg_config, "--variable=includedir", "zlib"], capture_output=True, text=True, check=False
        )
        if result.returncode == 0 and result.stdout.strip():
            candidate = Path(result.stdout.strip()) / "zlib.h"
            if candidate.is_file():
                return candidate
    for candidate in (
        Path("/usr/include/zlib.h"),
        Path("/usr/local/include/zlib.h"),
        Path("/opt/homebrew/include/zlib.h"),
        Path("/opt/local/include/zlib.h"),
    ):
        if candidate.is_file():
            return candidate
    return None


def zlib_include(work: Path, header: Path | None = None) -> list:
    """`-I` for a private directory holding just the system zlib headers.

    The workspace compiler targets the mcpp sysroot, which ships no zlib.
    Exposing the whole host include directory instead would let the host C++
    library shadow the sysroot one, so only the zlib header set is exposed.
    """
    header = header or find_zlib_header()
    if header is None:
        return []
    directory = Path(work) / "zlib_include"
    directory.mkdir(parents=True, exist_ok=True)
    for source in _quoted_include_closure(header):
        link = directory / source.name
        if not link.exists():
            link.symlink_to(source)
    return [f"-I{directory}"]


def _quoted_include_closure(header: Path) -> list:
    """The header and the siblings its quoted includes name, recursively."""
    seen: list[Path] = []
    pending = [header]
    while pending:
        current = pending.pop()
        if current in seen or not current.is_file():
            continue
        seen.append(current)
        for line in current.read_text(encoding="utf-8", errors="ignore").splitlines():
            match = re.match(r'\s*#\s*include\s+"([^"]+)"', line)
            if match:
                pending.append(current.parent / match.group(1))
    return sorted(seen)


def find_zlib_library(compiler: str | None = None) -> Path | None:
    """The zlib shared object a consumer links and loads at run time."""
    candidates = []
    if compiler:
        for name in ("libz.so.1", "libz.so", "libz.dylib", "libz.1.dylib"):
            result = subprocess.run([compiler, f"-print-file-name={name}"], check=False, capture_output=True, text=True)
            candidate = Path(result.stdout.strip())
            if result.returncode == 0 and candidate.is_absolute() and candidate.is_file():
                candidates.append(candidate)
    if shutil.which("ldconfig"):
        result = subprocess.run(["ldconfig", "-p"], check=False, capture_output=True, text=True)
        for line in result.stdout.splitlines():
            if "libz.so.1" in line and "=>" in line:
                candidate = Path(line.rsplit("=>", 1)[1].strip())
                if candidate.is_file():
                    candidates.append(candidate)
                    break
    candidates += [
        Path("/usr/lib/libz.so.1"),
        Path("/usr/lib/x86_64-linux-gnu/libz.so.1"),
        Path("/lib/x86_64-linux-gnu/libz.so.1"),
        Path("/usr/lib/aarch64-linux-gnu/libz.so.1"),
        Path("/lib/aarch64-linux-gnu/libz.so.1"),
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None
