#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
CC=${CC:-cc}
CXX=${CXX:-c++}
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror -c games12/soft_edges.cpp -o "$tmp/soft.o"
for entry in ms1:1:toolkit1 ms2:2:toolkit2 ms2:3:toolkit2 msx:4:toolkit2; do
    g=${entry%%:*}; rest=${entry#*:}; n=${rest%%:*}; t=${rest#*:}
    set -- -std=gnu11 -O1 -DNG_HAVE_SDL '-DMUSASHI_CNF="ng_musashi_conf.h"' \
       -DSLUG_MS1=1 -DSLUG_MS2=2 -DSLUG_MS2T=3 -DSLUG_MSX=4 "-DSLUG_GAME=$n" \
       "-Ilib/$t/include" "-Ilib/$t/src" "-Ilib/$t/ext/musashi" "-Ilib/$t/ext/stb" -Ishared/training
    "$CC" "$@" -c "games12/$g/video.c" -o "$tmp/video.o"
    "$CC" "$@" -c tests/soft_edges12_test.c -o "$tmp/test.o"
    "$CXX" "$tmp/video.o" "$tmp/test.o" "$tmp/soft.o" -lm -o "$tmp/test"
    "$tmp/test"
done
