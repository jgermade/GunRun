#!/bin/bash
# nodraw
# Builds Metal Slug 6: build.sh OUT [core|game|player ...]   (no part named: all three)
#   player/         the program with the window, the menu and the sound: ms6play
#   core/           what we put into the emulator core: wide picture, 60fps, artwork at the sides
#   flycast.patch   every line of Flycast itself that we changed; Flycast is the folder above, with core/ and the patch already in it
#   linux.sh, linux.cmake   the same for Linux: SYSTEM=linux build.sh OUT
#   mac.sh   the same on a Mac: SYSTEM=mac build.sh OUT
#   ../../gen       the game's translated code, made from the player's ROM (scripts/gen.sh); never in the source folder
# The menu, shaders, score attack and recorder are the other games' own files, read from slug-src (never changed from here); its libraries from slug-private.
set -e
HERE=$(cd "$(dirname "$0")" && (pwd -W 2>/dev/null || pwd)); FLY=$(dirname "$HERE"); MS6=$(dirname "$FLY"); P=$(dirname "$MS6"); W=$(dirname "$P")
OUT=${1:?where to}; case $OUT in /*|?:*) ;; *) OUT=$PWD/$OUT ;; esac; shift; PARTS=${*:-core game player}
TMP=${TMPDIR6:-$MS6/obj6}	# half-made files; may be thrown away

# What differs from system to system
TOOLS=${TOOLS:-$W/llvm-mingw-20250613-ucrt-x86_64}
SYSTEM=${SYSTEM:-windows}; [ $SYSTEM = windows ] || . "$HERE/$SYSTEM.sh"	# SYSTEM=linux: linux.sh gives its own values for the names below
CXX=${CXX:-$TOOLS/bin/x86_64-w64-mingw32-clang++.exe}
PRIVATE=${SLUG_PRIVATE:-$W/slug-private}
SDL=${SDL:-$PRIVATE/sdk/SDL3}; SDLLIB=${SDLLIB:-$PRIVATE/parts/engine/SDL3.dll}
CMAKE=${CMAKE:-$W/cmake-3.31.6-windows-x86_64/bin/cmake.exe}; NINJA=${NINJA:-$W/ninja.exe}
TOOLCHAIN=${TOOLCHAIN--DCMAKE_TOOLCHAIN_FILE=$FLY/vnba/tools/mingw-toolchain.cmake}
SO=${SO:-dll}; EXE=${EXE-.exe}; SYSLIBS=${SYSLIBS--luser32 -lgdi32}
ZLIBINC=${ZLIBINC:-$MS6/thirdparty/include}; ZLIBLIB=${ZLIBLIB:-$MS6/thirdparty/lib/libz.a}; JOBS=${JOBS:-3}
GAMELIB=${GAMELIB:-ms6_game.dll}; GAMELINK=${GAMELINK:--static -Wl,--exclude-all-symbols -s}; PLAYLINK=${PLAYLINK:--static}; ENCODERS=${ENCODERS:-$PRIVATE/objects/neogecomp/libvideo_encoders.a}; LIBRASHADER=${LIBRASHADER:-$PRIVATE/parts/engine/librashader.$SO}
# The other games' files
SLUG=${SLUG:-$W/slug-src}; SHARED=$SLUG/shared; LAUNCHER=$SLUG/launcher; NEO=$SLUG/lib/neogecomp

# HIDE_PATHS=1: the source paths kept in the core's messages begin with "ms6" and not with this computer's folders and user name. Off for now
HIDE_PATHS=${HIDE_PATHS:-0}; HIDE=; CORE=$TMP/core; [ "$HIDE_PATHS" = 1 ] && { HIDE="-ffile-prefix-map=$MS6=ms6"; CORE=$TMP/core-hidden; }

mkdir -p "$OUT" "$TMP"
core() {
	export LLVM_MINGW=$TOOLS; [ "$HIDE" ] && export CFLAGS="$HIDE $CFLAGS" CXXFLAGS="$HIDE $CXXFLAGS"	# (cmake reads these when it sets the folder up)
	[ -f "$CORE/build.ninja" ] || [ -f "$CORE/Makefile" ] || "$CMAKE" -S "$FLY" -B "$CORE" -G "${GENERATOR:-Ninja}" -DCMAKE_MAKE_PROGRAM="$NINJA" -DCMAKE_BUILD_TYPE=Release $TOOLCHAIN -DLIBRETRO=ON -DMS6_MINIMAL=ON \
		-DUSE_BREAKPAD=OFF -DUSE_LUA=OFF -DUSE_OPENMP=OFF -DUSE_DX9=OFF -DUSE_DX11=OFF -DUSE_VULKAN=OFF -DWITH_SYSTEM_ZLIB=ON -DZLIB_LIBRARY="$ZLIBLIB" -DZLIB_INCLUDE_DIR="$ZLIBINC" "${COREOPT[@]}"
	nice "$NINJA" -C "$CORE" -j $JOBS
	cp "$CORE/flycast_libretro.$SO" "$OUT/"
}
game() {	# only what is newer is compiled again
	mkdir -p "$TMP/game"; cd "$FLY"
	export CXX F="-std=c++17 -O2 -fno-strict-aliasing -w -DNDEBUG -DTARGET_NO_AREC -Icore -Icore/deps -Icore/deps/nowide/include $GAMEOPT"
	for f in "${GEN:-$MS6/gen}"/aot_gen_*.cpp core/hw/sh4/aot/aot_dll_shim.cpp; do o=$TMP/game/$(basename "$f" .cpp).o; [ "$o" -nt "$f" ] || printf '%s\n%s\n' "$f" "$o"; done |
		nice xargs ${XARGS--r} -P $JOBS -n 2 sh -c '"$CXX" $F -c "$0" -o "$1.part" && mv "$1.part" "$1"'
	"$CXX" -shared -o "$OUT/$GAMELIB" "$TMP"/game/*.o $GAMELINK
}
player() {
	local O=$TMP/player; mkdir -p "$O"; cd "$HERE/player"
	cc() { nice "$CXX" -std=gnu++20 -O2 -w -DNDEBUG $TARGET $HIDE "${@:3}" -c "$1" -o "$O/$2.o"; }
	local MENU=(-I$SHARED/look/recomp-common -I$NEO/recomp-common -I$SHARED -I$LAUNCHER/recomp-common)
	local DRAW=(-I$SHARED/shaders/shading -I$SHARED/shaders/common -I$SHARED/look/recomp-common -I$NEO/runtime -I$NEO/port -I$NEO/recomp-common -I$NEO/third_party -I$SDL/include)
	# ours
	cc menu6.cpp menu6 -idirafter $SHARED/training "${MENU[@]}" -I$SDL/include
	cc buttons6.cpp buttons6 "${MENU[@]}" -I$SDL/include
	cc over6.cpp over6 -I$LAUNCHER/port -I$LAUNCHER/recomp-common
	cc wait6.cpp wait6 -I$LAUNCHER/port -I$LAUNCHER/recomp-common
	cc shade6.cpp shade6 "${DRAW[@]}"
	cc ms6play.cpp ms6play -Iattackhud -I$SHARED/training -I$LAUNCHER/recomp-common -I$SHARED -I$FLY/core/deps/libretro-common/include -I$ZLIBINC -I$SDL/include
	# the other games'
	cc $SHARED/look/recomp-common/menu.cpp menu "${MENU[@]}"
	cc $SHARED/shaders/shading/shading.cpp shading "${DRAW[@]}"
	cc $SHARED/shaders/common/slug_border.cpp border "${DRAW[@]}"
	cc $NEO/recomp-common/settings.cpp settings "${DRAW[@]}"
	cc $SHARED/shaders/common/slug_hdr_vk.cpp hdr "${DRAW[@]}"
	# theirs with a few numbers of this machine: one speed only in the score attack; 59.8266 pictures and 44100 sounds a second, twice the size at most in the recorder
	swap() { local from=$1 to=$2; shift 2; cp "$from" "$to"; while [ $# -gt 0 ]; do grep -qF -- "$1" "$to" || { echo "$from has changed: $1"; exit 1; }; A=$1 B=$2 perl -pi -e 'BEGIN{binmode STDIN;binmode STDOUT} s/\Q$ENV{A}\E/$ENV{B}/' "$to"; shift 2; done; }
	swap $SHARED/training/slug_attack.cpp $O/attack6.cpp '"speed=" + (fast ? "optimized" : "arcade") + " rapid_fire="' '"rapid_fire="' ' + " vulcan_fix=" + (vulcan ? "1" : "0")' ''
	swap $SHARED/slug_capture.cpp $O/capture6.cpp '12000000.0 / 202752' 59.8266 '8000000.0 / 144' 44100.0
	swap $SHARED/slug_capture.h $O/slug_capture.h 'define SLUG_CAP_TIMES 3' 'define SLUG_CAP_TIMES 2'
	cc $O/attack6.cpp attack -Iattackhud -I$SHARED/training "${MENU[@]}"
	cc $O/capture6.cpp capture "${MENU[@]}" -I$NEO/third_party -I$LAUNCHER/port -I$SLUG/lib/faac/include
	local utf8=(); [ $SYSTEM != windows ] || { "$TOOLS/bin/windres" -O coff "$SHARED/utf8.rc" "$O/utf8.o"; utf8=(utf8.o); }	# its text is UTF-8: folders with any letters
	cd "$O"; "$CXX" $PLAYLINK "${utf8[@]}" ms6play.o menu6.o buttons6.o over6.o wait6.o menu.o shade6.o shading.o border.o settings.o attack.o hdr.o capture.o "$ENCODERS" "$SDLLIB" "$ZLIBLIB" -o "$OUT/ms6play$EXE" $SYSLIBS
	cp "$SDLLIB" "$OUT/"; [ "$LIBRASHADER" = none ] || cp "$LIBRASHADER" "$OUT/"; cp -r "$PRIVATE/parts/engine/shaders" "$PRIVATE/parts/engine/borders" "$OUT/"
	cp -r "$SHARED/shaders/presets/." "$OUT/shaders/"
}
for part in $PARTS; do $part; echo "$part done"; done
