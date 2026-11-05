# Handoff: меню, тулбар, Settings, reload и line numbers

Дата: 2026-11-05. Раунд затрагивает UI-полировку: меню, контекстное меню, тулбар,
диалог Settings, режимы перечитывания файла на активации, скрытие gutter и иконку
приложения. SVN не трогался. `bred4.exe` в этом раунде не запускался; Release-гейт не
гонялся по решению автора — проверка только Debug.

## Что сделано

### Меню и контекстное меню

- Порядок главного меню: **File / Edit / Search / View / Tools / Help**.
- **File** без изменений: New/Open/Open Recent, Reload As, Save/Save As, Exit.
- **Edit** (новое): Undo/Redo, Cut/Copy/Paste/Delete, Select All. Состояние серое по:
  истории (`brd_doc_can_undo/redo`), непустому STREAM-выделению (`win_edit_can_copy`),
  Unicode-тексту в буфере (`win_edit_can_paste`), наличию документа.
- **Search** без изменений; на пустом документе (одна пустая строка) серые все пункты
  Search, Select All и кнопки Find/Replace тулбара (`win_session_has_text`).
- **View**: Word Wrap, Show Invisibles, **Show Line Numbers**, Split View.
- **Debug** удалён вместе со сканом `assets\*`, `g_asset_paths`/`g_asset_count`,
  `IDM_ASSET_FIRST`, CMake-определением `BRED4_ASSETS_DIR` и исключением в
  `tests/check_fs_policy.cmake`.
- Контекстное меню панели повторяет Edit; правый клик ставит каретку в точку клика
  (внутри выделения выделение сохраняется), Shift+F10/VK_APPS — у каретки; в preview
  меню подавлено. Кадр показывает его через `BRED4WM_CONTEXT_MENU`.
- Новые Edit-команды **не** добавлены в HACCEL: Ctrl+Z/C/X/V/A остаются в таблице
  панели и не отбираются у поля ввода виджета поиска.

### Тулбар

Новый модуль `src/platform/win32/win_toolbar.c`.

- 11 кнопок по `res/tools24.bmp`: New/Open/Save, Undo/Redo, Cut/Copy/Paste,
  Find/Replace, Word Wrap. Индексы bred3: 0,1,2,5,6,8,3,4,9,10,11.
- При 96 dpi кнопка 32×32 (иконка 24 + 2×4 padding); `TBSTYLE_AUTOSIZE` +
  `TB_SETPADDING`; `TB_SETINDENT` = 6 px (масштабируется); `CCS_NODIVIDER`.
- Кнопки без текста (`iString = -1`); tooltip через `TBN_GETINFOTIP`
  (`win_toolbar_tip`, поле `cchTextMax`). `TB_ADDBITMAP` получает реальное число
  иконок (22) — иначе существует только нулевая.
- Open — `TBSTYLE_DROPDOWN` + `TBSTYLE_EX_DRAWDDARROWS`: иконка открывает диалог,
  стрелка — MRU-меню (`mru_fill_menu(HMENU)`, `mru_show_dropdown`).
- DPI: при `WM_DPICHANGED` тулбар пересобирается, иконки растягиваются
  `StretchBlt` (nearest-neighbour, чтобы сохранить точный `COLOR_BTNFACE`).
- Состояние событийное, кэш битовой маски гасит повторные `TB_ENABLEBUTTON`;
  Paste обновляется по `WM_CLIPBOARDUPDATE` (`AddClipboardFormatListener`),
  плюс `WM_ACTIVATEAPP` и конец `WM_COMMAND`; на CARET/DOC_CHANGED буфер не
  опрашивается.

### Settings

Новый модальный диалог `src/platform/win32/win_dlg_settings.{h,c}`;
шаблоны в `res/bred4.rc`, ID в `res/dlg_ids.h`.

