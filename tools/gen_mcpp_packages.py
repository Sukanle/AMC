#!/usr/bin/env python3
"""S2 scaffold: package the repository by logical module instead of by CMake
target.

The module boundary is a manifest decision, not a file move:

  - `Private/<Module>/` belongs to the module it implements (it is the module's
    implementation, not a module of its own).
  - `Lang/<language>/` entry points belong to the provider program, not to the
    `lang` module.
  - `Backend/{CodeIn,Codegen}.cpp` are language-level helpers and stay with
    `lang`.

With those three rules the module graph is a DAG (verified by
`tools/module_graph.py`), so every package can later get one interface root.

Run from the repository root: python3 tools/gen_mcpp_packages.py
"""

from __future__ import annotations

import os
import pathlib
import shutil
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
PKG = ROOT / "packages"

VERSION = "0.7.0"


def clang_resource_dir() -> str:
    """The resource directory of the clang the provider links against.

    It must belong to the same LLVM as the `libLLVM`/`clang-cpp` in
    `packages/extern/lib`: the provider reads clang's builtin headers from it
    (`stdarg.h`, ...). Ask the compiler rather than pinning a version.
    """
    override = os.environ.get("AMC_CLANG_RESOURCE_DIR", "").strip()
    if override:
        return override
    for candidate in ("clang", "clang++"):
        path = shutil.which(candidate)
        if not path:
            continue
        try:
            result = subprocess.run([path, "-print-resource-dir"], capture_output=True, text=True, check=True)
        except (OSError, subprocess.CalledProcessError):
            continue
        directory = result.stdout.strip()
        if directory:
            return directory
    return ""


