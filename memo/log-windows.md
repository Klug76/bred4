# Журнал: Windows (bred4)

Только записи этой машины; новые — в конец файла. Полные архивные
журналы — `archive/memo-full-*.md`, ротации этого лога —
`archive/memo-log-windows-<дата>.md`.

## 2026-11-17 — Convert indentation (Edit-меню)

**Команда.** Edit → Convert Indentation → To Spaces / To Tabs: подменю в главном и контекстном меню (`build_edit_popup`), на пустом документе серый весь popup — id popup-а через `SetMenuItemInfoW(MIIM_ID)`, как у Reload As. `IDM_EDIT_CONVERT_SPACES/TABS/MENU`, `WM_COMMAND` → `active_pane_command(BRED4CMD_CONVERT_*)`. Клавиш и записей в HACCEL нет.

**Поведение.** Scope: строки stream-выделения (строка с концом выделения в col 0 не входит), строки BLOCK, без выделения — весь документ. На BLOCK прямоугольник сохраняется: конверсия инвариантна по клеткам (визуальная ширина ведущего прогона та же), активный угол пересчитывается `block_set_active`, `banchor` не двигается. Stream/документ: каретка и оба угла выделения мапятся через series EI (`brd_view_apply_edit` + `brd_view_apply_edit_point` для `anchor_*`), виртуальная каретка сохраняет `caret_cell`/`caret_voff`; goal/bracket обновляются переустановкой каретки (`set_caret_cell`/`set_caret`). Одна undo-запись `BRD_OP_REPLACE_SPANS` (pre-snapshot через `brd_doc_begin_group_pre`, post — `brd_doc_group_post_sel`); нет отличий — нет записи и нет нотификации. Wrap-кэш инвалидируется `wrap_note_edit` до `finish_caret` (клеточные разрывы те же, байтовые смещения рядов меняются).

**Ядро и пробельные строки.** `brd_doc_convert_indent` получил флаг `include_ws_only` (после `to_spaces`): whitespace-only строки конвертируются наравне с текстовыми — to tabs полные табы + остаток пробелами (6 пробелов при tab_size 4 → `\t  `), to spaces — все клетки пробелами; пустые пропускаются. Paste-конверсия передаёт `false`, её поведение не изменилось. Trailing whitespace команда не трогает — Trim trailing whitespace вынесен в backlog как отдельная команда (решение автора 17.11).

**Тесты.** Core `DocFixture.ConvertIndentWhitespaceOnlyRows` (флаг false не пишет запись; true — обе стороны, undo байт-в-байт). Edit: `ConvertIndentWholeDocToSpaces`, `ConvertIndentSelectionToTabs`, `ConvertIndentSelectionEndingAtCol0`, `ConvertIndentNoChangeIsNoop`, `ConvertIndentWhitespaceOnlyRows`, `ConvertIndentBlockKeepsRectangle`, `ConvertIndentKeepsVirtualCaret`, `ConvertIndentUnderWrap`, `ConvertIndentEmptyDocIsNoop`; perf `Edit.MegaConvertIndentCost` (200k строк `"    x"` → tabs, Debug 160,5 мс, нестрогий порог 400 мс). Верификация: `build.bat Debug`, `test.bat fast` — 51/51; `gate.bat` — 52/52 + perf 3/3 (perf-прогон включает `Edit.MegaConvertIndentCost` со строгим порогом). Решения и карта правок — `docs/notes/plan_convert_indent_2026-11-17.md`; доки — ARCHITECTURE §10, PLAN (backlog-пункт закрыт), keys.md.

**Наблюдение.** Paste-конверсия в `win_edit_clipboard.c` не вызывает `wrap_note_edit` после своей серии: под wrap байтовые смещения рядов могли быть материализованы `win_edit_after_edit` до конверсии. Кандидат на отдельную правку с тестом, поведение paste в этом этапе не трогалось.

**Ротация memo.** Записи после последнего маркера (handoff Т14, очистка приватных ассетов, исправления по аудиту E6/paste) — в `archive/memo-full-2026-11-17f.md`. После ротации файл ~47 КБ: разрослось «Дежурное» (исторические абзацы дублируют ARCHITECTURE/PLAN) — нужна отдельная ручная чистка.