- Слева `LISTBOX` разделов: Application, Defaults, Current type: `<ext>`.
- Справа дочерние `DIALOGEX`-страницы (`DS_CONTROL | WS_CHILD`), создаются
  `CreateDialogParamW` и укладываются в рамку `IDC_SETTINGS_PAGE_AREA`.
- **Application**:
  - радиогруппа `Reload automatically` (default) / `Ask before reloading` /
    `Notify with a toast` (ID 2131/2132/2133, `CheckRadioButton`);
  - чекбокс `Show line numbers` (ID 2134).
- **Defaults** и **Current type**: выключенный `Virtual space` (T13 не реализован);
  Current type показывает `.txt (default)` для NoName/без расширения либо ext файла.
- OK пишет значения в `WinSettings`; Cancel/Esc/крестик ничего не меняют.
  `g_dlg_depth` защищает activate-check.

### Перечитывание файла на активации

`win_session_activate_action()` (`win_session.c`) — чистая матрица решений;
`activate_disk_check()` (`win_main_mru.c`) только исполняет действие.
`notified_changed` по-прежнему один показ на состояние и ставится до UI.

| Режим | Чистый | Dirty |
|---|---|---|
| Toast | тост | тост |
| Ask | `Reload` / `Not Now` | `Reload and Discard` / `Keep Changes` (default Keep) |
| Auto (default) | молчаливое перечитывание + тост `Reloaded: <путь>` | диалог как в Ask |

Ошибка перечитывания показывает штатный тост `doc_load_enc`; отдельного «Reloaded»
нет. Auto никогда не теряет правки молча.

### Line numbers / gutter

- Window-wide флаг `show_line_numbers`; View → Show Line Numbers и Settings.
- `win_edit_set_line_numbers` пересчитывает wrap-ширину, clamp, каретку,
  скроллбары и скан; preview всегда без gutter и восстанавливает флаг панели при
  выходе.
- Скрытый gutter: renderer не рисует полосу/номера, но оставляет **1 px** слева
  (`GUTTER_HIDDEN_INSET_PX`, `left_inset()`); при включённом — полоса + 4 px pad.
- `d2d_set_gutter` сам не инвалидирует; инвалидацию/пересчёт делает панель.

### Иконка

- `res/ico1.ico` (32×32 + 16×16, bred3) подключена как `IDI_APP` (502).
- `register_main_class` грузит её для `hIcon`/`hIconSm` (fallback
  `IDI_APPLICATION`); About TaskDialog показывает её же; exe в Explorer берёт
  единственный ICON-ресурс.

## Формат settings.ini

> Обновлено 2026-11-05: один `settings.ini` v5 разрезан на три файла
> (`settings.ini`, `find.ini`, `mru.ini`, у каждого `version=1`). Актуальная
> раскладка — ARCHITECTURE D5; раздел ниже оставлен как история раунда.

Файл: `%LOCALAPPDATA%\Bred4\settings.ini`, UTF-8, `version=5`; секции
`[recent]`, `[find]`, `[replace]`, `[settings]`.

```ini
[settings]
reload_on_activate=2   ; 0 toast, 1 ask, 2 auto; отсутствие = 2
show_line_numbers=1    ; 0/1; отсутствие = 1
```

- **Совместимость не поддерживается**: старый `prompt_reload` не читается и не
  пишется; `version=5` не поднимался, чтобы не сбрасывать MRU/историю поиска.
- `BrdMru.settings_dirty` защищает явное изменение от merge при read-modify-write;
  `win_mru_save` сбрасывает флаг после успешной записи.
- Настройки загружаются на старте (`mru_ensure_loaded`) и применяются к `g_opt`;
  gutter применяется к панелям сразу после их создания.

## Проверка

> Цифры ниже — на момент раунда. Актуальный гейт 2026-11-05 после split:
> Debug 39/39 + 3/3 perf, Release 39/39 + 3/3, `/WX` чисто.

