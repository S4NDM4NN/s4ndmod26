#!/bin/bash
# Cross-compile s4ndmod26 for Android arm64 (phone + Quest 3) with the NDK, in a scratch tree.
# Mirrors tools/local/build_wasm.sh: mod sources are synced over a copy of iortcw/ and built with its Makefile.
# Usage: tools/local/build_android.sh [modules|client]   (default: modules)
set -e
R="$(cd "$(dirname "$0")/../.." && pwd)"
NDK="${ANDROID_NDK_HOME:-$HOME/.local/share/android/android-ndk-r27c}"
API="${ANDROID_API:-29}"
S="${ANDROID_WORK:-$HOME/.cache/s4ndmod26-android}"
W=$S/wb
export PATH="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH"
CC=aarch64-linux-android$API-clang
mkdir -p $W/iortcw $W/third_party
cp -ru $R/iortcw/. $W/iortcw/ 2>/dev/null || true
cp -r $R/third_party/zlib $W/third_party/ 2>/dev/null || true
sync_dir() { for f in "$1"/*; do [ -f "$f" ] || continue; cmp -s "$f" "$2/$(basename $f)" || cp --remove-destination "$f" "$2/"; done; }
sync_dir $R/mod/src/cgame $W/iortcw/code/cgame
sync_dir $R/mod/src/ui $W/iortcw/code/ui
sync_dir $R/mod/src/game $W/iortcw/code/game
mkdir -p $W/iortcw/main/ui_mp && cp $R/mod/main/ui_mp/menudef.h $W/iortcw/main/ui_mp/
cd $W/iortcw
[ -f code/game/g_version.h ] || printf '#pragma once\n#define MOD_BUILD_VERSION "S4NDMoD android"\n' > code/game/g_version.h
for f in adler32 compress crc32 deflate trees zutil uncompr inflate inffast inftrees; do cmp -s $W/third_party/zlib/$f.c code/game/zlib_$f.c || cp $W/third_party/zlib/$f.c code/game/zlib_$f.c; done
for h in $W/third_party/zlib/*.h; do cmp -s $h code/game/$(basename $h) || cp $h code/game/; done
COMMON="S4ND_ANDROID=1 PLATFORM=linux ARCH=arm64 CC=$CC BUILD_STANDALONE=1 USE_INTERNAL_LIBS=0 BUILD_DIR=$S/eb"
case "${1:-modules}" in
 modules) # 16 KB page size: Play requires every native library of an app that targets Android 15+ to be built for it
  make -j16 $COMMON "SHLIBLDFLAGS=-shared \$(LDFLAGS) -Wl,-z,max-page-size=16384" BUILD_CLIENT=0 BUILD_SERVER=0 BUILD_GAME_SO=1 BUILD_GAME_QVM=0 release > $S/modules.log 2>&1 || { grep -E "error|\*\*\*" $S/modules.log | head -30; exit 1; }
  # cgame and ui: the same script CI uses for the mod pk3
  OUT=$S/eb/release-linux-arm64/main; mkdir -p $OUT
  ANDROID_NDK_HOME=$NDK ANDROID_API=$API $R/tools/ci/build-android-modules.sh $R $OUT $S/modobj
 ;;
 client)
  # The engine is linked as libmain.so (SDL's Android activity loads it and calls SDL_main), so everything needs -fPIC.
  # Not built yet here: OpenAL, curl, vorbis/opus, voip, freetype (each needs its own Android build), gl4es wiring.
  rm -rf $S/eb/release-linux-arm64/{client,renderer,splines}
  make -k -j16 CC="$CC -fPIC" CXX="$CC++ -fPIC" S4ND_ANDROID=1 PLATFORM=linux ARCH=arm64 BUILD_STANDALONE=1 USE_INTERNAL_LIBS=0 USE_INTERNAL_JPEG=1 \
    BUILD_DIR=$S/eb BUILD_CLIENT=1 BUILD_SERVER=0 BUILD_GAME_SO=0 BUILD_GAME_QVM=0 BUILD_RENDERER_OPENGL1=1 BUILD_RENDERER_OPENGL2=0 BUILD_RENDERER_REND2=0 \
    USE_RENDERER_DLOPEN=0 USE_OPENAL=0 USE_OPENAL_DLOPEN=0 USE_CURL=0 USE_CURL_DLOPEN=0 USE_CODEC_VORBIS=0 USE_CODEC_OPUS=0 USE_VOIP=0 USE_MUMBLE=0 USE_FREETYPE=0 \
    SDL_CFLAGS="-I$S/src/SDL2-2.30.9/include -I$S/gl4es-opt/include -I$S/src/OpenXR-SDK/include" SDL_LIBS="-L$S/sdl-build -lSDL2" release > $S/client.log 2>&1 || true
  grep -E "error:" $S/client.log | grep -v "undefined symbol: main" | head -30
  B=$S/eb/release-linux-arm64
  $CC++ -shared -o $S/libmain.so $(find $B/client $B/renderer $B/splines -name "*.o") $S/gl4es-opt/lib/libGL.a -L$S/sdl-build -lSDL2 -L$S/xr-build/src/loader -lopenxr_loader -llog -landroid -ldl -lm -lz -lGLESv2 -lEGL -Wl,--no-undefined -Wl,-z,max-page-size=16384
  echo $S/libmain.so ;;

 apk)
  # Debug APK: android/ project + SDL's Java glue + the libs from the 'modules' and 'client' steps.
  A=$S/apk; rm -rf $A; mkdir -p $A && cp -r $R/android/. $A/
  cp -r $S/src/SDL2-2.30.9/android-project/app/src/main/java/org $A/app/src/main/java/
  # The soft keyboard's own action key (the check mark on the headset's keyboard, "Send"/"Done" on a phone's) should
  # press Return in the game, not just close the keyboard: ask for a Send action, and for a single-line field (a multi-line
  # field makes the action key a newline, which the game doesn't use).
  SA=$A/app/src/main/java/org/libsdl/app/SDLActivity.java
  sed -i 's/outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI |/outAttrs.imeOptions = EditorInfo.IME_ACTION_SEND | EditorInfo.IME_FLAG_NO_EXTRACT_UI |/; s/InputType.TYPE_TEXT_FLAG_MULTI_LINE;/InputType.TYPE_TEXT_VARIATION_NORMAL;/' $SA
  # ...and the action key itself (the check mark / send arrow) is pressed as Return straight into the game, and closes the
  # keyboard.  (Plain sed and a snippet file: the Android image has no python.)
  cat > $A/ime_action.java <<'JAVA'

    @Override
    public boolean performEditorAction(int actionCode) {
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_ENTER);
        SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ENTER);
        if (SDLActivity.mTextEdit != null) {
            InputMethodManager imm = (InputMethodManager) SDL.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
            imm.hideSoftInputFromWindow(SDLActivity.mTextEdit.getWindowToken(), 0);
            SDLActivity.mScreenKeyboardShown = false;
        }
        return true;
    }
JAVA
  sed -i '/protected String mCommittedText = "";/r '$A/ime_action.java $SA
  grep -q IME_ACTION_SEND $SA && grep -q TYPE_TEXT_VARIATION_NORMAL $SA && grep -q performEditorAction $SA || { echo "SDL keyboard patch did not apply"; exit 1; }
  cp -r $S/src/SDL2-2.30.9/android-project/app/src/main/res/mipmap* $A/app/src/main/res/
  cp -r $R/android/app/src/main/res/mipmap* $A/app/src/main/res/      # the S4NDMoD icon replaces SDL's default
  cp -r $S/src/SDL2-2.30.9/android-project/gradle $S/src/SDL2-2.30.9/android-project/gradlew $A/
  sed -i "s#gradle-8.1.1-bin.zip#gradle-8.11.1-bin.zip#" $A/gradle/wrapper/gradle-wrapper.properties   # the Android Gradle plugin we use needs it
  J=$A/app/jniLibs/arm64-v8a; mkdir -p $J
  cp $S/libmain.so $S/sdl-build/libSDL2.so $J/
  cp $S/xr-build/src/loader/libopenxr_loader.so $J/
  cp $NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so $J/
  for m in cgame ui qagame; do cp $S/eb/release-linux-arm64/main/$m.mp.arm64.so $J/lib$m.mp.arm64.so; done
  # ANDROID_PK3: the mod pk3 to ship inside the app (assets/); the setup activity puts it in place on first start.
  # the table of official retail paks, shared with the launcher and the browser, for the import screen
  mkdir -p $A/app/src/main/assets && cp $R/launcher/retail_paks.json $A/app/src/main/assets/
  [ -n "${ANDROID_PK3:-}" ] && { mkdir -p $A/app/src/main/assets && cp "$ANDROID_PK3" $A/app/src/main/assets/; }
  printf 'sdk.dir=%s\n' "${ANDROID_SDK_ROOT:-$HOME/.local/share/android/sdk}" > $A/local.properties
  export JAVA_HOME="${JAVA_HOME:-$(ls -d $HOME/.local/share/android/jdk-17*)}" PATH="$JAVA_HOME/bin:$PATH"
  # ANDROID_VERSION_CODE / ANDROID_VERSION_NAME: stamped into the manifest (CI sets them).
  # ANDROID_BUILD=release: the non-debuggable store build, signed when S4ND_KEYSTORE* are set.
  # ANDROID_BUNDLE=1 (with ANDROID_BUILD=release): the .aab Play wants, in place of the APK.
  VARIANT=Debug; [ "${ANDROID_BUILD:-debug}" = release ] && VARIANT=Release
  TASK=assemble$VARIANT; [ -n "${ANDROID_BUNDLE:-}" ] && TASK=bundle$VARIANT
  (cd $A && ./gradlew --no-daemon $TASK ${ANDROID_VERSION_CODE:+-PversionCode=$ANDROID_VERSION_CODE} ${ANDROID_VERSION_NAME:+-PversionName=$ANDROID_VERSION_NAME} > $S/apk.log 2>&1) || { tail -30 $S/apk.log; exit 1; }
  if [ -n "${ANDROID_BUNDLE:-}" ]; then ls -la $A/app/build/outputs/bundle/$(echo $VARIANT | tr A-Z a-z)/*.aab; else ls -la $A/app/build/outputs/apk/$(echo $VARIANT | tr A-Z a-z)/*.apk; fi ;;
esac
find $S/eb -name "*.so"
