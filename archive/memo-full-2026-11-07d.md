## 2026-11-07 — Open Recent: лимиты 65/128, Copy Full Path

**Лимиты.** `WIN_PATH_BRIEF_CHARS` удалён; `MRU_MENU_PATH_CHARS 65` и `TITLE_PATH_CHARS 128` — в `win_main_internal.h` рядом с `APP_VERSION`, `win_path_brief` остался параметрическим. Меню — 65, заголовок — 128 (по указанию автора).

**Copy Full Path.** File → `Copy Full &Path` (`IDM_FILE_COPY_PATH`, между Save As и Exit, отделён сепараторами; grayed для NoName в `file_menu_update_state`). Копирует абсолютный лексический путь (`win_path_lexical`, фолбэк `meta.path`) через новый `win_edit_clipboard_set_text(HWND, const WCHAR *)` в `win_edit_clipboard.c` — модуль уже владеет буфером; фейк-клип тестов учитывается. Успех — INFO-лог, ошибка — тост `Could not copy the path.`

**Приёмка.** `test_edit_win32` +`Edit.ClipboardSetTextUsesFakeClip` (фейк-клип получает UTF-8 пути); `test.bat fast` 46/46, `gate.bat` 47/47 + perf 3/3. Ручная GUI-приёмка меню/заголовка — по разрешению автора, exe не запускался.
## 2026-11-07 — A7.4: тема (BrdTheme Light/Dark)

**Модель.** `render/win_theme.{h,c}`: `BrdThemeColor` и `BrdTheme` (bg/text/caret/dim/gutter/sel/bracket/xhair/caret_block + `syntax[32]`, заняты 14 классов), две встроенные темы — Light (прежняя палитра) и Dark (VS Code Dark+-подобная). `win_theme_init(theme, kind)` инициализирует и обнуляет неиспользуемые слоты.

**Рендер.** Статические `COL_*`/`COL_SYNTAX` удалены; `EditRenderer.theme` — единственный источник цвета, конверсия `rgb(BrdThemeColor)`. Обе точки создания кистей (device resources и PNG-дамп) читают тему. Новый метод vtable `set_theme`: пересоздаёт только кисти, `RowCache` не трогает; при отказе создания ресурсы освобождаются и пересоздадутся в следующем кадре. `win_edit_set_theme` дедуплицирует по `EditState.theme`, чтобы `win_ui_apply_all` на каждом тоггле не пересобирал кисти.

**UI/настройки.** `WinSettings.dark_theme` в `[settings]` (маска `PREF_THEME`), `WinUiState.theme` (Light/Dark), `win_ui_apply_all` раздаёт тему обеим панелям. Tools → Settings → Application: чекбокс Dark theme; смена применяется сразу (`win_ui_apply_all`), без сброса кэшей.

**Приёмка.** `test_prefs_win32` + `ThemeRoundTrip` (8/8), `test_render_win32` + `theme_change_keeps_row_cache` (40 строк: 40 misses до смены, 40 hits/0 misses после), fast 46/46, `gate.bat` 47/47 + perf 3/3. Ручная визуальная приёмка тёмной темы — по разрешению автора (exe не запускался). Дальше A7.5 — T7.1.
## 2026-11-07 — Backlog: тёмная тема для UI и три состояния темы