# module -> (sources, dependencies, extra cxxflags)
MODULES: dict[str, tuple[list[str], list[str], list[str]]] = {
    "impl": ([], ["core", "lang", "artifact"], []),
    "core": (
        [
            "src/SKL/AMC/Version.cpp",
            "src/SKL/AMC/Core/Adapter.cpp",
            "src/SKL/AMC/Error.cpp",
            "src/SKL/AMC/Core/Core.cpp",
            "src/SKL/AMC/IR/ChangeKind.cpp",
            "src/SKL/AMC/IR/Condition.cpp",
            "src/SKL/AMC/IR/LoweringJson.cpp",
            "src/SKL/AMC/IR/Artifact.cpp",
            "src/SKL/AMC/IR/TypeMapping.cpp",
            "src/SKL/AMC/IR/Verify.cpp",
            "src/SKL/AMC/IR/Compatibility.cpp",
            "src/SKL/AMC/IR/CallAbi.cpp",
            "src/SKL/AMC/Diagnostics/Error.cpp",
            "src/SKL/AMC/Diagnostics/Diagnostics.cpp",
            "src/SKL/AMC/Diagnostics/Verify.cpp",
            "src/SKL/AMC/Semantic/Identity.cpp",
            "src/SKL/AMC/Semantic/Serialize.cpp",
            "src/SKL/AMC/Semantic/Sync.cpp",
            "src/SKL/AMC/Support/Json.cpp",
            "src/SKL/AMC/Support/LeaseRegistry.cpp",
            "src/SKL/AMC/Support/Process.cpp",
            "src/SKL/AMC/Private/Support/File.cpp",
            "src/SKL/AMC/Util/Names.cpp",
            "src/SKL/AMC/Util/Json.cpp",
            "src/SKL/AMC/Util/Error.cpp",
        ],
        [],
        [],
    ),
    "platform": (["src/SKL/AMC/Platform/ELF.cpp", "src/SKL/AMC/Platform/Symbol.cpp"], ["core"], []),
    "lang": (
        [
            "src/SKL/AMC/Lang/Lang.cpp",
            "src/SKL/AMC/Lang/Target.cpp",
            "src/SKL/AMC/Backend/CodeIn.cpp",
            "src/SKL/AMC/Backend/Codegen.cpp",
        ],
        ["core"],
        [f'-DAMC_CODEIN_DIR="{ROOT}/CodeIn"'],
    ),
    "artifact": (
        ["src/SKL/AMC/Artifact/Metadata.cpp", "src/SKL/AMC/Artifact/Materialize.cpp"],
        ["core", "platform"],
        [],
    ),
    "backend": (
        [
            "src/SKL/AMC/Backend/Cpp/Backend.cpp",
            "src/SKL/AMC/Backend/Lua/Lua.cpp",
            "src/SKL/AMC/Backend/Rust/Backend.cpp",
            "src/SKL/AMC/Backend/Zig/Backend.cpp",
            "src/SKL/AMC/Backend/Wasm/Canonical.cpp",
            "src/SKL/AMC/Backend/Wasm/Classify.cpp",
            "src/SKL/AMC/Backend/Wasm/Bridge.cpp",
            "src/SKL/AMC/Backend/Wasm/Contract.cpp",
            "src/SKL/AMC/Backend/Wasm/RustGuest.cpp",
            "src/SKL/AMC/Backend/Wasm/CGuest.cpp",
            "src/SKL/AMC/Backend/Wasm/AssemblyScriptGuest.cpp",
            "src/SKL/AMC/Backend/Wasm/TypeScriptGuest.cpp",
            "src/SKL/AMC/Backend/Wasm/Wasm.cpp",
        ],
        ["core", "lang", "artifact", "impl"],
        [],
    ),
    "frontend": (
        [
            "src/SKL/AMC/Frontend/Cpp/Frontend.cpp",
            "src/SKL/AMC/Frontend/Cpp/Toolchain.cpp",
            "src/SKL/AMC/Frontend/Rust/Frontend.cpp",
            "src/SKL/AMC/Frontend/Zig/Lexer.cpp",
            "src/SKL/AMC/Frontend/Zig/Parser.cpp",
            "src/SKL/AMC/Frontend/Zig/Layout.cpp",
            "src/SKL/AMC/Frontend/Zig/Builder.cpp",
            "src/SKL/AMC/Frontend/Zig/Frontend.cpp",
        ],
        ["core", "lang", "impl"],
        # The resource directory and the LLVM warning suppression belong to the
        # translation units that use Clang, which live here.
        [f'-DABIX_CLANG_RESOURCE_DIR="{clang_resource_dir()}"', "-Wno-nonnull"],
    ),
    "pass": (
        [
            "src/SKL/AMC/Pass/Lowering.cpp",
            "src/SKL/AMC/Pass/Verify.cpp",
            "src/SKL/AMC/Pass/Semantic.cpp",
            "src/SKL/AMC/Pass/Artifact.cpp",
            "src/SKL/AMC/Pass/Compatibility.cpp",
            "src/SKL/AMC/Pass/TypeMapping.cpp",
            "src/SKL/AMC/Pass/Pipeline.cpp",
        ],
        ["core"],
        [],
    ),
    "query": (
        [
            "src/SKL/AMC/Query/Context.cpp",
            "src/SKL/AMC/Query/Query.cpp",
            "src/SKL/AMC/Query/Compatibility.cpp",
            "src/SKL/AMC/Query/Coverage.cpp",
        ],
        ["core"],
        [],
    ),
    "compilation": (
        [
            "src/SKL/AMC/Compilation/Config.cpp",
            "src/SKL/AMC/Compilation/Provider.cpp",
            "src/SKL/AMC/Compilation/Meta.cpp",
            "src/SKL/AMC/Compilation/Build.cpp",
            "src/SKL/AMC/Compilation/Cache.cpp",
            "src/SKL/AMC/Compilation/WasmContext.cpp",
        ],
        ["core", "lang", "artifact", "backend", "pass"],
        [],
    ),
    "cli": (
        [
            "main.cpp",
            "src/SKL/AMC/CLI/CLI.cpp",
            "src/SKL/AMC/CLI/Context.cpp",
            "src/SKL/AMC/CLI/Metadata.cpp",
            "src/SKL/AMC/CLI/Adapter.cpp",
            "src/SKL/AMC/CLI/Query.cpp",
            "src/SKL/AMC/CLI/Symbols.cpp",
            "src/SKL/AMC/CLI/Verify.cpp",
            "src/SKL/AMC/CLI/Diff.cpp",
            "src/SKL/AMC/CLI/Coverage.cpp",
            "src/SKL/AMC/CLI/Generate.cpp",
            "src/SKL/AMC/CLI/Cache.cpp",
            "src/SKL/AMC/CLI/Support.cpp",
        ],
        ["core", "platform", "artifact", "backend", "compilation", "pass", "query"],
        [],
    ),
    "dump": (
        [
            "src/SKL/AMC/Tool/Dump/Dump.cpp",
            "src/SKL/AMC/Tool/Dump/Json.cpp",
            "src/SKL/AMC/Tool/Dump/Text.cpp",
        ],
        ["core", "artifact", "query"],
        [],
    ),
    "mcp": (
        [
            "src/SKL/AMC/Tool/MCP/MCP.cpp",
            "src/SKL/AMC/Tool/MCP/State.cpp",
            "src/SKL/AMC/Tool/MCP/Tools.cpp",
            "src/SKL/AMC/Tool/MCP/Server.cpp",
        ],
        ["core", "artifact", "query"],
        [],
    ),
    "provider-cpp": (
        ["src/SKL/AMC/Lang/Cpp/Cpp.cpp"],
        ["core", "lang", "frontend", "backend"],
        [],
    ),
    "provider-rust": (["src/SKL/AMC/Lang/Rust/Rust.cpp"], ["core", "lang", "frontend", "backend"], []),
    "provider-zig": (["src/SKL/AMC/Lang/Zig/Zig.cpp"], ["core", "lang", "frontend", "backend"], []),
}

