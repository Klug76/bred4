## 2026-11-13 — JSON-диагностика: core/diag, волна, статус, F8

**Core.** Новый `src/core/diag/brd_diag.{h,c}` + `brd_diag_json.c`: независимый от лексера проход по строкам, свой watermark, чекпоинт состояния каждые 64 строки (глубина/стек контейнеров/block-comment/top_done в арене), convergence по совпадению состояния после same-line правок; спаны `(row,start,end,code)`, cap 1000, paint-path `brd_diag_line_view` не парсит. `BrdDoc.diag`, освобождение в `brd_doc_close`, хук в `brd_doc_touch_content_range`.

**JSON.** strict/JSONC/JSONL; режим выбирается по пути в `win_session.attach_language` (`.jsonc`/`.jsonl`, известные JSONC basename, `*.code-workspace`). Коды `EXPECT_*`, `TRAILING_COMMA`, `MISMATCHED_BRACKET`, `UNCLOSED`, `UNEXPECTED_CONTENT`, `INVALID_STRING/ESCAPE/NUMBER/COMMENT`, `NESTING_TOO_DEEP`; строка не переносится через EOL, mismatched close откатывает стек, unclosed — на открывающей.

**UI.** `BrdTheme.error`/`brush_error`; шов `brd_d2d_target_draw_line`; `draw_row` рисует красную волну после глифов, `record_diag_runs` — тестовый шов. Часть 4 статус-бара: `N err`. Search → Next/Previous Error + F8/Shift+F8 (выделение диапазона, reveal, тост при отсутствии). `BRED4WM_DIAG_PUBLISHED`; тик 2 мс/15 мс, prime 40 мс, тихий период общий с lex.

**Ассеты.** `assets/acceptance/valid.json`, `invalid_unclosed.json`, `invalid_tokens.jsonc|jsonl`, `invalid_wrap.json`; README обновлён; `test_brd_diag` прогоняет ассеты с ожидаемыми счётчиками/кодами.

**Тесты.** `test_brd_diag` 24/24 (strict/JSONC/JSONL, позиции, бюджеты 1/4096, incremental insert/backspace, split, сверка с fresh, convergence с сохранением хвоста, next/prev, deep nesting, cap, detach, ассеты); `render.diag_underline_runs`; `Statusbar.ShowsDiagnosticCount`; `EditDiag.NextPreviousErrorMovesCaret`. `test.bat fast` 50/50, `gate.bat` 51/51 + perf 3/3. Golden и блоб не менялись. Ручная GUI-приёмка — за автором.

**Доки.** `docs/notes/json_diag_2026-11-13.md` (семантика/ограничения), `docs/notes/handoff_diag_2026-11-13.md`, `docs/PLAN.md` (backlog), `docs/ARCHITECTURE.md` §12.3/12.4. Потолок отрисовки волны — 4096 сегментов на видимую строку.