## 2026-11-17 — Paste-конверсия: инвалидация wrap-кэша

**Дефект.** После конверсии отступов paste её series-правка не проходила через `wrap_note_edit`. Строки, которые insert note успел измерить (`edit_txn_finish` → `after_edit` → `ensure_caret_visible` → `brd_wrap_ensure_line`), оставались exact со старыми байтовыми смещениями рядов, а `brd_wrap_content_version` кэша отставал от `doc->content_version`. Следствия: `brd_wrap_byte_cell`/`cell_col`/`snap_byte` давали чужие клетки на сконвертированной длинной строке, а первый же `wrap_sync_layout` (paint/input) видел рассинхрон версий и сбрасывал раскладку целиком (`brd_wrap_reset` — все строки снова estimate).

**Исправление.** В `win_edit_cmd_paste` после успешной конверсии вызывается `wrap_note_edit(st, &cei)` до `win_edit_after_edit`: series-ветка точечно инвалидирует ровно сконвертированные строки и в конце нотирует новый `content_version`. Глобального сброса раскладки больше нет, каретка-reveal сразу измеряет строку по новым байтам.

**Стоимость.** O(число конвертированных строк); уже-estimate строки инвалидатор пропускает почти бесплатно (ранний выход), поэтому на больших вставках цикл — это O(N) чтений массива, а дорогие Fenwick-обновления получают только измеренные строки. Perf-тест `Edit.MegaPasteConversionCost` (20k строк клипа под wrap, Debug ≈65 мс, порог 300) — фикс дешевле прежнего поведения, т.к. исключён полный сброс раскладки.

**Тест.** `Edit.PasteConversionInvalidatesWrap`: длинная строка (400 символов) под wrap, клип `"        X"` в col 0 конвертируется в `"\t\tX"` (клетки те же, байтов −6); byte→cell через wrap-карту (`win_edit_cell_of_col`) сверяется с grid-картой на байтах конца строки. До фикса тест падал, после — зелёный; все `Edit.Paste*` (16) проходят.

**Верификация.** `build.bat Debug`; `test.bat fast` — 51/51; `gate.bat` — 52/52 + perf 3/3. Доки: ARCHITECTURE §10 (paste-абзац), `plan_convert_indent_2026-11-17.md` (кандидат закрыт).

## 2026-11-17 — memo: схема «файлы по машинам»

**Зачем.** Разработка идёт с Windows и macOS; один `memo.md` с дописыванием в конец и ротацией давал конфликты в git: общий хвост файла, переписывание при ротации, правки «Дежурного» in place. Правило «запись = отдельный файл» отклонено: за месяц набирается слишком много файлов.

**Схема.** `memo.md` — короткий вход (что читать и как писать); `memo/facts-common.md` (10,6 КБ) и `memo/facts-windows.md` (15,2 КБ) — дежурные факты, правятся in place; `memo/facts-macos.md` — заготовка под новый доп-target; `memo/log-windows.md` / `memo/log-macos.md` — хронология, каждая машина пишет только свой лог. Ротация — перенос своего лога в `archive/memo-log-<os>-<дата>.md` при >40 КБ; чужой лог не трогается. Конфликтов нет по построению, объём месяца не важен: рабочий лог каждой машины ограничен.

**Миграция.** «Дежурное» разделено по темам без потери текста (проверка: каждая непустая строка старого файла найдена в новом наборе); исторические абзацы «Статус вех» и «Закрытые значимые баги» вынесены в `archive/dezhurnoe-history-2026-11-17.md`; индекс старых архивов и указатели ротаций — в `archive/README.md`. Записи Convert indentation и paste-wrap перенесены в `memo/log-windows.md`.

**Правила.** Обновлён пользовательский `AGENTS.md` (memo: файлы по машинам, `<os>` = windows/macos/linux, без ротации общего файла) и проектный `AGENTS.md` (ссылка на схему).

## 2026-11-18 — Trim Trailing Whitespace (Edit-меню)

