#!/usr/bin/env python3
"""Compile the AMC C ABI headers as C11 and C++17.

The C ABI is the only surface a host loader is expected to consume. It must not
depend on a C++ module, the STL or LLVM; this gate compiles a translation unit
that only includes the headers with strict warnings, in both languages. The two
headers are included together to catch name collisions between the plugin and
metadata surfaces.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER_DIRS = [
    ROOT / "packages/plugin-capi/include",
    ROOT / "packages/metadata-capi/include",
]

SOURCE = """\
#include "SKL/AMC/Plugin/CAPI.h"
#include "SKL/AMC/Metadata/CAPI.h"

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

    amc_metadata *metadata = 0;
    amc_metadata_options metadata_options = {0, 0};
    amc_metadata_hash128 signature = {0, 0};
    amc_metadata_export exported;
    if (AMC_METADATA_API_VERSION == 0) return 1;
    if (amc_metadata_open("missing.abix", &metadata_options, &metadata) == AMC_METADATA_OK)
        (void)amc_metadata_lookup_export(metadata, signature, "exported", &exported);
    amc_metadata_close(metadata);
    return 0;
}
"""


def compiler() -> str:
    for name in (os.environ.get("CC"), "cc", "clang", "gcc"):
        if name and shutil.which(name):
            return name
    raise SystemExit("check_capi_header: no C compiler found")


def main() -> int:
    for header, dir_path in (
        ("SKL/AMC/Plugin/CAPI.h", HEADER_DIRS[0]),
        ("SKL/AMC/Metadata/CAPI.h", HEADER_DIRS[1]),
    ):
        if not (dir_path / header).is_file():
            print(f"check_capi_header: header is missing: {dir_path / header}", file=sys.stderr)
            return 1
    cc = compiler()
    with tempfile.TemporaryDirectory(prefix="amc-capi-") as directory:
        source = Path(directory) / "consumer.c"
        source.write_text(SOURCE, encoding="utf-8")
        includes = [flag for include in HEADER_DIRS for flag in ("-I", str(include))]
        commands = [
            [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", *includes, str(source)],
            [
                cc,
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsyntax-only",
                *includes,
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
    print("check_capi_header: C ABI headers compile as C11 and C++17")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
