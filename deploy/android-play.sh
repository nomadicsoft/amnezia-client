#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 || ! $1 =~ ^[1-9][0-9]{0,8}$ || ! -f $2 ]]; then
    echo "Usage: $0 VERSION_CODE_OFFSET PATH_TO_UPLOAD_KEY [ALIAS]" >&2
    exit 2
fi

export APP_ANDROID_VERSION_CODE_OFFSET=$1
keystore=$(realpath "$2")
alias_name=${3:-atmos-upload}
cd "$(dirname "$0")/.."
export QT_ROOT_PATH=${QT_ROOT_PATH:-"$HOME/Qt/6.10.3"}
export QT_HOST_PATH="$QT_ROOT_PATH/gcc_64"
export ANDROID_HOME=${ANDROID_HOME:-"$HOME/Android/Sdk"}
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/27.2.12479018"
export ANDROID_ABI=arm64-v8a APP_ANDROID_MIN_SDK=30 ANDROID_PLATFORM=android-30
export CONAN_HOME=${CONAN_HOME:-"$HOME/.conan2-atmosvpn"}
export ATMOSVPN_BUILD_FROM_SOURCE=1 ATMOSVPN_PLAY_ONLY=1
export GRADLE_OPTS="${GRADLE_OPTS:-} -Dorg.gradle.workers.max=2 -Dorg.gradle.parallel=false"
export JOBS=${JOBS:-4} GOMAXPROCS=${GOMAXPROCS:-2}
export BUILD_PATH="$PWD/build/android-play" CMAKE_BUILD_TYPE=Release
unset QT_ANDROID_KEYSTORE_PATH QT_ANDROID_KEYSTORE_STORE_PASS QT_ANDROID_KEYSTORE_ALIAS
unset SIGN FORCE CONFIGURE_ONLY SOURCE_PATH ABIS
export QT_ANDROID_SIGN_APK=OFF QT_ANDROID_SIGN_AAB=OFF

for tool in java jarsigner conan cmake ninja unzip; do
    command -v "$tool" >/dev/null || { echo "Missing tool: $tool" >&2; exit 1; }
done
readelf="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
for path in "$readelf" "$QT_ROOT_PATH/android_arm64_v8a/bin/qt-cmake" "$QT_HOST_PATH/libexec/moc" "$ANDROID_HOME/platforms/android-36/android.jar"; do
    [[ -f "$path" ]] || { echo "Missing prerequisite: $path" >&2; exit 1; }
done

deploy/build.sh -t android --abi "$ANDROID_ABI" --play --aab

shopt -s nullglob
bundles=("$BUILD_PATH"/client/android-build*/build/outputs/bundle/playRelease/*.aab)
if [[ ${#bundles[@]} != 1 ]]; then
    echo "Expected exactly one Play release bundle in $BUILD_PATH/client" >&2
    exit 1
fi

temp=$(mktemp -d "$BUILD_PATH/sign.XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
unzip -q "${bundles[0]}" 'base/lib/arm64-v8a/*.so' -d "$temp"
for library in "$temp"/base/lib/arm64-v8a/*.so; do
    headers=$("$readelf" -lW "$library")
    while read -r alignment; do
        if (( alignment < 16384 )); then
            echo "Native library needs 16 KB alignment: ${library##*/}" >&2
            exit 1
        fi
    done < <(awk '$1 == "LOAD" {print $NF}' <<< "$headers")
done

jarsigner -keystore "$keystore" -signedjar "$temp/release.aab" "${bundles[0]}" "$alias_name"
jarsigner -J-Duser.language=en -J-Duser.country=US -verify "$temp/release.aab" | grep -F 'jar verified.'
output="$BUILD_PATH/AtmosVPN-play-${APP_ANDROID_VERSION_CODE_OFFSET}.aab"
mv "$temp/release.aab" "$output"
echo "Verified upload bundle: $output"
