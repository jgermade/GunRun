#!/bin/bash
# Builds Metal Slug XX: build.sh OUT [libs|engine|translate|game ...]   (no part named: all, in this order)
#   game/           our part of the game's program: wide picture, 60fps, options, menu rows, Score attack, test commands (metalslugxx_test.h)
#   menu/ shade/ attack/ capture/   the other games' menu, shader list and borders, Score attack and recorder, with XX's few differences
#   engine/         our part of the engine, rexglue: shaders, HDR, and the switches between engine and game (rex/options.h)
#   compat/         small headers that the compiler lacks
#   rexglue.patch   every line of rexglue itself that we changed; rexglue is the folder above, with the patch already in it.
#                   Its first lines say which commit it belongs to and how to put it in
#   ../metalslugxx/generated   the game's translated code, made here from the player's own copy (../Assets/58410972); never in the source folder
#   linux/          what cmake needs to know to build for Linux here on Windows
# SYSTEM=windows (the one that is shipped, Direct3D 12) | windows-vulkan (a test of the Vulkan half, never shipped) | linux | mac.
#   mac is built on a Mac (ARCH=arm64, or x86_64 for an Intel one); cmake, ninja and python3 are taken from the PATH there.
#   Each has its own folder for half-made files and its own src/out/PLATFORM.
# HIDE_PATHS=1: no folder names of this computer in the program (always so on Linux). On Windows still off: it changes the bytes.
# KEEP="-k 0": goes on after a file that does not compile, to see all of them.
# LIMIT=200: stops after so many seconds with exit code 75, so that others get their turn; the next call goes on.
set -e
HERE=$(cd "$(dirname "$0")" && (pwd -W 2>/dev/null || pwd)); SRC=$(dirname "$HERE"); XX=$(dirname "$SRC"); W=$(dirname "$(dirname "$XX")")
OUT=${1:?where to}; case $OUT in /*|?:*) ;; *) OUT=$PWD/$OUT ;; esac; shift; PARTS=${*:-libs engine translate game}

SYSTEM=${SYSTEM:-windows}
if [ $SYSTEM = mac ]; then CMAKE=${CMAKE:-cmake} NINJA=${NINJA:-ninja} PYTHON=${PYTHON:-python3} JOBS=${JOBS:-$(sysctl -n hw.ncpu)} ARCH=${ARCH:-arm64}; fi

# What differs from system to system
TOOLS=${TOOLS:-$W/llvm-mingw-20250613-ucrt-x86_64}; CMAKE=${CMAKE:-$W/cmake-3.31.6-windows-x86_64/bin/cmake.exe}; NINJA=${NINJA:-$W/ninja.exe}
JOBS=${JOBS:-3}
case $SYSTEM in
	windows) PLATFORM=win-amd64; EXE=.exe; SO=dll; O=objxx; ON=() ;;
	windows-vulkan) PLATFORM=win-amd64-vulkan; EXE=.exe; SO=dll; O=objvk; ON=(-DREXGLUE_USE_D3D12=OFF -DREXGLUE_USE_VULKAN=ON -DREXGLUE_OUT_SUFFIX=-vulkan) ;;
	linux) PLATFORM=linux-amd64; EXE=; SO=so; O=objlinux; HIDE_PATHS=1
		export XX_SDK=${XX_SDK:-../linux-sdk/sniper} XX_RT=$XX/$O/rt XX_PKG=$XX/$O/pkg-config.bat
		ON=("-DCMAKE_TOOLCHAIN_FILE=$HERE/linux/toolchain.cmake")
		# SDL asks the system for its sound libraries by the name behind the SDK's links (libpulse.so.0). Unpacked on Windows the links
		# are copies, and it took libpulse.so, which only developers' systems have: no sound. So: the full names
		for l in asound pulse pipewire-0.3 jack udev; do for f in "$XX_SDK/usr/lib/x86_64-linux-gnu/lib$l.so."*.*; do [ ! -f "$f" ] || { n=${l^^}; ON+=("-D${n//-/_}_LIB=$f"); }; done; done ;;
	mac) PLATFORM=mac-${ARCH/x86_64/amd64}; EXE=; SO=dylib; O=objmac-$ARCH; HIDE_PATHS=1	# (13.3: the first whose own C++ library writes numbers as text)
		ON=(-DCMAKE_OSX_ARCHITECTURES=$ARCH -DCMAKE_OSX_DEPLOYMENT_TARGET=${MACOS:-13.3}) ;;
	*) echo "SYSTEM=$SYSTEM?"; exit 1 ;;
esac
B=${TMPDIRXX:-$XX/$O}	# half-made files; may be thrown away
PYTHON=${PYTHON:-$W/py/python.exe}
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1798254300}	# 26 December 2026, 11:05
[ $SYSTEM = mac ] || export PATH="$(cygpath "$TOOLS")/bin:$PATH"
MADE=$SRC/out/$PLATFORM; GAME=$SRC/metalslugxx; GEN=$GAME/generated

configure() {
	mkdir -p "$B" "$GEN"; [ -f "$B/kernel.def" ] || echo EXPORTS > "$B/kernel.def"; [ -f "$B/noexport.rsp" ] || : > "$B/noexport.rsp"
	[ -f "$GEN/rexglue.cmake" ] || sed -E 's/\{\{ cmake_var\("([A-Za-z0-9_]+)"\) \}\}/${\1}/g; s/\{\{ entrypoint_out_dir \}\}/generated\/default/g; s/\{\{ names.snake_case \}\}/metalslugxx/g; s/\{\{ sdk_version \}\}/0.8.0/g' \
		"$SRC/resources/templates/init/rexglue_cmake.inja" > "$GEN/rexglue.cmake"
	# The same source gives the same program to the byte, wherever it is built: the places named in error messages stay those of
	# before our files had their own folder, and the date in the version is a fixed one (SOURCE_DATE_EPOCH, at the top)
	local M="-fno-file-reproducible -fmacro-prefix-map=$HERE/game=$GAME/src -fmacro-prefix-map=$HERE/engine/include=$SRC/include -fmacro-prefix-map=$HERE/engine=$SRC/src/ui -fmacro-prefix-map=$B=$XX/build/game"
	[ -z "$HIDE_PATHS" ] || M="-fno-file-reproducible -ffile-prefix-map=$W/= -ffile-prefix-map=$XX/="
	local F="-march=x86-64-v3 -I$HERE/compat -I$HERE/engine/include $M"
	local L X="-fms-extensions"; L=("-DCMAKE_SHARED_LINKER_FLAGS=-Wl,--export-all-symbols -Wl,@$B/noexport.rsp $B/kernel.def")
	if [ $SYSTEM = linux ]; then	# (everything is handed on there without lists; compat/ is for llvm-mingw only)
		L=(); X="-include $HERE/linux/first.h"; F="--gcc-install-dir=$XX_SDK/usr/lib/gcc-14/lib/gcc/x86_64-linux-gnu/14 -march=x86-64-v3 -I$HERE/engine/include $M -ffile-prefix-map=$XX_SDK/=sdk/"; mkdir -p "$XX_RT"
		cp "$XX_SDK/usr/lib/gcc/x86_64-linux-gnu/10/libgcc_eh.a" "$XX_RT/"; cp "$XX_SDK/lib/x86_64-linux-gnu/libgcc_s.so.1" "$XX_RT/libgcc_s.so"
		printf '@"%s" "%s" %%*\r\n' "$PYTHON" "$HERE/linux/pkgconfig.py" > "$XX_PKG"
	fi
	if [ $SYSTEM = mac ]; then	# (of compat/ only the one header Apple's C++ library lacks as well)
		mkdir -p "$B/compat"; cp "$HERE/compat/libcxx_clock_cast.h" "$B/compat/"; L=(); local NEWCXX=
		# Old Command Line Tools leave their C++ headers behind, and clang looks there before the SDK: then the SDK's own are named (as slug-src/tools/mac.py)
		[ ! -d /Library/Developer/CommandLineTools/usr/include/c++/v1 ] || NEWCXX="-nostdinc++ -cxx-isystem $(xcrun --show-sdk-path)/usr/include/c++/v1"
		X="$NEWCXX -include $HERE/linux/first.h"
		F="-I$B/compat -I$HERE/engine/include -ffile-prefix-map=$W/= -ffile-prefix-map=$XX/="; [ $ARCH != x86_64 ] || F="-march=x86-64-v2 $F"	# (Rosetta has no AVX2 before macOS 15)
		[ -e "$SRC/.git" ] || git init -q "$SRC"	# (thirdparty/ puts its patch into FFmpeg with git)
		"$PYTHON" "$HERE/mac/init_h.py" "$GEN/default/metalslugxx_init.h" || exit 1
	fi
	"$CMAKE" -S "$GAME" -B "$B" -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
		"${ON[@]}" "${L[@]}" -DPython3_EXECUTABLE="$PYTHON" \
		"-DCMAKE_C_FLAGS=$F" "-DCMAKE_CXX_FLAGS=$F $X -DREXGLUE_ENABLE_PERF_COUNTERS" \
		-DREXSDK_DIR="$SRC" -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_BUILD_TESTS=OFF > "$B/configure.txt" 2>&1 || { tail -20 "$B/configure.txt"; exit 1; }
}
make() { nice -n 19 "$NINJA" -C "$B" -j$JOBS $KEEP "$@" > "$B/last.txt" 2>&1 || { grep -m5 "error\|FAILED" "$B/last.txt"; exit 1; }; }
objects() {	# objects TARGET: compiles what TARGET is made of, a few files at a time
	[ $SYSTEM != mac ] || { make "$1"; return; }	# (all at once: its bash 3.2 has no mapfile)
	local L; L=$("$NINJA" -C "$B" -t inputs "$1" | tr '\\' '/' | grep '\.obj$\|\.o$\|\.res$' | sort -u)
	echo "$L" | while mapfile -n 12 -t S && [ ${#S[@]} -gt 0 ]; do [ $SECONDS -lt ${LIMIT:-999999} ] || exit 75; make "${S[@]}"; done
}
libs() {	case $SYSTEM in linux|mac) return 0 ;; esac	# the libraries, and the list of their names that the engine must not hand on
	local L="spdlog fmt SDL3 aes128 libavcodec libavutil mspack o1heap snappy xxhash" a f; local T=(); for a in $L; do
		f=$("$NINJA" -C "$B" -t targets all | sed -n "s/^\([^ ]*lib$a\.a\): .*/\1/p" | head -1); T+=("$f"); done
	for f in "${T[@]}"; do objects "$f"; make "$f"; done
	for a in $L; do llvm-nm --defined-only --extern-only -f just-symbols "$MADE/lib$a.a"; done 2>/dev/null | grep -vE ':$|^$|^\.' | sort -u | sed 's/^/--exclude-symbols=/' > "$B/noexport.new"
	keep noexport.rsp
}
engine() {	# librexruntime; the console's 360 system functions are called __imp__NAME, which the linker hands on only by name
	objects rexruntime
	case $SYSTEM in linux|mac) make rexruntime; return ;; esac
	{ echo EXPORTS; find "$B/rexglue-sdk/src" -name '*.obj' | while read o; do llvm-nm --defined-only --extern-only "$o"; done | awk '$2=="T" && $3 ~ /^__imp_/ {print "  " $3}' | sort -u; } > "$B/kernel.new"
	keep kernel.def; make rexruntime
}
keep() { local n=$B/${1%.*}.new; cmp -s "$n" "$B/$1" && rm "$n" || { mv "$n" "$B/$1"; rm -f "$MADE/librexruntime.$SO"; }; }	# (a new list: link again)
translate() {	[ $SYSTEM = windows ] || { [ -f "$GEN/default/sources.cmake" ] || { echo "first: SYSTEM=windows $0 $OUT libs engine translate"; exit 1; }; return 0; }	# PowerPC to C++, only when its settings are newer; files that come out the same keep their time
	[ -f "$GEN/default/sources.cmake" ] && [ ! "$GAME/metalslugxx_config.toml" -nt "$B/translated" ] && return
	objects rexglue; make rexglue
	mkdir -p "$B/before"; [ ! -d "$GEN/default" ] || cp -rp "$GEN/default/." "$B/before"
	(cd "$GAME" && nice -n 19 "$MADE/rexglue$EXE" codegen metalslugxx_manifest.toml) > "$B/translate.txt" 2>&1 || { tail -5 "$B/translate.txt"; exit 1; }
	local f n; for f in "$B"/before/*; do [ -f "$f" ] || continue; n=$GEN/default/$(basename "$f"); if cmp -s "$f" "$n"; then touch -r "$f" "$n"; else echo "changed: $(basename "$f")"; fi; done; rm -r "$B/before"
	touch "$B/translated"; configure
}
game() { objects metalslugxx; make metalslugxx; mkdir -p "$OUT"; cp "$B/metalslugxx$EXE" "$MADE/librexruntime.$SO" "$OUT/";
	# The shader presets live in the GunRun source tree, just as when packaging the complete trial.
	local slug=${SLUG:-$W/slug-src}; [ -d "$HERE/../shared/shaders/presets" ] && slug="$HERE/..";
	if [ -d "$slug/shared/shaders/presets" ]; then mkdir -p "$OUT/shaders"; cp -r "$slug/shared/shaders/presets/." "$OUT/shaders/"; fi; }

[ -f "$B/build.ninja" ] && [ ! "$HERE/build.sh" -nt "$B/build.ninja" ] || configure
for p in $PARTS; do $p; done
echo built
