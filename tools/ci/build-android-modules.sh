#!/bin/bash
# Cross-compile the mod's client modules (cgame, ui) for Android arm64 with the NDK.
# These go into the mod pk3 as cgame.mp.arm64.so / ui.mp.arm64.so, so a pure server accepts Android clients (a client
# that loads its cgame/ui from outside the pk3 is rejected as "unpure").
# Used by the Dockerfile (game-android stage) and by tools/local/build_android.sh.
# Usage: build-android-modules.sh <repo root> <output dir> [work dir]
set -e
R="$(cd "$1" && pwd)"
OUT="$2"
WORK="${3:-$(mktemp -d)}"
NDK="${ANDROID_NDK_HOME:-$HOME/.local/share/android/android-ndk-r27c}"
API="${ANDROID_API:-29}"
export PATH="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
CC=aarch64-linux-android$API-clang
M="$R/mod/src"
mkdir -p "$OUT" "$WORK/ui" "$WORK/cgame"

mod_build() { # name, defines+includes, sources...
	local name=$1 flags=$2; shift 2
	local objs="" f o
	for f in "$@"; do
		o=$WORK/$name/$(echo "$f" | tr '/.' '__').o
		case $f in
			*.cpp) $CC++ -std=c++14 -c -Os -fPIC -fvisibility=hidden -w $flags -o "$o" "$f" & ;;
			*)     $CC -c -Os -fPIC -fvisibility=hidden -w $flags -o "$o" "$f" & ;;
		esac
		objs="$objs $o"
	done
	wait
	$CC++ -shared -Wl,-z,max-page-size=16384 -o "$OUT/$name.mp.arm64.so" $objs -llog -ldl -lm
}

# cgame and ui follow mod/src/*/Jamfile (the mod's own q_shared.c etc.)
(cd "$M/ui" && mod_build ui "-DUI_EXPORTS -I../game -I../../main/ui_mp" ui_*.c ../game/bg_misc.c ../game/q_math.c ../game/q_shared.c)
(cd "$M/cgame" && mod_build cgame "-DCGAMEDLL -I../game -I../ui -I../../../omnibot/Common" ../game/bg_*.c cg_*.c *.cpp ../game/q_math.c ../game/q_shared.c ../ui/ui_shared.c)