- `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` — чисто (`/WX`).
- Debug ctest (VS CMake):
  `".../CMake/bin/ctest.exe" --test-dir build --output-on-failure` — **36/36**.
- Новые тесты: `LineNumbersToggleChangesGeometry` (pad_left ровно 1 px, рост
  visible cells, preview), `ActivateActionMatrix`, settings round-trip/default/
  invalid/merge, персистенция `show_line_numbers`/`reload_on_activate`.
- Известный флейк: один промежуточный полный прогон дал
  `test_monkey_split_win32` → `invalid internal text in range insert: bad
  continuation`; повтор 3/3 и следующий полный прогон 36/36. Тест не трогает
  gutter/line numbers (только wrap); к раунду отношения не имеет.
- Release/`gate.bat` не гонялись. Ручная GUI-приёмка (меню, тулбар, Settings,
  reload-режимы, gutter, иконка) — за автором.

## Backlog / известные ограничения

- ~~Rename модели настроек~~ — сделано 2026-11-05 иначе: агрегат разрезан на
  `mru.ini`/`find.ini`/`settings.ini`; `BrdMru` снова означает только recent-list.
- Virtual space (T13) не реализован; в Settings только disabled-заглушка.
- Настройки per-type (Defaults/Current type) пока структурные: живых per-type
  опций нет.
- Диалог Settings не переживает смену DPI/перенос между мониторами с разным DPI
  без переоткрытия (страницы позиционируются по placeholder-рамке в пикселях).
- Тулбар на высоком DPI растягивает иконки nearest-neighbour (мягкость/артефакты
  возможны; при необходимости — отдельные PNG-наборы).
- Настраиваемый набор кнопок тулбара — backlog.
- В Settings сейчас нет Apply; изменения применяются по OK.

## Грабли для продолжения

- `IDC_STATIC` для RC определён в `res/dlg_ids.h` (windows.h его не даёт).
- `NMTBGETINFOTIPW` в текущем SDK имеет `cchTextMax`, не `cchText`.
- `TB_ADDBITMAP` при HBITMAP требует реальное число изображений в `wParam`.
- В `main_wnd_proc` уже есть свой `WM_DESTROY` (сбрасывает `g_main` и постит
  `WM_QUIT`); `RemoveClipboardFormatListener` встроен туда, второй `case` не нужен.
- `settings_flow` сравнивает **все** поля `WinSettings`; при добавлении опции не
  забыть расширить сравнение и `settings_store`.
- `win_edit_set_preview` при выходе обязан пересчитать wrap/clamp/scrollbar, иначе
  ширина текста после возврата gutter остаётся старой.
- `left_inset()` — единая точка левого края текста; не добавлять `PAD_LEFT_PX`
  повторно в `origin_x`/`viewport_cells`.

## Карта файлов

Новые:
- `src/platform/win32/win_toolbar.c`
- `src/platform/win32/win_dlg_settings.{h,c}`
- `res/res_ids.h`

Основные изменённые:
- `src/platform/win32/win_main.c`, `win_main_menu.c`, `win_main_mru.c`,
  `win_main_internal.h`, `win_edit.{h,c}`, `win_edit_internal.h`,
  `win_edit_input.c`, `win_edit_ctl.c`, `win_session.{h,c}`, `win_dlg_open.c`,
  `win_find.c`, `win_toolbar.c`
- `src/core/brd_mru.{h,c}`
- `res/bred4.rc`, `res/dlg_ids.h`, `res/res_ids.h`
- `render/win_edit_renderer_d2d.c` (1px inset, `left_inset`, gutter draw)
- `tests/test_brd_mru.c`, `test_session_win32.c`, `test_edit_win32.c`,
  `test_mru_win32.c`
- `docs/keys.md`, `docs/PLAN.md`, `docs/ARCHITECTURE.md`,
  `docs/notes/checklist_m7_wrap_visual.md`, `memo.md`
