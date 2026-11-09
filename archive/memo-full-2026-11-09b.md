
## 2026-11-09 — аудит подсветки: S1/S2/S4/S6 закрыты

**S2 (perf).** Ключ чекпоинта сида ослаблен до `content_version` + `row`: `seed_gen` убран из `BrdLex` и проверки, `reset_states` сбрасывает `seed_valid` (attach и смена контента — единственные инвалидаторы). Рост `lex_gen` от фонового A-скана больше не заставляет repaint мега-строки повторять префикс.

**S1 (корректность).** Закрытость строки на конце префикса больше не угадывается по байтам спана: сканер сам сообщает состояние через `EmitCtx.open_quote`/`open_doubled` (открытая строка и её стиль экранирования) и `edge_quote` (удвоенная строка, закрытая последним байтом). Все места `emit` незакрытой строки выставляют флаги (base, C# verbatim, CSV, BAT, INI, markup). Сид продолжает строку по флагу; удвоенные делимитеры идут через `next_doubled_char` и в префиксе, и в окне, пара на границе среза — peek `s[start]` + `skip` (второй байт пары пропускается). Эвристика `string_delimiter` удалена, `SliceSeed` несёт `quote/doubled/skip/comment/st`. Кейс `x,"aa""bb cc",y` (срез `[7,15)` и срез внутрь пары), C# `@"ab""cd"` — STRING.

**S4.** BAT-таблица: `line_comments = ["::", "rem"]`, флаг `BRD_LEX_F_ICASE`; `scan_bat` берёт комментарии из таблицы (для словесного префикса требуется граница слова), `line_comment_at` в сиде учитывает icase. `gen_lex_tables.py` перегенерировал только `brd_lex_tables_bat.c`.

**S6.** Новые кейсы в `test_brd_lex_a_doc.c`: `slice_seed_boundary_states` (экранированная кавычка на конце префикса, одинокая открывающая, блочный и строчный комментарий), `slice_seed_doubled_quotes` (CSV, пара на границе, C# verbatim), `slice_seed_bat_rem` (`REM`/`@rem`), `slice_seed_invalidated_by_edit` (срез → правка → срез поверх старого `seed_pos`).

**Проверки.** `test_brd_lex_a_doc` 31/31, `test.bat fast` 46/46, `gate.bat` 47/47 + perf 3/3, `gen_lex_vm --all --check` / `make_lex_a_golden --check` / `gen_lang_table --check` сходятся. `bench_lex --slice sample_minified` у EOF — 32 мс Debug (как до правок). S3 (фильтр скобок только в первых 32 КБ) остаётся документированным ограничением. Статус дописан в `docs/notes/audit_highlight_2026-11-09.md` §4.
