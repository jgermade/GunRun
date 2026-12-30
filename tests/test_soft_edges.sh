#!/bin/sh
# ROM-free regression for the stock video chip and the three GunRun renderers.
# Linux: uses the normal sources without the release linker's custom TLS
# section placement. Only the unused 60fps driver is stubbed.
set -eu
cd "$(dirname "$0")/.."
CXX=${CXX:-c++}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cat > "$tmp/declarations.h" <<'STUB'
namespace neogecomp { class NeoGeo; extern thread_local NeoGeo *slugRedraw; }
STUB
cat > "$tmp/stubs.cpp" <<'STUB'
#include <cstddef>
#include <vector>
namespace neogecomp { class NeoGeo; thread_local NeoGeo *slugRedraw = nullptr; }
namespace fps60 {
bool on = false;
void pal(int, unsigned, unsigned short, unsigned short, int) {}
void ram(const unsigned char *) {}
void reg(int, unsigned, unsigned short, int) {}
void line(int, const void *, unsigned long, bool) {}
void lost() {}
void left(const std::vector<unsigned char>&) {}
}
STUB
run() {
    env -u NEOGEOMP_WIDTH -u NEOGEOMP_EXTENDED "$1"
    NEOGEOMP_WIDTH=360 NEOGEOMP_EXTENDED=0 "$1"
    NEOGEOMP_WIDTH=400 NEOGEOMP_EXTENDED=0 "$1"
}
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror tests/soft_edges_test.cpp \
    lib/neogecomp/machine/neogeo_video.cpp -o "$tmp/stock"
run "$tmp/stock"
for game in 3 4 5; do
    if [ "$game" = 3 ]; then
        set -- -I games345/ms3 -I games345/margin
    else
        set -- "-DMARGIN_GAME=$game" "-Igames345/ms$game/normal" "-Igames345/ms$game/margin" \
            -I games345/margin/normal -I games345/margin
    fi
    "$CXX" -std=c++20 -O1 -w -ffunction-sections -fdata-sections -DNEOGECOMP_68K \
        "$@" -I lib/neogecomp/machine -I lib/neogecomp/recomp-common -I lib/zlib \
        -include "$tmp/declarations.h" -c "games345/ms$game/shared.cpp" -o "$tmp/video.o"
    "$CXX" -std=c++20 -O2 tests/soft_edges_test.cpp "$tmp/video.o" "$tmp/stubs.cpp" \
        -Wl,--gc-sections -o "$tmp/game"
    printf 'Metal Slug %s\n' "$game"
    run "$tmp/game"
done