**Команда.** Edit → Trim Trailing Whitespace в главном и контекстном меню, на пустом документе серый; клавиш нет. Область — как у Convert Indentation: строки stream-выделения (строка с концом в col 0 не входит), строки BLOCK, без выделения — весь документ. Удаляются хвостовые пробелы и табы; whitespace-only строка становится пустой, пустые и уже чистые пропускаются, NBSP и прочие Unicode-пробелы не трогаются (это текст).

**Реализация.** Core `brd_doc_trim_trailing_ws` (`brd_doc_series.c`) — один `brd_doc_replace_spans` со спанами `new_len = 0`: одна series-запись, нет отличий — нет записи. Платформенный `trim_trailing_ws` (`win_edit_edit.c`); общий хвост line-команд Convert/Trim вынесен в `line_command_rows` и `line_series_commit` (wrap_note_edit, маппинг каретки/выделения через series EI, BLOCK остаётся с теми же клетками, post-snapshot, одна нотификация). `BRED4CMD_TRIM_TRAILING`, `IDM_EDIT_TRIM_TRAILING`.

**Тесты.** Core `TrimTrailingWhitespaceRows` (пробелы/табы/whitespace-only → пустая, undo/redo байт-в-байт, no-op без записи). Edit: `TrimTrailingWholeDoc`, `TrimTrailingSelection`, `TrimTrailingBlockKeepsRectangle`, `TrimTrailingKeepsVirtualCaret`, `TrimTrailingNoChangeIsNoop`, `TrimTrailingUnderWrap`; perf `Edit.MegaTrimTrailingCost` (200k строк, Debug ≈126 мс, порог 400). `test.bat fast` — 51/51; `gate.bat` — 52/52 + perf 3/3. Доки: ARCHITECTURE §10, PLAN (backlog-пункт), keys.md.

**Наблюдение.** «Битый» хвост файла в первом прогоне perf-теста оказался ошибкой теста: `memcpy` литерала `"x   \r\n"` с длиной 7 копировал и завершающий NUL (в литерале 6 символов), сдвигая следующие строки. Для сырого буфера под `brd_file_from_mem` длину литерала брать без NUL.

## 2026-11-18 — Портативная сборка ядра: macOS-таргет

**Что сделано.** CMake: платформенный слой (edit/render/toast/log object-библиотеки), приложение `bred4` и Win32-интеграционные тесты включаются только при `WIN32`; MSVC-флаги (`/W4 /utf-8 /WX`), runtime и ASan — только для MSVC, на clang/gcc — `-Wall -Wextra` без `-Werror`. `test_render_glyphs` (чистый C с core-заголовками) вынесен из Win32-блока и регистрируется на любой ОС. README.md/README_RU.md — раздел macOS; `.github/workflows/macos-core.yml` — macos-latest, Debug, `ctest -LE perf`.

**Память.** `FLO_PAGE_SIZE` привязан к странице ОС: 16 КиБ на `__APPLE__ && __aarch64__`, иначе 4 КиБ. Иначе guard-страницы и decommit-единицы пула делили бы страницу с живыми данными: на 16-кибибайтной странице 4-кибибайтный guard попадает в ту же страницу, что и следующая область, а частичный decommit освобождает чужое.

**Тесты.** Три core-теста строили путь к ассетам через литеральный backslash (`"%s\\%s"`), который на macOS не разделитель: `test_brd_detect`, `test_brd_snapshot`, `test_brd_doc_stress` переведены на `/` (MSVC `fopen` принимает). CI run 44168359536 на arm64, `hw.pagesize` 16384: Configure/Build/Test зелёные — 35 записей (31 core fast, 3 policy, glyph, slow stress), perf исключён. Windows: `gate.bat` — 52/52 + perf 3/3; `test_brd_detect` 28/28, `test_brd_snapshot` 8/8.

**Что осталось.** GUI на macOS не портирован (Win32/D2D-слой вне таргета); `-Werror` на clang не включён — сначала чистка предупреждений; mac-специфика — `memo/facts-macos.md`.

## 2026-11-18 — handoff состояния; macOS заморожен

