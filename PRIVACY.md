# Privacy Policy

bred4 is a local text editor. It does not collect, transmit, or sell personal
data.

## Data collection and network access

- No telemetry, analytics, advertising, or crash reporting.
- No account or registration is required.
- Nothing is sent or fetched automatically: there are no background, startup or
  scheduled network requests. URLs that appear in documents (for example a JSON
  `$schema` value) are deliberately not fetched.
- On Windows, `Help -> Check for Updates` contacts GitHub, and only after the
  user clicks it: one request to the GitHub Releases API (`api.github.com`),
  then, if the user confirms the offered update, downloads of the signed
  manifest and of the release executable from the release page (`github.com`,
  `objects.githubusercontent.com`). The requests carry only what HTTPS itself
  requires (IP address, user agent); no document content, identifiers or usage
  data are sent. The download is verified against the public key embedded in
  the application before anything is installed.

## Local data

Settings, recent-file lists, search history, window/session state, and recovery
data are stored locally on the user's device. On Windows they live under
`%LOCALAPPDATA%\Bred4`; other platforms use their standard per-user
configuration directory. These files never leave the device.

Files are read or written only when the user opens or saves them. The clipboard
is read or written only when the user invokes copy, cut, or paste.

## Third parties

The application does not share data with third parties.

## Changes

Any changes to this policy will be published in this repository.

## Contact

Questions and reports: https://github.com/Klug76/bred4/issues

Effective date: 2026-12-25
