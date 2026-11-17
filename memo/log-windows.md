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
