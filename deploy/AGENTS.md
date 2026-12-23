# Windows release work

Read `../AGENTS.md` and `../docs/windows-releases.md` before building or publishing a Windows release.

Use `release-windows.ps1` for public AtmosVPN Windows releases. The contract is `https://atmoscompute.com/vpn/windows/stable.json` plus immutable versioned installers under `releases/VERSION/`. Build and test the app and service from the same commit, sign the installer, verify its public download, and publish the manifest last. Never publish an unsigned installer or replace an existing version with different bytes.

Use `-PreparedRelease` to retry publishing existing artifacts. Keep machine-specific signing/hosting settings in the Windows profile configuration and credentials in their existing local stores. The legacy ignored configuration remains supported. Do not use GitHub Actions or the upstream destructive `deploy_s3.sh` for this release flow. Do not mirror VPN downloads or promotion onto the Russian fork.

Report which commit/version was built, which checks ran, whether publication happened, and the final public installer URL. Do not call an untested Windows build or an unverified upload successful.

Windows release setup uses `deploy/setup-windows-release.ps1` and the existing web server over SSH. Support the existing RunCloud installation through its custom include directory, without editing generated site configuration. Hosting setup is independent of signing. Builds are manual; do not configure a release watcher or scheduled task. Signing is a separate opt-in setup step, and signed updater releases remain required. Keep hostnames and machine settings in the Windows profile, and reuse local OpenSSH credentials; never commit them. The server helper stages immutable releases and replaces the stable manifest atomically only after public installer verification. Do not introduce another hosting service for this workflow.