**Handoff.** `docs/notes/handoff_state_2026-11-18.md`: что готово (Т14 clipboard, Convert Indentation, Trim Trailing Whitespace, paste-wrap-инвалидация, memo по машинам, macOS core-target), инварианты line-команд и wrap-инвалидации, точки в дереве, зафиксированные решения, остаток (ручная UI-приёмка, мультикурсор/Classic, тёмная тема, Release/ASan по указанию), команды верификации и состояние git. HEAD `c96a0db`, дерево было чистое.

**macOS заморожен.** Решение автора 18.11: линию macOS дальше не трогаем. Портативная сборка ядра и CI `macos-core` остаются как есть; падение этого workflow не блокирует Windows-работу и не чинится без нового решения. GUI на macOS не портирован.
## 2026-11-18 — Верификация Release + ASan

**Что запускалось.** По указанию автора: `gate.bat release` (Debug-сборка, полный Debug ctest, Debug perf, затем Release-сборка, полный Release ctest, Release perf) и отдельно `build.bat DebugAsan` + `test.bat full Asan`. Исходники не менялись; рабочее дерево до и после прогонов чистое.

**Результат.** Оба прогона exit 0. Debug — 52/52 + perf 3/3; Release — 52/52 + perf 3/3. Release-сборка проходит `/WX`; единственные предупреждения — `C4028` в `tests/ubench.h:123,125` у bench-целей (собираются без `/WX`), новых предупреждений в коде приложения нет. ASan — сборка exit 0, полный набор 52/52 за 54,73 с (`test_brd_doc_stress` 18,99 с); известный флейк `sample_minified_h_scroll_frames` не проявился.

**Ограничение.** `test.bat full` и `test.bat full Asan` идут с `-LE perf`, поэтому perf-кейсы под ASan не гонялись — perf покрыт Debug/Release-прогонами гейта. Release/ASan остаются необязательными и запускаются только по указанию автора.

## 2026-11-18 — UI-приёмка Convert/Trim и clipboard (Computer Use)

**Convert Indentation.** Debug-сборка, фикстура с 4/8 пробелами, табами, смешанным прогоном, trailing whitespace и NBSP. Edit → Convert Indentation → To Tabs на всём документе (Ctrl+A): 4 пробела → `\t`, 8 → `\t\t`, `4 пробела + \t` → `\t\t`, три пробела остались, whitespace-only строка из 4 пробелов стала `\t`, tab-only не изменилась, хвостовые пробелы/табы и NBSP сохранены. To Spaces по выделению строк 2–5: табы стали пробелами, строка 6 (конец выделения в col 0) не тронута. Обе операции — одна undo-запись; Ctrl+Z вернул байты в исходное состояние (сверка через Ctrl+A/C и выгрузку буфера).

**Trim/меню.** Edit → Trim Trailing Whitespace на весь документ: хвостовые пробелы и таб удалены, whitespace-only строки (пробелы и таб) стали пустыми, NBSP в хвосте и ведущий отступ сохранены; undo вернул файл. На пустом документе Edit показывает Convert Indentation и Trim Trailing Whitespace disabled (серые), Select All тоже disabled, Paste активен. Контекстное меню редактора содержит оба пункта; Trim из него выполнен успешно. Convert из контекста не запускался — проверено только наличие пунктов.

**Clipboard Т14.** Блок 3×2 (Alt+Shift+Down/Right; каретка на col 3 эксклюзивна, ширина 2 клетки) через Ctrl+C даёт форматы `MSDEVColumnSelect` + `vscode-editor-data` (плюс UnicodeText/Text/OEMText). Block paste в col 3 строк 4–6 вставил `ab`/`kl`/`uv` колонкой; undo снял одной группой. Paste as Plain Text (Ctrl+Shift+V) в той же позиции вставил `ab\nkl\nuv` как многострочный текст — маркер проигнорирован, содержимое совпало с plain-частью буфера.

**Interop.** bred4 → VS Code: 6 строк scratch-текста вставлены без потерь (VS Code принял CRLF). VS Code → bred4: `VSCODE-SOURCE-123` вставлен. VS Code этой версии не выставляет отдельный CF-формат `vscode-editor-data`, в буфере видны Chromium custom MIME formats; вставка прошла plain-text путём, interop именно маркера с этой версией VS Code не подтверждён. Notepad++ не установлен, MSDEV-сценарий с Visual Studio не запускался.

