#!/usr/bin/env python3
"""Compile the AMC C ABI header as C11 and C++17.

The C ABI is the only surface a host loader is expected to consume. It must not
depend on a C++ module, the STL or LLVM; this gate compiles a translation unit
that only includes the header with strict warnings, in both languages.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER_DIR = ROOT / "packages/plugin-capi/include"

SOURCE = """\
#include "SKL/AMC/Plugin/CAPI.h"

int main(void) {
    amc_module *module = 0;
    amc_module_options options = {0, 0};
    amc_plugin_view view;
    amc_check_options check = {0, 0, 0, 0, {0, 0}};
    amc_check_report report;
    unsigned char out[16];
    if (AMC_PLUGIN_API_VERSION == 0) return 1;
    if (amc_module_open("missing.abix", &options, &module) != AMC_STATUS_OK) return 0;
    (void)amc_module_abi_hash(module, out);
    (void)amc_module_build_id(module, out);
    (void)amc_module_plugin(module, &view);
    (void)amc_plugin_check(module, module, &check, &report);
    amc_module_close(module);
    return 0;
}
"""


def compiler() -> str:
    for name in (os.environ.get("CC"), "cc", "clang", "gcc"):
        if name and shutil.which(name):
            return name
    raise SystemExit("check_capi_header: no C compiler found")


def main() -> int:
    if not (HEADER_DIR / "SKL/AMC/Plugin/CAPI.h").is_file():
        print("check_capi_header: header is missing", file=sys.stderr)
        return 1
    cc = compiler()
    with tempfile.TemporaryDirectory(prefix="amc-capi-") as directory:
        source = Path(directory) / "consumer.c"
        source.write_text(SOURCE, encoding="utf-8")
        commands = [
            [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", "-I", str(HEADER_DIR), str(source)],
            [
                cc,
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsyntax-only",
                "-I",
                str(HEADER_DIR),
                "-x",
                "c++",
                str(source),
            ],
        ]
        for command in commands:
            result = subprocess.run(command, check=False, capture_output=True, text=True)
            if result.returncode != 0:
                sys.stderr.write(result.stdout)
                sys.stderr.write(result.stderr)
                print(f"check_capi_header: failed: {' '.join(command)}", file=sys.stderr)
                return 1
    print("check_capi_header: C ABI header compiles as C11 and C++17")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
