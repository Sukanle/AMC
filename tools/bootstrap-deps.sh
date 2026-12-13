#!/bin/sh
# Materialize the dependency sources the `amc.extern` adapter points at.
#
# The adapter exposes headers through `packages/extern/include/SKL/{ABIX,MICS,EPCD}`
# and `SKL/HLMD`. Those are symlinks into `tmp/`, which is untracked: this script
# is what recreates them on a fresh checkout or on CI.
#
#   sh tools/bootstrap-deps.sh
#
# Pinned to the versions the CMake build used before the mcpp switch:
#   ABIX v0.6.0, MICS 6d2827f (ABIX's submodule pointer), EPCD c12ad66.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMP="$ROOT/tmp"
mkdir -p "$TMP"

ABIX_REF="v0.6.0"
MICS_REF="6d2827f795d1606e27eac185caa3696746feebd1"
EPCD_REF="c12ad66"

fetch() {
    name=$1
    ref=$2
    url=$3
    target="$TMP/$name"
    [ -e "$target" ] && return 0
    echo "bootstrap: cloning $name at $ref"
    git clone --filter=blob:none --no-checkout "$url" "$target"
    git -C "$target" fetch --depth 1 origin "$ref"
    git -C "$target" checkout --detach FETCH_HEAD
}

# Prefer a sibling checkout when the developer already has one; fall back to a
# network clone for CI.
if [ -e "$ROOT/../ABIX/.git" ]; then
    if [ ! -d "$TMP/abix-0.6.0/include" ]; then
        echo "bootstrap: using the sibling ABIX checkout"
        mkdir -p "$TMP/abix-0.6.0"
        git -C "$ROOT/../ABIX" archive "$ABIX_REF" include | tar -x -C "$TMP/abix-0.6.0"
    fi
else
    fetch abix-0.6.0 "$ABIX_REF" https://github.com/Sukanle/ABIX
fi

if [ -e "$ROOT/../ABIX/MICS/.git" ]; then
    if [ ! -d "$TMP/mics-0.6.0/include" ]; then
        echo "bootstrap: using the sibling MICS checkout"
        mkdir -p "$TMP/mics-0.6.0"
        git -C "$ROOT/../ABIX/MICS" archive "$MICS_REF" include | tar -x -C "$TMP/mics-0.6.0"
    fi
else
    fetch mics-0.6.0 "$MICS_REF" https://github.com/Sukanle/MICS
    git -C "$TMP/mics-0.6.0" submodule update --init --depth 1 HLMD || true
fi

if [ -e "$ROOT/../EPCD/.git" ]; then
    if [ ! -d "$TMP/epcd/include" ]; then
        echo "bootstrap: using the sibling EPCD checkout"
        mkdir -p "$TMP/epcd"
        git -C "$ROOT/../EPCD" archive "$EPCD_REF" include | tar -x -C "$TMP/epcd"
    fi
else
    fetch epcd "$EPCD_REF" https://github.com/Sukanle/EPCD
fi

# The adapter is a symlink farm (gitignored): headers here, libraries below.
INC="$ROOT/packages/extern/include"
LIB="$ROOT/packages/extern/lib"
mkdir -p "$INC/SKL" "$LIB"

# LLVM/Clang dev headers and libraries: a payload prefix when one is given
# (AMC_LLVM_DEV_PREFIX, e.g. an llvm-dev tarball), else the host install.
LLVM_PREFIX=${AMC_LLVM_DEV_PREFIX:-/usr}
# AMC never downloads LLVM: it uses what the machine has. Say what is missing
# before a build fails inside a Clang header.
sh "$ROOT/tools/check-llvm.sh" "$LLVM_PREFIX" || exit 2
for header in llvm llvm-c clang clang-c; do
    ln -sfn "$LLVM_PREFIX/include/$header" "$INC/$header"
done
# toml++ comes from a prefix when the distribution version is too old. (fmt is
# gone: AMC formats with std::format/std::print.)
TOML_PREFIX=${AMC_TOML_PREFIX:-/usr}
ln -sfn "$TOML_PREFIX/include/toml++" "$INC/toml++"

# ABIX, MICS and EPCD are modules now (path dependencies), so their headers are
# not linked into the adapter: an old header copy beside the module makes the
# same declarations belong to the global module and to the module at once.
# The macro-only headers come from the `mics.macros`/`epcd.macros` packages and
# the C ABI from `abix.cabi`, each on its own include path.

