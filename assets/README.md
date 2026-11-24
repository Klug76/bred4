# assets

Curated samples for manual acceptance, benchmarks and documentation. Automated
tests read their immutable fixtures from `tests/assets/`, and some tests also
open the stable samples here by bare file name (the search walks the `lex/`
group directories and the role directories); nothing here is a build input.

## Layout

- `lex/<group-id>/` — visual samples for View → Syntax. The directory name is
  the group id from `tools/langdefs.py GROUPS` (the menu label lives only
  there):
  - `programming/` — C/C++ (`sample.cpp`; the 67.5 KB performance corpus
    `bench/sample.cpp` stays in `bench/`), C#, JS/TS, Swift, Haxe, AS3;
  - `scripting/` — Python, PHP, PowerShell, Shell, Batch;
  - `web/` — HTML, XML, CSS, Markdown;
  - `data/` — JSON, YAML, INI, CSV/SCSV/TSV, Registry;
  - `build/` — CMake, Makefile, Docker, WinSCP, nginx, Apache, Samba,
    systemd, SSH config;
  - `shaders/` — HLSL, ShaderLab;
  - `vcs/` — Diff (`sample.patch`), Git Commit (`COMMIT_EDITMSG`) and
    Git Rebase (`git-rebase-todo`).
- `render/` — glyph/emoji and render-regression probes (`foo*.txt`,
  `frames*.txt`, `bug.txt`).
- `perf/` — large single-line corpora: `sample_minified.js` (2.3 MB, one
  line) and `sample_mega.json` (1 MB, one line).
- `encodings/` — codepage/BOM/EOL probes (`KOI8.TXT`, `Codepages.txt`,
  `utf16_*`, `win1251.txt`, `oem866.txt`, `malayalam.txt`, `lf1.tx`,
  `empty.txt`, …).
- `bench/` — `sample.cpp` (C++ performance corpus, 67.5 KB) and
  `bench_enter/` (historical Enter-at-top benchmark source and results).
  Build outputs are disposable and should stay in `temp/` or `build/`.
- `acceptance/` — small probes used by manual acceptance checklists; see
  `acceptance/README.md`.

Keep file names stable: auto-detection uses the basename
(`nginx.conf`, `Dockerfile`, `sshd_config`, `*.service`), so moving a sample
between group directories does not change its language. Every language in
`lex/` has at least one `sample.<ext>`; the exact-name formats
(`COMMIT_EDITMSG`, `git-rebase-todo`) keep their canonical names so the
detector sees them. A later cleanup can group the role directories the same
way; until then keep their names stable.

`temp/` is disposable scratch; see `temp/README.md`. Large generated inputs are
not stored in the repository: `tools/gen_acceptance_assets.py` creates the
10-MB Markdown file on demand.
