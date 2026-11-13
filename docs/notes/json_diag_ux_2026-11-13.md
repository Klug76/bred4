# JSON diagnostics: UX-обвязка (13.11)

Статус: этап 2, Debug-гейт зелёный. Продолжение `json_diag_2026-11-13.md`.
Handoff — `handoff_diag_ux_2026-11-13.md`.

## Решения

- **Настройки per-extension.** На вкладке Current type — группа Diagnostics:
  `Highlight errors` и `Show error tooltips`. Настройка ложится на расширение
  (`.json`, `.jsonc`, `.jsonl`, `code-workspace` — отдельно), как и syntax
  policy. Значения — `default/on/off`; default = on.
- **Highlight errors выключает диагностику полностью:** `brd_diag_detach`,
  скан не идёт, `N err` пуст, F8 говорит «No errors found», волн/gutter/tooltip
  нет. Show error tooltips только гасит подсказку и не трогает скан.
- **Cap 100, без Unlimited в UI.** `BRD_DIAG_MAX_SPANS_DEFAULT = 100`.
  При усечении статус показывает `100+ err`. Runtime-лимит
  `brd_diag_attach_limit(..., max_spans)` оставлен для тестов и будущего;
  пользовательской настройки и ключа в `settings.ini` нет. Причина отказа от
  Unlimited: 100 ошибок уже больше, чем нужно для навигации, а безлимит
  включает O(n²)-вставку спанов и O(n) F8 на патологических файлах.
- **Tooltip — нативный Win32** (`TOOLTIPS_CLASSW`, `TTF_TRACK`), как в
  `win_find`; системный DPI/шрифт, светлый как остальной UI.
- **Capability языка не в prefs.** Источник истины — registry реализаций в
  core (`BrdDiagImpl`, `brd_diag_supports`); mapping `BrdLang → BrdDiagLang` —
  одна таблица в `win_session`. Prefs хранят только намерение пользователя.

## Core

- `BrdDiagImpl`: `state_size`, `init/scan/row_end/eof`,
  `state_save/state_restore`. `struct BrdDiag` содержит только общие поля
  (spans/checkpoints/tail/convergence) + `impl` + `void *state`; JSON-состояние
  (`depth`, `stack`, `lex`, number/string/comment state) перенесено в
  приватный `JsonState` в `brd_diag_json.c`.
- `brd_diag_supports(lang)` — запись registry есть/нет; сейчас только
  `BRD_DIAG_JSON`. Attach неизвестного языка возвращает false.
- `brd_diag_attach_limit(doc, lang, mode, max_spans)` (0 = unlimited),
  `brd_diag_attach` — обёртка с default 100; `brd_diag_truncated`;
  `brd_diag_message(code)` — английские тексты для 13 кодов.
- Чекпоинты/конвергенция не изменились: `state_save` пишет state в blob
  (JSON: 4 + depth байт, max 512), `state_restore` восстанавливает; общий
  `BRD_DIAG_CKPT_BLOB_MAX` поднят до 1024 (арена хранит фактическую длину).

## Session и политика

- `WinSession`: `diag_enabled`, `diag_limit`, `BrdDiagLang diag_lang`,
  `uint32_t diag_mode`. `attach_lang(s, ...)` вызывает `diag_sync`:
  `diag_lang_for(BrdLang)` (JSON → JSON, остальное → NONE),
  `diag_mode_for(lang, path)` (JSON → strict/JSONC/JSONL).
- `win_session_configure_diagnostics(s, enabled, max_spans)` возвращает
  changed и переаттачивает пасс при смене флага/лимита. Выключение — detach;
  включение/смена лимита — новый пасс с row 0 (detach освобождает состояние;
  правки при выключенной диагностике не отслеживаются). Это 40 мс prime +
  фоновые тики, не фриз.
