# AtmosVPN Windows releases

Windows releases are built and signed on our Windows machine. GitHub stores source and release tags; GitHub Actions is not part of this workflow. Use `deploy/release-windows.ps1` for releases so the app, Windows service, probe helper, installer and manifest come from one commit and one version.

## Public contract

| Purpose | Location |
| --- | --- |
| Stable update manifest | `https://atmoscompute.com/vpn/windows/stable.json` |
| Versioned installer | `https://atmoscompute.com/vpn/windows/releases/VERSION/AtmosVPN_VERSION_windows_x64.exe` |
| Archived manifest | `https://atmoscompute.com/vpn/windows/releases/VERSION/manifest.json` |

For example, version `5.1.1.12` uses `releases/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe`. Installer names include the version. Never overwrite an existing version with different bytes, reuse the upstream Amnezia updater, or point the app at an unversioned installer. The stable manifest identifies the current installer.

The app's URL is set in the root `CMakeLists.txt`; the release script uses the same URL. Changes to the host, path, schema or filename must update both and their tests together. Windows x64 is the supported release platform. Android remains on its separate store workflow.

## One-time Windows setup

1. Use the existing Windows toolchain: Visual Studio 2022 C++ tools, Qt 6.10 or later with the application's modules, Qt Installer Framework, CMake, Conan, Git and the Windows SDK `signtool`. `deploy/build.bat` discovers the toolchain as before. Set `QT_ROOT_PATH`, `QIF_ROOT_PATH` or `VCVARS_PATH` when discovery is insufficient.
2. Make a trusted code-signing certificate available to `signtool` under the account running the release. A hardware key may need interactive approval. Unattended publishing requires a certificate provider that works without a prompt. The release script refuses unsigned installers or a signer different from the configured thumbprint.
3. Install rclone and configure an S3-compatible remote named `atmosvpn` with access only to the release bucket/prefix. Keep storage credentials in the Windows account's rclone configuration or credential environment, not this repository. Do not use the upstream `deploy/deploy_s3.sh`: it targets a different product and synchronizes/deletes files.
4. Configure HTTPS hosting so `/vpn/windows/` on **atmoscompute.com** serves the bucket's `vpn/windows/` prefix. This is a hosting prerequisite; adding the files in this repository does not create a bucket, credentials or a domain mapping. Serve objects directly at these URLs, without a login, HTML challenge or redirect to another origin. Respect `Cache-Control: no-store` for `stable.json`; versioned objects may be cached permanently. Keep this EN-only and do not mirror the downloads or promotion onto the Russian fork.
5. Copy `deploy/windows-release.example.json` to `deploy/windows-release.local.json` and fill in the real bucket, certificate subject and thumbprint. The local file is ignored by Git. Run `Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert` to list certificates available to the interactive signing account. Set `certificateRequiresUi` to `true` for a provider that needs a signing prompt.

The script uses `%LOCALAPPDATA%\AtmosVPN\releases` by default. Keep enough space for a full build and the installers you retain. There must be one publishing machine/account for the stable channel; a local file lock prevents overlapping scheduled and manual runs on that machine.

## Build and publish

From a checkout containing this workflow, in PowerShell:

```powershell
.\deploy\release-windows.ps1 -Ref origin/dev -Version 5.1.1.12 -Notes .\release-notes.txt -Publish
```

`release-notes.txt` is an optional UTF-8 file with one release-note item per line. Omit `-Notes` to publish without a detailed changelog. Omit `-Publish` to build a signed installer and candidate manifest without changing public storage. Ordinary unsigned development builds can still use `deploy/build.bat`; they are not public releases.

The release command:

