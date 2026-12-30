#!/bin/sh
# ROM-free checks for the optional composed-image shader used in MS6 and XX.
# Build and invoke the same slug-go --list-features entrypoint the launcher uses.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for s in 7zAlloc 7zArcIn 7zBuf 7zCrc 7zCrcOpt 7zDec 7zStream Bcj2 Bra Bra86 BraIA64 CpuArch Delta Lzma2Dec LzmaDec Ppmd7 Ppmd7Dec; do
    "${CC:-cc}" -O0 -c -DZ7_EXTRACT_ONLY -DZ7_PPMD_SUPPORT "launcher/recomp-common/lzma/$s.c" -o "$tmp/$s.o"
done
"${CXX:-c++}" -std=c++17 -O0 -w -Ilauncher/recomp-common ${SDL_CPPFLAGS:-} \
    launcher/slug/go.cpp launcher/recomp-common/settings.cpp launcher/recomp-common/archive.cpp \
    "$tmp/"*.o -lz -pthread -ldl -o "$tmp/mslug6"
cp "$tmp/mslug6" "$tmp/mslugxx"
cp "$tmp/mslug6" "$tmp/mslug3"
"$tmp/mslug3" --list-features | grep "^soft_edges[[:space:]]" > "$tmp/mslug3.features"
for game in mslug6 mslugxx; do
    "$tmp/$game" --list-features | grep '^shader[[:space:]]' > "$tmp/$game.features"
done
python3 - "$tmp" <<'PY'
from pathlib import Path
import sys
tmp=Path(sys.argv[1])
neo=(tmp/"mslug3.features").read_text().strip().split("\t")
assert neo[0]=="soft_edges" and neo[5]=="Off|On",neo
print("Neo Geo launcher: native Soft edges available")
for game in ("mslug6", "mslugxx"):
    row=(tmp/(game+".features")).read_text().strip().split("\t")
    assert len(row)==8, row
    labels, ids, numbered=map(lambda s:s.split("|"), row[5:])
    assert len(labels)==len(ids)
    assert ids[labels.index("Soft edges (screen)")]=="soft-edges-screen"
    assert ids[0]=="off" and ids[-1]=="your-own"
    assert numbered == ["off","crt","crt-lottes","crt-royale","crt-guest","crt-light",
                        "scanlines-light","scanlines-strong","scanlines-ossc","scanlines-dark",
                        "xbrz","scalefx","your-own","crt-newpixie","sharp-bilinear","bilinear"]
    print(game, "launcher settings: PASS")
p=Path("shared/shaders/presets/slug/soft-edges-screen.slangp")
values=dict(line.split(' = ') for line in p.read_text().splitlines())
assert values["shaders"]=='"2"'
assert values["scale_type0"]=='"source"' and values["scale0"]=='"1.0"'
assert values["filter_linear0"]==values["filter_linear1"]=='"false"'
for key in ('shader0', 'shader1'):
    assert (p.parent/values[key].strip('"')).is_file()
print("preset dependencies and native-size first pass: PASS")
PY
python3 tests/test_soft_edges_screen_shader.py
