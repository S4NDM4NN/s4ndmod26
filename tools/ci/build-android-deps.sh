#!/bin/bash
# Build the libraries the Android app bundles: SDL2, gl4es (OpenGL on top of GLES) and the OpenXR loader (for the
# Quest), in the layout tools/local/build_android.sh expects under its work directory:
#   <work>/src/SDL2-2.30.9/{include,android-project}   <work>/sdl-build/libSDL2.so
#   <work>/gl4es-opt/{lib/libGL.a,include}             <work>/xr-build/src/loader/libopenxr_loader.so
#   <work>/src/OpenXR-SDK/include
# Used by Dockerfile.build-base (android-apk-build-base); the versions below are the ones the app was developed with.
# Usage: build-android-deps.sh <work dir>      (needs cmake, make, git, curl and the NDK in ANDROID_NDK_HOME)
set -euo pipefail
S="$(mkdir -p "$1" && cd "$1" && pwd)"
NDK="${ANDROID_NDK_HOME:?ANDROID_NDK_HOME is not set}"
API="${ANDROID_API:-29}"
SDL_VERSION=2.30.9
OPENXR_TAG=release-1.1.43
TC="-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5"
JOBS="$(nproc)"
mkdir -p "$S/src"
cd "$S"

# SDL2: the shared library, plus its Java glue and gradle wrapper (android-project) for the app
curl -fsSL "https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/SDL2-${SDL_VERSION}.tar.gz" | tar xz -C src
cmake -S "src/SDL2-${SDL_VERSION}" -B sdl-build $TC "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF
cmake --build sdl-build -j"$JOBS"

# gl4es: static, no X11, no EGL wrapper (SDL creates the context itself), logging to logcat.  Pinned: the app was developed and tested against this commit, and the
# app crashes in realize_glenv() on the first draw without NOEGL.
GL4ES_COMMIT=ec16bedd8819c475326f4f1a3063772c6d986e06
mkdir -p src/gl4es && git -C src/gl4es init -q && git -C src/gl4es fetch -q --depth=1 https://github.com/ptitSeb/gl4es.git "$GL4ES_COMMIT" \
	&& git -C src/gl4es checkout -q FETCH_HEAD
cmake -S src/gl4es -B gl4es-build $TC -DNOX11=ON -DNOEGL=ON -DSTATICLIB=ON -DNO_LOADER=ON -DNO_INIT_CONSTRUCTOR=ON -DUSE_ANDROID_LOG=ON
cmake --build gl4es-build -j"$JOBS"
mkdir -p gl4es-opt/lib gl4es-opt/include
cp "$(find src/gl4es gl4es-build -name libGL.a | head -n1)" gl4es-opt/lib/
cp -r src/gl4es/include/. gl4es-opt/include/

# OpenXR loader
git clone --depth=1 --branch "$OPENXR_TAG" https://github.com/KhronosGroup/OpenXR-SDK.git src/OpenXR-SDK
cmake -S src/OpenXR-SDK -B xr-build $TC "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384" -DBUILD_API_LAYERS=OFF -DBUILD_TESTS=OFF -DBUILD_TESTING=OFF
cmake --build xr-build -j"$JOBS" --target openxr_loader

# keep only what the app build reads
rm -rf gl4es-build src/gl4es "src/SDL2-${SDL_VERSION}/test" "src/SDL2-${SDL_VERSION}/src" "src/SDL2-${SDL_VERSION}/docs"
find sdl-build -mindepth 1 -maxdepth 1 ! -name libSDL2.so -exec rm -rf {} +
find xr-build -mindepth 1 -maxdepth 1 ! -name src -exec rm -rf {} +
find xr-build/src -mindepth 1 -maxdepth 1 ! -name loader -exec rm -rf {} +
find xr-build/src/loader -mindepth 1 -maxdepth 1 ! -name libopenxr_loader.so -exec rm -rf {} +
find src/OpenXR-SDK -mindepth 1 -maxdepth 1 ! -name include -exec rm -rf {} +
ls -la sdl-build/libSDL2.so gl4es-opt/lib/libGL.a xr-build/src/loader/libopenxr_loader.so
