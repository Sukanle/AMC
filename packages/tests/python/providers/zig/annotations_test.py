#!/usr/bin/env python3
"""Zig source markers, generated bridge and comptime layout verification.

Usage:
    annotations_test.py <amc_bin_dir> <source_root>

Exercises F1: `// @amc(expose)` / `// @abix(expose, name = "...")` comment
markers select Zig types and functions without a TOML symbol list, generate
`generated/abix/bridge.zig` (C ABI wrappers + comptime `@typeInfo` tables),
and verify the `.abix` facts against Zig at compile time. When `zig` is
available the bridge is compiled into a shared library, C++/Rust consumers call
it, and a deliberate layout drift must fail the Zig compile.
"""

import json
import os
import platform as host_platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
IS_WINDOWS = sys.platform == "win32"
IS_MACOS = sys.platform == "darwin"

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))
try:
    from buildenv import compiler_env, module_flags, workspace_flags, workspace_ldflags
except Exception:  # direct invocation without run.py

    def compiler_env():
        return dict(os.environ)

    def module_flags():
        return []

    def workspace_flags():
        return []

    def workspace_ldflags():
        return []


def exe(name):
    return name + ".exe" if IS_WINDOWS else name


def library_name(base):
    if IS_WINDOWS:
        return base + ".dll"
    if IS_MACOS:
        return "lib" + base + ".dylib"
    return "lib" + base + ".so"


def compiler_runtime_flags(cxx):
    if IS_WINDOWS or IS_MACOS:
        return []
    flags = []
    for library in ("libstdc++.so.6", "libgcc_s.so.1"):
        result = subprocess.run([cxx, "-print-file-name=" + library], capture_output=True, text=True)
        path = result.stdout.strip()
        if os.path.isabs(path) and os.path.isfile(path):
            flags.append("-Wl,-rpath," + os.path.dirname(path))
    return flags


def runtime_env(work, extra_dirs=None):
    env = dict(os.environ)
    dirs = [str(work)] + list(extra_dirs or [])
    if IS_WINDOWS:
        env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    else:
        for directory in ("/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/lib64", "/lib64"):
            if os.path.isdir(directory):
                dirs.append(directory)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
    return env


def config_sources(path):
    if not os.path.isfile(path):
        return []
    entries = []
    current = None
    for raw in open(path, encoding="utf-8").read().splitlines():
        line = raw.strip()
        if line == "[[config_source]]":
            current = {}
            entries.append(current)
            continue
        if not line or line.startswith("["):
            current = None
            continue
        if current is not None and "=" in line:
            key, value = line.split("=", 1)
            value = value.strip()
            if value.startswith('"') and value.endswith('"'):
                value = value[1:-1]
            current[key.strip()] = value
    return entries


def find_source(entries, table, identity, origin, attribute=None, value=None):
    for entry in entries:
        if entry.get("table") != table or entry.get("identity") != identity:
            continue
        if entry.get("origin") != origin:
            continue
        if attribute is not None and entry.get("attribute") != attribute:
            continue
        if value is not None and entry.get("value") != value:
            continue
        return entry
    return None


SOURCE = """// @amc(expose)
pub const Point = extern struct {
    x: i32,
    y: i32,
};

// @amc(expose)
pub fn add(a: i32, b: i32) i32 {
    return a + b;
}

// @amc(expose)
// @abix(expose, name = "zig_point_sum")
pub fn point_sum(point: Point) i32 {
    return point.x + point.y;
}

// @amc(expose)
pub export fn zig_exported_double(value: i32) i32 {
    return value * 2;
}

pub export fn unmarked_export(value: i32) i32 {
    return value;
}

pub fn hidden(value: i32) i32 {
    return value;
}
"""

CONFIG = """[package]
name = "zig_annotated"
version = "1.0"

[[expose]]
output = "zig_annotated.abix"
language = "zig"
files = ["api.zig"]

# The source marker on `point_sum` must override this conflicting TOML entry.
[[zig.bring]]
function = "zig_point_sum"
symbol = "zig_point_sum"
returns = "f64"
params = ["f64"]
"""


def zig_target_flags():
    if sys.platform.startswith("linux"):
        arch = "aarch64" if host_platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
        return ["-target", arch + "-linux-gnu"]
    return []


