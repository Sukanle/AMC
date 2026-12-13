#!/bin/sh
# Check that the LLVM/Clang a build will use is actually installed, and say
# what to install when it is not.
#
#   sh tools/check-llvm.sh              # the host install (/usr)
#   sh tools/check-llvm.sh /opt/llvm    # a prefix, e.g. an llvm-dev payload
#
# AMC does not download LLVM: it compiles against whatever LLVM/Clang the
# machine already has (Homebrew, the distribution, MSYS2, an LLVM installer or
# a source build) and links its shared libraries. This script is the check that
# turns "the build died in a Clang header" into "install this".
#
# What it needs, and why:
#   include/llvm, include/clang   AMC compiles against the C++ APIs
#   libLLVM.<so|dylib>            IR, passes, support
#   libclang-cpp.<so|dylib>       the frontend
#   lib/clang/<major>/include     clang's builtin headers, used by the cpp
#                                 provider at run time (amc-cpp validates the
#                                 major against the one it was built with)
set -u

PREFIX=${1:-${AMC_LLVM_DEV_PREFIX:-/usr}}
fail=0

say() { printf '%s\n' "$*"; }
bad() {
    printf 'error: %s\n' "$*" >&2
    fail=1
}

say "checking LLVM/Clang under $PREFIX"

# ── headers and version ────────────────────────────────────────────────
CONFIG_H="$PREFIX/include/llvm/Config/llvm-config.h"
if [ -f "$CONFIG_H" ]; then
    VERSION=$(sed -n 's/^#define LLVM_VERSION_STRING "\(.*\)"$/\1/p' "$CONFIG_H" | head -1)
    MAJOR=$(sed -n 's/^#define LLVM_VERSION_MAJOR \([0-9][0-9]*\)$/\1/p' "$CONFIG_H" | head -1)
    say "  headers  llvm ${VERSION:-unknown}"
else
    bad "no $CONFIG_H — the LLVM development headers are not installed here"
    MAJOR=""
fi
[ -f "$PREFIX/include/clang/AST/ASTContext.h" ] ||
    bad "no $PREFIX/include/clang — the Clang development headers are not installed here"

# ── shared libraries ───────────────────────────────────────────────────
find_lib() {
    # $1 = stem (libLLVM, libclang-cpp); prints the first match.
    for d in "$PREFIX/lib" "$PREFIX/lib64"; do
        for f in "$d/$1".so* "$d/$1".dylib "$d/$1".dll; do
            [ -e "$f" ] && {
                printf '%s\n' "$f"; return 0
            }
        done
    done
    return 1
}
LLVM_LIB=$(find_lib libLLVM) || true
CLANG_LIB=$(find_lib libclang-cpp) || true
[ -n "$LLVM_LIB" ] && say "  libLLVM      $LLVM_LIB" || bad "no libLLVM.so/libLLVM.dylib under $PREFIX/lib — AMC links the LLVM shared library, not the static archives"
[ -n "$CLANG_LIB" ] && say "  libclang-cpp $CLANG_LIB" || bad "no libclang-cpp.so/libclang-cpp.dylib under $PREFIX/lib — AMC links the Clang frontend as a library"

# ── clang's builtin headers (used at run time) ─────────────────────────
RESOURCE=""
for d in "$PREFIX"/lib/clang/*; do
    [ -f "$d/include/stddef.h" ] && RESOURCE=$d
done
if [ -z "$RESOURCE" ] && [ "$PREFIX" = /usr ] && command -v clang >/dev/null 2>&1; then
    # Only for the host install: a custom prefix must carry its own resource
    # dir, or the provider would mix two LLVM majors.
    candidate=$(clang -print-resource-dir 2>/dev/null || true)
    [ -n "$candidate" ] && [ -f "$candidate/include/stddef.h" ] && RESOURCE=$candidate
fi
if [ -n "$RESOURCE" ]; then
    RESOURCE_MAJOR=$(basename "$RESOURCE")
    say "  resource dir $RESOURCE"
    if [ -n "$MAJOR" ] && [ "$RESOURCE_MAJOR" != "$MAJOR" ]; then
        bad "clang's resource dir is $RESOURCE_MAJOR but the headers are LLVM $MAJOR; the cpp provider exits when the major does not match"
    fi
else
    bad "no clang resource directory (lib/clang/<major>/include) — the cpp provider needs clang's builtin headers at run time"
fi

if [ "$fail" -ne 0 ]; then
    cat >&2 <<'HINTS'

Install one of these, then re-run:

  Debian/Ubuntu   apt install llvm-<major>-dev libclang-<major>-dev clang-<major>
  Fedora          dnf install llvm<major>-devel clang<major>-devel
  Arch            pacman -S llvm clang
  openSUSE        zypper install llvm<major>-devel clang<major>
  macOS           brew install llvm@<major>
                  then: export AMC_LLVM_DEV_PREFIX="$(brew --prefix llvm@<major>)"
  MSYS2           pacman -S mingw-w64-ucrt-x86_64-clang   (ships libclang-cpp.dll)
  Windows         the upstream LLVM installer ships LLVM-C.dll but NOT
                  clang-cpp; use MSYS2, or build LLVM from source

Or point AMC at a prefix you built yourself:

  export AMC_LLVM_DEV_PREFIX=/path/to/llvm
  export AMC_CLANG_RESOURCE_DIR=/path/to/llvm/lib/clang/<major>
  sh tools/bootstrap-deps.sh

The LLVM major must match what AMC was built against; libLLVM's C++ ABI also
has to agree with the C++ standard library AMC was built with (libstdc++ on
Linux, libc++ on macOS, MSVC on Windows).
HINTS
    exit 2
fi

say "ok: LLVM $VERSION at $PREFIX"
