---
name: release-windows-tag
description: Cut a new Bred4 release tag with the Windows exe and the Linux br4 tarball, then sign the update manifest. Use when the user asks to publish a release, bump the release version, create or push a version tag, or update the GitHub release notes. Covers the version source, release notes, Debug/ReleaseStatic gates, the WSL Release tty tree, annotated tag, CI verification, manifest signing, and the memo log.
---

# Release a Bred4 Windows build

Project: `E:/cpp/work/bred4`. Platform: Windows, Git Bash. `gh` is authenticated.
The release workflow builds `ReleaseStatic` on Windows and the `br4` tty
front-end on Ubuntu 22.04, then a single publish job attaches both assets to
the tag's release; the update manifest and its signature are added afterwards
by `tools/sign_release.ps1`. `macos-release.yml` runs on the same tag but only
uploads an Actions artifact. There is no `CHANGELOG.md`: release notes live in
the GitHub Release body and the memo log.

## Checklist

- [ ] Preflight: clean tree, `main == origin/main`, tag absent, signing key backed up, no blocking tails
- [ ] Bump `CMakeLists.txt` and update version-bearing docs
- [ ] Draft short What's New and hand off to the user; wait for approval
- [ ] Update `.github/workflows/release.yml` with the approved What's New and markers; run `release_notes`
- [ ] Run `gate.bat release` (Debug gate + ReleaseStatic build/tests)
- [ ] Build and test the tty Release tree in WSL (`ctest -LE perf`)
- [ ] Check `VersionInfo` of `build/ReleaseStatic/bred4.exe`
- [ ] Commit and push `main`
- [ ] macOS preflight (`macos-core` on `main`) if POSIX/tty/mac/test/build paths changed
- [ ] Create and push annotated tag `vX.Y.Z`
- [ ] Verify the GitHub Release and the Windows/Linux assets
- [ ] Hand the signing command to the user; verify four assets and the manifest
- [ ] Append the release entry to `memo/log-windows.md`

## 1. Preflight

Run from the repository root:

```sh
git status --short
git rev-parse HEAD main origin/main
git tag -l vX.Y.Z
git log --oneline vPREV..HEAD
```

- The tree must be clean. If not, stop and report.
- `main` and `origin/main` must be the same commit.
- The tag must not exist.
- Confirm the expected fixes/features are in `vPREV..HEAD`.
- Blocking tails: unresolved blockers in the latest `handoff/*` or current
  `memo/log-windows.md`, or a red relevant workflow run for this `HEAD`
  (`main`). A manual-only workflow that has not run is not red. Stop on a
  real blocker; do not tag around it.
- The update signing key `%USERPROFILE%\.bred4\update-signing-key.pfx` exists,
  its passphrase is at hand, and both are backed up offline. The key is created
  once (`tools/update_keygen.ps1`) and is never re-created per release.

## 2. Choose the version

The only version source is `CMakeLists.txt` line 9:

```cmake
project(bred4 VERSION X.Y.Z LANGUAGES C CXX)
```

The release workflow's tag guard fails if the tag version differs from this
value. Use a patch bump for fixes (`0.2.x`) and a minor bump for new features
(`0.3.0`); any `0.x` release is published as a prerelease.

## 3. Update version-bearing files

- `CMakeLists.txt` — the version above. RC/`VERSIONINFO`, window title, About
  dialog and the macOS bundle derive from it.
- `.github/ISSUE_TEMPLATE/beta_feedback.yml` — the example/placeholder version.
- `memo/facts-windows.md` — the "Версия и релиз" fact.
- `README.md` / `README_RU.md` — only if they contain a version-specific
  string. The hero image alt text should stay version-agnostic (`Bred4 beta`).
- Do not touch `res/app.manifest` (`1.0.0.0` is a static manifest identity).

## 4. What's New and release body