def zig_module_args(bridge_text, work, root_path):
    """Map the generated bridge's source module aliases to their files."""
    deps = []
    modules = []
    for line in bridge_text.splitlines():
        line = line.strip()
        if not line.startswith("// source module "):
            continue
        left, file = line[len("// source module ") :].split(" = ", 1)
        deps += ["--dep", left]
        modules.append("-M" + left + "=" + str(Path(work) / file.strip()))
    return [*deps, "-Mroot=" + str(root_path), *modules]


def main():
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if len(argv) < 2:
        print("usage: annotations_test.py <amc_bin_dir> <source_root>", file=sys.stderr)
        return 2
    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve()
    amc = bin_dir / exe("amc")
    zig = shutil.which("zig")
    rustc = shutil.which("rustc")
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    work = Path(tempfile.mkdtemp(prefix="amc-zig-annotations."))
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

    def run(args, env=None, cwd=None):
        return subprocess.run(
            args, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, cwd=cwd
        )

    def output(result):
        return (result.stdout or "") + (result.stderr or "")

    def query(artifact, *args):
        result = run([str(amc), "query", str(artifact), *args, "--format", "json"])
        try:
            return json.loads(result.stdout), ""
        except (ValueError, TypeError):
            return None, output(result)

    try:
        (work / "api.zig").write_text(SOURCE, encoding="utf-8")
        config = work / "api.abic.toml"
        config.write_text(CONFIG, encoding="utf-8")
        out = work / "out"
        artifact = out / "zig_annotated.abix"
        result = run([str(amc), "build", "-c", str(config), "-B", str(out)])
        if not check(
            result.returncode == 0 and artifact.is_file(),
            "source-marked Zig producer builds without a TOML symbol list",
            output(result)[-1000:],
        ):
            return 1

        for name in ("Point", "abix_add", "zig_point_sum", "zig_exported_double"):
            kind = "--type" if name == "Point" else "--function"
            data, detail = query(artifact, kind, name)
            ok = data is not None and data.get("match_count") == 1
            check(ok, f"source marker registers {name} in the artifact", detail or str(data)[-300:])
        data, detail = query(artifact, "--function", "hidden")
        check(
            data is not None and data.get("match_count") == 0,
            "an unmarked Zig function is not exported",
            detail or str(data)[-200:],
        )
        data, detail = query(artifact, "--function", "unmarked_export")
        check(
            data is not None and data.get("match_count") == 0,
            "an unmarked export fn is not exported when source markers define the selection",
            detail or str(data)[-200:],
        )
        data, detail = query(artifact, "--function", "zig_point_sum")
        match = (data or {}).get("matches", [{}])[0]
        check(
            match.get("return_type_name") == "i32" and len(match.get("parameters") or []) == 1,
            "the conflicting TOML [[zig.bring]] entry is overridden by the source marker",
            detail or str(match),
        )

        sources = config_sources(str(out / "zig_annotated.abix.meta"))
        check(
            find_source(sources, "expose", "Point", "source", attribute="amc(expose)") is not None
            and find_source(sources, "zig.bring", "abix_add", "source", attribute="amc(expose)") is not None
            and find_source(
                sources, "zig.bring", "zig_point_sum", "source", attribute="abix(expose)", value="zig_point_sum"
            )
            is not None
            and find_source(sources, "zig.bring", "zig_exported_double", "source", attribute="amc(expose)") is not None,
            ".abix.meta records source provenance for Zig comment annotations",
            repr(sources)[-800:],
        )
        check(
            find_source(sources, "zig.bring", "zig_point_sum", "toml") is None,
            "the overridden TOML [[zig.bring]] entry is not recorded as toml",
            repr(sources)[-500:],
        )

        bridge_path = work / "generated" / "abix" / "bridge.zig"
        if not check(bridge_path.is_file(), "the Zig producer writes generated/abix/bridge.zig"):
            return 1
        bridge_text = bridge_path.read_text(encoding="utf-8")
        check(
            "// source module amc_src_0 = api.zig" in bridge_text
            and 'const amc_src_0 = @import("amc_src_0");' in bridge_text
            and "export fn abix_add(" in bridge_text
            and "export fn zig_point_sum(" in bridge_text
            and "export fn zig_exported_double(" not in bridge_text
            and "amc_src_0.zig_exported_double" in bridge_text,
            "bridge.zig emits wrappers for plain fn markers and reuses existing export fn",
        )
        check(
            "amc_expected_types" in bridge_text
            and "amc_reflected_types" in bridge_text
            and "amc_expected_functions" in bridge_text
            and "amc_reflected_functions" in bridge_text
            and 'amcReflectType(amc_src_0.Point, "Point", true)' in bridge_text
            and "amcCheckFields(amc_src_0.Point" in bridge_text
            and "std.builtin.CallingConvention.c" in bridge_text,
            "bridge.zig embeds the comptime @typeInfo tables and layout/signature assertions",
        )
        check(
            '.name = "Point", .size = 8, .alignment = 4, .field_count = 2' in bridge_text
            and '.name = "abix_add", .param_count = 2' in bridge_text,
            "bridge.zig contains deterministic expected layout and signature facts",
        )
        build_helper = work / "generated" / "abix" / "build.zig"
        if not check(build_helper.is_file(), "the Zig producer writes generated/abix/build.zig"):
            return 1
        helper_text = build_helper.read_text(encoding="utf-8")
        check(
            "pub fn addModule(b: *std.Build, target: std.Build.ResolvedTarget, optimize: std.builtin.OptimizeMode)"
            in helper_text
            and "pub fn addLibrary(b: *std.Build, name: []const u8" in helper_text
            and 'b.path("generated/abix/bridge.zig")' in helper_text
            and 'b.path("api.zig")' in helper_text
            and 'bridge.addImport("amc_src_0", amc_src_0)' in helper_text,
            "the generated build helper wires source modules as amc_src_N imports",
        )

        # A TOML symbol list for an unmarked declaration must keep source-marked
        # exports too.
        mixed_config = work / "mixed.abic.toml"
        mixed_config.write_text(
            CONFIG.replace('output = "zig_annotated.abix"', 'output = "zig_mixed.abix"\nsymbols = ["unmarked_export"]'),
            encoding="utf-8",
        )
        result = run([str(amc), "build", "-c", str(mixed_config), "-B", str(work / "mixed_out")])
        mixed_artifact = work / "mixed_out" / "zig_mixed.abix"
        if check(
            result.returncode == 0 and mixed_artifact.is_file(),
            "source markers combine with a TOML [[expose]].symbols selection",
            output(result)[-800:],
        ):
            data, detail = query(mixed_artifact, "--function", "abix_add")
            check(
                data is not None and data.get("match_count") == 1,
                "a source-marked function remains in the projection with TOML symbols",
                detail or str(data),
            )
            data, detail = query(mixed_artifact, "--function", "unmarked_export")
            check(
                data is not None and data.get("match_count") == 1,
                "the TOML-selected unmarked function is also projected",
                detail or str(data),
            )

        library = None
        if not zig:
            print("  [SKIP] zig not found: bridge compile, mismatch and consumers skipped")
        else:
            # The generated build helper is imported from the project's root
            # build.zig; source modules are added automatically.
            (work / "build.zig").write_text(
                'const std = @import("std");\n'
                'const amc_bridge = @import("generated/abix/build.zig");\n'
                "pub fn build(b: *std.Build) void {\n"
                "    const target = b.standardTargetOptions(.{});\n"
                "    const optimize = b.standardOptimizeOption(.{});\n"
                '    const lib = amc_bridge.addLibrary(b, "zig_annotated", target, optimize);\n'
                "    b.installArtifact(lib);\n"
                "}\n",
                encoding="utf-8",
            )
            build_args = ["build", "-Doptimize=ReleaseSafe"]
            if sys.platform.startswith("linux"):
                arch = "aarch64" if host_platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
                build_args.append("-Dtarget=" + arch + "-linux-gnu")
            result = run([zig, *build_args], env=compiler_env(), cwd=str(work))
            library = work / "zig-out" / "lib" / library_name("zig_annotated")
            if not check(
                result.returncode == 0 and library.is_file(),
                "the generated build helper compiles the bridge and comptime assertions",
                output(result)[-1200:],
            ):
                library = None

        if zig:
            # Deliberate drift: the bridge embeds the old `.abix` layout; adding
            # a field to the Zig struct must fail the Zig compile.
            mismatch = work / "mismatch"
            (mismatch / "generated" / "abix").mkdir(parents=True, exist_ok=True)
            shutil.copyfile(bridge_path, mismatch / "generated" / "abix" / "bridge.zig")
            drifted = SOURCE.replace("    x: i32,\n    y: i32,\n};", "    z: i64,\n    x: i32,\n    y: i32,\n};", 1)
            (mismatch / "api.zig").write_text(drifted, encoding="utf-8")
            module_args = zig_module_args(bridge_text, mismatch, mismatch / "generated" / "abix" / "bridge.zig")
            result = run(
                [
                    zig,
                    "build-obj",
                    *module_args,
                    "-femit-bin=" + str(mismatch / "bridge.o"),
                    *zig_target_flags(),
                ],
                env=compiler_env(),
                cwd=str(mismatch),
            )
            check(
                result.returncode != 0 and "AMC type size mismatch" in output(result),
                "layout drift between the .abix and Zig's comptime @typeInfo table fails the build",
                output(result)[-800:],
            )

        # Projections and consumers.
        if library is not None and cxx and module_flags() and not IS_WINDOWS:
            gen_cpp = work / "gen_cpp"
            result = run([str(amc), "generate", str(artifact), "-l", "cpp", "-o", str(gen_cpp)])
            if check(
                result.returncode == 0, "amc generate -l cpp for the annotated Zig artifact", output(result)[-500:]
            ):
                pcm = work / "zig_annotated_projection.pcm"
                result = run(
                    [
                        cxx,
                        "-std=c++23",
                        "--precompile",
                        *module_flags(),
                        *workspace_flags(),
                        str(gen_cpp / "amc_generated.cppm"),
                        "-o",
                        str(pcm),
                    ]
                )
                if check(result.returncode == 0, "the C++ projection module precompiles", output(result)[-800:]):
                    consumer_src = work / "cpp_consumer.cpp"
                    consumer_src.write_text(
                        "import skl.amc.generated.zig_annotated;\n"
                        "#include <cstdio>\n"
                        "int main() {\n"
                        "    if (skl::amc::generated::zig_annotated::abix_add(2, 3) != 5) return 1;\n"
                        "    if (skl::amc::generated::zig_annotated::zig_exported_double(6) != 12) return 2;\n"
                        '    std::printf("cpp zig annotation consumer ok\\n");\n'
                        "    return 0;\n"
                        "}\n",
                        encoding="utf-8",
                    )
                    consumer = work / exe("cpp_consumer")
                    result = run(
                        [
                            cxx,
                            "-std=c++23",
                            *module_flags(),
                            *workspace_flags(),
                            "-fmodule-file=skl.amc.generated.zig_annotated=" + str(pcm),
                            str(consumer_src),
                            "-L",
                            str(library.parent),
                            "-lzig_annotated",
                            "-Wl,-rpath," + str(library.parent),
                            "-o",
                            str(consumer),
                            *workspace_ldflags(),
                            *compiler_runtime_flags(cxx),
                        ]
                    )
                    if check(
                        result.returncode == 0,
                        "the C++ consumer compiles against the Zig projection",
                        output(result)[-800:],
                    ):
                        result = run([str(consumer)], env=runtime_env(work, [str(library.parent)]))
                        check(
                            result.returncode == 0 and "cpp zig annotation consumer ok" in output(result),
                            "the C++ consumer calls the source-marked Zig library",
                            output(result)[-500:],
                        )

        if library is not None and rustc:
            gen_rust = work / "gen_rust"
            result = run([str(amc), "generate", str(artifact), "-l", "rust", "-o", str(gen_rust)])
            if check(
                result.returncode == 0, "amc generate -l rust for the annotated Zig artifact", output(result)[-500:]
            ):
                rust_src = work / "rust_consumer.rs"
                rust_src.write_text(
                    '#[path = "gen_rust/amc_generated.rs"]\n'
                    "pub mod abix;\n"
                    "use abix::*;\n"
                    "fn main() {\n"
                    "    assert_eq!(abix_add(2, 3), 5);\n"
                    "    let point = Point { x: 4, y: 5 };\n"
                    "    assert_eq!(zig_point_sum(point), 9);\n"
                    "    assert_eq!(zig_exported_double(6), 12);\n"
                    '    println!("rust zig annotation consumer ok");\n'
                    "}\n",
                    encoding="utf-8",
                )
                rust_bin = work / exe("rust_consumer")
                result = run(
                    [
                        rustc,
                        "--edition",
                        "2021",
                        "-O",
                        str(rust_src),
                        "--cfg",
                        "abix_link",
                        "-L",
                        str(library.parent),
                        "-o",
                        str(rust_bin),
                    ]
                )
                if check(
                    result.returncode == 0,
                    "the Rust consumer compiles against the Zig projection",
                    output(result)[-800:],
                ):
                    result = run([str(rust_bin)], env=runtime_env(work, [str(library.parent)]))
                    check(
                        result.returncode == 0 and "rust zig annotation consumer ok" in output(result),
                        "the Rust consumer calls the source-marked Zig library",
                        output(result)[-500:],
                    )

        # Contract annotations (`@abix(owned|contract|error|error-set|interface|
        # implements)`) write the same sidecar tables as C++/Rust and override
        # conflicting TOML entries.
        contract_dir = work / "contracts"
        contract_dir.mkdir()
        (contract_dir / "api.zig").write_text(
            '// @abix(owned, create = "handle_create", destroy = "handle_destroy")\n'
            "// @amc(expose)\n"
            "pub const Handle = opaque {};\n\n"
            "// @amc(expose)\n"
            '// @abix(expose, name = "handle_create")\n'
            '// @abix(contract, returns = "owned", release = "handle_destroy")\n'
            "pub fn make_handle() *Handle { return undefined; }\n\n"
            "// @amc(expose)\n"
            '// @abix(expose, name = "handle_destroy")\n'
            "pub fn drop_handle(handle: *Handle) void { _ = handle; }\n\n"
            "// @amc(expose)\n"
            '// @abix(interface, name = "ZigShape", version = 1, methods = ["zig_area"])\n'
            "pub const ShapeTag = extern struct { marker: i32 };\n\n"
            "// @amc(expose)\n"
            '// @abix(implements, interface = "ZigShape", methods = ["zig_area"])\n'
            "pub const SquareTag = extern struct { side: i32 };\n\n"
            "// @amc(expose)\n"
            '// @abix(expose, name = "zig_area")\n'
            "pub fn area(side: i32) i32 { return side * side; }\n\n"
            "// @amc(expose)\n"
            '// @abix(error-set, name = "ZigIoSet", domain = "0x1003000000000001", '
            'condition = "invalid_argument", codes = [{ name = "open_failed", value = 1, '
            'condition = "invalid_argument" }, { name = "denied", value = 2 }])\n'
            "pub const IoSetTag = extern struct { marker: i32 };\n\n"
            "// @amc(expose)\n"
            '// @abix(expose, name = "zig_compute")\n'
            '// @abix(error, domain = "0x1003000000000001", error_set = "ZigIoSet", '
            'condition = "invalid_argument", status = "return", success = 0, value = -1)\n'
            "pub fn compute(value: i32) i32 { return value; }\n",
            encoding="utf-8",
        )
        contract_config = contract_dir / "contracts.abic.toml"
        contract_config.write_text(
            '[package]\nname = "zig_contracts"\nversion = "1.0"\n\n'
            '[[expose]]\noutput = "zig_contracts.abix"\nlanguage = "zig"\nfiles = ["api.zig"]\n\n'
            "# Deliberately invalid TOML contracts: source annotations must replace them.\n"
            '[[owned]]\ntype = "Handle"\ncreate = "missing_create"\ndestroy = "missing_destroy"\n\n'
            '[[contract]]\nfunction = "handle_create"\nreturns = "owned"\nrelease = "missing_destroy"\n\n'
            '[[interface]]\nname = "ZigShape"\nmethods = ["missing_method"]\n\n'
            '[[error-set]]\nname = "ZigIoSet"\ndomain = "0x1003000000000001"\n\n'
            '[[error]]\nfunction = "zig_compute"\n',
            encoding="utf-8",
        )
        result = run([str(amc), "build", "-c", str(contract_config), "-B", str(contract_dir / "out")])
        contract_artifact = contract_dir / "out" / "zig_contracts.abix"
        if check(
            result.returncode == 0 and contract_artifact.is_file(),
            "Zig @abix(owned/contract/error/error-set/interface/implements) build from source",
            output(result)[-1000:],
        ):
            contract_sources = config_sources(str(contract_artifact) + ".meta")
            check(
                all(
                    find_source(contract_sources, table, identity, "source", attribute=attribute) is not None
                    for table, identity, attribute in (
                        ("owned", "Handle", "abix(owned)"),
                        ("contract", "handle_create", "abix(contract)"),
                        ("interface", "ZigShape", "abix(interface)"),
                        ("implements", "SquareTag#ZigShape", "abix(implements)"),
                        ("error-set", "ZigIoSet", "abix(error-set)"),
                        ("error", "zig_compute", "abix(error)"),
                    )
                ),
                "Zig contract annotations record source provenance for all six tables",
                repr(contract_sources)[-1000:],
            )
            check(
                all(
                    find_source(contract_sources, table, identity, "toml") is None
                    for table, identity in (
                        ("owned", "Handle"),
                        ("contract", "handle_create"),
                        ("interface", "ZigShape"),
                        ("error-set", "ZigIoSet"),
                        ("error", "zig_compute"),
                    )
                ),
                "Zig contract annotations override conflicting TOML contract entries",
                repr(contract_sources)[-800:],
            )

        # Negative annotation cases: malformed, unattached, non-pub, plain struct
        # and name on a type.
        def bad_case(name, source, needle):
            case = work / name
            case.mkdir()
            (case / "bad.zig").write_text(source, encoding="utf-8")
            cfg = case / "bad.abic.toml"
            cfg.write_text(
                '[package]\nname = "bad"\nversion = "1.0"\n\n'
                '[[expose]]\noutput = "bad.abix"\nlanguage = "zig"\nfiles = ["bad.zig"]\n',
                encoding="utf-8",
            )
            result = run([str(amc), "build", "-c", str(cfg), "-B", str(case / "out")])
            check(
                result.returncode != 0 and needle in output(result) and "bad.zig:" in output(result),
                name.replace("_", " ") + " fails closed with a source location",
                output(result)[-700:],
            )

        bad_case(
            "bad_kind",
            "// @amc(bogus)\npub fn value(a: i32) i32 { return a; }\n",
            "unsupported Zig source annotation kind `bogus`",
        )
        bad_case(
            "unattached_marker",
            "pub const Point = extern struct { x: i32 };\n// @amc(expose)\n",
            "not followed by a declaration",
        )
        bad_case(
            "non_pub_marker",
            "// @amc(expose)\nfn value(a: i32) i32 { return a; }\n",
            "must be `pub`",
        )
        bad_case(
            "name_on_type",
            '// @amc(expose)\n// @abix(expose, name = "renamed")\npub const Point = extern struct { x: i32 };\n',
            "@abix(expose) is only supported on functions",
        )
        bad_case(
            "plain_struct_marker",
            "// @amc(expose)\npub const Point = struct { x: i32 };\n",
            "has Zig-defined layout and cannot cross the C ABI; use `extern struct` or `packed struct`",
        )
        bad_case(
            "plain_fn_contract_only",
            '// @abix(contract, function = "other")\npub fn value(a: i32) i32 { return a; }\n',
            "requires `// @amc(expose)`",
        )
        bad_case(
            "bad_contract_arg_type",
            "// @amc(expose)\n// @abix(owned, create = 1)\npub const Handle = opaque {};\n",
            "argument `create` must be a string",
        )
        bad_case(
            "bad_contract_arg_name",
            '// @amc(expose)\n// @abix(owned, bogus = "x")\npub const Handle = opaque {};\n',
            "unknown argument `bogus` in [[abix(owned)]]",
        )
    finally:
        if keep:
            print("artifacts kept in " + str(work))
        else:
            shutil.rmtree(work, ignore_errors=True)

    print(f"=== zig source annotations: {passed} passed, {failed} failed ===")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
