# assets/acceptance

Small, deterministic probes for manual acceptance. They are safe to reopen and
do not modify the repository. Test executables are built into `build/` (Debug),
`build/Release`, `build/DebugAsan`; this directory contains data probes only.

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

- `md_frontmatter.md` — YAML frontmatter probe: the block at the top is YAML,
  the heading and JSON fence after it are Markdown, and the mid-document `---`
  rule stays a separator instead of opening a second frontmatter block.
- `invalid_tokens.json|html|xml` — error-class probes. Lines marked `lex:` must
  be red (scope `invalid`, kind 15) with the A-tier grammar; `struct:` lines
  are covered by the structural diagnostics: JSON (trailing/missing comma,
  mismatched brackets), HTML/XML (mismatched tags, entities). JSON `[5}]` is
  caught by the grammar itself; `invalid_tokens.html` has one mismatched close,
  `invalid_tokens.xml` two invalid entities and one mismatched close. XML `--`
  inside a comment is not marked: that rule has a begin without an end and is
  skipped by the generator. Scan check:

  ```bat
  build\bench_lex.exe --dump assets\acceptance\invalid_tokens.json 0 8
  build\bench_lex.exe --dump assets\acceptance\invalid_tokens.html 0 12
  build\bench_lex.exe --dump assets\acceptance\invalid_tokens.xml 0 7
  ```

- `valid.json` — clean JSON with escapes, numbers and nesting: no diagnostics.
- `invalid_unclosed.json` — unclosed array at EOF: one `UNCLOSED` squiggle on
  the opening bracket.
- `invalid_tokens.jsonc` — comments and trailing commas are clean in JSONC;
  `"bad" 3` gets a missing-colon squiggle.
- `invalid_tokens2.jsonc` — the same probe plus three box-drawing
  characters (`┌──`) on the line after: three multi-byte glyphs coalesce
  into ONE `Expected a property name` run (the validator is byte-level;
  adjacent same-code spans merge), so the counter shows **2 err** total.
  Adjacent same-code spans on one row merge everywhere — the counter and
  F8 step per run, not per byte.
- `invalid_tokens.jsonl` — one value per line, empty line allowed; the last
  line has a missing comma.
- `invalid_wrap.json` — one long line with two errors; checks the squiggle on
  wrapped visual rows and F8 navigation between them.
- `invalid_content.html` — three content-model errors (`td` outside `tr`,
  `li` and `option` outside a list/select), everything else clean; checks the
  `Unexpected tag` squiggle placed on the opening tag.
- `invalid_css.css` — stray `}`, unclosed block at EOF and an unterminated
  comment: three `CSS` squiggles on braces / the `/*` opener.
- `invalid_csv.csv` — the third record has one extra field (`Field count
  differs`) and the last record ends inside a quoted field at EOF
  (`Unclosed quoted field` on the opening quote).
- `schema_violation.json` — opened against the builtin `package.json`
  schema: `name` and `version` hold numbers where strings are required —
  two `Value does not match the schema type` squiggles.

  Stage 1 (JSON): diagnostics are red wavy underlines, the status bar shows
  `N err`, and F8 / Shift+F8 jump to the next / previous error. The same
  probes are asserted headlessly in `tests/test_brd_diag.c`.

- `valid.html` / `valid.xml` — clean markup: no diagnostics.
- `invalid_unclosed.html` / `invalid_unclosed.xml` — two unclosed tags at EOF.
- `invalid_tags.html` / `invalid_tags.xml` — mismatched closing tag.
- `invalid_stray.html` — closing tag with no opener.
- `invalid_attrs.xml` — unquoted value and an attribute without `=`.
- `invalid_entity.xml` — bare `&`.
- `invalid_roots.xml` — second root element.

  HTML/XML diagnostics use the same red wavy underlines, the status bar
  `N err`, and F8 / Shift+F8; asserted headlessly in `tests/test_brd_diag.c`.

- `valid.bat` / `invalid_tokens.bat` — Batch/CMD structural probes:
  unclosed block, `for %i`, `for` without `do`, `if` without command,
  `else` without a matching `if`, missing `goto`/`call` labels. Expected
  errors are asserted in `tests/test_brd_diag.c`.
- `valid.reg` / `invalid_tokens.reg` — Registry probes: unclosed string,
  missing `=`, bad type, short/long DWORD, odd hex data, unclosed section.
- `invalid_tokens.ini` / `invalid_tokens.service` — INI/systemd probes:
  unclosed section, key without `=`, unterminated value quote, trailing
  continuation. Nginx/Apache/SSH diagnostics use the valid samples in
  `assets/lex/build/` for manual checks; error cases are in
  `tests/test_brd_diag.c`.
- `diag_configs/` — invalid `nginx.conf`, `httpd.conf` и `sshd_config`
  с каноническими именами (язык определяется автоматически); ожидаемые
  ошибки — в `diag_configs/README.md` и `tests/test_brd_diag.c`.
- `invalid_tokens.cmake`, `diag_build/Dockerfile`, `invalid_tokens.mk` —
  build-файлы: незакрытые `(`/`if`/`$(`, `FROM` не первым, битый JSON-массив.
  Чистые образцы — `assets/lex/build/cmake_demo.cmake` и `Dockerfile`.
- `invalid_tokens.yaml`, `invalid_tokens.md`, `invalid_tokens.tex` —
  YAML (tab/flow/quote), Markdown (unclosed fence) и LaTeX (env/brace/math).
  Чистые образцы — `assets/lex/data/sample.yaml`,
  `assets/acceptance/md_acceptance.md`, `assets/lex/web/sample.tex`.

- `ab_1500.cpp` — 1500-line C++ file; line 1 has `#include <vector>` for the
  A/B re-highlight jump check.
- `odd_malayalam.bin` — 3-byte `0A 0D 41` malformed UTF-16 LE repro kept for
  the width-policy history.

The 10-MB Markdown file for the background-scan acceptance is not stored here.
Generate it into `build/acceptance/`; the default corpus repeats an 8-line block
(fence every 8 lines, worst case), `--realistic` mixes prose, lists, tables and
fences (about one fence per 17 lines), and `--mb N` changes the size:

```bat
python -I tools\gen_acceptance_assets.py
python -I tools\gen_acceptance_assets.py --realistic
build\bench_lex.exe --profile build\acceptance\bred4_md_10mb_real.md
```

`print_wrap_pages.txt` — print pagination probe: three long paragraph lines
(~5 KB of numbered words each) so A4-width word wrap spans several pages
(6 at 12 pt / print geometry). Used for the headless
`--print <file> --printer <name>` acceptance: the footer runs `1 / 6`…`6 / 6`,
a wrapped word line continues across the page boundary without loss
(`--pages 2-2` prints exactly page 2 with footer `2 / 6`).
