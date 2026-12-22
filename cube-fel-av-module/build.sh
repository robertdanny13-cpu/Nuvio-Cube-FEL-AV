#!/usr/bin/env bash
# build.sh: host tests + Zygisk libraries + Magisk zip -> dist/nuvio-cube-fel-av-<version>.zip
# Needs the Android NDK: NDK=/path/to/ndk (or ANDROID_NDK_LATEST_HOME / ANDROID_NDK_HOME).
set -euo pipefail
cd "$(dirname "$0")"
NDK=${NDK:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-}}}
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
[ -x "$TC/clang++" ] || { echo "NDK not found (set NDK=...)" >&2; exit 1; }
VER=$(sed -n 's/^version=//p' module/module.prop | tr -d '\r')
OUT=dist/nuvio-cube-fel-av-$VER.zip
rm -rf build && mkdir -p build/zip/zygisk dist
for t in codec_policy_test eos_filter_test; do
  g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -Werror tests/$t.cpp -o build/$t
  build/$t
done
for abi in armeabi-v7a:armv7a-linux-androideabi26 arm64-v8a:aarch64-linux-android26; do
  a=${abi%%:*}; t=${abi#*:}
  "$TC/clang++" --target=$t -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fno-exceptions -fno-rtti \
    -ffile-prefix-map="$PWD"=. -static-libstdc++ -Wall -Wextra -Werror -Wl,--gc-sections \
    -Wl,--exclude-libs,ALL -Wl,-s jni/nuvio_fel.cpp -o build/zip/zygisk/$a.so -llog -ldl
done
cp module/module.prop module/customize.sh lib/libdvfelplay.so README.md LICENSE build/zip/
if [ -f settings-app/build/settings.apk ]; then cp settings-app/build/settings.apk build/zip/settings.apk; fi
if grep -aqE "/home/|/Users/" build/zip/zygisk/*.so; then echo "personal path in binary" >&2; exit 1; fi
(cd build/zip && zip -qr9 "../../$OUT" .)
ls -la "$OUT"