**User review gate.** After preflight, draft a short What's New (3-5
user-facing bullets, platform tags, no internal terms) and give the exact
English block in chat (a Russian translation is review-only, never in the
body). Stop and hand control to the user; only approved English text may be
pasted into `release.yml`, and gates/tag wait for that approval.

The body is inline in `.github/workflows/release.yml` (the `Publish release`
step). Edit only the `**In this build**` block for the new release; copy the
current release body as the base and keep the rest intact: the intro,
`**Assets**`, `**Known issues**`, the Windows and Linux requirements, the
Windows printing note and the beta warning. Keep it in English and use the
`${{ steps.version.outputs.version }}` placeholder, not a literal version.

Do not add a screenshot by default; add it only if the user explicitly asks.

Every release body must carry the updater notes section between
`<!-- bred4:update-notes -->` and `<!-- /bred4:update-notes -->`. The in-app
update dialog shows only that section: headings are dropped, `* ` and `- `
become `• `, backticks are stripped, `[text](url)` becomes `text (url)`, the
limit is 4 KB. Without the markers the dialog shows the versions and no notes.
Put the user-facing changes of this build there; the rest of the body stays for
the release page.

After editing the body, validate the markers before the gates:

```sh
cmake -DBRED4_SOURCE_DIR=<repo root> -P tests/check_release_notes.cmake
```

The `release_notes` policy test (`ctest -R '^release_notes$'`) must pass on
the final body.

## 5. Local gates

Run from the repository root:

```sh
MSYS_NO_PATHCONV=1 cmd /c gate.bat release
```

`gate.bat release` runs the Debug gate and then builds and tests
`ReleaseStatic` (the published asset: full non-perf suite with the skip check,
plus non-blocking perf). A separate `build.bat ReleaseStatic` /
`test.bat full ReleaseStatic` is only needed if you want to re-run that part
manually after a failure.

The Linux job publishes the tty front-end, and GCC's `-O3` enables warnings that
the Debug tree hides (`-Wformat-truncation`, `-Wunused-result`), so build and
test the Release tty tree in WSL before tagging. Use a fresh build directory
for each release (for example `$HOME/bred4-release-031`, replacing the suffix
with the new version): `/mnt/e` is a 9p mount whose mtimes can make a reused
tree look up to date or print a `Clock skew detected` warning from gmake.

```sh
wsl.exe -e bash -lc 'cmake -S /mnt/e/cpp/work/bred4 -B $HOME/bred4-release-031 -DCMAKE_BUILD_TYPE=Release'
wsl.exe -e bash -lc 'cmake --build $HOME/bred4-release-031 --parallel 12'
wsl.exe -e bash -lc 'ctest --test-dir $HOME/bred4-release-031 -LE perf --output-on-failure'
```

Inspect the shipped exe without launching it:

```sh
powershell -NoProfile -Command "(Get-Item 'E:\cpp\work\bred4\build\ReleaseStatic\bred4.exe').VersionInfo | Format-List FileVersion,ProductVersion,FileDescription"
```

Expect the new version in FileVersion/ProductVersion and
`Bred4 text editor` in FileDescription. Do not launch `bred4.exe` without
explicit permission.

## 6. Commit, macOS preflight and tag

Project policy: commit and push without asking; do not discuss the commit in
the chat.

```sh
git status --short
git add CMakeLists.txt \
  .github/ISSUE_TEMPLATE/beta_feedback.yml \
  .github/workflows/release.yml \
  memo/facts-windows.md
git diff --cached --stat
git commit -m "Release X.Y.Z: <short summary>"
git push
```

Add `README.md`/`README_RU.md` only if section 3 changed them; never
`git add -A` (unrelated untracked files stay out of the release commit).

**macOS preflight (before the tag).** If the release commit changed any of
these paths since the previous tag, run `macos-core` on `main` and wait for
success; confirm the selected run's `headSha == HEAD` first:

