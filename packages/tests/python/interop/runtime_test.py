#!/usr/bin/env python3
"""F3 runtime integration: plugin manifest metadata region, loader lookup, hot reload.

Usage:
    runtime_test.py <amc_bin_dir> [source_root]

A C++ source-marker plugin is built as a real ABIX plugin with `[plugin]` and
`[[requires]]`. `amc plugin manifest` emits a C translation unit that defines
`abix_plugin_query` and embeds the plugin's ABIX Metadata Region (including the
C ABI export table v1), so the published plugin carries its metadata table next
to the native wrapper code. The generated manifest is compiled as strict C11 and
linked with the generated bridge into a shared library.

The runtime consumer exercises the F3 integration:

1. `amc_library_open` loads the library through ABIX's loader and the metadata
   region is verified (structure, content hash, canonical version);
2. types and layouts are looked up/verified by 128-bit TypeID and name;
3. exports are resolved by signature hash + canonical name and called through
   the resolved native symbol; the embedded `abix_plugin_query` manifest is
   readable through the same loader handle;
4. hot reload replaces the library file (atomic rename -> new inode), reloads
   it and observes the new implementation; a failed reload keeps the previous
   image and metadata intact;
5. version/layout/signature gates fail closed.
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
IS_WINDOWS = sys.platform == "win32"
IS_MACOS = sys.platform == "darwin"

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
try:
    from buildenv import compiler_env  # noqa: F401  (kept for parity with other cases)
except Exception:  # direct invocation without run.py

    def compiler_env():
        return dict(os.environ)


def exe_name(base: str) -> str:
    return base + ".exe" if IS_WINDOWS else base


def library_name(base: str = "plugin") -> str:
    if IS_WINDOWS:
        return base + ".dll"
    if IS_MACOS:
        return "lib" + base + ".dylib"
    return "lib" + base + ".so"


def compiler_runtime_flags(cxx: str) -> list:
    if IS_WINDOWS or IS_MACOS:
        return []
    flags = []
    for library in ("libstdc++.so.6", "libgcc_s.so.1"):
        result = subprocess.run([cxx, "-print-file-name=" + library], capture_output=True, text=True)
        path = result.stdout.strip()
        if os.path.isabs(path) and os.path.isfile(path):
            flags.append("-Wl,-rpath," + os.path.dirname(path))
    return flags


def runtime_env(work: str, extra_dirs: list[str] | None = None) -> dict:
    env = dict(os.environ)
    dirs = [work] + list(extra_dirs or [])
    if IS_WINDOWS:
        env["PATH"] = os.pathsep.join(dirs + [env.get("PATH", "")])
    else:
        for directory in ("/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/lib64", "/lib64"):
            if os.path.isdir(directory):
                dirs.append(directory)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("LD_LIBRARY_PATH", "")])
        env["DYLD_LIBRARY_PATH"] = os.pathsep.join(dirs + [env.get("DYLD_LIBRARY_PATH", "")])
    return env


def signature_parts(text: str) -> tuple[int, int]:
    digits = text[2:] if text.lower().startswith("0x") else text
    if len(digits) != 32:
        raise ValueError("signature must have 32 hex digits: " + text)
    return int(digits[:16], 16), int(digits[16:], 16)


def find_abix_plugin_include(source_root: str) -> str | None:
    candidates = []
    local = Path(source_root).resolve().parent / "ABIX" / "packages" / "plugin" / "include"
    if (local / "SKL" / "ABIX" / "Plugin" / "Manifest.h").is_file():
        candidates.append(local)
    for path in sorted((Path.home() / ".mcpp" / "xpkgs").glob("skl.abix-x-plugin/*/ABIX-*/packages/plugin/include")):
        if (path / "SKL" / "ABIX" / "Plugin" / "Manifest.h").is_file():
            candidates.append(path)
    return str(candidates[-1]) if candidates else None


def main() -> int:
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    keep = "--keep-artifacts" in sys.argv[1:] or os.environ.get("KEEP_ARTIFACTS", "") == "1"
    if not argv:
        print("usage: runtime_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = os.path.abspath(argv[0])
    source_root = os.path.abspath(argv[1]) if len(argv) > 1 else str(Path(SCRIPT_DIR).resolve().parents[3])
    amc = os.path.join(bin_dir, exe_name("amc"))
    build_bin = os.environ.get("AMC_BUILD_BIN_DIR") or os.path.dirname(bin_dir)
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    if not os.path.isfile(amc) or not cxx:
        print("  [SKIP] runtime test needs amc and a C++ compiler")
        return 0
    if IS_WINDOWS:
        print("  [SKIP] runtime hot-reload test is not enabled on Windows yet")
        return 0
    plugin_include = find_abix_plugin_include(source_root)
    if plugin_include is None:
        print("  [SKIP] runtime test needs the ABIX plugin C header (SKL/ABIX/Plugin/Manifest.h)")
        return 0

    work = os.environ.get("AMC_RUNTIME_WORK_DIR") or tempfile.mkdtemp(prefix="amc-runtime.")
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

    def write(path, text):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as handle:
            handle.write(text)
        return path

    try:
        # 1. Host artifact with one interface; the plugin will require it.
        host_dir = os.path.join(work, "host")
        write(
            os.path.join(host_dir, "host.hpp"),
            "#include <stdint.h>\n[[amc(expose)]]\ninline int32_t host_ping(int32_t x) { return x; }\n",
        )
        host_config = write(
            os.path.join(host_dir, "host.abic.toml"),
            "[package]\n"
            'name = "runtime_host"\n'
            'version = "1.5.0"\n'
            "\n"
            "[[expose]]\n"
            'output = "host.abix"\n'
            'language = "cpp"\n'
            'flags = ["-std=c++23"]\n'
            'files = ["host.hpp"]\n'
            "\n"
            "[[interface]]\n"
            'name = "IRenderBackend"\n'
            "version = 1\n"
            'methods = ["host_ping"]\n',
        )
        host_out = os.path.join(host_dir, "out")
        r = run([amc, "build", "-c", host_config, "-B", host_out], cwd=host_dir)
        host_abix = os.path.join(host_out, "host.abix")
        if not check(
            r.returncode == 0 and os.path.isfile(host_abix),
            "the host artifact declares IRenderBackend for the plugin requirement",
            output(r)[-800:],
        ):
            return 1

        # 2. Build the plugin twice: same ABI/signature, different implementation.
        def build_plugin(version: str, offset: int):
            directory = os.path.join(work, version)
            header = write(
                os.path.join(directory, "plugin.hpp"),
                "#include <stdint.h>\n"
                "struct [[amc(expose)]] PluginPoint { int32_t x; int32_t y; };\n"
                "[[amc(expose)]]\n"
                '[[abix(expose, name = "producer_add")]]\n'
                "inline int32_t add(int32_t a, int32_t b) { return a + b + %d; }\n"
                "[[amc(expose)]]\n"
                '[[abix(expose, name = "producer_point_sum")]]\n'
                "inline int32_t point_sum(PluginPoint p) { return p.x + p.y; }\n" % offset,
            )
            del header
            config = write(
                os.path.join(directory, "plugin.abic.toml"),
                "[package]\n"
                'name = "runtime_plugin"\n'
                'version = "1.0.0"\n'
                "\n"
                "[[expose]]\n"
                'output = "plugin.abix"\n'
                'language = "cpp"\n'
                'flags = ["-std=c++23"]\n'
                'files = ["plugin.hpp"]\n'
                "\n"
                "[plugin]\n"
                'tier = "t3"\n'
                'host = "%s"\n'
                "\n"
                "[[requires]]\n"
                'interface = "IRenderBackend"\n'
                'min = "1.0.0"\n'
                'max = "1.9.9"\n' % host_abix,
            )
            out = os.path.join(directory, "out")
            build = run([amc, "build", "-c", config, "-B", out], cwd=directory)
            abix = os.path.join(out, "plugin.abix")
            manifest_src = os.path.join(directory, "plugin_manifest.c")
            if build.returncode != 0 or not os.path.isfile(abix):
                return dict(ok=False, detail=output(build)[-800:])
            manifest = run(
                [
                    amc,
                    "plugin",
                    "manifest",
                    abix,
                    "-c",
                    config,
                    "--host",
                    host_abix,
                    "--output",
                    manifest_src,
                ],
                cwd=directory,
            )
            if manifest.returncode != 0 or not os.path.isfile(manifest_src):
                return dict(ok=False, detail=output(manifest)[-800:])
            bridge_src = os.path.join(directory, "generated", "abix", "bridge.cpp")
            if not os.path.isfile(bridge_src):
                return dict(ok=False, detail="missing generated/abix/bridge.cpp")
            bridge_obj = os.path.join(directory, "bridge.o")
            manifest_obj = os.path.join(directory, "plugin_manifest.o")
            lib = os.path.join(work, library_name("plugin_" + version))
            r1 = run([cxx, "-std=c++23", "-fPIC", "-I", directory, "-c", bridge_src, "-o", bridge_obj])
            r2 = run(
                [
                    cxx,
                    "-x",
                    "c",
                    "-std=c11",
                    "-fPIC",
                    "-I",
                    os.path.join(source_root, "packages", "macros", "include"),
                    "-I",
                    plugin_include,
                    "-c",
                    manifest_src,
                    "-o",
                    manifest_obj,
                ]
            )
            link_flags = ["-dynamiclib"] if IS_MACOS else ["-shared"]
            r3 = (
                run([cxx, *link_flags, bridge_obj, manifest_obj, "-o", lib])
                if r1.returncode == 0 and r2.returncode == 0
                else r1
            )
            ok = r1.returncode == 0 and r2.returncode == 0 and r3.returncode == 0 and os.path.isfile(lib)
            return dict(
                ok=ok,
                abix=abix,
                config=config,
                manifest=manifest_src,
                bridge=bridge_src,
                lib=lib,
                detail=(r1.stderr + r2.stderr + r3.stderr)[-1000:],
            )

        v1 = build_plugin("v1", 0)
        v2 = build_plugin("v2", 100)
        if not check(
            v1.get("ok", False),
            "the plugin manifest compiles as C11 with the generated bridge into a shared library",
            str(v1.get("detail", "")),
        ):
            return 1
        if not check(
            v2.get("ok", False), "the second plugin build (same ABI, new code) links", str(v2.get("detail", ""))
        ):
            return 1
        manifest_text = open(v1["manifest"], encoding="utf-8").read()
        check(
            "ABIX_DEFINE_PLUGIN_QUERY(&manifest)" in manifest_text
            and "amc_plugin_metadata_region" in manifest_text
            and "__abix_metadata" in manifest_text
            and ".abix.metadata" in manifest_text
            and "0x41,0x42,0x49,0x58" in manifest_text,
            "the emitted plugin manifest defines abix_plugin_query and embeds the ABIX Metadata Region",
        )

        # 3. Query the artifact so the runtime consumer knows the hashes.
        r = run([amc, "query", v1["abix"], "--function", "producer_add", "--format", "json"])
        try:
            add_match = json.loads(r.stdout)["matches"][0]
            signature = signature_parts(add_match["signature"])
        except Exception as exc:
            check(False, "amc query reports producer_add for the plugin artifact", str(exc) + " :: " + output(r)[-400:])
            return 1
        r = run([amc, "query", v1["abix"], "--type", "PluginPoint", "--format", "json"])
        try:
            point_hi, point_lo = signature_parts(json.loads(r.stdout)["matches"][0]["id"])
        except Exception as exc:
            check(False, "amc query reports PluginPoint for the plugin artifact", str(exc) + " :: " + output(r)[-400:])
            return 1

        # 4. Runtime consumer: open through ABIX loader, lookup/fail, hot reload.
        lib_active = os.path.join(work, library_name("plugin"))
        broken_path = os.path.join(work, "broken.bin")
        write(broken_path, "not a shared library and not a metadata region\n")
        shutil.copy2(v1["lib"], lib_active)
        sig_hi, sig_lo = signature
        runtime_source = write(
            os.path.join(work, "runtime_consumer.cpp"),
            "#include <cstdint>\n"
            "#include <cstdio>\n"
            "#include <cstring>\n"
            '#include "SKL/AMC/Metadata/CAPI.h"\n'
            "\n"
            "struct abix_semver_mirror { uint32_t major, minor, patch, reserved; };\n"
            "struct abix_plugin_manifest_mirror {\n"
            "    uint32_t manifest_version, flags;\n"
            "    const char *name;\n"
            "    abix_semver_mirror version;\n"
            "    const void *dependencies;\n"
            "    uint32_t dependency_count, capability_count;\n"
            "    const void *capabilities;\n"
            "    const void *extensions;\n"
            "    uint32_t extension_count, reserved;\n"
            "};\n"
            "using query_fn = const abix_plugin_manifest_mirror *(*)();\n"
            "using add_fn = int32_t (*)(int32_t, int32_t);\n"
            "\n"
            "static bool replace_with(const char *source, const char *target) {\n"
            '    std::FILE *in = std::fopen(source, "rb");\n'
            "    if (!in) return false;\n"
            "    char tmp[4096];\n"
            '    std::snprintf(tmp, sizeof(tmp), "%%s.next", target);\n'
            '    std::FILE *out = std::fopen(tmp, "wb");\n'
            "    if (!out) { std::fclose(in); return false; }\n"
            "    char buffer[8192]; size_t n; bool ok = true;\n"
            "    while ((n = std::fread(buffer, 1, sizeof(buffer), in)) > 0)\n"
            "        if (std::fwrite(buffer, 1, n, out) != n) { ok = false; break; }\n"
            "    if (std::ferror(in)) ok = false;\n"
            "    std::fclose(in);\n"
            "    if (std::fclose(out) != 0) ok = false;\n"
            "    if (!ok) return false;\n"
            "    return std::rename(tmp, target) == 0;\n"
            "}\n"
            "\n"
            "int main(int argc, char **argv) {\n"
            "    if (argc != 4) return 2;\n"
            "    const char *lib_path = argv[1];\n"
            "    const char *next_path = argv[2];\n"
            "    const char *broken_path = argv[3];\n"
            "    const amc_metadata_hash128 signature{0x%016XULL, 0x%016XULL};\n"
            "    const amc_metadata_hash128 point_id{0x%016XULL, 0x%016XULL};\n"
            "    const amc_metadata_hash128 wrong_signature{0x%016XULL, 0x%016XULL};\n"
            "    amc_metadata_options options{};\n"
            "    options.struct_size = sizeof(options);\n"
            "    options.abi_version = AMC_METADATA_API_VERSION;\n"
            "    amc_metadata_options bad_options = options;\n"
            "    bad_options.abi_version = AMC_METADATA_API_VERSION + 1;\n"
            "\n"
            "    amc_library *library = nullptr;\n"
            "    if (amc_library_open(lib_path, &bad_options, &library) != AMC_METADATA_ABI_VERSION_MISMATCH)\n"
            "        return 10;\n"
            "    if (amc_library_open(lib_path, &options, &library) != AMC_METADATA_OK || !library) return 11;\n"
            "    amc_metadata *md = amc_library_metadata(library);\n"
            "    if (!md) return 12;\n"
            "    amc_metadata_type type_view{};\n"
            "    if (amc_metadata_lookup_type(md, point_id, &type_view) != AMC_METADATA_OK\n"
            '        || !type_view.name || std::strcmp(type_view.name, "PluginPoint") != 0\n'
            "        || type_view.size != 8 || type_view.align != 4 || type_view.field_count != 2) return 13;\n"
            '    if (amc_metadata_lookup_type_by_name(md, "PluginPoint", &type_view) != AMC_METADATA_OK\n'
            "        || type_view.type_id.lo != point_id.lo || type_view.type_id.hi != point_id.hi) return 14;\n"
            "    if (amc_metadata_verify_type(md, point_id, 8, 4, nullptr) != AMC_METADATA_OK) return 15;\n"
            "    if (amc_metadata_verify_type(md, point_id, 16, 4, &type_view) != AMC_METADATA_LAYOUT_MISMATCH\n"
            "        || type_view.size != 8) return 16;\n"
            "    amc_metadata_export export_view{};\n"
            '    if (amc_metadata_lookup_export(md, wrong_signature, "producer_add", &export_view)\n'
            "            != AMC_METADATA_NOT_FOUND) return 17;\n"
            '    if (amc_metadata_lookup_export(md, signature, "producer_missing", &export_view)\n'
            "            != AMC_METADATA_NOT_FOUND) return 18;\n"
            "    void *fn = nullptr;\n"
            '    if (amc_library_lookup_export(library, signature, "producer_add", &export_view, &fn)\n'
            "            != AMC_METADATA_OK || !fn) return 19;\n"
            "    if (reinterpret_cast<add_fn>(fn)(1, 2) != 3) return 20;\n"
            "    void *missing = reinterpret_cast<void *>(1);\n"
            '    if (amc_library_lookup_export(library, signature, "producer_missing", &export_view, &missing)\n'
            "            != AMC_METADATA_NOT_FOUND || missing != nullptr) return 21;\n"
            "    void *raw = nullptr;\n"
            '    if (amc_library_resolve_symbol(library, "no_such_symbol", &raw) != AMC_METADATA_NOT_FOUND\n'
            "        || raw != nullptr) return 22;\n"
            "    void *query_symbol = nullptr;\n"
            '    if (amc_library_resolve_symbol(library, "abix_plugin_query", &query_symbol) != AMC_METADATA_OK\n'
            "        || !query_symbol) return 23;\n"
            "    {\n"
            "        const abix_plugin_manifest_mirror *manifest =\n"
            "            reinterpret_cast<query_fn>(query_symbol)();\n"
            '        if (!manifest || !manifest->name || std::strcmp(manifest->name, "runtime_plugin") != 0\n'
            "            || manifest->version.major != 1 || manifest->version.minor != 0\n"
            "            || manifest->version.patch != 0 || manifest->dependency_count != 1) return 24;\n"
            "    }\n"
            "\n"
            "    /* Hot reload: replace with a new inode, reload, observe new code. */\n"
            "    if (!replace_with(next_path, lib_path)) return 25;\n"
            "    if (amc_library_reload(library) != AMC_METADATA_OK) return 26;\n"
            "    fn = nullptr;\n"
            '    if (amc_library_lookup_export(library, signature, "producer_add", &export_view, &fn)\n'
            "            != AMC_METADATA_OK || !fn) return 27;\n"
            "    if (reinterpret_cast<add_fn>(fn)(1, 2) != 103) return 28;\n"
            "    md = amc_library_metadata(library);\n"
            "    if (!md || amc_metadata_lookup_type(md, point_id, &type_view) != AMC_METADATA_OK\n"
            "        || type_view.size != 8) return 29;\n"
            "    query_symbol = nullptr;\n"
            '    if (amc_library_resolve_symbol(library, "abix_plugin_query", &query_symbol) != AMC_METADATA_OK\n'
            "        || !query_symbol) return 30;\n"
            "\n"
            "    /* Failed reload: corrupt image must be rejected and keep the v2 image. */\n"
            "    if (!replace_with(broken_path, lib_path)) return 31;\n"
            "    if (amc_library_reload(library) == AMC_METADATA_OK) return 32;\n"
            "    fn = nullptr;\n"
            '    if (amc_library_lookup_export(library, signature, "producer_add", &export_view, &fn)\n'
            "            != AMC_METADATA_OK || !fn) return 33;\n"
            "    if (reinterpret_cast<add_fn>(fn)(1, 2) != 103) return 34;\n"
            "    md = amc_library_metadata(library);\n"
            "    if (!md || amc_metadata_verify_type(md, point_id, 8, 4, nullptr) != AMC_METADATA_OK) return 35;\n"
            "    amc_library_close(library);\n"
            '    std::printf("runtime plugin ok\\n");\n'
            "    return 0;\n"
            "}\n" % (sig_lo, sig_hi, point_lo, point_hi, sig_hi ^ 1, sig_lo),
        )
        runtime_exe = os.path.join(work, exe_name("runtime_consumer"))
        link_flags = ["-ldl"] if sys.platform.startswith("linux") else []
        rpath_flags = ["-Wl,-rpath," + build_bin]
        if sys.platform.startswith("linux"):
            rpath_flags += ["-Wl,-rpath-link," + build_bin]
        r = run(
            [
                cxx,
                "-std=c++17",
                runtime_source,
                "-I",
                os.path.join(source_root, "packages", "metadata-capi", "include"),
                "-L",
                build_bin,
                "-lmetadata_capi",
                *rpath_flags,
                *link_flags,
                "-o",
                runtime_exe,
            ]
        )
        if not check(r.returncode == 0, "the runtime consumer compiles against the metadata C ABI", output(r)[-800:]):
            return 1
        r = run(
            [runtime_exe, lib_active, v2["lib"], broken_path],
            env=runtime_env(work, [build_bin]),
        )
        code = r.returncode
        if not check(
            code == 0 and "runtime plugin ok" in output(r),
            "ABIX loader + metadata lookup, plugin manifest and hot reload work end to end",
            output(r)[-600:] + " (exit %d)" % code,
        ):
            if code == 28:
                print("  [INFO] reload succeeded but the native symbol still resolves to the old image")
        # 5. The `.abix` artifact itself has no plugin metadata table dependency:
        # the published manifest carries it, and amc metadata still reads it.
        r = run([amc, "metadata", "--from-elf", v1["lib"], "--format", "json"])
        try:
            region_metadata = json.loads(r.stdout)
        except Exception:
            region_metadata = {}
        check(
            r.returncode == 0
            and region_metadata.get("counts", {}).get("functions", 0) > 0
            and region_metadata.get("counts", {}).get("types", 0) > 0,
            "amc metadata can still read a region carrying only the embedded plugin metadata",
            output(r)[-500:],
        )
    finally:
        if keep:
            print("  [KEEP] retained artifacts: " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)

    print("=== runtime: %d passed, %d failed ===" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
