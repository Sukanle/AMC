#!/bin/sh
# Package AMC for distribution in one of two shapes.
#
#   sh tools/pack.sh amc-only [--out <dir>] [--toolchain <spec>]
#   sh tools/pack.sh amc-full [--out <dir>] [--toolchain <spec>]
#
# amc-only
#   amc, its providers, ABIX and fmt. libLLVM and libclang-cpp come from the
#   host, as does clang's builtin-header directory (the provider finds it from
#   the libclang-cpp it loads). ~2 MB. The machine needs a matching LLVM:
#   `sh tools/check-llvm.sh` is the build-time check, and the provider refuses
#   to run when the loaded clang's major differs from its resource directory.
#
# amc-full
#   The whole shared-library closure, LLVM included, plus clang's resource
#   directory. No LLVM on the host. ~90 MB.
#
# Both shapes share one directory: bin/{amc,amc-cpp,amc-rust,amc-zig,amc-dump,
# amc-mcp}, lib/, and a `amc` wrapper at the root. `mcpp pack` writes one
# bundle per program, each carrying its own copy of the closure, so this script
# merges them; packing six programs separately would be six times the size.
set -eu

usage() {
    sed -n '2,22p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
}

VARIANT=""
OUT="$PWD/dist"
TOOLCHAIN=""
while [ $# -gt 0 ]; do
    case "$1" in
        amc-only | amc-full)
            VARIANT=$1; shift
            ;;
        --out)
            OUT=$2; shift 2
            ;;
        --toolchain)
            TOOLCHAIN=$2; shift 2
            ;;
        -h | --help) usage ;;
        *)
            echo "error: unknown argument: $1" >&2
            usage
            ;;
    esac
done
[ -n "$VARIANT" ] || usage

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

die() {
    echo "error: $*" >&2; exit 1
}
log() { echo ">> $*" >&2; }

# The programs a distribution ships. `amc` finds its providers beside itself
# (`<exe dir>/amc-cpp`), so they belong in the same bin/.
MEMBERS="amc.cli amc.dump amc.mcp amc.provider-cpp amc.provider-rust amc.provider-zig"

TOOLCHAIN_ARG=""
[ -n "$TOOLCHAIN" ] && TOOLCHAIN_ARG="--toolchain $TOOLCHAIN"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

log "packing $MEMBERS (vendored)"
# shellcheck disable=SC2086
mcpp pack -p amc.cli -p amc.dump -p amc.mcp \
    -p amc.provider-cpp -p amc.provider-rust -p amc.provider-zig \
    --mode vendored -o "$WORK/" $TOOLCHAIN_ARG >"$WORK/pack.log" 2>&1 ||
    {
        tail -20 "$WORK/pack.log" >&2
        die "mcpp pack failed"
    }

VERSION=$(sed -n 's/^version = "\(.*\)"$/\1/p' packages/cli/mcpp.toml | head -1)
[ -n "$VERSION" ] || die "cannot read the version from packages/cli/mcpp.toml"
TRIPLE=$(basename "$WORK"/cli-*.tar.gz .tar.gz | sed "s/^cli-$VERSION-//")
[ -n "$TRIPLE" ] || die "cannot read the target triple from the pack output"

STAGE="$WORK/amc-$VERSION-$TRIPLE-$VARIANT"
mkdir -p "$STAGE/bin" "$STAGE/lib"

log "merging the bundles"
for archive in "$WORK"/*.tar.gz; do
    name=$(basename "$archive" .tar.gz)
    mkdir -p "$WORK/x/$name"
    tar xzf "$archive" -C "$WORK/x/$name"
    tree="$WORK/x/$name/$name"
    cp -a "$tree/bin/." "$STAGE/bin/"
    cp -a "$tree/lib/." "$STAGE/lib/" 2>/dev/null || true
    # One launcher at the root, not one per program.
    [ -f "$tree/amc" ] && cp -a "$tree/amc" "$STAGE/amc"
    [ -f "$tree/mcpp-package.json" ] && cp -a "$tree/mcpp-package.json" "$STAGE/"
done

if [ "$VARIANT" = amc-only ]; then
    # The host provides LLVM and everything only libclang-cpp needed. What
    # stays is AMC's own non-system closure: ABIX and fmt.
    log "dropping the LLVM closure (the host provides it)"
    rm -f "$STAGE"/lib/libLLVM* "$STAGE"/lib/libclang-cpp* \
        "$STAGE"/lib/libicu* "$STAGE"/lib/libxml2* "$STAGE"/lib/libzstd* \
        "$STAGE"/lib/libedit* "$STAGE"/lib/libncursesw* "$STAGE"/lib/libffi* \
        "$STAGE"/lib/libz.so*
else
    # `mcpp pack` bundles libraries, not data directories. The provider reads
    # clang's builtin headers (stdarg.h, ...) from the resource directory, so a
    # "full" package that left it out would still need the host's clang.
    RESOURCE=${AMC_CLANG_RESOURCE_DIR:-$(clang -print-resource-dir 2>/dev/null || true)}
    [ -n "$RESOURCE" ] && [ -f "$RESOURCE/include/stddef.h" ] ||
        die "no clang resource directory; set AMC_CLANG_RESOURCE_DIR"
    MAJOR=$(basename "$RESOURCE")
    LIBMAJOR=$(basename "$(ls "$STAGE"/lib/libLLVM.so.* 2>/dev/null | head -1)" | sed 's/^libLLVM\.so\.\([0-9]*\).*/\1/')
    [ "$MAJOR" = "$LIBMAJOR" ] ||
        die "clang resource directory is $MAJOR but the bundled libLLVM is $LIBMAJOR"
    log "bundling clang's resource directory ($RESOURCE)"
    mkdir -p "$STAGE/lib/clang"
    cp -a "$RESOURCE" "$STAGE/lib/clang/$MAJOR"
fi

mkdir -p "$OUT"
ARCHIVE="$OUT/amc-$VERSION-$TRIPLE-$VARIANT.tar.gz"
log "packing $ARCHIVE"
tar czf "$ARCHIVE" -C "$WORK" "$(basename "$STAGE")"
sha256sum "$ARCHIVE" | awk '{print $1}' >"$ARCHIVE.sha256"

echo
echo "package: $(basename "$ARCHIVE")"
echo "size:    $(du -h "$ARCHIVE" | cut -f1)"
echo "sha256:  $(cat "$ARCHIVE.sha256")"
if [ "$VARIANT" = amc-only ]; then
    echo "needs:   libLLVM.so + libclang-cpp.so of the same major on the host"
    echo "         (brew, the distribution's llvm packages, MSYS2 clang)"
else
    echo "needs:   the system C library, libstdc++ and the loader only"
fi