```sh
git diff --name-only vPREV..HEAD | grep -E '^(src/platform/(tty|mac)/|src/core/|tests/|CMakeLists\.txt|build\.sh|tools/gen_)'
gh workflow run macos-core.yml --ref main
gh run list --workflow macos-core.yml --branch main --limit 1 \
  --json databaseId,headSha,status,conclusion
gh run watch <new-run-id> --exit-status
```

If it fails, fix on `main` and re-push before tagging. `macos-core` is
Debug-only; for Release-sensitive mac changes run local `./build.sh Release`.
(`macos-release.yml` is post-tag or manual, not a pre-tag gate.)

Then create and push the annotated tag:

```sh
git tag -a vX.Y.Z -m "Bred4 X.Y.Z - <short summary>"
git push origin vX.Y.Z
```

The tag must point at the commit that contains the `CMakeLists.txt` bump.
Pushing the tag triggers the Windows and macOS release workflows.

## 7. Verify CI and the release

```sh
gh run list --limit 8
gh run watch <windows-run-id> --exit-status
gh run watch <macos-run-id> --exit-status
gh release view vX.Y.Z --json tagName,name,isPrerelease,assets
gh release view vX.Y.Z --json body --jq .body
```

Expected: the version job passes the tag guard; the Windows run succeeds
(`ReleaseStatic`, core/policy tests) and the Linux run succeeds (Release tty
build, every non-perf test); the release title is `Bred4 X.Y.Z`, prerelease is
true for `0.x`, and there are two assets: `bred4-X.Y.Z-windows-x64.exe` and
`bred4-X.Y.Z-linux-x86_64.tar.gz` (the signing step below adds two more). The
macOS run succeeds and exposes an Actions artifact named `bred4-X.Y.Z-macos`;
it is not attached to the release.

Download the asset to a temp directory and verify `VersionInfo` again:

```sh
TMPDIR="C:/Users/admin/AppData/Local/Temp/bred4-X.Y.Z"
mkdir -p "$TMPDIR"
gh release download vX.Y.Z --pattern "bred4-X.Y.Z-windows-x64.exe" --dir "$TMPDIR"
powershell -NoProfile -Command "(Get-Item '$TMPDIR/bred4-X.Y.Z-windows-x64.exe').VersionInfo | Format-List FileVersion,ProductVersion,FileDescription"
```

Verify the Linux archive as well; the glibc floor belongs to the build image,
so confirm the symbol versions instead of assuming them:

```sh
gh release download vX.Y.Z --pattern "bred4-X.Y.Z-linux-x86_64.tar.gz" --dir "$TMPDIR"
tar -tzf "$TMPDIR/bred4-X.Y.Z-linux-x86_64.tar.gz"
wsl.exe -e bash -lc 'objdump -T /tmp/br4 | grep -o "GLIBC_[0-9.]*" | sort -Vu'
```

Extract the archive into `/tmp` inside WSL first; the highest `GLIBC_*` symbol
must stay at or below 2.35.

If the body has a typo, fix it with `gh release edit vX.Y.Z --notes-file <file>`;
do not rebuild or move the tag for a text fix.

## 8. Sign the update manifest

The updater verifies a signed manifest before it offers a release; an unsigned
release is invisible to it and looks like "no updates". Signing is part of the
release, not an extra.

**Interactive handoff.** The script prompts for the key passphrase with
`Read-Host -AsSecureString`; an agent cannot answer that prompt. Give the
user this command to run in their own terminal from the repository root:

```sh
powershell -ExecutionPolicy Bypass -File tools/sign_release.ps1 -Version X.Y.Z
```

Never ask for or paste the passphrase in chat, and never pass it on the
command line or in a file. The user reports only completion.

The script downloads `bred4-X.Y.Z-windows-x64.exe`, verifies its build
attestation (repository, signer workflow, tag commit and tag ref, no self-hosted
runners), checks `VERSIONINFO`, writes the deterministic `bred4-win64.manifest`
(schema, product, version, arch, asset, size, sha256), signs it with the offline
key (raw ECDSA P-256 `r||s`, 64 bytes), self-checks the signature and uploads
the manifest and `bred4-win64.manifest.sig`.

