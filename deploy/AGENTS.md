# Windows release work

Read `../AGENTS.md` and `../docs/windows-releases.md` before building or publishing a Windows release.

Use `release-windows.ps1` for public AtmosVPN Windows releases. The contract is `https://atmoscompute.com/vpn/windows/stable.json` plus immutable versioned installers under `releases/VERSION/`. Build and test the app and service from the same commit, sign the installer, verify its public download, and publish the manifest last. Never publish an unsigned installer or replace an existing version with different bytes.

Use `-PreparedRelease` to retry publishing existing artifacts. Keep credentials and machine-specific signing/storage settings in the ignored local configuration. Do not use GitHub Actions or the upstream destructive `deploy_s3.sh` for this release flow. Do not mirror VPN downloads or promotion onto the Russian fork.

Report which commit/version was built, which checks ran, whether publication happened, and the final public installer URL. Do not call an untested Windows build or an unverified upload successful.
