#!/usr/bin/env python3
"""Cross-compile the Windows x64 call-ABI smoke test and run it under Wine.

Usage:
    windows_call_abi_test.py <source_root>

The test is skipped when zig or a usable Wine binary is unavailable. Set
WINE=/path/to/wine or ZIG=/path/to/zig to override discovery. The default Wine
search includes the Steam compatibility tool directory used by the development
host (DW-Proton Latest).
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def run(args, **kwargs):
    return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)


def find_wine() -> str | None:
    explicit = os.environ.get("WINE") or os.environ.get("WINE_BIN")
    if explicit and Path(explicit).is_file():
        return explicit
    on_path = shutil.which("wine")
    if on_path:
        return on_path
    home = Path.home()
    candidates = [
        home / ".local/share/Steam/compatibilitytools.d/DW-Proton Latest/files/bin/wine",
        home / ".local/share/Steam/compatibilitytools.d/Proton-GE Latest/files/bin/wine",
        home / ".local/share/Steam/compatibilitytools.d/Proton-CachyOS Latest/files/bin/wine",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return str(candidate)
    for candidate in sorted(home.glob(".local/share/Steam/compatibilitytools.d/*/files/bin/wine")):
        if candidate.is_file():
            return str(candidate)
    return None


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    root = Path(sys.argv[1]).resolve()
    source = root / "tests/cross/windows_call_abi_smoke.cpp"
    abi = root / "src/SKL/AMC/IR/CallAbi.cpp"
    if not source.is_file() or not abi.is_file():
        print("  [FAIL] Windows call-ABI smoke sources are missing", file=sys.stderr)
        return 1

    zig = os.environ.get("ZIG") or shutil.which("zig")
    wine = find_wine()
    if not zig:
        print("  [SKIP] zig is not installed")
        return 0
    if not wine:
        print("  [SKIP] Wine is not installed (set WINE=...)")
        return 0

    print(f"  [INFO] zig={zig}")
    print(f"  [INFO] wine={wine}")
    with tempfile.TemporaryDirectory(prefix="amc-win-call-abi.") as temporary:
        work = Path(temporary)
        executable = work / "windows_call_abi.exe"
        compile_result = run(
            [
                zig,
                "c++",
                "-target",
                "x86_64-windows-gnu",
                "-std=c++17",
                f"-I{root / 'include'}",
                f"-I{root / 'dependencies/ABIX/MICS/include'}",
                f"-I{root / 'dependencies/ABIX/MICS/HLMD'}",
                str(source),
                str(abi),
                "-o",
                str(executable),
            ]
        )
        if compile_result.returncode != 0:
            print("  [FAIL] Windows call-ABI smoke did not cross-compile", file=sys.stderr)
            print((compile_result.stdout + compile_result.stderr)[-1000:], file=sys.stderr)
            return 1
        print("  [PASS] Windows call-ABI smoke cross-compiled with zig")

        prefix = work / "wineprefix"
        env = dict(os.environ)
        env["WINEPREFIX"] = str(prefix)
        env["WINEDEBUG"] = "-all"
        result = run([wine, str(executable)], env=env, timeout=180)
        output = (result.stdout or "") + (result.stderr or "")
        if result.returncode != 0 or "windows call abi: OK" not in output:
            print("  [FAIL] Windows call-ABI smoke failed under Wine", file=sys.stderr)
            print(output[-1000:], file=sys.stderr)
            return 1
        print("  [PASS] Windows call-ABI smoke ran under Wine")
    return 0


if __name__ == "__main__":
    sys.exit(main())
