# Repository instructions

Follow `AGENTS.md`. Windows release and updater work also follows `docs/windows-releases.md` and `deploy/AGENTS.md`.

Use the local Windows release script, with signed versioned AtmosVPN installers and the app/service built together. Verify the public installer before updating `https://atmoscompute.com/vpn/windows/stable.json`. GitHub Actions is not the release builder. Never commit signing/storage credentials or report publication before verifying it.

Windows release setup uses `deploy/setup-windows-release.ps1` and the existing web server over SSH. Support the existing RunCloud installation through its custom include directory, without editing generated site configuration. Hosting setup is independent of signing. Builds are manual; do not configure a release watcher or scheduled task. Signing is a separate opt-in setup step, and signed updater releases remain required. Keep hostnames and machine settings in the Windows profile, and reuse local OpenSSH credentials; never commit them. The server helper stages immutable releases and replaces the stable manifest atomically only after public installer verification. Do not introduce another hosting service for this workflow.