# The C++ ABI provider (`vendor/libstdcxx`) points at the toolchain's libstdc++
# headers and libraries. Both are host artefacts, so they are symlinked in
# rather than committed: a fresh checkout has only `mcpp.toml` there.
GCC_PREFIX=${AMC_GCC_PREFIX:-}
if [ -z "$GCC_PREFIX" ]; then
    for candidate in "$HOME"/.mcpp/registry/data/xpkgs/xim-x-gcc/*/; do
        [ -d "$candidate/include/c++" ] && GCC_PREFIX=$candidate
    done
fi
if [ -n "$GCC_PREFIX" ] && [ -d "$GCC_PREFIX/include/c++" ]; then
    cxx_dir=$(ls -d "$GCC_PREFIX"/include/c++/*/ 2>/dev/null | head -1)
    [ -n "$cxx_dir" ] && ln -sfn "${cxx_dir%/}" "$ROOT/vendor/libstdcxx/cxx"
    if [ -d "$GCC_PREFIX/lib64" ]; then
        ln -sfn "$GCC_PREFIX/lib64" "$ROOT/vendor/libstdcxx/lib"
    elif [ -d "$GCC_PREFIX/lib" ]; then
        ln -sfn "$GCC_PREFIX/lib" "$ROOT/vendor/libstdcxx/lib"
    fi
else
    echo "warning: no libstdc++ prefix found; set AMC_GCC_PREFIX for vendor/libstdcxx" >&2
fi

# Host libraries: the adapter aliases the linker name and the SONAME to one
# file, which is what mcpp's runtime closure check expects.
llvm_soname=$(readlink -f "$LLVM_PREFIX/lib/libLLVM.so" 2>/dev/null | xargs -r basename)
clang_soname=$(readlink -f "$LLVM_PREFIX/lib/libclang-cpp.so" 2>/dev/null | xargs -r basename)
if [ "$LLVM_PREFIX" = /usr ]; then
    # Drop the files a previous payload bootstrap left behind: they would
    # shadow the host libraries for the adapter's RUNPATH lookups.
    rm -f "$LIB/libstdc++.so.6" "$LIB/libgcc_s.so.1"
    [ -n "${llvm_soname:-}" ] && ln -sfn "$LLVM_PREFIX/lib/$llvm_soname" "$LIB/$llvm_soname"
    [ -n "${clang_soname:-}" ] && ln -sfn "$LLVM_PREFIX/lib/$clang_soname" "$LIB/$clang_soname"
else
    # A payload's shared libraries carry RUNPATH=$ORIGIN/../lib, and both glibc
    # and mcpp's closure check resolve $ORIGIN from the real path. A symlink
    # into the payload would therefore make the RUNPATH point at the payload
    # directory, so link the payload files into the adapter instead (hard link,
    # falling back to a copy across filesystems).
    for pair in "$llvm_soname:$LLVM_PREFIX/lib/libLLVM.so" "$clang_soname:$LLVM_PREFIX/lib/libclang-cpp.so"; do
        soname=${pair%%:*}
        real=$(readlink -f "${pair#*:}" 2>/dev/null)
        [ -n "$soname" ] && [ -n "$real" ] || continue
        rm -f "$LIB/$soname"
        ln "$real" "$LIB/$soname" 2>/dev/null || cp "$real" "$LIB/$soname"
    done
    # libstdc++/libgcc_s are not part of an llvm-dev payload: a real install
    # finds them through the SubOS loader configuration, so the adapter
    # provides them for the RUNPATH lookup above.
    for dep in libstdc++.so.6 libgcc_s.so.1; do
        dep_path=$(readlink -f "$(g++ -print-file-name="$dep" 2>/dev/null)" 2>/dev/null)
        [ -n "${dep_path:-}" ] && [ -f "$dep_path" ] || continue
        rm -f "$LIB/$dep"
        ln "$dep_path" "$LIB/$dep" 2>/dev/null || cp "$dep_path" "$LIB/$dep"
    done
fi
[ -n "${llvm_soname:-}" ] && ln -sfn "$llvm_soname" "$LIB/libLLVM.so"
[ -n "${clang_soname:-}" ] && ln -sfn "$clang_soname" "$LIB/libclang-cpp.so"
for dep in libffi.so.8 libxml2.so.16 libzstd.so.1 libz.so.1 libedit.so.0 libncursesw.so.6 libicuuc.so.78 libicudata.so.78; do
    [ -e "/usr/lib/$dep" ] && ln -sfn "/usr/lib/$dep" "$LIB/$dep"
done

# ABIX/MICS runtime libraries come from a built ABIX tree until ABIX publishes
# them as an mcpp package.
ABIX_LIB_DIR=${AMC_ABIX_LIB_DIR:-$ROOT/build/Release/lib}
if [ -d "$ABIX_LIB_DIR" ]; then
    for library in "$ABIX_LIB_DIR"/libabix-*.so*; do
        [ -e "$library" ] && ln -sfn "$library" "$LIB/$(basename "$library")"
    done
else
    echo "bootstrap: warning: $ABIX_LIB_DIR not found; set AMC_ABIX_LIB_DIR"
fi

echo "bootstrap: adapter ready (packages/extern/include, packages/extern/lib)"
