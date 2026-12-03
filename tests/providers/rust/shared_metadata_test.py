#!/usr/bin/env python3
"""Compile-time test for the shared metadata crate.

Usage:
    shared_metadata_test.py <amc_bin_dir> [source_root]

The default Rust projection embeds the ABIX metadata parser so a copied
projection is self-contained. `--rust-shared-metadata` opts into the local
`tools/skl-abix-metadata` crate; `--rust-embedded-metadata` names the default.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def exe(name: str) -> str:
    return name + ".exe" if sys.platform == "win32" else name


def run(args, **kwargs):
    return subprocess.run(
        args,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        **kwargs,
    )


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: shared_metadata_test.py <amc_bin_dir> [source_root]", file=sys.stderr)
        return 2
    bin_dir = Path(sys.argv[1]).resolve()
    source_root = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else bin_dir.parent.parent
    amc = bin_dir / exe("amc")
    crate = source_root / "tools" / "skl-abix-metadata"
    fixture = source_root / "tests" / "fixtures" / "rust" / "demo"

    if not amc.is_file():
        print("  [FAIL] amc binary is missing", file=sys.stderr)
        return 1
    if not (crate / "Cargo.toml").is_file() or not (fixture / "rust_demo.abic.toml").is_file():
        print("  [FAIL] shared metadata crate or Rust fixture is missing", file=sys.stderr)
        return 1
    cargo = shutil.which("cargo")
    rustc = shutil.which("rustc")
    if not cargo or not rustc:
        print("  [SKIP] cargo and rustc are required for the shared metadata test")
        return 0

    with tempfile.TemporaryDirectory(prefix="amc-rust-shared-meta.") as temporary:
        work = Path(temporary)
        target_dir = work / "target"
        env = dict(os.environ)
        env.pop("AMC_RUST_EMBEDDED_METADATA", None)
        env.pop("AMC_RUST_SHARED_METADATA", None)
        env["CARGO_TARGET_DIR"] = str(target_dir)
        env["CARGO_NET_OFFLINE"] = "true"

        built = run([cargo, "build", "--manifest-path", str(crate / "Cargo.toml")], env=env)
        if built.returncode != 0:
            print("  [FAIL] shared metadata crate did not build", file=sys.stderr)
            print((built.stdout + built.stderr)[-1200:], file=sys.stderr)
            return 1
        print("  [PASS] shared metadata crate builds")

        artifact_dir = work / "artifact"
        artifact_dir.mkdir()
        built = run(
            [str(amc), "build", "-c", str(fixture / "rust_demo.abic.toml"), "-B", str(artifact_dir)],
            cwd=fixture,
        )
        artifact = artifact_dir / "rust_demo.abix"
        if built.returncode != 0 or not artifact.is_file():
            print("  [FAIL] Rust fixture artifact did not build", file=sys.stderr)
            print((built.stdout + built.stderr)[-1200:], file=sys.stderr)
            return 1
        print("  [PASS] Rust fixture artifact builds")

        embedded_out = work / "embedded"
        shared_out = work / "shared"
        default_out = work / "default"
        generated = run([str(amc), "generate", str(artifact), "-l", "rust", "-o", str(default_out)], env=env)
        if generated.returncode != 0:
            print("  [FAIL] default Rust projection failed", file=sys.stderr)
            print((generated.stdout + generated.stderr)[-1200:], file=sys.stderr)
            return 1
        generated = run(
            [str(amc), "generate", str(artifact), "-l", "rust", "--rust-embedded-metadata", "-o", str(embedded_out)],
            env=env,
        )
        if generated.returncode != 0:
            print("  [FAIL] embedded Rust projection failed", file=sys.stderr)
            print((generated.stdout + generated.stderr)[-1200:], file=sys.stderr)
            return 1
        generated = run(
            [str(amc), "generate", str(artifact), "-l", "rust", "--rust-shared-metadata", "-o", str(shared_out)],
            env=env,
        )
        if generated.returncode != 0:
            print("  [FAIL] shared Rust projection failed", file=sys.stderr)
            print((generated.stdout + generated.stderr)[-1200:], file=sys.stderr)
            return 1

        embedded_text = (embedded_out / "amc_generated.rs").read_text(encoding="utf-8")
        shared_text = (shared_out / "amc_generated.rs").read_text(encoding="utf-8")
        default_text = (default_out / "amc_generated.rs").read_text(encoding="utf-8")
        if "pub mod metadata" not in default_text or "skl_abix_metadata" in default_text:
            print("  [FAIL] default projection is not standalone", file=sys.stderr)
            return 1
        if "pub use skl_abix_metadata::metadata;" not in shared_text:
            print("  [FAIL] --rust-shared-metadata did not re-export the shared metadata module", file=sys.stderr)
            return 1
        if "pub mod metadata" in shared_text:
            print("  [FAIL] shared projection still embeds the metadata parser", file=sys.stderr)
            return 1
        if "pub mod metadata" not in embedded_text:
            print("  [FAIL] --rust-embedded-metadata did not embed the metadata parser", file=sys.stderr)
            return 1
        if len(shared_text.splitlines()) >= len(embedded_text.splitlines()):
            print("  [FAIL] shared projection did not shrink", file=sys.stderr)
            return 1
        print("  [PASS] embedded projection is standalone; shared mode remains available")

        rlib = target_dir / "debug" / ("libskl_abix_metadata.rlib")
        if not rlib.is_file():
            print("  [FAIL] shared metadata rlib is missing", file=sys.stderr)
            return 1
        checked = run(
            [
                rustc,
                "--edition",
                "2021",
                "--crate-type",
                "lib",
                "--emit=metadata",
                "--extern",
                f"skl_abix_metadata={rlib}",
                str(shared_out / "amc_generated.rs"),
                "-o",
                str(work / "shared.rmeta"),
            ]
        )
        if checked.returncode != 0:
            print("  [FAIL] shared projection does not type-check", file=sys.stderr)
            print((checked.stdout + checked.stderr)[-1200:], file=sys.stderr)
            return 1
        print("  [PASS] shared projection type-checks against the crate")

        cargo_project = work / "cargo"
        (cargo_project / "src").mkdir(parents=True)
        shutil.copyfile(shared_out / "amc_generated.rs", cargo_project / "src" / "lib.rs")
        crate_path = str(crate).replace("\\", "/")
        (cargo_project / "Cargo.toml").write_text(
            "[package]\n"
            "name = \"amc_shared_projection_check\"\n"
            "version = \"0.1.0\"\n"
            "edition = \"2021\"\n"
            "\n"
            "[lib]\n"
            "path = \"src/lib.rs\"\n"
            "\n"
            "[dependencies]\n"
            f"skl-abix-metadata = {{ path = \"{crate_path}\" }}\n"
            "\n"
            "[workspace]\n",
            encoding="utf-8",
        )
        checked = run([cargo, "check", "--offline"], cwd=cargo_project, env=env)
        if checked.returncode != 0:
            print("  [FAIL] shared projection does not build as a Cargo dependency", file=sys.stderr)
            print((checked.stdout + checked.stderr)[-1200:], file=sys.stderr)
            return 1
        print("  [PASS] shared projection builds as a Cargo path dependency")

        build_project = work / "cargo-build-script"
        (build_project / "src").mkdir(parents=True)
        (build_project / "Cargo.toml").write_text(
            "[package]\n"
            "name = \"amc_shared_projection_build\"\n"
            "version = \"0.1.0\"\n"
            "edition = \"2021\"\n"
            "build = \"build.rs\"\n"
            "\n"
            "[dependencies]\n"
            f"skl-abix-metadata = {{ path = \"{crate_path}\" }}\n"
            "\n"
            "[workspace]\n",
            encoding="utf-8",
        )
        (build_project / "build.rs").write_text(
            "fn main() {\n"
            "    let amc = std::env::var(\"AMC\").expect(\"AMC must point at the amc binary\");\n"
            "    let abix = std::env::var(\"AMC_ABIX\").expect(\"AMC_ABIX must point at an artifact\");\n"
            "    let out_dir = std::env::var(\"OUT_DIR\").expect(\"OUT_DIR\");\n"
            "    let status = std::process::Command::new(&amc)\n"
            "        .args([\"generate\", &abix, \"-l\", \"rust\", \"--rust-module\", \"-o\", &out_dir])\n"
            "        .status()\n"
            "        .expect(\"run amc generate\");\n"
            "    assert!(status.success(), \"amc generate failed\");\n"
            "    println!(\"cargo:rerun-if-changed={}\", abix);\n"
            "    println!(\"cargo:rerun-if-env-changed=AMC\");\n"
            "    println!(\"cargo:rerun-if-env-changed=AMC_ABIX\");\n"
            "}\n",
            encoding="utf-8",
        )
        (build_project / "src" / "lib.rs").write_text(
            'include!(concat!(env!("OUT_DIR"), "/amc_generated.rs"));\n',
            encoding="utf-8",
        )
        build_env = dict(env)
        build_env["AMC"] = str(amc)
        build_env["AMC_ABIX"] = str(artifact)
        checked = run([cargo, "check", "--offline"], cwd=build_project, env=build_env)
        if checked.returncode != 0:
            print("  [FAIL] shared projection does not build through build.rs / OUT_DIR", file=sys.stderr)
            print((checked.stdout + checked.stderr)[-1200:], file=sys.stderr)
            return 1
        print("  [PASS] shared projection builds through build.rs / OUT_DIR")

    return 0


if __name__ == "__main__":
    sys.exit(main())
