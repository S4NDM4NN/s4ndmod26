#!/bin/bash
# Fail if any native library inside an APK/AAB is not built for 16 KB memory pages (Play requires it for apps that
# target Android 15 or later).  Every PT_LOAD segment of an arm64 library must be aligned to at least 0x4000.
# Usage: check-16kb.sh <file.apk|file.aab>     (needs the NDK's llvm-readelf: ANDROID_NDK_HOME)
set -euo pipefail
F="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
NDK="${ANDROID_NDK_HOME:-$HOME/.local/share/android/android-ndk-r27c}"
READELF="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
python3 -I - "$F" "$T" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
for n in z.namelist():
    if n.endswith('.so') and 'arm64-v8a' in n:
        z.extract(n, sys.argv[2])
PY
bad=0; n=0
while IFS= read -r so; do
  n=$((n+1))
  # the Align column of every LOAD line, as a number
  a=$("$READELF" -lW "$so" | awk '$1=="LOAD"{print $NF}' | while read -r v; do echo $((v)); done | sort -n | head -1)
  if [ "${a:-0}" -lt 16384 ]; then echo "NOT 16 KB aligned (align $a): ${so#$T/}"; bad=1; else echo "ok  ${so#$T/}"; fi
done < <(find "$T" -name '*.so' | sort)
[ "$n" -gt 0 ] || { echo "no arm64 libraries found in $F"; exit 1; }
exit $bad