**Не покрыто.** Overwrite-paste: CUA `pressKey` не поддерживает `Insert` (`unsupported key token`), а пункта меню для overwrite нет — ручная проверка за автором (Ins). Также не проверялись BLOCK + Paste as Plain Text full-дубль и запуск Convert из контекстного меню.

**Завершение.** bred4 закрыт штатно по PID: диалог «Don't Save» → exit; лог `flo exit: 0 live blocks, 0 bytes`, `=== bred4 exit ===`. VS Code закрыт по PID. Рабочее дерево не менялось; приложение запускалось с разрешения автора.

## 2026-11-18 — Ручная приёмка: замечаний нет

**Результат.** Автор прогнал оставшийся ручной чек-лист — overwrite-paste (`Ins`), BLOCK + Paste as Plain Text (full-дубль), interop с Visual Studio (`MSDEVColumnSelect`), plain-обмен с Notepad и VS Code. Все сценарии прошли, замечаний нет. Вместе с прогоном через Computer Use (Convert Indentation, Trim Trailing Whitespace, серое меню, block copy/plain paste, bred4 ↔ VS Code) ручная UI-приёмка этапа закрыта.

**Статус.** Открытых дефектов по этапу нет; в остатке backlog — настоящий мультикурсор Т14, тёмная тема UI и необязательные Release/ASan-прогоны по указанию. Код не менялся.

## 2026-11-18 — Мульти-каретка Т14: выровненная ось

**Решение.** Поведение большой Visual Studio, не VS Code: `Alt+Shift+↑/↓` создаёт ось кареток, `Alt+Shift+←/→` расширяет прямоугольник; короткие строки уходят в виртуальные клетки, общая колонка не разъезжается. Независимые каретки, `Alt+click`/`Ctrl+D` и Classic N≠M — backlog. Ось — это `BLOCK` с `blk_c0==blk_c1` и `blk_r0<blk_r1`; отдельного массива кареток и нового состояния нет. Структурные правки (склейка, Enter, full-дубль paste) сохраняют текст, но схлопывают ось в одну каретку; copy с нулевой оси недоступен.

**Операции.** Ввод, Backspace/Delete, Tab/Shift+Tab, Enter, End/Home и paste применяются ко всем строкам. Вставка/удаление внутри строки — одна series-правка (`brd_doc_replace_spans`): таб режется, wide-глиф не разрезается, за EOL паддинг; клетка оси сдвигается на ширину payload. Backspace в col 0 и Delete на EOL/за EOL склеивают строки построчно снизу вверх в одной undo-группе. End/Home схлопывают любое BLOCK-выделение в ось по активной строке (End — реальный EOL, Home — первый непробельный, повторно col 0). Enter расщепляет все строки в общей клетке. Paste: N==M/N==1 — сегмент в каждую строку; иначе full-дубль; ось сохраняется при одинаковой ширине сегментов, иначе схлопывается; plain-команда форсирует full. Отрисовка — тонкий caret-bar на каждую видимую строку, активная строка сохраняет блочную каретку.

**Реализация.** `win_edit_block.c`: `axis_row_insert_span` (zero-width insert), `axis_delete_row_span`/`axis_apply_row_delete`, `win_block_axis_insert/backspace/delete/enter`, `axis_commit`/`axis_collapse`, `win_block_collapse_to_cell`; `span_set_apply` выделен из `block_apply`; `win_block_paste_rows` принимает нулевую ширину. `win_edit_edit.c`: ветки `type_cp`/`type_enter`/Backspace/Delete; `win_block_tab` для оси. `win_edit_move.c`: End/Home схлопывают BLOCK в ось, helper первого непробельного символа. Renderer: caret-bar по строкам, пропуск нулевых selection-fill. Формат `BrdView`/`BrdOpSelSnap`/undo не менялся: undo восстанавливает zero-width BLOCK, redo — post-состояние.

