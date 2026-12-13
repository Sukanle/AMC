#!/bin/sh
# End-to-end check for skl.mplugin.amc.
#
#   AMC=/path/to/staged/amc sh plugins/mcpp/tests/run.sh
#
# `AMC` names an amc executable whose providers sit beside it (or set
# AMC_PROVIDERS_FILE). The script is deliberately not part of `mcpp test`:
# the plugin is a package of its own, and this is its consumer fixture.
set -eu

: "${AMC:?set AMC to an amc executable with its providers installed beside it}"
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
FIXTURE="$HERE/consumer"

cd "$FIXTURE"
rm -rf target

echo "== first build"
AMC="$AMC" mcpp build

ARTIFACT=$(find target/.build-mcpp/out -name '*.abix' | head -n 1)
test -n "$ARTIFACT"
test -f "$ARTIFACT"
for generated in \
    amc_generated.hpp \
    amc_abi_check.hpp \
    amc_generated.rs \
    amc_generated.zig \
    amc_lua_contract.hpp
do
    find target/.build-mcpp/out -name "$generated" | grep -q . || {
        echo "missing projection: $generated" >&2
        exit 1
    }
done

echo "== the program still builds and runs"
APP=$(find target -type f -perm -u+x -path '*/bin/app' | head -n 1)
test -n "$APP"
"$APP"

echo "== a transitive header re-runs amc build"
marker=$(mktemp)
sleep 1
touch include/amc_demo_detail.hpp
AMC="$AMC" mcpp build
test "$ARTIFACT" -nt "$marker" || {
    echo "amc build did not re-run after a transitive header changed" >&2
    exit 1
}
rm -f "$marker"

echo "== amc verify accepts the frozen contract"
CONTRACT="$PWD/target/amc_demo.contract.abix"
cp "$ARTIFACT" "$CONTRACT"
AMC_DEMO_CONTRACT="$CONTRACT" AMC="$AMC" mcpp build

echo "== amc verify rejects a drifted layout"
cp include/amc_demo_detail.hpp "$CONTRACT.detail"
sed -i 's/using step_type = std::int32_t;/using step_type = std::int64_t;/' include/amc_demo_detail.hpp
log=$(mktemp)
if AMC_DEMO_CONTRACT="$CONTRACT" AMC="$AMC" mcpp build >"$log" 2>&1; then
    echo "amc verify accepted a drifted layout" >&2
    cat "$log" >&2
    exit 1
fi
grep -q 'drift' "$log" || {
    echo "the build failed, but not because amc verify reported drift" >&2
    cat "$log" >&2
    exit 1
}
cp "$CONTRACT.detail" include/amc_demo_detail.hpp
rm -f "$CONTRACT.detail" "$CONTRACT" "$log"

echo "== an unchanged build is a no-op"
AMC="$AMC" mcpp build

echo "ok: skl.mplugin.amc"
