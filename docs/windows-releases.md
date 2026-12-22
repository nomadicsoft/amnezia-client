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

## One-command setup over existing SSH

From the existing Windows build checkout, run:

```powershell
.\deploy\setup-windows-release.ps1
```

The script asks for the existing SSH alias or `user@hostname` for the **atmoscompute.com web server** when no configuration exists. It reuses Windows OpenSSH authentication, including the SSH agent, private-key files and verified host keys. The public repository contains no SSH credentials or production server addresses. Optional arguments are `-SshTarget`, `-SshPort`, `-NginxSite`, `-CertificateThumbprint` and `-CertificateRequiresUi`. An omitted port preserves the SSH alias's configured port.

The setup command:

1. Checks the local SSH client and existing build tools. Use the same developer terminal as the working Windows build; the existing Visual Studio/Qt/Conan toolchain remains in use.
2. Copies the two setup/helper scripts to a unique temporary directory on the existing web server. The first server setup needs root or passwordless sudo and Python 3.8+.
3. Finds the unique HTTPS nginx site for `atmoscompute.com`, creates `/srv/atmosvpn-releases`, and adds one include for `/vpn/windows/`. If automatic selection is ambiguous, supply `-NginxSite` with the actual configuration path. Conflicting download routes are rejected. The marketing `/vpn` route and the Russian site remain unchanged.
4. Backs up the original site configuration under `/var/backups/atmosvpn`, runs `nginx -t`, and reloads nginx gracefully. A validation or reload failure restores the original configuration. Repeated setup reuses the same directories and include.
5. Creates a unique test file through SSH, reads it through the public HTTPS path, and removes it. No fake installer or manifest is published.
6. Detects valid-date code-signing certificates with private keys, selecting automatically when only one exists. If several exist, it offers a numbered choice. The actual release must still pass Authenticode validation.
7. Saves machine-specific settings to `%LOCALAPPDATA%\AtmosVPN\windows-release.json`, outside the public checkout. No credentials are copied into this file. Existing ignored `deploy/windows-release.local.json` configurations remain supported by the release script.

The remaining local prerequisites are an SSH login usable without unattended password prompts and a trusted code-signing certificate available to the Windows account. If the SSH host has not been verified yet, log in with `ssh` normally first; setup and publication never disable host-key checking. A certificate provider requiring a PIN/UI needs `-CertificateRequiresUi` and manual publishing. Certificate issuance, hardware-key approval and Windows login cannot be completed by the repository script.

No object-storage account, rclone installation, additional hosting service or GitHub Actions runner is required for SSH publishing. Older S3/rclone release configurations still work through their existing path.

The release script reads the profile configuration first, then the legacy ignored file. Use `-Config` to select another private configuration explicitly. The build directory defaults to `%LOCALAPPDATA%\AtmosVPN\releases`; keep enough disk space for a full build and the installers you retain.

The build still uses Visual Studio 2022 C++ tools, Qt 6.10 or later, Qt Installer Framework, CMake, Conan, Git and the Windows SDK `signtool`. `deploy/build.bat` discovers the installed toolchain. Set `QT_ROOT_PATH`, `QIF_ROOT_PATH` or `VCVARS_PATH` in the Windows account's environment when discovery needs an explicit path, so scheduled runs see the same settings.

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
5. Uploads the immutable installer and archives its manifest, then downloads the installer through the public HTTPS URL and checks its size and SHA-256.
6. Publishes `stable.json` **last**, with `Cache-Control: no-store`, and verifies the public manifest. SSH uploads go into a private incoming directory; the server verifies and stages the immutable release before it becomes downloadable. After public installer verification, the server holds a publication lock and atomically replaces `stable.json` on the same filesystem. Old versioned installers remain available.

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

After the first successful manual release, rerun setup with:

```powershell
.\deploy\setup-windows-release.ps1 -EnableSchedule
```

This registers an interactive-user Windows Task Scheduler task every 15 minutes. It requires the machine to be awake, the same Windows account to be logged on, SSH authentication to be usable, and signing to work without UI. The task ignores overlapping starts. Setup refuses scheduled publishing for a certificate configured as interactive.

Create and push a tag such as `windows/v5.1.1.12` on the intended commit. The registered task uses the configured build/signing account and this command:

```text
Program: powershell.exe
Arguments: -NoProfile -File "C:\path\to\repo\deploy\release-windows.ps1" -Ref latest-windows-tag -Publish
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
powershell -NoProfile -File .\deploy\tests\windows-setup.tests.ps1
ctest --test-dir .\deploy\build\client\tests -C Release --output-on-failure --no-tests=error
```

Before the first public release, run a native Windows upgrade from the previous installer, check that the GUI and service versions agree, confirm that saved profiles/login survive, and reconnect the VPN. The PowerShell release tests exercise SSH/S3 publishing order and failure cases with mocked transport. Run `python3 -m unittest discover -s deploy/tests -p test_release_host.py` on Linux to test server-side staging, atomic publication and nginx setup. These checks do not replace the first native Windows upgrade or the setup command’s real SSH/HTTPS probe.
