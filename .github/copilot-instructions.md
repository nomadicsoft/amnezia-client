# Repository instructions

Follow `AGENTS.md`. Windows release and updater work also follows `docs/windows-releases.md` and `deploy/AGENTS.md`.

Use the local Windows release script, with signed versioned AtmosVPN installers and the app/service built together. Verify the public installer before updating `https://atmoscompute.com/vpn/windows/stable.json`. GitHub Actions is not the release builder. Never commit signing/storage credentials or report publication before verifying it.
