#!/usr/bin/env bash
# Builds the settings app without Gradle: aapt2 + javac + d8 + apksigner from the Android SDK.
# Signing: KEYSTORE/KEY_ALIAS/KEY_PASS from the environment, else a throwaway key (warns).
set -euo pipefail
cd "$(dirname "$0")"
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:?set ANDROID_HOME}}
BT=$SDK/build-tools/$(ls "$SDK/build-tools" | sort -V | tail -n1)
JAR=$SDK/platforms/$(ls "$SDK/platforms" | grep -v -i -E "beta|preview|ext" | sort -V | tail -n1)/android.jar
echo "build-tools: $BT"; echo "android.jar: $JAR"
rm -rf build && mkdir -p build/gen build/classes build/dex
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -I "$JAR" --manifest AndroidManifest.xml --min-sdk-version 25 --target-sdk-version 28 \
  --java build/gen -o build/unsigned.apk build/res.zip
javac -source 8 -target 8 -bootclasspath "$JAR" -encoding UTF-8 -nowarn -d build/classes \
  $(find src build/gen -name '*.java')
"$BT/d8" --min-api 25 --lib "$JAR" --output build/dex $(find build/classes -name '*.class')
(cd build/dex && zip -q ../unsigned.apk classes.dex)
"$BT/zipalign" -f -p 4 build/unsigned.apk build/aligned.apk
if [ -z "${KEYSTORE:-}" ]; then
  echo "::warning::no signing key given; using a throwaway key (updates of the app will need a reinstall)"
  KEYSTORE=build/throwaway.jks; KEY_ALIAS=throwaway; KEY_PASS=throwaway
  keytool -genkeypair -keystore "$KEYSTORE" -alias "$KEY_ALIAS" -storepass "$KEY_PASS" -keypass "$KEY_PASS" \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Nuvio audio fixes" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KEYSTORE" --ks-key-alias "$KEY_ALIAS" --ks-pass "pass:$KEY_PASS" \
  --key-pass "pass:$KEY_PASS" --out build/settings.apk build/aligned.apk
"$BT/apksigner" verify build/settings.apk
ls -la build/settings.apk
