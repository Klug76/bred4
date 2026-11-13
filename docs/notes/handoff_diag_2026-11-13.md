# Handoff: JSON-диагностика (этап 1)

Дата: 2026-11-13. Статус: **этап закрыт**, Debug-гейт зелёный; Release не
пересобирался (по правилу — только по указанию автора). Рабочая копия **не
закоммичена** — SVN ведёт автор. История: `handoff_md_2026-11-13.md`
(md-frontmatter), `handoff_lex_md_2026-11-12.md` (Python/M7.7 + V8),
`handoff_lex_vm_2026-11-12.md` (VM/A9). Подробности этапа 1 —
`json_diag_2026-11-13.md`; лог — `archive/memo-full-2026-11-13d.md`.

## Что сделано

1. **Core `src/core/diag/`.** `brd_diag.{h,c}` — независимый от лексера проход
   по строкам: свой watermark, чекпоинт состояния каждые 64 строки (глубина,
   стек контейнеров, block-comment, `top_done` в арене), convergence после
   same-line правок; спаны `(row,start,end,code)`, cap 1000; paint-path
   `brd_diag_line_view` не парсит. `brd_diag_json.c` — strict/JSONC/JSONL:
   `EXPECT_KEY/COLON/VALUE/COMMA`, `TRAILING_COMMA`, `MISMATCHED_BRACKET`,
   `UNCLOSED`, `UNEXPECTED_CONTENT`, `INVALID_STRING/ESCAPE/NUMBER/COMMENT`,
   `NESTING_TOO_DEEP`. `BrdDoc.diag`, освобождение в `brd_doc_close`, хук в
   `brd_doc_touch_content_range`.
2. **Режимы.** В `win_session.attach_language`: `.jsonc` → JSONC, `.jsonl` →
   JSONL; basename `tsconfig.json`, `jsconfig.json`, `settings.json`,
   `tasks.json`, `launch.json`, `*.code-workspace` → JSONC; остальное JSON —
   strict. Save As язык не переаттачивает, режим остаётся от attach.
3. **Планировщик.** `scan_pending` учитывает `brd_diag_pending`; `diag_run` —
   64 КиБ на шаг, 2 мс на 15-мс тик, prime 40 мс на set_doc/lex_refresh; тихий
   период общий с lex. `BRED4WM_DIAG_PUBLISHED` обновляет статус и панели.
4. **Рендер.** `BrdTheme.error`/`brush_error`; шов
   `brd_d2d_target_draw_line`; `draw_row` после глифов рисует зигзаг (period
   4 px, amplitude 1 px). Потолок — 4096 сегментов на видимую строку.
   Тестовый шов `record_diag_runs`.
5. **UI.** Часть 4 статус-бара: `N err`. Search → Next/Previous Error
   (F8/Shift+F8): выделение диапазона, reveal, тост «No errors found.».
6. **Ассеты.** `valid.json` (0 ошибок), `invalid_unclosed.json` (UNCLOSED),
   `invalid_tokens.jsonc` (комментарии/trailing comma чистые, одна ошибка),
   `invalid_tokens.jsonl` (одно значение на строку, ошибка в последней),
   `invalid_wrap.json` (длинная строка, две ошибки). `invalid_tokens.json` с
   этапа 0 теперь получает волны на `struct:`-строках. README обновлён.

## Текущие числа

- `test_brd_diag` **24/24**: strict/JSONC/JSONL, позиции, бюджеты 1/4096,
  incremental insert/backspace, split, сверка с fresh, convergence с
  сохранением хвоста, next/prev, deep nesting, cap, detach, прогон ассетов.
- `test_render_win32` **61/61** (`diag_underline_runs`); `test_edit_win32`
  **170/170** (`Statusbar.ShowsDiagnosticCount`,
  `EditDiag.NextPreviousErrorMovesCaret`).
- `test.bat fast` **50/50**; `gate.bat` **51/51 + perf 3/3**.
- Golden и A-блоб не менялись; lex/perf не трогались. Отдельного бенча
  диагностики нет: скан бюджетный (64 КиБ/шаг, 2 мс/тик), cap 1000.

## Инварианты

1. **Владение.** `BrdDiag` — указатель в `BrdDoc`, освобождается в
   `brd_doc_close`; attach только для `BRD_LANG_JSON`, иначе detach.
2. **Чекпоинты.** Каждые 64 строки; после правки resume от чекпоинта ниже
   `min_row` (не более 63 строк переигрывания). Convergence — только при
   неизменном числе строк и совпадении состояния на первой границе 64 строк
   после `max_row`; иначе скан до EOF.