1. Fetches Git and resolves the chosen branch, tag or full commit. It creates a separate detached worktree, preserving the developer's current checkout and uncommitted changes.
2. Sets the four-part version for CMake, enables tests, and builds the app and service together. The version must be greater than the published version; each component must be between 0 and 65535.
3. Runs CTest before packaging. A failed build, test, signing operation or signature check stops the release. Signing the application binaries and IFW installer uses the existing CPack signing hooks.
4. Keeps the signed installer and generated candidate `stable.json` in the printed release directory. The manifest includes the full commit, release date, platform, version, byte count and SHA-256 of the **signed** installer.
5. Uploads the immutable installer, downloads it through the public HTTPS URL, and checks its size and SHA-256. It then archives the manifest.
6. Publishes `stable.json` **last**, with `Cache-Control: no-store`, and verifies the public manifest. S3-compatible object replacement makes this final small-object write atomic. Old versioned installers remain available.

Never manually change a checksum to make a failed verification pass. An installer upload or public verification failure must leave the stable manifest unchanged. A failure verifying the manifest after its upload means the upload may already be live; check hosting/caching before retrying.

The manifest shape is:

```json
{
  "schema": 1,
  "product": "AtmosVPN",
  "platform": "windows-x64",
  "channel": "stable",
  "version": "5.1.1.12",
  "commit": "FULL_40_CHARACTER_GIT_COMMIT",
  "releaseDate": "2026-12-22",
  "description": "A new version of AtmosVPN is available.",
  "changes": ["Release note"],
  "installer": {
    "url": "https://atmoscompute.com/vpn/windows/releases/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe",
    "size": 123456789,
    "sha256": "SHA256_OF_THE_SIGNED_INSTALLER"
  }
}
```

This example is documentation, not a publishable manifest. Always generate real metadata from the built installer.

## Retrying an interrupted upload

Keep the release directory printed by the build. Publishing that exact artifact again avoids rebuilding/re-signing different bytes under the same version:

```powershell
.\deploy\release-windows.ps1 -PreparedRelease 'C:\path\to\printed\release'
```

This verifies the local file and signing certificate again, then follows the same publication sequence. An already-published identical release is a no-op. A version already published with different contents, or an attempted downgrade, is rejected. To withdraw a bad release, publish a corrected build with a higher version; the client never automatically downgrades.

## Optional scheduling without GitHub Actions

Create and push a tag such as `windows/v5.1.1.12` on the intended commit. A Windows Task Scheduler task can run every 15 minutes under the configured build/signing account:

```text
Program: powershell.exe
Arguments: -NoProfile -File C:\path\to\repo\deploy\release-windows.ps1 -Ref latest-windows-tag -Publish
```

Replace the example local path. Keep the checkout containing the release script up to date. The script fetches tags, chooses the highest numeric Windows release tag, derives the version from it and skips a version/commit already published. Use Task Scheduler's “Do not start a new instance” setting; the script also holds its release lock. The machine must be awake and the signing provider must be usable by that account. A hardware certificate requiring UI should stay on manual releases.

## Application behavior and verification

- Automatic checks run at launch by default and can be disabled in application settings. About → Check for updates provides a manual check and reports failures distinctly from “latest version”.
- The app checks our public manifest, compares all four numeric version components, and accepts only the expected product, platform, channel and versioned URL under the same HTTPS origin. It does not send account credentials or VPN configuration in the update request.
- Downloads are streamed to a private temporary directory and must match the declared byte count and SHA-256. Installation rechecks the file while holding it against modification, then asks Windows to validate its Authenticode signature.
- The user chooses when to install and is told that the app and VPN connection will close. Windows elevation consent is still required. Cancelling elevation leaves the current app running. The installer updates both the GUI and service while preserving the existing AtmosVPN app identity and settings.
- A manifest failure, interrupted download, invalid hash or unsigned installer must never launch an executable.

Verification commands:

```powershell
powershell -NoProfile -File .\deploy\tests\windows-release.tests.ps1
ctest --test-dir .\deploy\build\client\tests -C Release --output-on-failure --no-tests=error
```

Before the first public release, run a native Windows upgrade from the previous installer, check that the GUI and service versions agree, confirm that saved profiles/login survive, and reconnect the VPN. The release tests exercise publishing order and failure cases with mocked storage; they do not prove that the configured production hosting or certificate is ready.
