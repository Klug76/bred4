# assets/acceptance

Small, deterministic probes for manual acceptance. They are safe to reopen and
do not modify the repository.

- `replace.js` — find/replace probe (`foo(` patterns, brackets after matches).
- `input_probe.php` — comment/string/heredoc editing probe.
- `fence.md` — Markdown fence editing probe (Enter inside a fence).
- `md_acceptance.md` — Markdown highlighting probe: headings, inline, blocks,
  every fence alias group (literal, specials, attributes, tildes, indentation,
  nesting, unknown, unclosed at EOF) and long/Unicode lines. Expected classes
  match VS Code `markdown-basics`; scan check:

  ```bat
  build\bench_lex.exe --profile assets\acceptance\md_acceptance.md
  ```

- `md_frontmatter.md` — YAML frontmatter probe. Known limitation (13.11): the
  VM treats `\A` as line start, so the inner frontmatter begin matches the
  closing `---` again and the whole file stays YAML; the probe is the repro.
- `ab_1500.cpp` — 1500-line C++ file; line 1 has `#include <vector>` for the
  A/B re-highlight jump check.
- `odd_malayalam.bin` — 3-byte `0A 0D 41` malformed UTF-16 LE repro kept for
  the width-policy history.
- `test_core_orig.exe`, `test_core_edit.exe` — old acceptance pair for the
  raw-byte edit check.

The 10-MB Markdown file for the background-scan acceptance is not stored here.
Generate it into `build/acceptance/`; the default corpus repeats an 8-line block
(fence every 8 lines, worst case), `--realistic` mixes prose, lists, tables and
fences (about one fence per 17 lines), and `--mb N` changes the size:

```bat
python -I tools\gen_acceptance_assets.py
python -I tools\gen_acceptance_assets.py --realistic
build\bench_lex.exe --profile build\acceptance\bred4_md_10mb_real.md
```
