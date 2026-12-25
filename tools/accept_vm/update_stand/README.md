# Update stand (HTTPS) for acceptance

A disposable local replacement for GitHub Releases, used to exercise the
updater end to end without publishing anything. It lives in the guest: the
client and the server share the same machine, so no NAT, portproxy or
cross-machine certificate work is involved.

## Pieces

- `make_cert.ps1` (host) - self-signed certificate for `localhost`, valid for a
  day, exported as PFX + CER.
- `make_release.ps1` (host) - signs a local exe with the real update key and
  writes `dist/<tag>/` plus a GitHub-shaped `releases.json`.
- `guest_server.ps1` (guest, elevated) - imports the certificate, binds port
  8443 and serves the root over HTTPS.

## Steps

1. Certificate on the host:

       powershell -File tools\accept_vm\update_stand\make_cert.ps1

   Copy `stand.pfx` and `stand.cer` into the guest (`C:\testshare\update_stand\cert`).

2. "New" build: temporarily raise `project(bred4 VERSION ...)` in
   `CMakeLists.txt`, build `ReleaseStatic` (or `Debug`), keep the exe, restore
   the source. Do not commit the version bump.

3. Release layout on the host (real signing key, passphrase is prompted unless
   `-Passphrase` is passed programmatically):

       powershell -File tools\accept_vm\update_stand\make_release.ps1 `
         -Version 0.3.4 -ExePath <path to the 0.3.4 exe> `
         -OutRoot <stand root>

   Copy the stand root into the guest (`C:\testshare\update_stand\root`).

4. Start the server in the guest **elevated**:

       powershell -File C:\testshare\update_stand\guest_server.ps1

   Check from the guest: `curl https://localhost:8443/api/releases` (or a
   browser) returns the JSON and the certificate is trusted.

5. Client: a Debug build with the dev gate and the stand URL. Set for the
   session before launching `bred4.exe`:

       set BRED4_UPDATE_ENABLE=1
       set BRED4_UPDATE_API=https://localhost:8443/api/releases
       set BRED4_LOG=debug

   The client's VERSIONINFO must be lower than the served release; install it
   into a user folder or `C:\Program Files\Bred4` (the elevated path brings UAC).

## Automated run

`run_stand.ps1 -Vm <clone> -Mode failure|happy -Work <host work dir>` deploys
the stand and the client into the guest, starts the server task, launches the
client and drives the dialogs with window messages (`stand_driver.ps1`), then
reports the on-disk version, `.old-*` siblings and the `update:` log lines.
`send_seq.ps1` is the keyboard fallback used while debugging.

Prerequisites in `-Work`: `cert\stand.pfx|cer` (from `make_cert.ps1`),
`root\` (from `make_release.ps1`), `client-0.3.3.exe` and `new-0.3.4.exe`
(a `ReleaseStatic` client built with the stand key and the stand URL baked in,
and a `ReleaseStatic` build with the version bumped to the served one).
The stand key lives outside the repository; the real key is not needed.

## Scenario matrix

`stand_matrix.ps1 -Vm <clone> [-Only name,...]` deploys the stand once and runs:

- `uac-approve` - client in `C:\Program Files\Bred4`, the host approves the UAC
  prompt with `Alt+Y` through `Msvm_Keyboard`; expects an elevated install.
- `uac-cancel` - same, the host sends `Esc`; expects a cancellation and no
  change on disk.
- `badhash` - the served exe is flipped after signing; expects a verification
  error.
- `missing-exe` - the served exe is renamed away; expects HTTP 404.
- `downgrade` - the release list carries only an older tag; expects
  "up to date".

Per scenario it prints the on-disk `VERSIONINFO`, `.old-*` siblings and the
`update:` log lines. The clone clock is aligned with the host before TLS starts;
readiness is checked on the listening port, not through HTTPS.

## Notes

- The certificate is valid for `localhost` only; do not use an IP address.
- If the guest has a proxy configured, `AUTOMATIC_PROXY` may route the request:
  check `netsh winhttp show proxy` and disable it in the clone.
- The server log prints `stand: 200/404 <path>`; it is the quickest way to see
  which asset the updater asked for.
- Failure scenarios are produced by editing the served files: tamper with the
  signature, change `sha256` in the manifest (then re-sign), swap the exe for a
  non-PE file, remove an asset (404), serve a lower version (downgrade), etc.
