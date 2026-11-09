
## 2026-11-10 — рефакторинг: вынос B-сканера из brd_lex.c (этап 1)

**Разрез.** Чистый побайтовый сканер вынесен в `brd_lex_scan_b.c` + внутренний `brd_lex_scan_b.h`: `scan_line`, `scan_md/markup/ini/bat/csv/base`, все строковые/идентификаторные/kw/fence/MD-хелперы. В заголовок ушли общие символы: `LS_*`, `QUOTE_ESC_*`, `EmitCtx` + inline `emit`/`clear_bits`, объявления `next_doubled_char`/`next_quoted_char`/`ps_escaped_tail`/`scan_line`. `brd_lex.c` (2330 → 1131 строк) остаётся фасадом: межстрочное состояние, сид/сетка, кэш спанов/kind-map, A-тир, публичный API.

**Механика.** Перенос дословный (скрипт вырезал блок `is_digit…scan_line`), без переименований; у общих функций снят `static`. CMake: `brd_lex_scan_b.c` в `BRED4_CORE_SOURCES`. Попутно: `next_doubled_char` тоже понадобился сиду (C# MLSTR) — добавлен в заголовок.

**Проверки.** Debug `/WX`; `test_brd_lex` 18/18, `test_brd_lex_a` 43/43, `test_brd_lex_a_doc` 37/37, `test_brd_lex_a_tables` 15/15, `test_brd_bracket` 19/19; `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3; `--slice sample_minified` 33.7 мс Debug (как до). Этап 2 (B-state + сид в `brd_lex_b.c`) — следующим шагом.
