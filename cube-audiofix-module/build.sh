#!/usr/bin/env bash
# build.sh: Zygisk libraries + Magisk zip -> dist/nuvio-cube-audiofix-<version>.zip
# Needs the Android NDK: NDK=/path/to/ndk (or ANDROID_NDK_HOME / ANDROID_NDK_LATEST_HOME).
set -euo pipefail
cd "$(dirname "$0")"
NDK=${NDK:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}}
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
[ -x "$TC/clang++" ] || { echo "NDK not found (set NDK=...)" >&2; exit 1; }
VER=$(sed -n 's/^version=//p' module/module.prop | tr -d '\r')
OUT=dist/nuvio-cube-audiofix-$VER.zip
rm -rf build && mkdir -p build/zip/zygisk dist
for abi in armeabi-v7a:armv7a-linux-androideabi28 arm64-v8a:aarch64-linux-android28; do
  a=${abi%%:*}; t=${abi#*:}
  "$TC/clang++" --target=$t -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fno-exceptions -fno-rtti \
    -ffile-prefix-map="$PWD"=. -static-libstdc++ -Wall -Wextra -Wno-unused-parameter -Werror \
    -Wl,--gc-sections -Wl,--exclude-libs,ALL -Wl,-s jni/audiofix.cpp -o build/zip/zygisk/$a.so -llog
done
cp module/module.prop module/customize.sh README.md build/zip/
if [ -f settings-app/build/settings.apk ]; then cp settings-app/build/settings.apk build/zip/settings.apk; fi
(cd build/zip && zip -qr9 "../../$OUT" .)
ls -la "$OUT"