**Тесты.** В `test_edit_win32` добавлено 24 кейса (ввод на всех строках, паддинг, tab split, wide boundary, Backspace/Delete по строкам и на границах, mixed short/long Delete, склейки col0/EOL, Tab/Shift+Tab, End/Home, Enter в т.ч. внутри таба, paste row-wise/N==1/N≠M/plain, no-op, undo/redo, collapse прямоугольника); `test_edit_win32` — 315/315. `test_render_win32` — тест caret-per-row, 66/66. `monkey_common.c::set_random_block` иногда создаёт нулевую ширину; block-monkey с `BRED4_MONKEY_VALIDATE=1` на сидах 1–3 зелёный. `gate.bat` — 52/52 + perf 3/3.

**Не покрыто.** Ручная UI-приёмка оси за автором; copy/cut с нулевой оси, независимые каретки, меню Multiple Carets и Classic — backlog. Документация: ARCHITECTURE §10, REQUIREMENTS Т14, PLAN, keys.md, `docs/notes/plan_multicursor_axis_2026-11-18.md`; факт — `memo/facts-windows.md`.

## 2026-11-18 — Мульти-каретка: финальная верификация

**Уточнение к предыдущей записи.** После неё добавлен тест full-дубля paste внутри таба и общий helper `axis_split_tab_at` (используется и Enter, и N≠M-paste). Итог: 25 axis-кейсов в `test_edit_win32`; полный `test_edit_win32` — 320/320; `test_render_win32` — 66/66; block-monkey с `BRED4_MONKEY_VALIDATE=1` — сиды 1–4; `gate.bat` — 52/52 + perf 3/3.

**Статус.** Код и тесты этапа готовы, документация обновлена (`ARCHITECTURE` §10, REQUIREMENTS Т14, PLAN, keys.md, `plan_multicursor_axis_2026-11-18.md`, `memo/facts-windows.md`). Ручная UI-приёмка оси (Alt+Shift, ввод, границы строк, Enter, paste) — за автором. В дереве остаются незакоммиченные правки кода и документации.
## 2026-11-18 — Headless find-popup больше не забирает foreground

**Симптом.** При прогоне тестов активное окно Windows иногда на миг теряло фокус. Проверка WinEvent-хуком (`EVENT_SYSTEM_FOREGROUND`) показала: `test_find_win32.exe` делал foreground скрытый `Bred4FindWnd` (`vis=False`, `WS_EX_TOOLWINDOW|WS_EX_LAYERED`, без `WS_EX_NOACTIVATE`), затем фокус возвращался ZCode/приложению. Одиночные фильтры воспроизводили не всегда — гонка при создании popup.

**Причина.** Тестовый fixture вызывал `win_find_init` **до** `win_find_set_headless(true)`. В `win_find_init` флаг headless сбрасывается `memset`, поэтому popup и tooltip создавались без `WS_EX_NOACTIVATE`, и Windows могла активировать скрытый popup. К оси/мульти-каретке отношения не имеет — это старая дыра герметичности find-тестов.

**Исправление.** `win_find_init` сохраняет предустановленный `F.headless` через `memset`; popup и tooltip в headless создаются с `WS_EX_NOACTIVATE`; `win_find_set_headless` переключает exstyle и у уже созданных окон; тесты вызывают `win_find_set_headless(true)` перед `win_find_init` (три места). Регресс-шов `win_find_debug_popup_noactivate` + проверка в `HeadlessOpenNeverShowsThePopup`.

**Верификация.** WinEvent-хук во время `test_find_win32` (37/37), `test.bat full` (52/52) и perf-прогонов не зафиксировал ни одного изменения foreground. `gate.bat` — 52/52 + perf 3/3. Факт записан в `memo/facts-windows.md`.
## 2026-11-18 — handoff по оси Т14 и focus-фиксу

**Handoff.** `docs/notes/handoff_multicursor_axis_2026-11-18.md`: состояние после этапа мульти-каретки и исправления focus-утечки. Зафиксированы поведение выровненной оси, инварианты и точки в дереве, решения (VS-семантика, схлопывание при структурных правках, Classic в backlog), результаты тестов/гейта, остаток (ручная UI-приёмка, Release/ASan по указанию, backlog Т14) и состояние git. В старом `handoff_state_2026-11-18.md` добавлен указатель на новый снимок и оговорка, что macOS-линия возобновлена M9-коммитами другой копии.

