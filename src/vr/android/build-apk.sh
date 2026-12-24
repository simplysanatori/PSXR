#!/usr/bin/env bash
# PSXR android: packs libpsxr.so, the three cores and the Khronos OpenXR loader into an APK.
# No Gradle: javac, d8, aapt2, zipalign and apksigner (Azahar VR's android/build-apk.sh).
#
#   src/vr/android/build-apk.sh [OUT.apk]
#
# PSXR_ANDROID_FLAVOR: quest (default) or xrelite (VIVE XR Elite: Android 10, HTC's categories).
# PSXR_VERSION: as 0.1.0 (default: psxr-version.txt's). PSXR_RELEASE=1: aligned, then signed with the release
# key through ~/.local/share/psxr-signing/sign.sh. PSXR_UNSIGNED=1: aligned, not signed (CI).
# Otherwise signed with PSXR's own debug key (~/.cache/psxr-android-debug.keystore).
# Where the parts are (defaults: the build dirs in docs, notes/ANDROID.md):
#   PSXR_ANDROID_BUILD   ~/frame-build/psxr-android   (host/, ps1/, ps2/, psp/, deps/)
#   PSXR_PPSSPP_SRC      PPSSPP's tree the PSP core is from, for its assets/
#                        (default cores/psp)
#   PSXR_PS1_SRC         DuckStation's tree, for its licences (default cores/ps1)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
HERE="$ROOT/src/vr/android"
FLAVOR="${PSXR_ANDROID_FLAVOR:-quest}"
case "$FLAVOR" in
    quest) MIN_SDK=32; APK_NAME=psxr-quest.apk ;;
    xrelite) MIN_SDK=29; APK_NAME=psxr-xr-elite.apk ;;
    *) echo "error: unknown PSXR_ANDROID_FLAVOR: $FLAVOR" >&2; exit 1 ;;
esac
B="${PSXR_ANDROID_BUILD:-$HOME/frame-build/psxr-android}"
SDK_DIR="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
NDK_DIR="${ANDROID_NDK_ROOT:-$HOME/Android/android-ndk-r28c}"
OPENXR_DIR="${OPENXR_ANDROID_DIR:-$HOME/Android/openxr}"
BUILD_TOOLS="${ANDROID_BUILD_TOOLS:-$SDK_DIR/build-tools/35.0.0}"
ANDROID_JAR="$SDK_DIR/platforms/android-34/android.jar"
export JAVA_HOME="${JAVA_HOME:-$HOME/Android/jdk-21}"
export PATH="$JAVA_HOME/bin:$PATH"
PPSSPP_SRC="${PSXR_PPSSPP_SRC:-$ROOT/cores/psp}"
PS1_SRC="${PSXR_PS1_SRC:-$ROOT/cores/ps1}"
OUT_APK="${1:-$B/$APK_NAME}"
VERSION="${PSXR_VERSION:-$(head -n 1 "$ROOT/psxr-version.txt")}"
if [[ ! "$VERSION" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]]; then
    echo "error: PSXR_VERSION is not a version: $VERSION" >&2
    exit 1
fi
VERSION_CODE=$((BASH_REMATCH[1] * 10000 + BASH_REMATCH[2] * 100 + BASH_REMATCH[3]))
((VERSION_CODE > 0)) || VERSION_CODE=1
STAGE="$B/apk-stage-$FLAVOR"
KEYSTORE="${XDG_CACHE_HOME:-$HOME/.cache}/psxr-android-debug.keystore"
STRIP="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"

# APK name <- built file. Android extracts lib/<abi>/lib*.so only: every core gets a lib prefix.
declare -A LIBS=(
    [libpsxr.so]="$B/host/host/libpsxr.so"
    [libpsxr_ps1_libretro.so]="$B/ps1/bin/psxr_ps1_libretro.so"
    [libarmsx2_libretro.so]="$B/ps2/bin/armsx2_libretro.so"
    [libppsspp_libretro.so]="$B/psp/ppsspp_libretro_android.so"
    [libshaderc_shared.so]="$B/deps/lib/libshaderc_shared.so"
    [libopenxr_loader.so]="$OPENXR_DIR/prefab/modules/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so"
)
# The cores' packs: the app copies assets/system to its files and hands that folder to the cores as
# the system folder (android_main.cpp), as the Frame's install.sh links them under system/.
declare -A PACKS=(
    [PPSSPP]="$PPSSPP_SRC/assets"
    [pcsx2/resources]="$ROOT/bin/resources"
    [psxr/resources]="$B/ps1/bin/resources"
)
for req in "${PACKS[@]}"; do
    if [[ ! -d "$req" ]]; then
        echo "error: missing: $req" >&2
        exit 1
    fi
done
for req in "${LIBS[@]}" "$ANDROID_JAR" "$BUILD_TOOLS/aapt2" "$JAVA_HOME/bin/javac"; do
    if [[ ! -f "$req" ]]; then
        echo "error: missing: $req" >&2
        exit 1
    fi
done

mkdir -p "$(dirname "$OUT_APK")"
rm -rf "$STAGE"
mkdir -p "$STAGE"/{classes,dex,assets/shaders,assets/licenses,apk/lib/arm64-v8a}

echo "[1/5] Java"
javac --release 17 -cp "$ANDROID_JAR" -d "$STAGE/classes" \
    "$HERE/java/io/github/simplysanatori/psxr/"*.java
