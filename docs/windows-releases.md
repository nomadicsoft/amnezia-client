# AtmosVPN Windows releases

Builds are started manually on the Windows machine. No release watcher or scheduled task is configured. Unsigned previews use the manual-download channel now; signed in-app installation remains available when a signing certificate is configured. The signed release workflow remains `deploy/release-windows.ps1`, keeping the app, Windows service, probe helper, installer and manifest on one commit and version.

## Public contract

| Purpose | Location |
| --- | --- |
| Manual update manifest | `https://atmoscompute.com/vpn/windows/manual.json` |
| Manual download page | `https://atmoscompute.com/vpn/windows/manual/VERSION/index.html` |
| Manual installer | `https://atmoscompute.com/vpn/windows/manual/VERSION/AtmosVPN_VERSION_windows_x64.exe` |
| Stable update manifest | `https://atmoscompute.com/vpn/windows/stable.json` |
| Versioned installer | `https://atmoscompute.com/vpn/windows/releases/VERSION/AtmosVPN_VERSION_windows_x64.exe` |
| Archived manifest | `https://atmoscompute.com/vpn/windows/releases/VERSION/manifest.json` |

For example, version `5.1.1.12` uses `releases/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe`. Installer names include the version. Never overwrite an existing version with different bytes, reuse the upstream Amnezia updater, or point the app at an unversioned installer. The stable manifest identifies the signed installer. The separate manual manifest announces a preview and links to its versioned HTML download page; it never authorizes in-app installer execution. The original `windows-manual/503b0aa/` URLs remain immutable historical downloads.

The app's stable URL is set in the root `CMakeLists.txt`; its manual fallback is `manual.json` in the same directory. The release script uses the same URLs. Changes to the host, path, schema or filename must update both and their tests together. Windows x64 is the supported release platform. Android remains on its separate store workflow.

## One-command setup over existing SSH

From the existing Windows build checkout, run:

```powershell
.\deploy\setup-windows-release.ps1
```

The script asks for the existing SSH alias or `user@hostname` for the **atmoscompute.com web server** when no configuration exists. It reuses Windows OpenSSH authentication, including the SSH agent, private-key files and verified host keys. The public repository contains no SSH credentials or production server addresses. Optional hosting arguments are `-SshTarget`, `-SshPort` and `-NginxSite`. Signing is an explicit later step using `-ConfigureSigning`; certificate arguments also opt into that step. An omitted port preserves the SSH alias's configured port.

The setup command:

1. Checks the local SSH client and reuses the existing SSH login. Hosting setup does not require the build toolchain or a signing certificate.
2. Copies the two setup/helper scripts to a unique temporary directory on the existing web server. The first server setup needs root or passwordless sudo and Python 3.8+.
3. Detects standard nginx or RunCloud. For RunCloud it uses `/usr/local/sbin/nginx-rc` (or its installed alternative) with `/etc/nginx-rc/nginx.conf`, follows the active configuration includes, and finds the HTTPS server for `atmoscompute.com`.
4. Creates `/srv/atmosvpn-releases` and configures `/vpn/windows/`. On RunCloud it writes an application-specific `*.location.main-before.atmosvpn-windows-downloads.conf` or `*.location.main.atmosvpn-windows-downloads.conf` file through an existing custom include under `/etc/nginx-rc/extra.d/`. It does not edit RunCloud's generated site files. Missing custom includes or conflicting routes stop setup with an explanation. On standard nginx it adds the existing download snippet to the selected site.
5. Backs up changed configuration files under `/var/backups/atmosvpn`, validates configuration with the detected binary, and reloads gracefully. A validation or reload failure restores the previous configuration. The marketing `/vpn` route and the Russian site remain unchanged.
6. Creates a unique test file through SSH, reads it through the public HTTPS path, and removes it. No installer or update manifest is published.
7. Saves machine-specific settings to `%LOCALAPPDATA%\AtmosVPN\windows-release.json`, outside the public checkout. No credentials are copied into this file. Existing ignored `deploy/windows-release.local.json` configurations remain supported by the release script. Rerunning hosting setup preserves existing signing/build settings and does not access the certificate store unless signing was explicitly requested.

