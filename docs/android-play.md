# Build AtmosVPN for Google Play

Use Ubuntu 24.04 on x86-64, either natively or in WSL2. On Windows, run `wsl --install -d Ubuntu-24.04` in an elevated PowerShell if needed, then run the remaining commands in Ubuntu. Keep the checkout in the Linux home directory so Git preserves executable bits and Linux filenames. No GitHub Actions or upstream signing secrets are needed.

The local release script builds one **ARM64** Android App Bundle for **Android 11 and newer**, targeting API 36. Confirm the application ID before the first upload. Google Play uses it to identify future updates.

| Build | Application ID | AtmosCompute features |
| --- | --- | --- |
| Google Play | `com.atmoscompute.atmosvpn` | Sign in, import existing servers, refresh and connect |
| Direct APK | `com.atmoscompute.atmosvpn.direct` | Same features plus paid server creation with the team balance |

Both can be installed alongside Amnezia. Each keeps separate settings. Use one VPN connection at a time. The Play build only requests access to existing connections and limits the split tunneling picker to apps visible to Android, including those with a launcher entry. The direct build can list all installed internet apps. The Windows background scanner is unavailable on Android.

## 1. Prepare the checkout and tools

Allow extra disk space and time for the first native dependency build. Conan compiles the VPN libraries from source and downloads the required Go toolchain. Gradle uses the repository wrapper.

```bash
sudo apt update
sudo apt install -y git curl unzip zip build-essential pkg-config perl autoconf automake \
    libtool gettext bison flex ninja-build openjdk-17-jdk python3-venv \
    libgl1 libegl1 libxkbcommon0 libfontconfig1 libdbus-1-3 libxcb1 libglib2.0-0t64
cd "$HOME"
git clone --branch feature/atmosvpn-android --recurse-submodules \
    https://github.com/nomadicsoft/amnezia-client.git atmosvpn
cd atmosvpn
python3 -m venv "$HOME/.venvs/atmosvpn"
source "$HOME/.venvs/atmosvpn/bin/activate"
python -m pip install cmake==3.31.6 conan==2.28.0 aqtinstall==3.3.0
```

Use `--branch dev` after the PR merges. For an existing checkout, switch to the branch and run `git submodule update --init --recursive`.

Set up the build environment. Repeat this block in a fresh terminal.

```bash
cd "$HOME/atmosvpn"
source "$HOME/.venvs/atmosvpn/bin/activate"
export JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export ANDROID_HOME="$HOME/Android/Sdk"
export QT_ROOT_PATH="$HOME/Qt/6.10.3"
export CONAN_HOME="$HOME/.conan2-atmosvpn"
export PATH="$JAVA_HOME/bin:$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$PATH"
```

Download the **Linux** ZIP under [Android command line tools only](https://developer.android.com/studio#command-line-tools-only) and save a copy as `$HOME/android-tools.zip`. In WSL, copy it from Windows Downloads using `/mnt/c/Users/<user>/Downloads/`. Install the SDK and accept its licenses.

```bash
mkdir -p "$ANDROID_HOME/cmdline-tools"
unzip "$HOME/android-tools.zip" -d "$ANDROID_HOME/cmdline-tools"
mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
sdkmanager --licenses
sdkmanager 'platform-tools' 'platforms;android-30' 'platforms;android-36' \
    'build-tools;36.0.0' 'ndk;27.2.12479018'
conan profile detect
modules=(qtremoteobjects qt5compat qtimageformats qtshadertools qtnetworkauth)
aqt install-qt linux desktop 6.10.3 linux_gcc_64 -O "$HOME/Qt" -m "${modules[@]}"
aqt install-qt linux android 6.10.3 android_arm64_v8a -O "$HOME/Qt" -m "${modules[@]}"
```

## 2. Create an upload key once

Reuse the registered upload key for an existing Play app. For a new listing, create a key outside the checkout. Back it up securely with its alias and password. Never commit or share the keystore.

```bash
install -d -m 700 "$HOME/.keys"
keytool -genkeypair -storetype PKCS12 -keystore "$HOME/.keys/atmos-upload.p12" \
    -alias atmos-upload -keyalg RSA -keysize 2048 -validity 10000
chmod 600 "$HOME/.keys/atmos-upload.p12"
```

## 3. Build and sign

```bash
deploy/android-play.sh 1 "$HOME/.keys/atmos-upload.p12"
```

The first argument is the **version code offset**. In this branch the base is 2194, so `1` yields 2195. Increase the offset for each new upload and check that the resulting code exceeds the previous Play release. Pass the alias as a third argument if it differs from `atmos-upload`. Set `JOBS=2` before the command to reduce parallel compilation.

The script runs the Play release build, checks native ELF load segment alignment for 16 KB pages, prompts for the keystore password with `jarsigner`, and verifies the signature. Only use the path printed after a successful run. With offset 1 that file is **`build/android-play/AtmosVPN-play-1.aab`**. The suffix is the offset. In WSL, run `explorer.exe "$(wslpath -w "$PWD/build/android-play")"` to open the folder. Leave the key in Linux.

## 4. Test and upload

1. In Play Console create the AtmosVPN listing, choose **Testing → Internal testing**, create a release, enable [Play App Signing](https://developer.android.com/studio/publish/app-signing) and upload the signed AAB. Google signs installable APKs with the app signing key. Keep the upload key for future releases.
2. Resolve any bundle warnings, including [16 KB page support](https://developer.android.com/guide/practices/page-sizes). Add your tester account, roll out to the internal track and install using the opt-in link. A phone cannot install an AAB directly.
3. Sign in through the browser, then return to AtmosVPN. Check the account and team, refresh the server list twice and verify there are no duplicates. Approve Android's VPN prompt, load a website, verify the expected exit IP, disconnect, then reconnect from the notification or tile. Confirm signing out preserves imported profiles. The Play build should have no paid launch action.
4. Before publishing, complete the [VPN service declaration](https://support.google.com/googleplay/android-developer/answer/12564964), required demo, foreground service declarations, reviewer access, Data safety and privacy policy. Verify the policy covers this VPN app and its data use. The Play build avoids the team-balance purchase flow under the [payments policy](https://support.google.com/googleplay/android-developer/answer/9858738). Internal testing does not guarantee production approval.

## Optional direct APK for testing server creation

Use the same environment and a separate build directory. This builds a debug APK with the direct app ID. Confirming a server order incurs a real charge.

```bash
export ANDROID_NDK_ROOT="$ANDROID_HOME/ndk/27.2.12479018"
ATMOSVPN_BUILD_FROM_SOURCE=1 CMAKE_BUILD_TYPE=Debug APP_ANDROID_MIN_SDK=30 \
    ANDROID_ABI=arm64-v8a GOMAXPROCS=2 JOBS=4 \
    deploy/build.sh -t android --abi arm64-v8a -b "$PWD/build/android-direct"
find build/android-direct/client -path '*/outputs/apk/oss/debug/*.apk'
```

Install that APK on a test phone and use **+ → Add server**. Keep the direct APK out of Play Console.
