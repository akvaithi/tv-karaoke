#!/usr/bin/env bash
# Builds out/karaoke.apk, the TV's Karaoke button. `./build.sh install TV-ADDRESS:5555` also installs it.
set -euo pipefail; cd "$(dirname "$0")"
T=${ANDROID_TOOLS:-$HOME/.local/share/android}; export JAVA_HOME=$T/jdk17 PATH=$T/jdk17/bin:$PATH
BT=$T/sdk/build-tools/34.0.0; JAR=$T/sdk/platforms/android-34/android.jar
rm -rf out; mkdir -p out/{cls,dex}
"$BT/aapt2" compile --dir app/res -o out/res.zip
"$BT/aapt2" link -o out/base.apk -I "$JAR" --manifest app/AndroidManifest.xml out/res.zip
javac -nowarn --release 11 -cp "$JAR" -d out/cls $(find app/src -name '*.java') 2>&1 | grep -v '^Note:\|warning' || true
"$BT/d8" --release --min-api 29 --lib "$JAR" --output out/dex $(find out/cls -name '*.class')
(cd out && cp dex/classes.dex . && zip -q base.apk classes.dex)
"$BT/zipalign" -f -p 4 out/base.apk out/aligned.apk
# The signing key stays on this machine; updates must use the same one.
KS=$T/karaoke.keystore; [ -f "$KS" ] || (umask 077; keytool -genkeypair -keystore "$KS" -storepass android -alias k -keyalg RSA -keysize 2048 -validity 20000 -dname CN=karaoke 2>/dev/null)
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --out out/karaoke.apk out/aligned.apk
ls -l out/karaoke.apk
if [ "${1:-}" = install ]; then adb connect "${2:?give the TV address, like 192.168.1.50:5555}" >/dev/null; adb -s "$2" install -r out/karaoke.apk; fi
