# assets

Curated samples for manual acceptance, benchmarks and documentation. Automated
tests read their immutable fixtures from `tests/assets/` through
`BRED4_TEST_ASSETS_DIR`; nothing here is a build input.

## Layout

- `bench/` — `sample.cpp` (C++ performance corpus, 67.5 KB) and
  `bench_enter/` (historical Enter-at-top benchmark source and results).
  Build outputs are disposable and should stay in `temp/` or `build/`.
- `acceptance/` — small probes used by manual acceptance checklists; see
  `acceptance/README.md`.
- Flat files (`sample_minified.js`, `brackets_*`, `php_builtins.php`, `telemetry.csv`,
  encoding samples, render regressions) are curated samples referenced by tests
  and docs by name. `reg_demo.reg` and `cmake_demo.cmake` are visual-review
  samples for the 2026-11-14 language types; `sample.sh` and `sample.swift`
  cover Shell and Swift (2026-11-19); `sample.patch`, `Dockerfile` and
  `Makefile` cover Diff, Docker and Makefile (2026-11-20); `nginx.conf`,
  `httpd.conf`, `smb.conf`, `demo.service` and `sshd_config` cover nginx,
  Apache, Samba, systemd and SSH (2026-11-25). A later cleanup can group them into
  `lex/`, `render/`, `encodings/`; until then keep their names stable.

`temp/` is disposable scratch; see `temp/README.md`. Large generated inputs are
not stored in the repository: `tools/gen_acceptance_assets.py` creates the
10-MB Markdown file on demand.
