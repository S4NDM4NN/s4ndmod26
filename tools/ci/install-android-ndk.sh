#!/bin/bash
# Install a trimmed Android NDK (just the arm64 C/C++ cross toolchain, ~320 MB instead of ~2 GB) for building the
# mod's cgame/ui client modules.  Used by Dockerfile.build-base (android-build-base stage).
# Usage: install-android-ndk.sh <version, e.g. r27c> <destination dir>
# NDK_ZIP=<path> uses an already downloaded zip instead of fetching it.
set -euo pipefail
VERSION="$1"
DEST="$2"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

ZIP="${NDK_ZIP:-$WORK/ndk.zip}"
if [ -z "${NDK_ZIP:-}" ]; then
	curl -fsSL -o "$ZIP" "https://dl.google.com/android/repository/android-ndk-${VERSION}-linux.zip"
fi
unzip -q "$ZIP" "android-ndk-${VERSION}/toolchains/llvm/prebuilt/linux-x86_64/*" "android-ndk-${VERSION}/source.properties" \
	"android-ndk-${VERSION}/build/*" "android-ndk-${VERSION}/sources/android/cpufeatures/*" -d "$WORK"

SRC="$WORK/android-ndk-${VERSION}/toolchains/llvm/prebuilt/linux-x86_64"
DST="$DEST/toolchains/llvm/prebuilt/linux-x86_64"
CLANG_VER="$(ls "$SRC/lib/clang")"
mkdir -p "$DST/bin" "$DST/lib/clang/$CLANG_VER/lib/linux" "$DST/sysroot/usr/lib" "$DST/sysroot/usr/include"

# compiler driver, linker, archiver and the target wrappers (everything else in bin/ is tooling we do not use)
for f in clang clang++ "clang-${CLANG_VER}" ld ld.lld lld llvm-ar llvm-ranlib llvm-strip llvm-objcopy llvm-nm \
		aarch64-linux-android29-clang aarch64-linux-android29-clang++; do
	cp -a "$SRC/bin/$f" "$DST/bin/"
done
# lld links libxml2 from ../lib
cp -a "$SRC"/lib/libxml2.so "$SRC"/lib/libxml2.so.2 "$DST/lib/"
# compiler headers, the arm64 runtime (builtins + libunwind), and the arm64 sysroot
cp -a "$SRC/lib/clang/$CLANG_VER/include" "$DST/lib/clang/$CLANG_VER/"
cp -a "$SRC/lib/clang/$CLANG_VER/lib/linux/libclang_rt.builtins-aarch64-android.a" "$SRC/lib/clang/$CLANG_VER/lib/linux/aarch64" \
	"$DST/lib/clang/$CLANG_VER/lib/linux/"
cp -a "$SRC/sysroot/usr/include/." "$DST/sysroot/usr/include/"
for a in arm-linux-androideabi i686-linux-android x86_64-linux-android riscv64-linux-android; do
	rm -rf "$DST/sysroot/usr/include/$a"
done
cp -a "$SRC/sysroot/usr/lib/aarch64-linux-android" "$DST/sysroot/usr/lib/"
cp -a "$WORK/android-ndk-${VERSION}/source.properties" "$DEST/"
# the cmake toolchain file (build/cmake) that SDL2, gl4es and the OpenXR loader are built with: under 1 MB
cp -a "$WORK/android-ndk-${VERSION}/build" "$DEST/"
# SDL2 compiles the NDK's cpu-features source
mkdir -p "$DEST/sources/android"
cp -a "$WORK/android-ndk-${VERSION}/sources/android/cpufeatures" "$DEST/sources/android/"
echo "installed NDK ${VERSION} (arm64 toolchain only) in $DEST"
