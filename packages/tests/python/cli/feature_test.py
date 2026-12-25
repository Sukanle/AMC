#!/usr/bin/env python3
"""AMC feature-set test: parsing, IR generation, native binding, IR reuse and
front/back separation.

Usage:
    feature_test.py <amc_bin_dir> [source_root]

Unlike the interop suites this does not require an installed Rust/Zig native
toolchain: the frontends (`amc-cpp`, `amc-rust`) parse their language directly
and every backend projects the same `.abix`. It is cross-platform and also runs
on Windows (where it uses `amc.exe`).

Aspects:
    A. front/back separation  - language providers, --describe-language, IPC
    B. code parsing           - amc build (C++ and Rust frontends) -> .abix
    C. IR generation          - validate / inspect / query / dump the artifact
    D. native language binding- generate cpp/zig/rust/lua; compile the C++ one
    E. IR reuse               - one artifact drives every backend
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from buildenv import (  # noqa: E402
    abix_libraries,
    abix_objects,
    compiler_env,
    module_flags,
    workspace_flags,
    workspace_ldflags,
)

# `--keep-artifacts`, or KEEP_ARTIFACTS=1 in the environment (set by the CMake
# option SKL_ABIX_KEEP_TEST_ARTIFACTS), retains the temporary working directory
# instead of deleting it at the end of the run.
if "--keep-artifacts" in sys.argv:
    os.environ["KEEP_ARTIFACTS"] = "1"
KEEP_ARTIFACTS = os.environ.get("KEEP_ARTIFACTS", "") == "1"


def exe_name(base: str) -> str:
    return base + ".exe" if sys.platform == "win32" else base


class Report:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.skipped = 0
        self.errors: list[str] = []

    def ok(self, msg: str) -> None:
        self.passed += 1
        print(f"  [PASS] {msg}")

    def fail(self, msg: str, detail: str = "") -> None:
        self.failed += 1
        self.errors.append(msg)
        print(f"  [FAIL] {msg}")
        if detail:
            print(f"         {detail.strip()[:400]}")

    def skip(self, msg: str) -> None:
        self.skipped += 1
        print(f"  [SKIP] {msg}")


def main() -> int:
    argv = [arg for arg in sys.argv[1:] if arg != "--keep-artifacts"]
    if not argv:
        print("usage: feature_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2

    bin_dir = Path(argv[0]).resolve()
    source_root = Path(argv[1]).resolve() if len(argv) > 1 else bin_dir.parent.parent
    fixtures = source_root / "packages" / "tests" / "python" / "fixtures"
    if not fixtures.is_dir():
        fixtures = source_root / "AMC" / "packages" / "tests" / "python" / "fixtures"
    fixture_configs = {
        "amc_test": fixtures / "cpp" / "basics" / "amc_test.abic.toml",
        "rust_demo": fixtures / "rust" / "demo" / "rust_demo.abic.toml",
        "templates": fixtures / "cpp" / "templates" / "templates.abic.toml",
        "inheritance": fixtures / "cpp" / "templates" / "inheritance.abic.toml",
    }
    amc = bin_dir / exe_name("amc")

    def bin_path(name: str) -> str:
        return str(bin_dir / exe_name(name))

    def run(args, **kwargs):
        return subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", **kwargs)

    report = Report()
    if not amc.is_file():
        print(f"amc not found at {amc}", file=sys.stderr)
        return 2

    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("c++")
    zig = shutil.which("zig")
    rustc = shutil.which("rustc")
    work = Path(tempfile.mkdtemp(prefix="amc-feature."))

    try:
        # --- A. front/back separation ------------------------------------
        langs = run([str(amc), "--list-languages"])
        advertised = langs.stdout.split() if langs.returncode == 0 else []
        if all(lang in advertised for lang in ("cpp", "rust", "zig", "lua")):
            report.ok(f"amc --list-languages advertises the providers ({', '.join(advertised)})")
        else:
            report.fail("amc --list-languages advertises cpp/rust/zig/lua", langs.stderr)

        for lang, needs_frontend in (("cpp", True), ("rust", True), ("zig", False)):
            desc = run([str(amc), "--describe-language", lang])
            text = desc.stdout
            if desc.returncode != 0 or "protocol=jsonl-v1" not in text:
                report.fail(f"amc --describe-language {lang} shows the JSONL protocol", desc.stderr)
                continue
            if needs_frontend and "frontend" not in text:
                report.fail(f"amc --describe-language {lang} advertises a frontend")
            elif not needs_frontend and "backend" not in text:
                report.fail(f"amc --describe-language {lang} advertises a backend")
            else:
                report.ok(f"amc --describe-language {lang}: {text.strip()}")

        ipc_input = '{"type":"INIT","protocol":1}\n{"type":"QUERY_CAPABILITIES"}\n{"type":"DONE"}\n'
        for provider in ("amc-cpp", "amc-rust"):
            proc = run([bin_path(provider), "--ipc"], input=ipc_input)
            if '"type":"READY"' in proc.stdout and '"type":"CAPABILITIES"' in proc.stdout:
                report.ok(f"{provider} --ipc handshake: READY + CAPABILITIES")
            else:
                report.fail(f"{provider} --ipc handshake", proc.stdout + proc.stderr)

        # The manifest, not a hard-coded table, is the discovery source.
        manifest = work / "providers.toml"
        manifest.write_text(
            "version = 1\n\n"
            "[[provider]]\n"
            'language = "demo"\n'
            'roles = ["backend"]\n'
            'protocol = "direct"\n'
            'contract = "demo"\n',
            encoding="utf-8",
        )
        manifest_env = dict(os.environ)
        manifest_env["AMC_PROVIDERS_FILE"] = str(manifest)
        listed = run([str(amc), "--list-languages"], env=manifest_env)
        if listed.returncode == 0 and listed.stdout.split() == ["demo"]:
            report.ok("amc --list-languages follows AMC_PROVIDERS_FILE")
        else:
            report.fail("amc --list-languages follows AMC_PROVIDERS_FILE", listed.stdout + listed.stderr)
        described = run([str(amc), "--describe-language", "demo"], env=manifest_env)
        if described.returncode == 0 and "demo backend protocol=direct contract=demo" in described.stdout:
            report.ok("amc --describe-language follows AMC_PROVIDERS_FILE")
        else:
            report.fail("amc --describe-language follows AMC_PROVIDERS_FILE", described.stdout + described.stderr)
        unknown = run([str(amc), "--describe-language", "missing"], env=manifest_env)
        if unknown.returncode != 0 and "one of: demo" in unknown.stderr:
            report.ok("amc --describe-language reports the manifest languages on an unknown language")
        else:
            report.fail("amc --describe-language unknown-language diagnostic", unknown.stderr)

        # New envelope: schema + id + object protocol; legacy INIT above stays
        # valid, and the previous abix.plugin/1 schema is accepted for one version.
        new_ipc = (
            '{"schema":"amc.provider/1","id":1,"type":"HELLO","protocol":{"major":1,"minor":0}}\n'
            '{"schema":"amc.provider/1","id":2,"type":"QUERY_CAPABILITIES"}\n'
            '{"schema":"amc.provider/1","id":3,"type":"DESCRIBE"}\n'
            '{"schema":"amc.provider/1","id":4,"type":"DONE"}\n'
        )
        proc = run([bin_path("amc-cpp"), "--ipc"], input=new_ipc)
        if all(
            token in proc.stdout
            for token in (
                '"schema":"amc.provider/1"',
                '"id":1,"type":"READY"',
                '"protocol":{"major":1',
                '"type":"CAPABILITIES"',
                '"type":"DESCRIBE_RESULT"',
            )
        ):
            report.ok("amc-cpp --ipc speaks the amc.provider/1 envelope")
        else:
            report.fail("amc-cpp --ipc speaks the amc.provider/1 envelope", proc.stdout + proc.stderr)

        legacy_ipc = (
            '{"schema":"abix.plugin/1","id":1,"type":"HELLO","protocol":{"major":1,"minor":0}}\n'
            '{"schema":"abix.plugin/1","id":2,"type":"DONE"}\n'
        )
        proc = run([bin_path("amc-cpp"), "--ipc"], input=legacy_ipc)
        if proc.returncode == 0 and '"schema":"amc.provider/1"' in proc.stdout and '"type":"READY"' in proc.stdout:
            report.ok("amc-cpp --ipc still accepts the legacy abix.plugin/1 envelope")
        else:
            report.fail("amc-cpp --ipc still accepts the legacy abix.plugin/1 envelope", proc.stdout + proc.stderr)

        proc = run(
            [bin_path("amc-cpp"), "--ipc"],
            input='{"schema":"amc.provider/1","id":1,"type":"HELLO","protocol":{"major":2,"minor":0}}\n',
        )
        if proc.returncode != 0 and '"code":"PLUGIN-PROTOCOL-MISMATCH"' in proc.stdout:
            report.ok("amc-cpp --ipc rejects an unsupported protocol major")
        else:
            report.fail("amc-cpp --ipc rejects an unsupported protocol major", proc.stdout + proc.stderr)

        cancel_ipc = (
            '{"schema":"amc.provider/1","id":1,"type":"HELLO","protocol":{"major":1,"minor":0}}\n'
            '{"schema":"amc.provider/1","id":2,"type":"CANCEL","target":9}\n'
            '{"schema":"amc.provider/1","id":3,"type":"DONE"}\n'
        )
        proc = run([bin_path("amc-cpp"), "--ipc"], input=cancel_ipc)
        if '"type":"CANCELLED"' in proc.stdout and '"target":9' in proc.stdout:
            report.ok("amc-cpp --ipc acknowledges CANCEL when idle")
        else:
            report.fail("amc-cpp --ipc acknowledges CANCEL when idle", proc.stdout + proc.stderr)

        bad_project = (
            '{"schema":"amc.provider/1","id":1,"type":"HELLO","protocol":{"major":1,"minor":0}}\n'
            '{"schema":"amc.provider/1","id":2,"type":"PROJECT","input":"/missing/demo.abix","output":"/tmp/demo"}\n'
            '{"schema":"amc.provider/1","id":3,"type":"DONE"}\n'
        )
        proc = run([bin_path("amc-rust"), "--ipc"], input=bad_project)
        if '"code":"PLUGIN-CAPABILITY-FAILED"' in proc.stdout and '"diagnostics"' in proc.stdout:
            report.ok("amc-rust --ipc reports capability diagnostics")
        else:
            report.fail("amc-rust --ipc reports capability diagnostics", proc.stdout + proc.stderr)

        # --- B. code parsing -> .abix ------------------------------------
        artifacts: dict[str, Path] = {}
        for name in ("amc_test", "rust_demo", "templates", "inheritance"):
            out = work / name
            built = run([str(amc), "build", "-c", str(fixture_configs[name]), "-B", str(out)])
            found = next(iter(out.rglob("*.abix")), None)
            if built.returncode == 0 and found is not None:
                artifacts[name] = found
                report.ok(f"{name}: frontend parsed the source into {found.name}")
            else:
                report.fail(f"{name}: amc build produced a .abix", built.stderr + built.stdout)

        # M4.2: the semantic sidecar carries the direct ABI links, and the
        # lowered contract is written next to every exported artifact.
        for name, artifact in artifacts.items():
            lowering_path = Path(str(artifact) + ".lowering")
            semantic_path = Path(str(artifact) + ".semantic")
            if not lowering_path.is_file():
                report.fail(f"{name}: lowering sidecar is written", str(lowering_path))
                continue
            if not semantic_path.is_file():
                report.fail(f"{name}: semantic sidecar is written", str(semantic_path))
                continue
            try:
                lowering = json.loads(lowering_path.read_text(encoding="utf-8"))
                semantic = json.loads(semantic_path.read_text(encoding="utf-8"))
            except json.JSONDecodeError as error:
                report.fail(f"{name}: M4 sidecars are valid JSON", str(error))
                continue
            linked_types = [item for item in semantic.get("types", []) if item.get("abi_type")]
            linked_functions = [item for item in semantic.get("functions", []) if item.get("abi_signature")]
            rejected = [item for item in lowering.get("types", []) if item.get("status") == "rejected"] + [
                item for item in lowering.get("functions", []) if item.get("status") == "rejected"
            ]
            if lowering.get("schema") == "amc.lowering/1" and not rejected:
                report.ok(f"{name}: lowering sidecar has no rejected exported entity")
            else:
                report.fail(f"{name}: lowering sidecar has no rejected exported entity", str(rejected[:3]))
            if linked_types:
                report.ok(f"{name}: semantic types carry abi_type links")
            else:
                report.fail(f"{name}: semantic types carry abi_type links")
            if not semantic.get("functions"):
                report.ok(f"{name}: no semantic functions to link")
            elif linked_functions:
                report.ok(f"{name}: semantic functions carry abi_signature links")
            else:
                report.fail(f"{name}: semantic functions carry abi_signature links")

        # A lowering sidecar from a different build must fail generation
        # explicitly rather than silently projecting stale entities.
        mismatch_source = artifacts.get("templates")
        if mismatch_source is not None:
            stale_abix = work / "stale_lowering.abix"
            shutil.copyfile(mismatch_source, stale_abix)
            stale_lowering = Path(str(mismatch_source) + ".lowering")
            if stale_lowering.is_file():
                lowered = json.loads(stale_lowering.read_text(encoding="utf-8"))
                if lowered.get("types"):
                    lowered["types"][0]["abi"] = "0" * 32
                    lowered["types"][0]["status"] = "lowered"
                    Path(str(stale_abix) + ".lowering").write_text(json.dumps(lowered, indent=2), encoding="utf-8")
                    stale = run([str(amc), "generate", str(stale_abix), "-l", "rust", "-o", str(work / "stale_gen")])
                    stale_output = stale.stdout + stale.stderr
                    if stale.returncode != 0 and "lowering sidecar references" in stale_output:
                        report.ok("a stale lowering sidecar is rejected at generation")
                    else:
                        report.fail("a stale lowering sidecar is rejected at generation", stale_output)
                else:
                    report.skip("a stale lowering sidecar is rejected at generation")
            else:
                report.skip("a stale lowering sidecar is rejected at generation")

        # The v2 error contract requires a domain; a v1 declaration (no domain)
        # must be rejected instead of being read with an implicit contract.
        legacy_config = work / "legacy_error.abic.toml"
        legacy_text = fixture_configs["amc_test"].read_text(encoding="utf-8")
        legacy_text = legacy_text.replace(
            'files = ["amc_test_types.hpp"]',
            f'files = ["{(fixtures / "cpp" / "basics" / "amc_test_types.hpp").as_posix()}"]',
        )
        legacy_text += '\n[[error]]\nfunction = "amc_test_compute"\nsuccess = 0\n'
        legacy_config.write_text(legacy_text, encoding="utf-8")
        legacy = run([str(amc), "build", "-c", str(legacy_config), "-B", str(work / "legacy_error")])
        legacy_output = legacy.stdout + legacy.stderr
        if legacy.returncode != 0 and "domain" in legacy_output:
            report.ok("[[error]] without a domain (v1) is rejected")
        else:
            report.fail("[[error]] without a domain (v1) is rejected", legacy_output)

        bad_condition_config = work / "bad_condition.abic.toml"
        bad_condition_text = (
            legacy_text.replace("legacy_error.abix", "bad_condition.abix")
            + 'domain = "0x1003000000000001"\ncondition = "definitely_not_a_condition"\n'
        )
        bad_condition_config.write_text(bad_condition_text, encoding="utf-8")
        bad_condition = run([str(amc), "build", "-c", str(bad_condition_config), "-B", str(work / "bad_condition")])
        bad_condition_output = bad_condition.stdout + bad_condition.stderr
        if bad_condition.returncode != 0 and "GenericCondition" in bad_condition_output:
            report.ok("[[error]] with an unknown condition is rejected")
        else:
            report.fail("[[error]] with an unknown condition is rejected", bad_condition_output)

        unknown_set_config = work / "unknown_error_set.abic.toml"
        unknown_set_text = (
            legacy_text.replace("legacy_error.abix", "unknown_error_set.abix")
            + 'domain = "0x1003000000000001"\nerror_set = "MissingSet"\n'
        )
        unknown_set_config.write_text(unknown_set_text, encoding="utf-8")
        unknown_set = run([str(amc), "build", "-c", str(unknown_set_config), "-B", str(work / "unknown_error_set")])
        unknown_set_output = unknown_set.stdout + unknown_set.stderr
        if unknown_set.returncode != 0 and "unknown error set" in unknown_set_output:
            report.ok("[[error]] with an unknown error set is rejected")
        else:
            report.fail("[[error]] with an unknown error set is rejected", unknown_set_output)

        mismatch_config = work / "error_set_domain_mismatch.abic.toml"
        mismatch_text = (
            '[package]\nname = "mismatch"\nversion = "1.0"\n'
            '[[expose]]\nlanguage = "cpp"\nflags = ["-std=c++17"]\n'
            'output = "build/mismatch.abix"\n'
            f'files = ["{(fixtures / "cpp" / "basics" / "amc_test_types.hpp").as_posix()}"]\n'
            'symbols = ["amc_test_compute"]\n'
            '[[error-set]]\nname = "DemoErrors"\ndomain = "0x1003000000000002"\n'
            '[[error]]\nfunction = "amc_test_compute"\n'
            'domain = "0x1003000000000001"\nerror_set = "DemoErrors"\nsuccess = 0\n'
        )
        mismatch_config.write_text(mismatch_text, encoding="utf-8")
        mismatch = run([str(amc), "build", "-c", str(mismatch_config), "-B", str(work / "error_set_domain_mismatch")])
        mismatch_output = mismatch.stdout + mismatch.stderr
        if mismatch.returncode != 0 and "does not match error set" in mismatch_output:
            report.ok("[[error]] domain must match its error set")
        else:
            report.fail("[[error]] domain must match its error set", mismatch_output)

        template_artifact = artifacts.get("templates")
        if template_artifact is not None:
            semantic_path = Path(str(template_artifact) + ".semantic")
            if semantic_path.is_file():
                try:
                    semantic = json.loads(semantic_path.read_text(encoding="utf-8"))
                except json.JSONDecodeError as error:
                    report.fail("template semantic sidecar is valid JSON", str(error))
                else:
                    template_names = {item.get("name") for item in semantic.get("templates", [])}
                    instances = semantic.get("instances", [])
                    constrained = any(
                        parameter.get("constraint")
                        for declaration in semantic.get("templates", [])
                        if declaration.get("name") == "multiply"
                        for parameter in declaration.get("parameters", [])
                    )
                    if {"Box", "add", "multiply"} <= template_names:
                        report.ok("template declarations are recorded (Box/add/multiply)")
                    else:
                        report.fail("template declarations are recorded (Box/add/multiply)", str(template_names))
                    if len(instances) >= 6:
                        report.ok("template instances are recorded")
                    else:
                        report.fail("template instances are recorded", f"count={len(instances)}")
                    if constrained:
                        report.ok("Concepts constraint metadata is recorded")
                    else:
                        report.fail("Concepts constraint metadata is recorded")
                    if any(item.get("explicit_specialization") for item in instances):
                        report.ok("explicit specialization is recorded")
                    else:
                        report.fail("explicit specialization is recorded")
            else:
                report.fail("template semantic sidecar is written", str(semantic_path))

        inheritance_artifact = artifacts.get("inheritance")
        if inheritance_artifact is not None:
            context = run([str(amc), "context", str(inheritance_artifact), "--format", "json"])
            if context.returncode == 0:
                try:
                    context_data = json.loads(context.stdout)
                except json.JSONDecodeError as error:
                    report.fail("inheritance context is valid JSON", str(error))
                else:
                    derived = next(
                        (item for item in context_data.get("types", []) if item.get("name") == "Derived"),
                        None,
                    )
                    base_offsets = []
                    if derived is not None:
                        base_offsets = [
                            field.get("offset")
                            for field in context_data.get("fields", [])
                            if field.get("owner") == derived.get("id") and field.get("name") == "BaseB"
                        ]
                    if base_offsets and base_offsets[0] > 0:
                        report.ok("base-class subobject offsets are recorded")
                    else:
                        report.fail("base-class subobject offsets are recorded", str(base_offsets))
            else:
                report.fail("inheritance context is readable", context.stderr)

        overload_config = work / "overloads.abic.toml"
        overload_header = (fixtures / "cpp" / "templates" / "overloads.hpp").as_posix()
        overload_config.write_text(
            '[package]\nname = "overloads"\nversion = "1.0"\n'
            '[[expose]]\nlanguage = "cpp"\nflags = ["-std=c++17"]\n'
            'output = "build/overloads.abix"\n'
            f'files = ["{overload_header}"]\nsymbols = ["Overloaded"]\n'
            '[thunks]\noutput = "overload_thunks.cpp"\n'
            '[[bring]]\ntype = "Overloaded"\nmethods = ["pick"]\nconstructor = []\n',
            encoding="utf-8",
        )
        overload_build = run([str(amc), "build", "-c", str(overload_config), "-B", str(work / "overloads")])
        overload_thunks = work / "overload_thunks.cpp"
        overload_text = overload_thunks.read_text(encoding="utf-8") if overload_thunks.is_file() else ""
        overload_symbols = set(re.findall(r"abix_Overloaded_pick_[0-9a-f]+", overload_text))
        if overload_build.returncode == 0 and len(overload_symbols) >= 2:
            report.ok("overloaded exposed methods get distinct thunk symbols")
        else:
            report.fail(
                "overloaded exposed methods get distinct thunk symbols",
                overload_build.stderr + overload_build.stdout + "\n" + overload_text[:800],
            )

        # --- C. IR generation / inspection -------------------------------
        cxx_artifact = artifacts.get("amc_test")
        if cxx_artifact is not None:
            valid = run([str(amc), "validate", str(cxx_artifact)])
            if valid.returncode == 0:
                report.ok("amc validate accepts the C++ artifact")
            else:
                report.fail("amc validate accepts the C++ artifact", valid.stderr)

            inspect = run([str(amc), "inspect", str(cxx_artifact)])
            if inspect.returncode == 0 and "type" in inspect.stdout.lower():
                report.ok("amc inspect reads the IR")
            else:
                report.fail("amc inspect reads the IR", inspect.stdout + inspect.stderr)

            query = run([str(amc), "query", str(cxx_artifact), "--type", "AmcTestFoo", "--layout"])
            if query.returncode == 0:
                report.ok("amc query resolves a type from the IR")
            else:
                report.fail("amc query resolves a type from the IR", query.stderr)

            context = run([str(amc), "context", str(cxx_artifact), "--format", "json"])
            if context.returncode == 0 and '{"' in context.stdout:
                report.ok("amc context renders the IR as JSON")
            else:
                report.fail("amc context renders the IR as JSON", context.stdout + context.stderr)

        # --- D. native language binding ----------------------------------
        generated: dict[str, Path] = {}
        if cxx_artifact is not None:
            expected = {
                "cpp": "amc_generated.hpp",
                "zig": "amc_generated.zig",
                "rust": "amc_generated.rs",
                "lua": "amc_lua_contract.hpp",
            }
            for lang, filename in expected.items():
                out = work / f"gen-{lang}"
                gen = run([str(amc), "generate", str(cxx_artifact), "-l", lang, "-o", str(out)])
                produced = next(iter(out.rglob(filename)), None)
                if gen.returncode == 0 and produced is not None:
                    generated[lang] = produced
                    report.ok(f"amc generate -l {lang} produced {filename}")
                else:
                    report.fail(f"amc generate -l {lang} produced {filename}", gen.stderr)

            # The same artifact also projects to a LuaJIT binding module that
            # a consumer `dofile`s instead of writing ffi.cdef by hand.
            ffi_out = work / "gen-lua-ffi"
            ffi_gen = run([str(amc), "generate", str(cxx_artifact), "-l", "lua", "--lua-ffi", "-o", str(ffi_out)])
            ffi_file = ffi_out / "amc_lua_ffi.lua"
            if ffi_gen.returncode == 0 and ffi_file.is_file():
                report.ok("amc generate -l lua --lua-ffi produced amc_lua_ffi.lua")
                luajit = shutil.which("luajit")
                if not luajit:
                    report.skip("the generated LuaJIT binding parses (no luajit)")
                else:
                    parsed = run([luajit, "-e", f"assert(loadfile([[{ffi_file.as_posix()}]]))"])
                    if parsed.returncode == 0:
                        report.ok("the generated LuaJIT binding parses")
                    else:
                        report.fail("the generated LuaJIT binding parses", parsed.stderr)
            else:
                report.fail("amc generate -l lua --lua-ffi produced amc_lua_ffi.lua", ffi_gen.stderr)

            # The C++ binding must be usable: compile a TU that includes it.
            header = generated.get("cpp")
            if header is None:
                report.skip("C++ binding compile check (no generated header)")
            elif not cxx:
                report.skip("C++ binding compile check (no C++ compiler)")
            else:
                src = work / "binding_check.cpp"
                src.write_text(
                    "// The projection's descriptors are ABIX module types.\n"
                    "import skl.abix.model;\n"
                    "import skl.abix.metadata;\n"
                    "import skl.abix.runtime;\n"
                    f'#include "{header.name}"\n'
                    "int main() { return 0; }\n",
                    encoding="utf-8",
                )
                abix_includes = os.environ.get("ABIX_INCLUDE_DIRS")
                if abix_includes:
                    include_flags = [f"-I{path}" for path in abix_includes.split(os.pathsep) if path]
                else:
                    include_flags = [f"-I{source_root}"] + workspace_flags()
                # The claim is that the projection compiles. Linking it needs
                # the ABIX module objects, which only a package graph can supply;
                # the mcpp-plugins `tests/amc-module-consumer` fixture covers
                # consuming the generated projection through mcpp.
                compile_result = run(
                    [
                        cxx,
                        "-std=c++23",
                        "-fsyntax-only",
                        *module_flags(),
                        f"-I{header.parent}",
                        *include_flags,
                        str(src),
                    ]
                )
                if compile_result.returncode == 0:
                    report.ok("the generated C++ binding compiles")
                else:
                    report.fail("the generated C++ binding compiles", compile_result.stderr)

            # The Rust binding must be valid Rust: compile the projection.
            rust_proj = generated.get("rust")
            if rust_proj is None:
                report.skip("Rust binding compile check (no generated projection)")
            elif not rustc:
                report.skip("Rust binding compile check (no rustc)")
            else:
                if "pub mod metadata" in rust_proj.read_text(encoding="utf-8"):
                    report.ok("the CodeIn Rust metadata reader is embedded")
                else:
                    report.fail("the CodeIn Rust metadata reader is embedded")
                compile_result = run(
                    [
                        rustc,
                        "--edition",
                        "2021",
                        "--crate-type",
                        "lib",
                        str(rust_proj),
                        "-o",
                        str(work / "amc_generated.rlib"),
                    ]
                )
                if compile_result.returncode == 0:
                    report.ok("the generated Rust binding compiles")
                else:
                    report.fail("the generated Rust binding compiles", compile_result.stderr)

        # --- E. IR reuse -------------------------------------------------
        if cxx_artifact is not None:
            if len(generated) == 4:
                report.ok("one .abix drives all four backends (cpp/zig/rust/lua)")
            else:
                report.fail(f"one .abix drives all four backends (got {sorted(generated)})")

        # --- F. P0 regressions: bitfields, opaque handles, CLI gates -----
        p0 = work / "p0"
        p0.mkdir()

        def build_case(name: str, header: str, symbols: list[str], ignored: list[str] | None = None) -> Path | None:
            case = p0 / name
            case.mkdir()
            (case / f"{name}.hpp").write_text(header, encoding="utf-8")
            config = case / f"{name}.abic.toml"
            ignore_toml = "".join(
                f'[[ignore]]\ndeclaration = "{declaration}"\nreason = "test fixture"\n'
                for declaration in (ignored or [])
            )
            config.write_text(
                f'[package]\nname = "{name}"\nversion = "1.0"\n'
                f'[[expose]]\nlanguage = "cpp"\nflags = ["-std=c++17"]\n'
                f'output = "{name}.abix"\n'
                f'files = ["{name}.hpp"]\nsymbols = {json.dumps(symbols)}\n'
                f"{ignore_toml}",
                encoding="utf-8",
            )
            built = run([str(amc), "build", "-c", str(config), "-B", str(case / "out")])
            artifact = case / "out" / f"{name}.abix"
            if built.returncode != 0 or not artifact.is_file():
                report.fail(f"P0 fixture {name} builds", built.stdout + built.stderr)
                return None
            return artifact

        bits = build_case(
            "p0_bits",
            "struct Bits { unsigned a : 1; unsigned b : 1; };\n"
            "struct __attribute__((packed)) PackedBits { unsigned long long a : 63; unsigned long long b : 2; };\n"
            "int use_bits(Bits *);\n"
            "int use_bits_value(Bits);\n"
            "int use_packed_bits(PackedBits);\n",
            ["Bits", "PackedBits", "use_bits", "use_bits_value", "use_packed_bits"],
            ignored=["PackedBits"],
        )
        if bits is not None:
            zig_out = p0 / "p0_bits_zig"
            rust_out = p0 / "p0_bits_rust"
            run([str(amc), "generate", str(bits), "-l", "zig", "-o", str(zig_out)])
            run([str(amc), "generate", str(bits), "-l", "rust", "-o", str(rust_out)])
            zig_text = (zig_out / "amc_generated.zig").read_text(encoding="utf-8")
            rust_text = (rust_out / "amc_generated.rs").read_text(encoding="utf-8")
            if "bytes: [4]u8 align(4)" in zig_text and "pub struct Bits([u8; 4])" in rust_text:
                report.ok("bitfields keep the native 4-byte layout (opaque blob)")
            else:
                report.fail("bitfields keep the native 4-byte layout (opaque blob)")
            context = run([str(amc), "context", str(bits), "--format", "json"])
            if context.returncode == 0:
                document = json.loads(context.stdout)
                functions = {item.get("name"): item for item in document.get("functions", [])}
                value_call = functions.get("use_bits_value", {}).get("call_abi")
                packed_call = functions.get("use_packed_bits", {}).get("call_abi")
                if isinstance(value_call, dict) and isinstance(packed_call, dict):
                    report.ok("by-value bitfields keep a call-ABI record, including packed eightbyte crossings")
                else:
                    report.fail(
                        "by-value bitfields keep a call-ABI record, including packed eightbyte crossings",
                        f"use_bits_value={value_call} use_packed_bits={packed_call}",
                    )
            else:
                report.fail("amc context reads the bitfield artifact", context.stderr[-400:])

        opaque = build_case(
            "p0_opaque",
            "struct Session;\nint session_open(Session **out);\nint session_get(const Session *s);\n",
            ["Session", "session_open", "session_get"],
        )
        if opaque is not None:
            zig_out = p0 / "p0_opaque_zig"
            cpp_out = p0 / "p0_opaque_cpp"
            run([str(amc), "generate", str(opaque), "-l", "zig", "-o", str(zig_out)])
            run([str(amc), "generate", str(opaque), "-l", "cpp", "-o", str(cpp_out)])
            zig_text = (zig_out / "amc_generated.zig").read_text(encoding="utf-8")
            check_text = (cpp_out / "amc_abi_check.hpp").read_text(encoding="utf-8")
            if "pub const Session = opaque {};" in zig_text and "sizeof(Session)" not in check_text:
                report.ok("opaque handles are not given a fake size in Zig/C++ checks")
            else:
                report.fail("opaque handles are not given a fake size in Zig/C++ checks")

        vector = build_case(
            "p0_vector",
            "typedef int v4si __attribute__((vector_size(16)));\nv4si vadd(v4si a, v4si b);\n",
            ["v4si", "vadd"],
        )
        if vector is not None:
            context = run([str(amc), "context", str(vector), "--format", "json"])
            if context.returncode == 0:
                document = json.loads(context.stdout)
                aliases = {item.get("name"): item for item in document.get("types", [])}
                alias = aliases.get("v4si", {})
                if alias.get("size") == 16 and alias.get("align") == 16:
                    report.ok("C++ vector typedef keeps its 16-byte ABI layout")
                else:
                    report.fail("C++ vector typedef keeps its 16-byte ABI layout", str(alias))
            else:
                report.fail("amc context reads the vector artifact", context.stderr[-400:])

            cpp_out = p0 / "p0_vector_cpp"
            generated = run([str(amc), "generate", str(vector), "-l", "cpp", "-o", str(cpp_out)])
            if generated.returncode == 0:
                check_text = (cpp_out / "amc_abi_check.hpp").read_text(encoding="utf-8")
                if "offsetof(v4si, underlying)" not in check_text and "sizeof(v4si)" in check_text:
                    report.ok("a typedef alias keeps size/alignment checks without offsetof on its synthetic field")
                else:
                    report.fail("a typedef alias keeps size/alignment checks without offsetof on its synthetic field")
            else:
                report.fail("the vector typedef C++ check generates", generated.stderr[-400:])

        thiscc = build_case(
            "p0_thiscc",
            "struct S { int v; int get() const; static int make(); };\n__attribute__((ms_abi)) int ms_fn(int x);\n",
            ["S", "get", "make", "ms_fn"],
        )
        if thiscc is not None:
            context = run([str(amc), "context", str(thiscc), "--format", "json"])
            if context.returncode == 0:
                document = json.loads(context.stdout)
                functions = {item.get("name"): item for item in document.get("functions", [])}
                get = functions.get("S::get", {})
                make = functions.get("S::make", {})
                ms = functions.get("ms_fn", {})
                if int(get.get("flags", 0)) & 2 and not (int(make.get("flags", 0)) & 2):
                    report.ok("non-static methods carry has_this and static methods do not")
                else:
                    report.fail(
                        "non-static methods carry has_this and static methods do not",
                        f"get={get.get('flags')} make={make.get('flags')}",
                    )
                call_abi = ms.get("call_abi") or {}
                if ms.get("calling_convention") == 7 and call_abi.get("target") == 1:
                    report.ok("ms_abi overrides the module call-ABI target")
                else:
                    report.fail("ms_abi overrides the module call-ABI target", str(ms))
            else:
                report.fail("amc context reads the this/CC artifact", context.stderr[-400:])

        overloads = build_case(
            "p0_overloads",
            "int overload_call(int x);\nint overload_call(int x, ...);\ndouble overload_call(double x, double y);\n",
            ["overload_call"],
        )
        if overloads is not None:
            query = run([str(amc), "query", str(overloads), "--function", "overload_call", "--format", "json"])
            try:
                matches = json.loads(query.stdout).get("matches", [])
            except Exception:
                matches = []
            symbols = {item.get("symbol") for item in matches if item.get("symbol")}
            identities = {item.get("identity") for item in matches if item.get("identity")}
            if len(matches) >= 3 and len(symbols) >= 3 and len(identities) >= 3:
                report.ok("C++ overloads keep distinct mangled symbols and identities")
            else:
                report.fail(
                    "C++ overloads keep distinct mangled symbols and identities",
                    f"matches={matches}",
                )
            rust_out = p0 / "p0_overloads_rust"
            zig_out = p0 / "p0_overloads_zig"
            run([str(amc), "generate", str(overloads), "-l", "rust", "-o", str(rust_out)])
            run([str(amc), "generate", str(overloads), "-l", "zig", "-o", str(zig_out)])
            rust_text = (rust_out / "amc_generated.rs").read_text(encoding="utf-8")
            zig_text = (zig_out / "amc_generated.zig").read_text(encoding="utf-8")
            # Rust/Zig projections expose only C ABI entry points; C++ mangled
            # source functions (including overloads) stay filtered.
            if "overload_call" not in rust_text and "overload_call" not in zig_text:
                report.ok("Rust/Zig projections stay C ABI-only for C++ overloaded source symbols")
            else:
                report.fail(
                    "Rust/Zig projections stay C ABI-only for C++ overloaded source symbols",
                    "a C++ mangled overload leaked into the Rust or Zig projection",
                )
            if rustc:
                compile_result = run(
                    [
                        rustc,
                        "--edition",
                        "2021",
                        "--crate-type",
                        "lib",
                        str(rust_out / "amc_generated.rs"),
                        "-o",
                        str(work / "overloads.rlib"),
                    ]
                )
                if compile_result.returncode == 0:
                    report.ok("the overloaded Rust binding compiles")
                else:
                    report.fail("the overloaded Rust binding compiles", compile_result.stderr)
            if zig:
                compile_result = run(
                    [zig, "build-obj", str(zig_out / "amc_generated.zig"), "-femit-bin=" + str(work / "overloads.o")]
                )
                if compile_result.returncode == 0:
                    report.ok("the overloaded Zig binding compiles")
                else:
                    report.fail("the overloaded Zig binding compiles", compile_result.stderr)

        variadic = build_case(
            "p0_variadic",
            "int sum_values(int count, ...);\n",
            ["sum_values"],
        )
        if variadic is not None:
            context = run([str(amc), "context", str(variadic), "--format", "json"])
            if context.returncode == 0:
                document = json.loads(context.stdout)
                functions = {item.get("name"): item for item in document.get("functions", [])}
                flags = functions.get("sum_values", {}).get("flags", 0)
                if int(flags) & 1:
                    report.ok("C++ variadic function is recorded on Function::flags")
                else:
                    report.fail("C++ variadic function is recorded on Function::flags", str(flags))
                call_abi = functions.get("sum_values", {}).get("call_abi")
                if isinstance(call_abi, dict) and call_abi.get("target") is not None and call_abi.get("hash"):
                    report.ok("amc context exposes the stored call-ABI record")
                else:
                    report.fail("amc context exposes the stored call-ABI record", str(call_abi))

                valid = run([str(amc), "validate", str(variadic)])
                if valid.returncode == 0:
                    report.ok("amc validate accepts the stored call-ABI record")
                else:
                    report.fail("amc validate accepts the stored call-ABI record", valid.stderr[-400:])

                tampered = p0 / "p0_variadic_tampered.abix"
                data = bytearray(variadic.read_bytes())
                count = int.from_bytes(data[16:20], "little")
                directory = int.from_bytes(data[20:24], "little")
                for index in range(count):
                    entry = directory + index * 24
                    section = int.from_bytes(data[entry : entry + 4], "little")
                    offset = int.from_bytes(data[entry + 4 : entry + 8], "little")
                    if section == 32:
                        data[offset + 24] ^= 0xFF
                        break
                tampered.write_bytes(data)
                rejected = run([str(amc), "validate", str(tampered)])
                if rejected.returncode != 0 and "call-ABI record" in (rejected.stdout + rejected.stderr):
                    report.ok("amc validate rejects a tampered call-ABI record")
                else:
                    report.fail(
                        "amc validate rejects a tampered call-ABI record", (rejected.stdout + rejected.stderr)[-400:]
                    )
            else:
                report.fail("amc context reads the variadic artifact", context.stderr[-400:])

        poly = build_case(
            "p0_polymorphic",
            "struct V { virtual ~V(); int value; virtual int get() const; };\nint use_v(V *v);\nV make_v(int value);\n",
            ["V", "use_v", "make_v"],
        )
        if poly is not None:
            context = run([str(amc), "context", str(poly), "--format", "json"])
            if context.returncode == 0:
                document = json.loads(context.stdout)
                functions = {item.get("name"): item for item in document.get("functions", [])}
                pointer_call = functions.get("use_v", {}).get("call_abi")
                value_call = functions.get("make_v", {}).get("call_abi")
                if isinstance(pointer_call, dict) and value_call is None:
                    report.ok("by-value polymorphic records fail closed while pointers stay modeled")
                else:
                    report.fail(
                        "by-value polymorphic records fail closed while pointers stay modeled",
                        f"use_v={pointer_call} make_v={value_call}",
                    )
                valid = run([str(amc), "validate", str(poly)])
                if valid.returncode == 0:
                    report.ok("amc validate accepts an artifact without CALL_ABI for unsupported values")
                else:
                    report.fail(
                        "amc validate accepts an artifact without CALL_ABI for unsupported values", valid.stderr[-400:]
                    )

                zig_out = p0 / "p0_polymorphic_zig"
                rust_out = p0 / "p0_polymorphic_rust"
                cpp_out = p0 / "p0_polymorphic_cpp"
                run([str(amc), "generate", str(poly), "-l", "zig", "-o", str(zig_out)])
                run([str(amc), "generate", str(poly), "-l", "rust", "-o", str(rust_out)])
                run([str(amc), "generate", str(poly), "-l", "cpp", "-o", str(cpp_out)])
                zig_text = (zig_out / "amc_generated.zig").read_text(encoding="utf-8")
                rust_text = (rust_out / "amc_generated.rs").read_text(encoding="utf-8")
                check_text = (cpp_out / "amc_abi_check.hpp").read_text(encoding="utf-8")
                if (
                    "bytes: [16]u8 align(8)" in zig_text
                    and "pub struct V([u8; 16])" in rust_text
                    and "offsetof(V, value)" not in check_text
                ):
                    report.ok("polymorphic records project as opaque blobs, not bogus field structs")
                else:
                    report.fail("polymorphic records project as opaque blobs, not bogus field structs")
            else:
                report.fail("amc context reads the polymorphic artifact", context.stderr[-400:])

        renamed_header = p0 / "renamed.hpp"
        renamed_header.write_text("struct Renamed { int x; };\nint use_renamed(Renamed *);\n", encoding="utf-8")
        renamed_config = p0 / "renamed.abic.toml"
        renamed_config.write_text(
            '[package]\nname = "p0_renamed"\nversion = "1.0"\n'
            '[[expose]]\nlanguage = "cpp"\nflags = ["-std=c++17"]\n'
            'output = "renamed.abix"\n'
            'files = ["renamed.hpp"]\nsymbols = ["Renamed", "use_renamed"]\n',
            encoding="utf-8",
        )
        run([str(amc), "build", "-c", str(renamed_config), "-B", str(p0 / "renamed_out")])
        if bits is not None:
            renamed_artifact = p0 / "renamed_out" / "renamed.abix"
            if renamed_artifact.is_file():
                diff = run([str(amc), "diff", str(bits), str(renamed_artifact)])
                combined = diff.stdout + diff.stderr
                if diff.returncode != 0 and "type_removed" in combined and "type_added" in combined:
                    report.ok("amc diff reports removed/added types and exits non-zero")
                else:
                    report.fail("amc diff reports removed/added types and exits non-zero", combined)

        print(f"\nAMC feature set: {report.passed} passed, {report.failed} failed, {report.skipped} skipped")
        return 0 if report.failed == 0 else 1
    finally:
        if KEEP_ARTIFACTS:
            print(f"  [KEEP] retained artifacts: {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