"$BUILD_TOOLS/d8" --min-api "$MIN_SDK" --lib "$ANDROID_JAR" --output "$STAGE/dex" \
    "$STAGE/classes/io/github/simplysanatori/psxr/"*.class

echo "[2/5] Assets and native libraries"
cp "$ROOT"/src/vr/post/slang/* "$STAGE/assets/shaders/"
"$ROOT/scripts/release/licences.sh" "$STAGE/assets/licenses" "$PS1_SRC" "$PPSSPP_SRC"
rm -f "${STAGE:?}/assets/licenses/libraries/"Qt* # no Qt in an APK
for dst in "${!PACKS[@]}"; do
    mkdir -p "$STAGE/assets/system/$(dirname "$dst")"
    cp -a "${PACKS[$dst]}" "$STAGE/assets/system/$dst"
done
rm -rf "${STAGE:?}/assets/system/pcsx2/resources/arcade" # a memory card with Namco's data on it
# PCSX2's game patches: in a clean tree they are only in ARMSX2's Android folder.
if [[ ! -f "$STAGE/assets/system/pcsx2/resources/patches.zip" ]]; then
    cp "$ROOT/platforms/android/app/src/main/assets/resources/patches.zip" "$STAGE/assets/system/pcsx2/resources/"
fi
LIB_DST="$STAGE/apk/lib/arm64-v8a"
for name in "${!LIBS[@]}"; do
    cp "${LIBS[$name]}" "$LIB_DST/$name"
    [[ "$name" == libopenxr_loader.so ]] || "$STRIP" --strip-unneeded "$LIB_DST/$name"
done
# No BIOS, game, key or Dev name, and no build machine paths in what ships.
"$ROOT/scripts/release/check-files.sh" "$STAGE" "${OUT_APK%.apk}.files.txt"

echo "[3/5] Manifest ($FLAVOR)"
MANIFEST="$STAGE/AndroidManifest.xml"
cp "$HERE/AndroidManifest.xml" "$MANIFEST"
if [[ "$FLAVOR" == xrelite ]]; then
    # The XR Elite's: Android 10, the Khronos immersive category, HTC's controllers, no Meta lines.
    sed -i \
        -e 's/android:minSdkVersion="32"/android:minSdkVersion="29"/' \
        -e '/android.hardware.vr.headtracking/s/android:required="true"/android:required="false"/' \
        -e 's#^\( *\)<category android:name="com.oculus.intent.category.VR" />#\1<category android:name="org.khronos.openxr.intent.category.IMMERSIVE_HMD" />#' \
        -e '/com.oculus.supportedDevices/d' \
        -e 's#^\( *\)<meta-data android:name="com.oculus.vr.focusaware".*#\1<meta-data android:name="com.htc.vr.content.NumDoFHmd" android:value="6DoF" />\n\1<meta-data android:name="com.htc.vr.content.NumDoFController" android:value="6DoF" />\n\1<meta-data android:name="com.htc.vr.content.NumController" android:value="2" />#' \
        -e 's/Meta Quest Horizon OS metadata/VIVE metadata/' \
        "$MANIFEST"
    if grep -q 'com\.oculus\|minSdkVersion="32"' "$MANIFEST"; then
        echo "error: the XR Elite manifest was not made right" >&2
        exit 1
    fi
fi

echo "[4/5] Packaging"
# Debug-key builds are debuggable (run-as for the app's files); release and CI builds are not.
DEBUG_MODE=()
[[ -n "${PSXR_RELEASE:-}${PSXR_UNSIGNED:-}" ]] || DEBUG_MODE=(--debug-mode)
"$BUILD_TOOLS/aapt2" link -o "$STAGE/unaligned.apk" -I "$ANDROID_JAR" --manifest "$MANIFEST" "${DEBUG_MODE[@]}" \
    -A "$STAGE/assets" --min-sdk-version "$MIN_SDK" --target-sdk-version 34 \
    --version-code "$VERSION_CODE" --version-name "$VERSION" --replace-version
cp "$STAGE/dex/classes.dex" "$STAGE/apk/"
(cd "$STAGE/apk" && zip -q -r -u "$STAGE/unaligned.apk" classes.dex lib)
"$BUILD_TOOLS/zipalign" -f -p 4 "$STAGE/unaligned.apk" "$STAGE/aligned.apk"

if [[ -n "${PSXR_UNSIGNED:-}" ]]; then
    cp "$STAGE/aligned.apk" "$OUT_APK"
    ls -lh "$OUT_APK"
    echo "Done (not signed): $OUT_APK"
    exit 0
fi
echo "[5/5] Signing"
if [[ -n "${PSXR_RELEASE:-}" ]]; then
    # The release key is the owner's: only its script touches it.
    "$HOME/.local/share/psxr-signing/sign.sh" "$STAGE/aligned.apk" "$OUT_APK"
else
    if [[ ! -f "$KEYSTORE" ]]; then
        mkdir -p "$(dirname "$KEYSTORE")"
        keytool -genkeypair -keystore "$KEYSTORE" -storepass android -keypass android \
            -alias psxr-debug -keyalg RSA -keysize 2048 -validity 10000 \
            -dname "CN=PSXR Debug" >/dev/null 2>&1
    fi
    "$BUILD_TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-key-alias psxr-debug \
        --ks-pass pass:android --key-pass pass:android --out "$OUT_APK" "$STAGE/aligned.apk"
fi
ls -lh "$OUT_APK"
echo "Done: $OUT_APK"
