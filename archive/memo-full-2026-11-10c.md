
## 2026-11-10 — рефакторинг: BrdLexB — состояние и сид (этап 2)

**Разрез.** Межстрочное состояние и сид с чекпоинтами вынесены в `brd_lex_b.c` + внутренний `brd_lex_b.h` с владельцем `BrdLexB`: массив `state` (uint16) с версией/watermark, последний `SliceSeed`, сетка `ckpts`, `slice_row/version`, `dbg_replay`. `BrdLex` содержит `BrdLexB b`. Общий буфер спанов, `kind_map` и ключ кэша остались в фасаде — их пишет и tier A.

**API модуля.** `lexb_free/reset/ensure_state/slice_seed/debug_replay` + `lexb_state_at/store_state`; `lexb_ensure_state` возвращает `LEXB_OK/LEXB_RESET/LEXB_OOM`, фасад на RESET очищает общий span-кэш (поведение прежнего `reset_states` сохранено). `line_spans_b` больше не трогает `state`/`ckpts` напрямую.

**Итог.** `brd_lex.c` 1131 → 891 строк; `brd_lex_b.c` 264; `brd_lex_scan_b.c` 1149. Публичный API не менялся.

**Проверки.** Debug `/WX`; `test_brd_lex` 18/18, `test_brd_lex_a` 43/43, `test_brd_lex_a_doc` 37/37, `test_brd_lex_a_tables` 15/15, `test_brd_bracket` 19/19; `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3; `gate.bat release` 48/48 + perf 3/3; `--slice sample_minified` Debug 32.2 мс / Release 13.8 мс — без изменений.