After the user reports completion, verify independently:
- `gh release view vX.Y.Z --json assets` lists exactly four names:
  `bred4-X.Y.Z-windows-x64.exe`, `bred4-X.Y.Z-linux-x86_64.tar.gz`,
  `bred4-win64.manifest`, `bred4-win64.manifest.sig`;
- the manifest's `version`, `size` and `sha256` match the downloaded exe;
- `bred4-win64.manifest.sig` is 64 bytes.
Keep these fields in the memo log.

Release assets are never replaced: if the manifest upload fails because files
exist, inspect the release; re-run only when manifest assets are absent
(published exe with dark channel is fixed by re-running).

Attestation exists only for releases cut after 2026-12-24 (`v0.3.3` and older have none).

## 9. Memo log

Append an entry to `memo/log-windows.md`:

```text
## YYYY-MM-DD — Релиз X.Y.Z: <short summary>

**Что вошло**: ...
**Release notes**: ...
**Проверки**: gate results, ReleaseStatic, VersionInfo.
**CI и публикация**: Windows run id/status, release URL, asset name/size,
VersionInfo of the downloaded asset; macOS run id and artifact.
**Подпись**: manifest size/sha256, signature, four assets.
**Осталось**: ...
```

Draft the entry with Write into a temp file, then append with one command:

```sh
cat "<tmp>" >> E:/cpp/work/bred4/memo/log-windows.md
```

Commit and push the memo entry.

## Pitfalls

- `gate.bat release` builds and tests `ReleaseStatic` itself; a bare `gate.bat`
  runs only the Debug gate.
- The tag guard only checks `CMakeLists.txt`, not README or the workflow body.
- The release body is inline YAML; keep the indentation and the version
  placeholder intact.
- Do not enable auto-generated release notes; the body is curated.
- Do not add the screenshot by default; it duplicates the README hero.
- Do not create or rewrite published tags, and never force-push a tag. If CI
  fails before the release is published, stop and ask before deleting the tag;
  if the release is already published, ship a follow-up instead.
- Only the `publish` job owns the release; build jobs must not call
  `action-gh-release` (concurrent calls race on release creation and the body).
- The Linux asset is built on `ubuntu-22.04`: the advertised floor is glibc
  2.35, and a local 24.04 build is not evidence for anything older.
- GCC warns differently at `-O3` than in Debug; the WSL Release tree exists to
  catch `-Wformat-truncation` and `-Wunused-result` before the tag exists.
- `macos-release.yml` cannot publish release assets (`contents: read`); its
  artifact is expected and not a failure. It is post-tag; run `macos-core`
  on `main` before tagging when POSIX/tty/mac/test/build files changed.
- There is no `CHANGELOG.md`; do not add one as part of a release.
- A release without `bred4-win64.manifest` and its `.sig` is silently invisible
  to the updater; the signing step is not optional.
- Do not re-create the signing key per release: its public half is embedded in
  every shipped exe. Losing the PFX or its passphrase stops the update channel
  for installed copies; keep both backed up offline.
- Sign only the CI-built asset of the tag. The script ties the attestation to the
  tag commit, so a hand-built or hand-uploaded exe is rejected.

## Definition of done

- `vX.Y.Z` exists, points at the version-bump commit and is pushed.
- The Windows and Linux jobs succeeded and the GitHub Release has the expected
  title, body, prerelease flag and the two CI assets (Windows exe, Linux
  tarball).
- `bred4-win64.manifest` and `bred4-win64.manifest.sig` are attached, so the
  release carries four assets; the manifest version, size and sha256 match the
  published exe.
- The user approved the What's New text and the release body contains it
  with the updater notes markers; `release_notes` passed.
- The downloaded asset reports the new version.
- macOS produced its Actions artifact.
- The release entry is in `memo/log-windows.md`.