# Packages that already have a module interface root. `core` is the first
# (tools/gen_core_module.py generates the .cppm files); the rest follow in
# topological order.
# Sibling checkouts, imported as modules. ABIX and EPCD are locked to AMC's
# version and are not published to the index, so they are path dependencies;
# MICS is ABIX's own library. `path` is relative to the package directory.
LOCAL_DEPS = {
    "core": {
        "abix.interface": "../../../ABIX/packages/interface",
        "abix.cabi": "../../../ABIX/packages/cabi",
        "abix.runtime": "../../../ABIX/packages/runtime",
        "abix.binary": "../../../ABIX/packages/binary",
        "abix.metadata": "../../../ABIX/packages/metadata",
        "abix.model": "../../../ABIX/packages/model",
        "abix.error": "../../../ABIX/packages/error",
        "abix.utils": "../../../ABIX/packages/utils",
        "mics.all": "../../../ABIX/MICS/packages/mics",
        "epcd.core": "../../../EPCD/packages/core",
        "epcd.macros": "../../../EPCD/packages/macros",
        "mics.macros": "../../../ABIX/MICS/macros",
    },
    "platform": {
        "abix.binary": "../../../ABIX/packages/binary",
    },
    "artifact": {
        "abix.metadata": "../../../ABIX/packages/metadata",
        "abix.abix": "../../../ABIX/packages/abix",
    },
}

# The host libLLVM is a libstdc++ build. The toolchain row passes
# `-nostdinc++` with libc++ headers, so the libstdc++ headers are named here;
# `-I` is searched before `-isystem`, which is what makes them win.
LIB_MODULE = {
    "impl": "modules/impl.cppm",
    "core": "modules/core.cppm",
    "platform": "modules/platform.cppm",
    "lang": "modules/lang.cppm",
    "artifact": "modules/artifact.cppm",
    "pass": "modules/pass.cppm",
    "query": "modules/query.cppm",
    "backend": "modules/backend.cppm",
    "frontend": "modules/frontend.cppm",
    "compilation": "modules/compilation.cppm",
    "cli": "modules/cli.cppm",
}

# Dependencies published as their own mcpp package (path for now).
EXTERNAL_DEPS = {
    # LJSON 5.0.6 ships its own mcpp package; the tag carries it, so CI does not
    # need a checkout of the sibling repository.
    "core": [
        (
            "skl.ljson",
            {"git": "https://github.com/Sukanle/LJSON.git", "tag": "v5.0.6"},
            ["json5-comments"],
        )
    ],
}

# Programs, not modules: the target name is the program name.
PROGRAMS = {
    "cli": "amc",
    "dump": "amc-dump",
    "mcp": "amc-mcp",
    "provider-cpp": "amc-cpp",
    "provider-rust": "amc-rust",
    "provider-zig": "amc-zig",
}


def fmt_list(items: list[str]) -> str:
    if not items:
        return "[]"
    body = "".join('    "{}",\n'.format(item.replace(chr(34), r"\\\"")) for item in items)
    return "[\n" + body + "]"


