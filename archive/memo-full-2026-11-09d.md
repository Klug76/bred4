
## 2026-11-09 — п.2 доработок: фенс, PS-строки, ensure_states, латч тостов

**MD-фенс.** Строчный комментарий внутри фенса эмитит вложенный сканер (JS/JSON/TS), но сид его не классифицировал: `line_comment_at` смотрел MD-таблицу без `line_comments`. Теперь `EmitCtx.line_comment` выставляется в местах emit строчных комментариев (scan_base, scan_bat, scan_ini), сид использует флаг; `line_comment_at` удалён.

**PowerShell.** `scan_string_ps`: backtick экранирует в двойных кавычках, удвоение (`''`, `""`) — в обоих стилях, backslash литерален. Стиль экранирования строки идёт через `EmitCtx.open_esc/edge_esc` (`QUOTE_ESC_BACKSLASH/DOUBLED/PS`), поиск закрывающей кавычки в сиде — `next_quoted_char`; на границе среза учитываются пара (второй байт — контент) и нечётный хвост backtick-ов.

**ensure_states off-by-one.** Цикл начинал со строки `state_valid_to`, состояние которой ещё не известно, и не вычислял `state[row]` при первом запросе строки > 0. Теперь сканирует с `state_valid_to - 1` до `row` включительно. Видимый эффект: первый рендер строки MD-фенса при прокрутке (без строки 0) больше не теряет состояние фенса; тест `md_fence_scrolled_first`.

**Тост cap/scan-limit.** Латч вынесен в `win_lex_notice.c/h` (`win_lex_notice_check` — один тост на документ, `win_lex_notice_text`), `win_main.c` только логирует и показывает; `test_lex_notice_win32` проверяет оба вида и повтор после смены документа.

**Проверки.** `test_brd_lex_a_doc` 34/34, `test_brd_lex` 18/18, `test_lex_notice_win32` 2/2, `test.bat fast` 47/47, `gate.bat` 48/48 + perf 3/3.
