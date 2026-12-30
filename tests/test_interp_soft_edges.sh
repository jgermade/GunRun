#!/bin/sh
# ROM-free regression using actual Metal Slug 3/4/5 60fps renderers,
# not the emulation-thread renderers nor a mock interpolation implementation.
set -eu
cd "$(dirname "$0")/.."
CXX=${CXX:-c++}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for game in 3 4 5; do
    if [ "$game" = 3 ]; then
        set -- -I games345/ms3 -I games345/margin
    else
        set -- "-DMARGIN_GAME=$game" "-Igames345/ms$game/sixty" "-Igames345/ms$game/margin" \
            -I games345/margin/sixty -I games345/margin
    fi
    "$CXX" -std=c++20 -O1 -w -ffunction-sections -fdata-sections -DNEOGECOMP_68K \
        "-DTEST_GAME=$game" "$@" -I lib/neogecomp/machine -I lib/neogecomp/recomp-common -I lib/zlib \
        tests/interp_soft_edges_test.cpp -Wl,--gc-sections -o "$tmp/game"
    printf 'Metal Slug %s (60fps renderer)\n' "$game"
    env -u NEOGEOMP_WIDTH -u NEOGEOMP_EXTENDED "$tmp/game"
    NEOGEOMP_WIDTH=360 NEOGEOMP_EXTENDED=0 "$tmp/game"
    NEOGEOMP_WIDTH=400 NEOGEOMP_EXTENDED=0 "$tmp/game"
done
