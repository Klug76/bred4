# Handoff: диагностика, UX-этап 2

Дата: 2026-11-13. Статус: **этап закрыт**, Debug-гейт зелёный
(51/51 + perf 3/3); Release не пересобирался. Обновление 14.11: фикс
live-синхронизации tooltip-чекбокса и Settings Apply — см.
`handoff_2026-11-14.md`. Рабочая копия **не закоммичена** — SVN ведёт автор. История: `handoff_diag_2026-11-13.md`
(этап 1), `json_diag_ux_2026-11-13.md` (этот этап), лог —
`archive/memo-full-2026-11-13e.md`.

## Что сделано

1. **Core стал язык-агностичным.** `BrdDiagImpl` (`state_size`,
   `init/scan/row_end/eof/state_save/state_restore`) + registry в
   `brd_diag.c`; `BrdDiag` хранит только общие поля + `impl`/`void *state`.
   JSON-состояние вынесено в приватный `JsonState` (`brd_diag_json.c`).
   `brd_diag_supports(lang)` — источник истины о capability.
2. **Cap 100 + усечение.** `BRD_DIAG_MAX_SPANS_DEFAULT = 100`,
   `brd_diag_attach_limit(..., max_spans)` (0 = unlimited; только API),
   `brd_diag_truncated`; статус — `N+ err`. Unlimited в UI/prefs не выводится.
3. **Per-type настройки.** `WinTypeSyntax.diag`/`diag_tip`; секция
   `[diagnostics]`: `type.<ext>=on|off`, `tooltip.<ext>=on|off`; default on.
   Вкладка Current type: группа Diagnostics (`Highlight errors`,
   `Show error tooltips`; tooltip дизейблится при снятом errors, значение
   сохраняется). Полное выключение — detach пасса (скан/`N err`/F8/волны/
   gutter/tooltip выключены).
4. **Session/политика.** `WinSession` — `diag_enabled`, `diag_limit`,
   `BrdDiagLang diag_lang`, `diag_mode`; `diag_lang_for`/`diag_mode_for` —
   единственный mapping; `win_session_configure_diagnostics` возвращает
   changed. `win_main.diag_policy_apply()` вызывается из `panes_set_doc` и
   `settings_flow`; `hl_changed`/`diag_changed`/`tip_changed` раздельные.
5. **Gutter-маркеры.** `gutter_width` в vtable, квадрат ~0.5 cell_w в левом
   padding-поле, цвет `brush_error`, после номера строки, в wrap только на
   первом визуальном ряду; `record_gutter_marks` (`BrdGutterMark`).
6. **Tooltip.** Нативный `TOOLTIPS_CLASSW` (`TTF_TRACK`); hover в
   `win_edit_input.c`, `TrackMouseEvent(TME_LEAVE)`, скрытие на
   mouseleave/клик/scroll/wheel/key/char/killfocus/doc-apply/diag-publish/
   set_doc/refresh/WM_NCDESTROY. Тестовый шов
   `win_edit_debug_hover_text`; флаг панели — `win_edit_set_diag_tooltips`.
7. **`win_edit_diag_refresh`** — `diag_prime` + invalidate + tip hide, без
   lex reset; `win_statusbar` печатает `N+ err` по `brd_diag_truncated`.

## Инварианты

1. Capability — registry в core; prefs хранят только намерение пользователя.
2. Диагностика следует языку, определённому для файла (path/per-file/auto);
   per-type чекбокс только выключает. Смена syntax-политики диагностику не
   переключает.
3. Выключение `Highlight errors` — detach; включение/смена лимита — новый
   пасс с row 0 (40 мс prime + фоновые тики), правки при выключенной
   диагностике не отслеживаются.
4. `Show error tooltips` не делает rescan: только флаг панели + скрытие
   открытого tooltip.
5. Paint path не парсит: `brd_diag_line_view` + `gutter_width` только читают.
6. Tooltip учитывает `diag_tooltips`; при detach/пустом списке — скрыт.
7. `diag_mode`/`diag_lang` общего состояния; чекпоинты сериализуются через
   impl, JSON blob ≤ 4+512 байт.

## Текущие числа

- `test_brd_diag` **28/28**; `test_prefs_win32` **13/13**;
  `test_session_win32` **20/20**; `test_render_win32` **62/62**;
  `test_edit_win32` **172/172**.
- `test.bat fast` **50/50**; `gate.bat` **51/51 + perf 3/3**.

## Известные ограничения

- Per-extension настройка доступна только для открытого расширения; чтобы
  выключить `.jsonc`, нужно открыть `.jsonc`.
- При Auto чекбокс — политика, фактический язык определяется по файлу.
- Cap 100 скрывает ошибки после сотой; `100+ err` это показывает.
- Tooltip светлый; тёмная тема UI — backlog.
- Второй язык: enum + `brd_diag_xml.c` + запись в registry + строка mapping;
  prefs/UI миграции не требуют.

## Что осталось / следующий шаг

- **Ручная GUI-приёмка:** открыть `valid.json`, `invalid_tokens.*`,
  `invalid_unclosed.json`, `invalid_wrap.json`; проверить волны, `100+ err`,
  F8/Shift+F8, gutter-маркеры, tooltip над спаном и gutter, настройки
  Current type (Highlight errors off/on, Show error tooltips off/on).
- **Backlog:** HTML-валидатор; XML well-formedness; schema; остальные языки;
  intra-row чекпоинты для мега-строк; тёмная тема UI.
- Release-числа и `gate.bat release` — только по указанию автора.
- SVN-коммит рабочей копии — за автором.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
build\test_brd_diag.exe
build\test_edit_win32.exe
build\test_render_win32.exe
```

GUI-проверка: ассеты в `assets/acceptance/`; F8 / Shift+F8 — Search → Next /
Previous Error; настройки — Tools → Settings → Current type. Лог приложения —
`bred4_dbg.log` рядом с exe.

## Файлы (рабочая копия)

- Core: `src/core/diag/brd_diag.h`, `brd_diag.c`, `brd_diag_json.c`,
  `brd_diag_internal.h`.
- Платформа: `win_session.{h,c}`, `win_main.c`, `win_statusbar.c`,
  `win_prefs.{h,c}`, `win_dlg_settings.c`, `win_edit.{h,c}`,
  `win_edit_internal.h`, `win_edit_ctl.c`, `win_edit_input.c`, `res/dlg_ids.h`,
  `res/bred4.rc`.
- Рендер: `render/win_edit_renderer.h`, `win_edit_renderer_types.h`,
  `win_edit_renderer_d2d.c`.
- Тесты: `tests/test_brd_diag.c`, `test_prefs_win32.c`,
  `test_session_win32.c`, `test_edit_win32.c`, `test_render_win32.c`.
- Доки: `docs/notes/json_diag_ux_2026-11-13.md`,
  `docs/notes/json_diag_2026-11-13.md`, `docs/notes/handoff_diag_ux_2026-11-13.md`,
  `docs/PLAN.md`, `docs/ARCHITECTURE.md` §12.3/12.4/12.5/D5, `memo.md`
  (+ `archive/memo-full-2026-11-13e.md`).