If automatic site selection is ambiguous, supply `-NginxSite` with the actual nginx site configuration path. RunCloud setup reads the managed files to find the correct custom include; it never replaces or patches those managed files. See [RunCloud's nginx layout](https://runcloud.io/docs/cheat-sheet-nginx) and [custom configuration types](https://runcloud.io/blog/nginx-config).

The local prerequisite for hosting is an SSH login usable without unattended password prompts. If the SSH host has not been verified yet, log in with `ssh` normally first; setup and publication never disable host-key checking. The setup command never registers a scheduled task.

No object-storage account, rclone installation, additional hosting service or GitHub Actions runner is required for SSH publishing. Older S3/rclone release configurations still work through their existing path.

The release script reads the profile configuration first, then the legacy ignored file. Use `-Config` to select another private configuration explicitly. The build directory defaults to `%LOCALAPPDATA%\AtmosVPN\releases`; keep enough disk space for a full build and the installers you retain.

The build still uses Visual Studio 2022 C++ tools, Qt 6.10 or later, Qt Installer Framework, CMake, Conan, Git, plus the Windows SDK `signtool` for signed releases. `deploy/build.bat` discovers the installed toolchain. Set `QT_ROOT_PATH`, `QIF_ROOT_PATH` or `VCVARS_PATH` in the Windows account's environment when discovery needs an explicit path.

## Manual previews with update notifications

After pulling the change, rerun hosting setup once to install the updated helper and the `manual.json` and `manual/` RunCloud routes. It preserves existing configuration and does not request a certificate or create a schedule:

```powershell
.\deploy\setup-windows-release.ps1
```

Start a release manually from the Windows build checkout:

```powershell
.\deploy\release-windows.ps1 -Manual -Ref origin/dev -Version 5.1.1.12 -Publish
```

Use a new, increasing four-part version for every release. This runs the build and tests with signing disabled, prepares the installer and `manual.json`, and publishes over the existing SSH connection. No code-signing certificate is required. Omit `-Publish` to prepare artifacts only. `-Notes .\release-notes.txt` supplies optional release notes. The older `deploy/build.bat -arch x64 -i ifw` command remains a local build only and does not announce a release.

For a manual preview, explicitly add `-SkipTests` to omit building and running the C++ test suite. Tests remain enabled by default, and signed releases reject this switch. The release-script checks, app/service build, packaging, version validation, public installer hash/size checks, and manifest-last publication still run. Report C++ tests as skipped and verify installation, saved profiles, VPN connectivity, and update checks on Windows before treating the preview as validated. Skipping tests does not resolve a known test failure or crash.

The publisher stages the immutable installer and an English download page under `manual/VERSION/`. The page states that the preview is unsigned and shows its version, commit and SHA-256. It verifies the public installer bytes and page before atomically updating `manual.json` last. Publication never writes `stable.json`. Retry an interrupted upload without rebuilding:

```powershell
.\deploy\release-windows.ps1 -Manual -PreparedRelease 'C:\path\to\printed\release'
```

Both manual checks and the existing launch check first request `stable.json`. Only HTTP 404 falls back to `manual.json`. A valid newer manual release opens the existing update screen with a **Download update** action. That action opens the verified AtmosCompute download-page URL in the browser; it does not download or execute an installer inside the app or disconnect the VPN. The user downloads and runs the installer manually. Equal or older versions report that the installed app is current. Malformed metadata, server errors and network errors remain failed checks.

When signed releases begin, publish `stable.json` through the normal signed workflow. The app then uses that feed, without consulting the manual channel. Use a newer version for the first signed release. Keep both sets of immutable downloads available for existing links.

The currently published `503b0aa` build predates manual-feed support. It needs one manual upgrade to a build containing this change. Publishing `manual.json` alone cannot add this feature to an already installed binary. The publisher prints the new download-page URL for updating website links.

## Configure signing later

Once a trusted code-signing certificate is available to the Windows account, run:

```powershell
.\deploy\setup-windows-release.ps1 -ConfigureSigning
```

This verifies hosting again and lets you select the certificate. `-CertificateThumbprint` selects one explicitly; `-CertificateRequiresUi` marks a provider needing a signing prompt. If no matching certificate exists, hosting settings are retained and only the requested signing step fails. No subscription or certificate is purchased by the script.

## Manually build and publish a signed release

After signing has been configured, run in PowerShell:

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

The manual manifest uses the same schema and fields, with `channel: "manual"`, an installer URL under `manual/VERSION/`, and `downloadPage: "https://atmoscompute.com/vpn/windows/manual/VERSION/index.html"`. The parser restricts both URLs to that exact origin and version. Keep manual and stable metadata in their respective channels.

## Retrying an interrupted upload

Keep the release directory printed by the build. Publishing that exact artifact again avoids rebuilding/re-signing different bytes under the same version:

```powershell
.\deploy\release-windows.ps1 -PreparedRelease 'C:\path\to\printed\release'
```

This verifies the local file and signing certificate again, then follows the same publication sequence. An already-published identical release is a no-op. A version already published with different contents, or an attempted downgrade, is rejected. To withdraw a bad release, publish a corrected build with a higher version; the client never automatically downgrades.

## Application behavior and verification

- Automatic checks run at launch by default and can be disabled in application settings. About → Check for updates uses the same feeds. If both feeds return HTTP 404, the app says no release information is published yet; it does not claim the installed version is the latest. Manual releases use browser downloads; signed releases use the verified in-app installer flow.
- The app checks our public manifest, compares all four numeric version components, and accepts only the expected product, platform, channel and versioned URL under the same HTTPS origin. It does not send account credentials or VPN configuration in the update request.
- Downloads are streamed to a private temporary directory and must match the declared byte count and SHA-256. Installation rechecks the file while holding it against modification, then asks Windows to validate its Authenticode signature.
- The user chooses when to install and is told that the app and VPN connection will close. Windows elevation consent is still required. Cancelling elevation leaves the current app running. The installer updates both the GUI and service while preserving the existing AtmosVPN app identity and settings.
- A manifest failure, interrupted download, invalid hash or unsigned installer must never launch an executable.

Verification commands:

```powershell
powershell -NoProfile -File .\deploy\tests\windows-release.tests.ps1
powershell -NoProfile -File .\deploy\tests\windows-setup.tests.ps1
powershell -NoProfile -File .\deploy\tests\windows-manual-release.tests.ps1
ctest --test-dir .\deploy\build\client\tests -C Release --output-on-failure --no-tests=error
```

Before the first public release, run a native Windows upgrade from the previous installer, check that the GUI and service versions agree, confirm that saved profiles/login survive, and reconnect the VPN. The PowerShell release tests exercise SSH/S3 publishing order and failure cases with mocked transport. Run `python3 -m unittest discover -s deploy/tests -p test_release_host.py` on Linux to test server-side staging, atomic publication and nginx setup. These checks do not replace the first native Windows upgrade or the setup command’s real SSH/HTTPS probe.