## 2026-11-18 — Переход на строку (Go to Line)

**Задача.** Последний незакрытый пункт M7/Т11: «переход на строку» числился в плане, но в коде отсутствовал — ни пункта меню, ни `Ctrl+G`, ни команды в `WinMainCmd`.

**Реализация.** `win_edit_goto_line` (`win_edit_ctl.c`, объявлена в `win_edit.h`): 1-based номер клампится в документ, снимаются stream-выделение и BLOCK/ось (`drop_block` + `brd_view_clear_selection`), сбрасываются виртуальная каретка и affinity, каретка ставится в байтовый col 0 через `set_caret(..., true)`, якоря обновляются, `finish_caret` делает reveal, скроллбары и `BRED4WM_CARET`. Правки документа и undo-записи нет; соседняя панель split не синхронизируется. Модальный диалог — `win_dlg_goto.c`/`IDD_GOTO_LINE` (label с диапазоном, `ES_NUMBER`, текущая строка подставлена и выделена; пустое поле не закрывает диалог, 0 и слишком большое число клампятся); вызов через `win_modal_enter/leave` из `goto_line_flow` (`win_main.c`). Меню Search → Go to Line... (`Ctrl+G` в HACCEL кадра, счётчик 9→10), включение по тому же `win_session_has_text`-гейту, что у Find.

**Тесты.** 6 новых `Edit.GotoLine*` в `test_edit_win32` (каретка и сброс выделения, кламп границ, схлопывание BLOCK-оси, reveal + сброс h_scroll, wrap по логической строке, отсутствие undo и правок). `test.bat fast` — 51/51; `gate.bat` — 52/52 + perf 3/3.

**Доки.** keys.md, PLAN M7 (пункт помечен сделанным, добавлен абзац с семантикой), REQUIREMENTS Т11, ARCHITECTURE §10.

**Не покрыто.** Ручная UI-приёмка диалога (запуск `bred4.exe` — только с разрешения автора); Release/ASan — по указанию.

## 2026-11-18 — Блочная каретка: тонкие бары вместо overwrite-блока

**Причина.** Автор: блочное выделение рисовало overwrite-подобную каретку на активном углу (а ось — блок на активной строке), визуально путается с режимом Ins. Запрос — рисовать ту же псевдо-мульти-каретку, что у оси.

**Решение.** BLOCK больше не рисуется блочной кареткой: активная каретка — тот же тонкий бар 2px, что и у остальных строк. У прямоугольника бар идёт по активному краю (`caret_cell`) на каждой видимой строке `blk_r0..blk_r1`, активная строка тоже получает бар; selection-fill остаётся только при ширине > 0. Ось (нулевая ширина) визуально не изменилась, кроме активной строки. Overwrite вне BLOCK по-прежнему блочная каретка.

**Реализация.** `win_edit_renderer_d2d.c`: `caret_geom` для BLOCK отдаёт ширину бара (2px); одиночный caret-fill для BLOCK не пушится; прежний axis-цикл обобщён на любой BLOCK (`has_selection`, `caret_cell >= 0`, строки клипятся вьюпортом; одной строки тоже достаточно). Порядок отрисовки прежний: бар рисуется последним, поверх selection.

**Тесты.** `zero_width_block_emits_caret_per_row` — все строки, включая активную, тонкие бары; новый `wide_block_marks_active_edge_with_caret_bars` — правый/левый край, одна строка; `caret_past_eol_shape` — BLOCK-каретка за EOL теперь бар. `test_render_win32` 67/67; `test.bat fast` 51/51; `gate.bat` 52/52 + perf 3/3.

**Доки.** ARCHITECTURE §10 (T14), `plan_multicursor_axis_2026-11-18.md`, `handoff_multicursor_axis_2026-11-18.md`, `memo/facts-windows.md`.

**Не покрыто.** Визуальная приёмка (запуск приложения — по разрешению автора).

## 2026-11-18 — Tab по многострочному выделению: отступ входит в выделение

**Симптом.** Если выделить несколько строк обычным stream-выделением и нажать Tab, у первой строки добавленный отступ оказывался вне выделения: верхний край уезжал на ширину отступа, таб/пробелы торчали ступенькой.