- Frame: `diag_policy_apply()` резолвит `win_prefs_diag_for_path` /
  `win_prefs_diag_tip_for_path` по `meta.path` (путь → `.txt`), зовёт
  configure и `win_edit_set_diag_tooltips`; вызывается из `panes_set_doc`
  после `highlight_policy_apply` и из `settings_flow`. `hl_changed`,
  `diag_changed`, `tip_changed` сравниваются раздельно (diag-изменение не
  сбрасывает lex).
- `win_edit_diag_refresh(HWND)` — только `diag_prime` + invalidate + tip hide.
  `win_edit_set_diag_tooltips(HWND, bool)` — флаг панели; off скрывает
  открытый tooltip.

## Prefs и UI

- `WinTypeSyntax.diag`/`diag_tip` (`WIN_DIAG_DEFAULT/ON/OFF`), секция
  `[diagnostics]`: `type.<ext>=on|off`, `tooltip.<ext>=on|off`. Round-trip,
  `win_prefs_equal`, merge по `PREF_HIGHLIGHT` (таблица `types[]`).
- Вкладка Current type: группа Diagnostics; tooltip-checkbox дизейблится при
  снятом Highlight errors, значение сохраняется. Применение — по пути
  текущего документа, не по выбранному в syntax-комбо языку; диагностика
  следует языку, определённому для файла.
- Живая синхронизация чекбоксов — в `page_proc`, а не `settings_proc`:
  `BN_CLICKED` от контролов дочерней `DS_CONTROL`-страницы приходит в диалог
  страницы; кадр получает `WM_COMMAND` только для своих контролов (секции,
  OK/Cancel). Поэтому `Highlight errors` → `Show error tooltips` синхронизируется
  локально.

## Рендер

- Gutter: vtable `gutter_width` (0 при скрытом gutter); квадратный маркер
  ~0.5 cell_w (кламп 3–8 px) в левом padding-поле, цвет `brush_error`,
  после номера строки; в wrap только на первом визуальном ряду. Тестовый шов
  `record_gutter_marks` (`BrdGutterMark`).
- Tooltip: в `EditState` — native tooltip, hover-поля; `WM_MOUSEMOVE` без drag
  делает `TrackMouseEvent(TME_LEAVE)` и `tip_update`; цель — gutter-зона
  (`x < gutter_width`, первый визуальный ряд в wrap) или байтовый col внутри
  спана (point-спаны по `col == start`). Скрытие — mouseleave, клик,
  scroll/wheel, keydown/char, killfocus, doc-apply, diag-publish,
  set_doc/lex_refresh/diag_refresh/set_diag_tooltips(false), WM_NCDESTROY.
- `win_edit_debug_hover_text(HWND, x, y, out, cap)` — та же логика без окна,
  учитывает `diag_tooltips`.
- `BrdTheme.error` уже отдельное поле от `syntax[invalid]`; RGB не менялся.

## Числа

- `test_brd_diag` **28/28** (refactor + cap 100 + truncation + messages).
- `test_prefs_win32` **13/13** (`[diagnostics]` round-trip, default on,
  `set_type` preserves diag).
- `test_session_win32` **20/20** (configure attach/detach/attach, limit).
- `test_render_win32` **62/62** (`diag_gutter_marks`).
- `test_edit_win32` **172/172** (`ShowsTruncatedDiagnosticCount`,
  `HoverTextOverSpanAndGutter`).
- `test.bat fast` **50/50**; `gate.bat` **51/51 + perf 3/3**.

## Ограничения

- Настройка per-extension доступна только для открытого расширения; чтобы
  выключить `.jsonc`, нужно открыть `.jsonc`.
- При Auto чекбоксы — политика: фактический язык определяется по файлу.
- Cap 100 скрывает ошибки после сотой; `100+ err` это показывает.
- Tooltip светлый; тёмная тема UI — backlog.
- Второй язык: enum + `brd_diag_xml.c` + запись в registry + строка mapping;
  prefs/UI миграции не требуют.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
build\test_brd_diag.exe
build\test_edit_win32.exe
build\test_render_win32.exe
```