def manifest(name: str, sources: list[str], deps: list[str], flags: list[str]) -> str:
    is_program = name in PROGRAMS
    lines = [
        "[package]",
        'namespace = "amc"',
        f'name = "{name}"',
        f'version = "{VERSION}"',
        f'description = "AMC logical module {name}"',
        'license = "Apache-2.0"',
        'standard = "c++23"',
        "",
    ]
    if name in LIB_MODULE:
        # Module package: the interface root plus its generated partitions.
        lines += ["[lib]", f'path = "{LIB_MODULE[name]}"', ""]
        extra = [
            s for s in sources if s.endswith(".c") or s.endswith("Private/Support/File.cpp") or s.endswith("main.cpp")
        ]
        lines += [
            "[build]",
            'cxx_runtime = { shared = "self-contained" }',
            f"sources = {fmt_list(['modules/*.cppm', 'src/*.cpp'] + [f'../../{s}' for s in extra])}",
        ]
    else:
        lines += [
            "[build]",
            'cxx_runtime = { shared = "self-contained" }',
            f"sources = {fmt_list([f'../../{s}' for s in sources])}",
        ]
    include_dirs = ["../../include", "../extern/include"]
    lines.append(f"include_dirs = {fmt_list(include_dirs)}")
    if any(s.endswith(".c") for s in sources):
        lines.append('c_standard = "c23"')
    # `defines` reaches the C and the C++ units alike; the ljson sources are C,
    # and their behaviour (comments, trailing commas) is macro-selected.
    defines = ["AMC_MCPP_MODULES"] + [f[2:] for f in flags if f.startswith("-DJSON_")]
    other = [f for f in flags if not f.startswith("-DJSON_")]
    lines.append(f"defines = {fmt_list(defines)}")
    # The host libLLVM is a libstdc++ build: the compiler must use the same
    # C++ runtime for AMC's own code, or every std type in an LLVM signature
    # is a different type.
    other = ["-stdlib=libstdc++"] + other
    lines.append(f"cxxflags = {fmt_list(other)}")
    lines.append("")
    lines.append("[dependencies]")
    lines.append('amc.extern = { path = "../extern" }')
    for package, source, features in EXTERNAL_DEPS.get(name, []):
        pairs = ", ".join(f'{key} = "{value}"' for key, value in source.items())
        rendered = ", ".join(f'"{f}"' for f in features)
        lines.append(f"{package} = {{ {pairs}, features = [{rendered}] }}")
    for dep in deps:
        lines.append(f'amc.{dep} = {{ path = "../{dep}" }}')
    for dep_name, path in LOCAL_DEPS.get(name, {}).items():
        lines.append(f'{dep_name} = {{ path = "{path}", linkage = "static" }}')
    # Every module includes SKL/AMC/Macros.h, which needs ABIX's macro-only
    # header; it is a path package, not a module.
    if name in LIB_MODULE:
        lines.append('abix.macros = { path = "../../../ABIX/packages/macros" }')
        if "mics.macros" not in LOCAL_DEPS.get(name, {}):
            lines.append('mics.macros = { path = "../../../ABIX/MICS/macros" }')
    lines.append("")
    lines.append(f"[targets.{PROGRAMS.get(name, name)}]")
    lines.append('kind = "bin"' if is_program else 'kind = "lib"')
    if not is_program:
        # Symbol visibility is mcpp's, not a macro's: a shared build publishes
        # exactly this set (the C++ ABI names all carry the `skl` namespace).
        lines.append('exports = ["*skl*"]')
    if is_program:
        lines.append(f'main = "../../{sources[0]}"')
    return "\n".join(lines) + "\n"


def main() -> None:
    members = ["extern"]
    for name, (sources, deps, flags) in MODULES.items():
        (PKG / name).mkdir(parents=True, exist_ok=True)
        (PKG / name / "mcpp.toml").write_text(manifest(name, sources, deps, flags))
        members.append(name)
    members.append("tests")  # test programs, no lib target
    members.append("bench")  # performance baselines
    extra = (
        "\n# AMC compiles against the LLVM/Clang C++ headers as modules; GCC cannot\n"
        "# parse them with modules, and the flags are clang's.\n"
        "[workspace.toolchain]\n"
        'linux = "llvm@23"\n'
        "\n# Iteration profile: no debug information, no debug-section compression.\n"
        "[workspace.profile.fast]\n"
        "opt = 0\n"
        "debug = false\n"
        'split_debuginfo = "off"\n'
    )
    (ROOT / "mcpp.toml").write_text(
        "[workspace]\nmembers = [\n" + "".join(f'  "packages/{m}",\n' for m in members) + "]\n" + extra
    )
    print(f"wrote {len(members)} packages")


if __name__ == "__main__":
    main()
