#!/usr/bin/env python3
"""Package AMC for distribution in one of two shapes.

    python3 tools/pack.py amc-only [--out <dir>] [--toolchain <spec>]
    python3 tools/pack.py amc-full [--out <dir>] [--toolchain <spec>]

amc-only
    amc, its providers and ABIX. libLLVM and libclang-cpp come from the host,
    as does clang's builtin-header directory (the provider finds it from the
    libclang-cpp it loads). The machine needs a matching LLVM:
    `python3 tools/check_llvm.py` is the build-time check, and the provider
    refuses to run when the loaded clang's major differs from its resource
    directory.

amc-full
    The whole shared-library closure, LLVM included, plus clang's resource
    directory. No LLVM on the host.

Both shapes share one directory: bin/{amc,amc-cpp,amc-rust,amc-zig,amc-dump,
amc-mcp}, lib/, `amc-providers.toml` (from the repository `providers.toml`,
also beside the `amc` wrapper at the root), and an `amc` wrapper at the root. `mcpp pack` writes one bundle
per program, each carrying its own copy of the closure, so this script merges
them; packing six programs separately would be six times the size.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# The programs a distribution ships. `amc` finds its providers beside itself
# (`<exe dir>/amc-cpp`), so they belong in the same bin/.
MEMBERS = ("skl.amc.cli", "skl.amc.dump", "skl.amc.mcp", "skl.amc.provider")

# Libraries the host provides in the `amc-only` shape.
HOST_CLOSURE = (
    "libLLVM*",
    "libclang-cpp*",
    "libicu*",
    "libxml2*",
    "libzstd*",
    "libedit*",
    "libncursesw*",
    "libffi*",
    "libz.so*",
)


def log(message: str) -> None:
    print(f">> {message}", file=sys.stderr)


def die(message: str) -> int:
    print(f"error: {message}", file=sys.stderr)
    return 1


def version_of(manifest: Path) -> str:
    for line in manifest.read_text(encoding="utf-8").splitlines():
        if line.startswith('version = "'):
            return line.split('"')[1]
    return ""


def resource_dir() -> Path | None:
    configured = os.environ.get("AMC_CLANG_RESOURCE_DIR")
    if configured:
        candidate = Path(configured)
        return candidate if (candidate / "include" / "stddef.h").is_file() else None
    try:
        found = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    candidate = Path(found.stdout.strip())
    return candidate if (candidate / "include" / "stddef.h").is_file() else None


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Package AMC (see the module docstring for the two shapes).",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    parser.add_argument("variant", choices=("amc-only", "amc-full"))
    parser.add_argument("--out", type=Path, default=Path.cwd() / "dist")
    parser.add_argument("--toolchain", default="")
    args = parser.parse_args(argv)

    out = args.out.resolve()
    work = Path(tempfile.mkdtemp(prefix="amc-pack-"))
    try:
        command = ["mcpp", "pack", "--all-programs"]
        for member in MEMBERS:
            command += ["-p", member]
        command += ["--mode", "vendored", "-o", str(work)]
        if args.toolchain:
            command += ["--toolchain", args.toolchain]
        log("packing " + " ".join(MEMBERS) + " (vendored)")
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode != 0:
            print("\n".join((result.stdout + result.stderr).splitlines()[-20:]), file=sys.stderr)
            return die("mcpp pack failed")

        version = version_of(ROOT / "packages" / "cli" / "mcpp.toml")
        if not version:
            return die("cannot read the version from packages/cli/mcpp.toml")
        archives = sorted(work.glob("*.tar.gz"))
        if not archives:
            return die("mcpp pack produced no archive")
        # `cli-<version>-<triple>.tar.gz`
        first = archives[0].name[: -len(".tar.gz")]
        triple = first[len(f"cli-{version}-") :]
        if not triple:
            return die("cannot read the target triple from the pack output")

        stage = work / f"amc-{version}-{triple}-{args.variant}"
        (stage / "bin").mkdir(parents=True, exist_ok=True)
        (stage / "lib").mkdir(parents=True, exist_ok=True)

        log("merging the bundles")
        for archive in archives:
            name = archive.name[: -len(".tar.gz")]
            extract = work / "x" / name
            extract.mkdir(parents=True, exist_ok=True)
            with tarfile.open(archive) as bundle:
                bundle.extractall(extract, filter="data")
            tree = extract / name
            for directory in ("bin", "lib"):
                source = tree / directory
                if source.is_dir():
                    shutil.copytree(source, stage / directory, dirs_exist_ok=True, symlinks=True)
            for single in ("amc", "mcpp-package.json"):
                if (tree / single).is_file():
                    shutil.copy2(tree / single, stage / single)

        # `amc` resolves each provider from `amc-providers.toml` beside the
        # driver (`bin/amc-providers.toml`), and a wrapper entry point at the
        # bundle root is itself a valid `$AMC`, so ship the manifest at both
        # levels.
        provider_manifest = ROOT / "providers.toml"
        if not provider_manifest.is_file():
            return die("missing providers.toml")
        shutil.copy2(provider_manifest, stage / "bin" / "amc-providers.toml")
        shutil.copy2(provider_manifest, stage / "amc-providers.toml")

        if args.variant == "amc-only":
            log("dropping the LLVM closure (the host provides it)")
            for pattern in HOST_CLOSURE:
                for path in (stage / "lib").glob(pattern):
                    path.unlink()
        else:
            resource = resource_dir()
            if resource is None:
                return die("no clang resource directory; set AMC_CLANG_RESOURCE_DIR")
            bundled = sorted((stage / "lib").glob("libLLVM.so.*"))
            lib_major = bundled[0].name.split("libLLVM.so.")[1].split(".")[0] if bundled else ""
            if resource.name != lib_major:
                return die(f"clang resource directory is {resource.name} but the bundled libLLVM is {lib_major}")
            log(f"bundling clang's resource directory ({resource})")
            target = stage / "lib" / "clang" / resource.name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(resource, target, symlinks=True, dirs_exist_ok=True)

        out.mkdir(parents=True, exist_ok=True)
        archive = out / f"amc-{version}-{triple}-{args.variant}.tar.gz"
        log(f"packing {archive}")
        with tarfile.open(archive, "w:gz") as bundle:
            bundle.add(stage, arcname=stage.name)
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        archive.with_name(archive.name + ".sha256").write_text(digest + "\n", encoding="utf-8")

        print()
        print(f"package: {archive.name}")
        print(f"size:    {archive.stat().st_size / (1024 * 1024):.1f} MiB")
        print(f"sha256:  {digest}")
        if args.variant == "amc-only":
            print("needs:   libLLVM.so + libclang-cpp.so of the same major on the host")
            print("         (brew, the distribution's llvm packages, MSYS2 clang)")
        else:
            print("needs:   the system C library, libstdc++ and the loader only")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