**Причина.** `indent_lines` (`win_edit_edit.c`) после `brd_doc_indent_range` сдвигает верхний край через `brd_view_shift_rows` и отдельно `anchor_col += delta`. Для края, стоявшего в col 0, это переносило его за вставленный отступ.

**Исправление.** До правки запоминаются три позиции на первой строке диапазона: верхний край stream-выделения в col 0, каретка в col 0, якорь в col 0. После сдвига они восстанавливаются в 0, поэтому новый отступ попадает внутрь выделения. Край в середине строки по-прежнему сдвигается (сохраняется выбранный текст), outdent клампит в 0 как раньше.

**Тесты.** Новые `Edit.TabMultiLineFromLineStartKeepsIndentSelected` (выделение вниз, якорь в col 0; undo/redo держат край в 0) и `Edit.TabUpwardSelectionWithCaretAtLineStartKeepsZero` (выделение вверх, каретка в col 0, якорь едет); `Edit.TabMultiLineEndAtColZeroSkipsLastRow` теперь ожидает `sel_col0 == 0`. В матрице обновлены пять Tab-ожиданий и добавлен кейс `tab-rtl-top-col0`. `test_edit_win32` 328/328, `test_edit_matrix_win32` 10/10, `test.bat fast` 51/51, `gate.bat` 52/52 + perf 3/3.

**Доки.** keys.md (строка `Tab`).

## 2026-11-18 — Проба darkmodelib: тёмный хром и системные диалоги

**Задача.** Перед этапом тёмной темы проверить darkmodelib 0.77.0 (upstream `e8ec95b`) на Win11 23H2: хром, popup-меню, диалоги, live-переключение, системные Open/Save, legacy stc32; ранний Win7-сигнал по импортам.

**Стенд.** Отдельный `temp/dark_probe1` (в .gitignore), C++20, `_WIN32_WINNT=0x0601`, `_DARKMODELIB_NO_INI_CONFIG`, `_DARKMODELIB_CUSTOM_MEM=0x002`, реальный `tools24.bmp`. Автопрогон `--auto` + `probe.log` + BMP→PNG; системная тема тёмная (`AppsUseLightTheme=0`).

**Результаты.** darkmodelib собирается и работает: main dark/light/auto, title bar, menu bar, toolbar, statusbar; popup-меню темнеют при тёмной теме приложения (ForceDark); Settings с listbox/combo/edit/checkbox/radio/groupbox/buttons и live-toggle dark↔light внутри модального диалога; find-подобный popup и toast; TaskDialog — тёмные. Светлая тема выглядит как текущая. Тулбар: светлый фон BMP стал прозрачным, светлых квадратов нет; контраст старых глифов оценивать визуально (отложено). Системные `IFileOpenDialog`/`IFileSaveDialog` на Win11 при тёмной системе тёмные **даже когда тема приложения светлая** — следуют теме Windows, не приложению; системный preview pane присутствует и не отключается. Кастомные Encoding/EOL/BOM в системном Save отрисовались и `OnFileOk` прочитал значения, но диалог не QI-ит `IFileDialogControlEvents` — live-события не приходят; практический вывод старого M5 про «контролы без событий» подтверждён, значения читаются на OK. Legacy `GetOpenFileName`+stc32: тёмными стали title bar и наш нижний стрип, shell (список/навигация/стандартные combo) остался светлым — полностью без хаков не красится. Импорт-аудит probe-exe (`dumpbin /imports`): Win10-only статических импортов нет.

**Ворота.** darkmodelib годится для этапа 1; popup-меню не блокер; live Settings работает. Legacy-диалоги не красить (оставить полностью светлыми), опция системных диалогов остаётся чистым путём и должна явно говорить «follows the Windows theme». Win7: финальный гейт — `DebugStatic` + `dumpbin` по `bred4.exe` + (если VM доступна) запуск; на Win7 darkmodelib no-op, хром светлый.

**Артефакты.** Отчёт `docs/notes/dark_probe_2026-11-18.md`; скриншоты/лог в `temp/dark_probe1/build/` (не коммитятся).
