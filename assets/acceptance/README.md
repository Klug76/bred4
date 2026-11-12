# assets/acceptance

Small, deterministic probes for manual acceptance. They are safe to reopen and
do not modify the repository.

- `replace.js` — find/replace probe (`foo(` patterns, brackets after matches).
- `input_probe.php` — comment/string/heredoc editing probe.
- `fence.md` — Markdown fence editing probe (Enter inside a fence).
- `ab_1500.cpp` — 1500-line C++ file; line 1 has `#include <vector>` for the
  A/B re-highlight jump check.
- `odd_malayalam.bin` — 3-byte `0A 0D 41` malformed UTF-16 LE repro kept for
  the width-policy history.
- `test_core_orig.exe`, `test_core_edit.exe` — old acceptance pair for the
  raw-byte edit check.

The 10-MB Markdown file for the background-scan acceptance is not stored here.
Generate it into `build/acceptance/`:

```bat
python -I tools\gen_acceptance_assets.py
```
