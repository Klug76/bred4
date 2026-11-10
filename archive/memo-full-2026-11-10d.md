
## 2026-11-10 — рефакторинг: A-тир и общий span-кэш (этап 3)

**Разрез.** A-тир вынесен в `brd_lex_a.c` (+`brd_lex_a.h`): `lexa_release`, `lexa_reset_watermark`, `lexa_line_spans`, публичные `brd_lex_scan_*`/`brd_lex_valid_to`/`brd_lex_note_content_change*`; статики `a_buf_ensure`, `a_eol_bytes`, `a_version_guard`, `a_scan_rows`, `a_cache_hit`. Общий span-кэш и kind-map — в `brd_lex_spans.c` (`BrdLexSpans`, `lexs_*`). `line_spans_b` переехал в `brd_lex_b.c` как `lexb_line_spans` (state + seed + окно в одном модуле). `brd_lex_internal.h` определяет `struct BrdLex`; его видят только фасад и A, B/сканер/spans работают через свои структуры.

**Итог.** `brd_lex.c` 891 → 275 строк; a 370, b 390, spans 108, scan_b 1149. `brd_lex.h` не менялся. `brd_lex_note_content_change*` оставлены в фасаде — они вызывают `doc_over_cap`/`a_disable` (attach-политика).

**Проверки.** Debug/Release `/WX`; `test_brd_lex` 18/18, `test_brd_lex_a` 43/43, `test_brd_lex_a_doc` 37/37, `test_brd_lex_a_tables` 15/15, `test_brd_bracket` 19/19; `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3; `gate.bat release` 48/48 + perf 3/3; `--slice sample_minified` Debug 31.0 мс / Release 13.9 мс — как до.
