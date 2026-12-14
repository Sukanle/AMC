#!/usr/bin/env python3
"""Guard the C++ ABI surface of the artifact-layer shared libraries.

Usage:
    export_surface_test.py <build_dir> [--update]

The default AMC build produces static archives, where the symbol set is a link
detail rather than a contract. `-DAMC_ARTIFACT_SHARED=ON` produces versioned
shared libraries and a reviewable ABI, so this gate compares the exported
`skl::amc` symbols against `tests/abi/exported_symbols.txt`.

Static builds report SKIP. After an intentional ABI change, regenerate the
snapshot with `--update` and bump `SKL_AMC_ABI_VERSION` (see
docs/architecture/cpp-abi-policy.md).
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

# Shared libraries that carry a C++ ABI contract, in dependency order.
LIBRARIES = (
    "libamc-io",
    "libamc-platform",
    "libabix-format",
    "libabix-abi",
    "libabix-metadata",
    "libabix-tools",
)

# Prefixes that belong to the AMC namespaces. Everything else in the dynamic
# symbol table (std:: weak instantiations, third-party C libraries) is not part
# of the reviewed surface.
AMC_PREFIXES = ("_ZN3skl3amc", "_ZN2skl3amc", "_ZNK3skl3amc", "_ZN3skl4amc")


def find_shared_library(build_dir: Path, base: str):
    for pattern in (base + ".so", base + ".dylib"):
        candidate = build_dir / pattern
        if candidate.is_file():
            return candidate
    for pattern in (base + ".so.*", base + ".*.dylib"):
        matches = sorted(build_dir.glob(pattern))
        if matches:
            return matches[0]
    return None


def exported_symbols(library: Path, cxxfilt: str):
    result = subprocess.run(
        ["nm", "-D", "--defined-only", "--format=posix", str(library)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if result.returncode != 0:
        raise SystemExit(f"nm failed on {library}: {result.stderr.strip()}")
    mangled = []
    for line in result.stdout.splitlines():
        name = line.split(" ", 1)[0]
        if name.startswith(AMC_PREFIXES):
            mangled.append(name)
    if not mangled:
        return []
    demangled = subprocess.run(
        [cxxfilt], input="\n".join(mangled), capture_output=True, text=True, encoding="utf-8", errors="replace"
    )
    names = [line.strip() for line in demangled.stdout.splitlines() if line.strip()]
    return sorted(set(names))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", help="Configured AMC build directory")
    parser.add_argument("--update", action="store_true", help="Rewrite the snapshot instead of comparing")
    parser.add_argument("--snapshot", default=None, help="Override the snapshot path")
    args = parser.parse_args()

    build_dir = Path(args.build_dir).resolve()
    snapshot = Path(args.snapshot) if args.snapshot else Path(__file__).resolve().parent / "exported_symbols.txt"

    if not shutil.which("nm"):
        print("  [SKIP] nm is required for the ABI export gate")
        return 0
    if sys.platform != "linux":
        print("  [SKIP] the ABI export gate currently inspects ELF only")
        return 0
    cxxfilt = shutil.which("c++filt")
    if not cxxfilt:
        print("  [SKIP] c++filt is required for the ABI export gate")
        return 0

    found = {}
    for base in LIBRARIES:
        library = find_shared_library(build_dir, base)
        if library is not None:
            found[base] = library
    if not found:
        print("  [SKIP] static build: no artifact-layer shared libraries to inspect")
        return 0

    missing = [base for base in LIBRARIES if base not in found]
    if missing:
        print(f"  [FAIL] shared libraries missing next to {build_dir}: {', '.join(missing)}", file=sys.stderr)
        return 1

    current = []
    for base in LIBRARIES:
        for symbol in exported_symbols(found[base], cxxfilt):
            current.append(f"{base}\t{symbol}")
    current.sort()

    if args.update:
        snapshot.write_text("\n".join(current) + "\n", encoding="utf-8")
        print(f"  [OK] wrote {len(current)} exported symbols to {snapshot}")
        return 0

    if not snapshot.is_file():
        print(f"  [FAIL] snapshot missing: {snapshot} (run with --update)", file=sys.stderr)
        return 1
    expected = sorted(line for line in snapshot.read_text(encoding="utf-8").splitlines() if line.strip())

    added = [line for line in current if line not in set(expected)]
    removed = [line for line in expected if line not in set(current)]
    if not added and not removed:
        print(f"  [PASS] {len(current)} exported symbols match the ABI snapshot")
        return 0

    print("  [FAIL] the artifact-layer C++ ABI surface changed", file=sys.stderr)
    for line in added[:40]:
        print(f"    + {line}", file=sys.stderr)
    for line in removed[:40]:
        print(f"    - {line}", file=sys.stderr)
    if len(added) > 40 or len(removed) > 40:
        print("    ...", file=sys.stderr)
    print(
        "  If this is intentional: bump SKL_AMC_ABI_VERSION, update the policy, then rerun with --update.",
        file=sys.stderr,
    )
    return 1


if __name__ == "__main__":
    sys.exit(main())