3. **Границы.** Строка JSON не переносится через EOL (raw newline —
   `INVALID_STRING` в конце строки); block-comment в JSONC переносится; JSONL
   сбрасывает состояние на каждой строке.
4. **Диапазоны.** `TRAILING_COMMA` — на запятой; `MISMATCHED_BRACKET` — на
   закрывающей; `UNCLOSED` — на открывающей (самая глубокая); `INVALID_ESCAPE`
   покрывает `\q`/`\uZ`; `INVALID_NUMBER` — токен.
5. **Навигация.** `next` — `start > col`; `prev` — `end < col` на той же
   строке, чтобы повторный Shift+F8 не выбирал текущий диапазон; wrap-around.
6. **Paint.** `draw_diag_underlines` не более 4096 сегментов на видимую строку;
   `brd_diag_line_view` только читает; рендер никогда не запускает парсер.
7. **Правка.** `brd_diag_note_content_change_range` не парсит: только переносит
   до 1000 спанов и выставляет watermark; парсинг — только в тике.
8. **Режимы.** strict: комментарии/trailing comma/второе top-level — ошибки;
   JSONC: комментарии и trailing comma разрешены; JSONL: одно значение на
   строку, пустые строки ok.
9. **Глубина** > 512 — `NESTING_TOO_DEEP`, дальнейшие открывающие игнорируются.

## Известные ограничения

- **Одна длинная строка** не имеет intra-row чекпоинтов: после правки скан
  начинается с начала строки. Это задержка обновления диагностики, не фриз:
  разбор идёт кусками 64 КиБ по 2 мс за тик; синхронный ввод не парсит.
  Единственный синхронный всплеск — prime 40 мс на открытии.
- **Split/merge строк** (число строк изменилось) выключает convergence — скан
  до EOF.
- Нет tooltip с текстом ошибки, gutter-маркеров, schema-валидации,
  переключателя в настройках; HTML/XML-структура не проверяется. Всё — в
  backlog (`docs/PLAN.md`).
- Cap 1000 без индикатора «too many errors».
- `settings.json` в любом каталоге считается JSONC (эвристика по basename).

## Что осталось / следующий шаг

- **Ручная GUI-приёмка**: открыть `valid.json`, `invalid_tokens.json`,
  `invalid_tokens.jsonc|jsonl`, `invalid_unclosed.json`, `invalid_wrap.json` в
  light/dark; проверить волны, `N err`, F8/Shift+F8 и wrap на длинной строке.
- **Backlog**: переключатель «Highlight JSON errors»; HTML-валидатор; XML
  well-formedness; tooltip; gutter; schema; остальные языки; intra-row
  чекпоинты для мега-строк; настройка cap.
- Release-числа и `gate.bat release` — только по указанию автора.
- SVN-коммит рабочей копии — за автором.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
build\test_brd_diag.exe
test.bat core
```

GUI-проверка: ассеты в `assets/acceptance/`; F8 / Shift+F8 — Search → Next /
Previous Error. Лог приложения — `bred4_dbg.log` рядом с exe.

## Файлы (рабочая копия)

- Core: `src/core/diag/brd_diag.h`, `brd_diag.c`, `brd_diag_json.c`,
  `brd_diag_internal.h`; `src/core/brd_doc.h`, `brd_doc.c`.
- Платформа: `win_session.c`, `win_edit_input.c`, `win_edit_ctl.c`,
  `win_edit_internal.h`, `win_edit.h`, `win_edit_edit.c`, `win_main.c`,
  `win_main_menu.c`, `win_main_internal.h`, `win_statusbar.c`.
- Рендер: `render/win_theme.h`, `win_theme.c`, `win_edit_renderer.h`,
  `win_edit_renderer_types.h`, `win_edit_renderer_d2d.c`,
  `d2d_com/win_d2d_wrap.h`, `win_d2d_wrap.cpp`.
- Тесты: `tests/test_brd_diag.c`, `test_render_win32.c`, `test_edit_win32.c`,
  `CMakeLists.txt`.
- Ассеты: `assets/acceptance/valid.json`, `invalid_unclosed.json`,
  `invalid_tokens.jsonc`, `invalid_tokens.jsonl`, `invalid_wrap.json`,
  `invalid_tokens.json`, `README.md`.
- Доки: `docs/notes/json_diag_2026-11-13.md`,
  `docs/notes/handoff_diag_2026-11-13.md`, `docs/PLAN.md` (backlog),
  `docs/ARCHITECTURE.md` §12.3/12.4, `memo.md`
  (+ `archive/memo-full-2026-11-13d.md`).