В `docs/PLAN.md` → Backlog добавлено: `dark_theme` сейчас перекрашивает только панели редактора (`BrdTheme`), меню/тулбар/статус-бар/диалоги/заголовок остаются светлыми; нужно согласованное тёмное оформление UI (owner-draw/тёмные контролы, `DWMWA_USE_IMMERSIVE_DARK_MODE` с guard'ом, Win7-fallback). Вместо чекбокса рассмотреть три состояния — Auto (системная тема, `AppsUseLightTheme`), Light, Dark — с persisted-ключом `theme=auto|light|dark` (сброс старых форматов допустим). Приёмка: переключение без перезапуска, редактор и UI согласованы.

## 2026-11-07 — A7.5: T7.1 и пары из language-configuration

**Данные.** Пары скобок и autoClosingPairs перенесены из VS Code
`language-configuration` (commit 90ca413d: json/javascript/typescript-basics/
css/html/xml/markdown-basics/php/csharp/powershell) в `tools/langdefs.py`;
`gen_lang_table.py` генерирует `BrdLangBracketPair`/`BrdLangAutoPair` в
`brd_lang_table.{h,c}`, API `brd_lang_brackets`/`brd_lang_auto_pairs`;
`not_in` — маска string/comment. INI/BAT сохранили прежний `()[]{}`, CSV/Plain
без пар.

**Скобки.** `brd_bracket` больше не содержит зашитой таблицы: пары из реестра,
многосимвольные литералы (`<!--`/`-->`, `${`/`}`, `<`/`>`), при пересечении
побеждает длинный; `BrdBracketMatch.len0/len1`, рендер красит все байты
литерала. T7.1: опциональный `BrdBracketLex` (PLAIN/STRING/COMMENT) — скобка
под кареткой в строке/комментарии пары не даёт, литералы внутри них не меняют
глубину; A-спаны на авторитетных строках, иначе B-спаны (включая TS/C#/PS),
без лекса — побайтовый поиск. Кэш `bracket_refresh` учитывает `lex_gen`.

**Лекс.** `brd_lex_span_kind_at` (только A, вне watermark false, скан не
запускает), `brd_lex_span_kind_best` (A, иначе B; B-путь вынесен из
`brd_lex_line` и не заходит в A-доскан). B-state после дальнего прыжка
засевается нейтралью — осознанно: скобки согласованы с цветами экрана.

**Тесты/гейт.** `test_brd_bracket` +7 (строка/комментарий, fallback,
`<!-- -->`, `${ }`, `< >`), `test_brd_lex` (данные реестра),
`test_brd_lex_a_doc` +3 (span kind A/B, TS без A). `gen_lang_table --check`,
`gen_lex_vm --all --check`, `make_lex_a_golden --check` сходятся; `gate.bat`
47/47 + perf 3/3. Документы: `plan_a7_5_2026-11-07.md`, ARCHITECTURE
§12.5–12.6, PLAN M7.5, handoff, third_party. Следующий — A7.6/A9; кандидат
A7.7 (A-таблицы TS/C#/PS).

## 2026-11-07 — A7.6/A9: статусы документации

**Доки.** PLAN M7.6 отмечен сделанным: B — 13 языков, A — 10 (TS/C#/PS пока
B/approx), остаток A7.7/A6.6/A8/A9. REQUIREMENTS T10 дополнен статусом A/B и
T7.1; ARCHITECTURE §12.1/12.5/12.6 — покрытие языков, реестр пар, поведение
T7.1; в handoff §10 отмечены выполненные gate и проверки генераторов.
Release-сборка, Release-perf и ручная GUI-приёмка не выполнялись — ждут
разрешения автора.

## 2026-11-07 — A7.6: ручная GUI-приёмка (A7.1–A7.5)

**Приёмка.** `bred4.exe` запускался по разрешению автора с demo.js (`(1)`,
`"("`, `${x}`, `f(")")`, `// (comment)`). Подтверждено: View → Syntax
(Auto/Off + 13 языков, Auto отмечен); тулбарное меню Syntax ▼ и тултип
«Syntax: Auto/JSON»; T7.1 — пара на `(1)`, нет пары на `(` в строке и
комментарии, `f(")")` закрывается последней `)`, `${`/`}` подсвечивается
двумя байтами; Settings Application (reload/line numbers/brackets/syntax/
dark) и Current type (Auto/On/Off, combo `.js`); Dark theme применилась,
Light восстановлен; off-switch убирает цвета и пару, Auto возвращает её
без движения каретки.

**Найдено/исправлено.** (1) `TBN_GETINFOTIP` отдаёт индекс кнопки, а
`win_toolbar_tip` ждал команду — тултипы были пустыми; маппинг через
`TB_GETBUTTON` (`win_main.c`). (2) Смена подсветки/языка не обновляла пару
скобок до движения каретки; `win_edit_lex_refresh` теперь вызывает
`bracket_refresh`, добавлен `Edit.BracketRefreshAfterLexChange`.
Кросс-процессные `TB_GETITEMRECT`/`TB_GETBUTTON` из PowerShell (указатели
не маршалятся) дали краши COMCTL32 — артефакт harness, не приложения;
в дальнейшем не использовать.

**Гейт.** `gate.bat` 47/47 + perf 3/3; все экземпляры закрыты WM_CLOSE по
PID, `flo exit: 0`.

## 2026-11-07 — A6.6: Release-цифры и bench_lex

**Release-гейт.** `gate.bat release` по указанию автора: Release-сборка,
Release 47/47 + perf 3/3; Debug-гейт тоже 47/47 + perf 3/3.

**bench_lex.** Добавлен Windows-only `tests/bench_lex.c` (не в ctest):
10-МБ JSON/MD генерируются в памяти, время — QPC, память — `PrivateUsage`;
цель `bench_lex` в CMake. Release 10 МБ JSON: открытие 403.6 мс
(doc 15.5 + cells 387.9 + attach 0.2), полный скан 12.5 мс (800 МБ/с),
память +2.7 МБ; Debug: 1082.8 мс (105.3 + 977.0 + 0.5), скан 34.7 мс
(288 МБ/с). MD 10 МБ / 1.35 млн строк: Debug-скан 27.8 с, Release 5.8 с
(~2 МБ/с), память +126 МБ (doc ~65 + lex ~61). `lex_perf.md` обновлён;
MD-стоимость и память — A8.

## 2026-11-07 — диагностика: JS regex в PHP-ветке

**Симптом.** `assets/3_in_1.php:313` (`async`) красится как строка;
`bench_lex --dump` показывает, что строка 310 (`/"...`) целиком `kind=2`
(STRING), и состояние течёт дальше.

**Диагноз.** В ветке `php → html → js` правило `string.regexp` не срабатывает
(в standalone JS/HTML — работает): `/abc/g` там тоже не распознаётся, а `"`
внутри regex открывает строку. `MAX_STATE_DEPTH=256` убирает state-depth
skips PHP (452 states / 9798 rules, +5.8% ins), но regex всё равно не
матчится; эксперимент откачен (128 + регенерация, Debug/Release rebuild,
`test.bat fast` 46/46).

**Статус.** Не регрессия A7.5 — ограничение вложенных грамматик/генератора,
чинить в A8. Добавлен режим `bench_lex --dump <file> <row> [count]`.
