# Tab size, insertSpaces (smart Tab), Virtual space за EOL — 3 этапа

Статус: план согласован 2026-11-16, ред. 3 после аудита и уточнений. Развилки: insertSpaces = VS Code-семантика (режим Auto/Spaces/Tabs); virtual space — только за концом строки; очередь после E3: E4 — полный Т13, E5 — автоотступ на Enter, E6 — vertical selection (см. «После E3»); страница Defaults удаляется, дефолты — в код-таблице по языкам; **3-state не используется**: per-type контролы двухтактные и показывают эффективное значение, отсутствие ключа в INI = дефолт языка. Реализованы E1–E4 (2026-11-16), гейт после каждого; далее E5 → E6.

## Контекст

`BRD_TAB_SIZE=4` зашит по ядру (brd_deriv.h:14); `brd_cluster_next` уже принимает `tab_size`, `BrdDeriv.tab_size` существует, но строится константой (brd_deriv.c:11) и сверяется с ней (brd_grid.c:105/221); `brd_cluster_walk` (brd_deriv.c:75) жёстко берёт константу и вызывается из `brd_doc_snap_col` (brd_doc.c:956), `cell_of_col_impl` (brd_grid.c:369), `brd_wrap_byte_cell` (brd_wrap.c:1234) — живые пути клетка↔байт. Insert-spaces отсутствует: `handle_tab` вставляет литеральный `\t` через `type_cp`. Каретка жёстко клампится в `set_caret` (win_edit_view.c:637-639). Страница Defaults мертва (код `IDC_SETTINGS_VSPACE_*` не читает); в ресурсах — disabled-чекбоксы Virtual space 2141 (Defaults) и 2152 (Current type).

Модель настроек: дефолт по языку — core-функция `brd_indent_defaults(BrdLang)`: все языки `{tab=4, mode=auto, vspace=on}`, исключение `BRD_LANG_NONE` (plain/txt) `{tab=4, mode=auto, vspace=off}`. `mode` — `BrdIndentMode` (Auto/Spaces/Tabs): Auto берёт доминирующий отступ текущей и соседних строк (ничьи — табы). Пользовательский per-type override — на странице Current type; приоритет: per-type override → дефолт языка. Глобальных контролов в Application нет; состояния «inherit» нет.

Порядок: E1 (tab size) → E2 (insertSpaces) → E3 (vspace за EOL; зависит от E1/E2) → E4 (полный Т13, закрыт). Гейт после каждого этапа, запись в memo.

## Этап E1 — Tab size по документу + удаление Defaults

**Ядро.** `BrdDoc.tab_size` (int, default `BRD_TAB_SIZE`=4) + `brd_doc_set_tab_size(doc, n)`; новая мини-пара `src/core/brd_indent.{h,c}`: `BrdIndentPrefs { int tab_size; bool insert_spaces; bool vspace; }`, `brd_indent_defaults(BrdLang)` (brd_lang.h; `brd_lang_from_name`/`brd_lang_from_path`).
Протянуть `doc->tab_size` в: `cells_walk`/`cells_from`/`cells_after_edit` (brd_doc.c:116/169/209, включая 280-299), `brd_doc_col_step` (921), `brd_cells_max_prime` (342-369), `brd_doc_indent_range` (1699-1868), `brd_word.c:19`, `brd_doc_snap_col` (943-964).
`brd_cluster_walk`: добавить параметр `tab_size` (в callers 1 и 3 `marks == NULL` — поле `BrdDeriv.tab_size` недоступно) и протянуть из трёх вызовов: brd_doc.c:956, brd_grid.c:369, brd_wrap.c:1234.
`BrdDeriv`: `d->tab_size = doc->tab_size` (brd_deriv_new), сверка с `doc->tab_size` в `rebuild_map`/`ensure_map_common` (brd_grid.c:105/153/221/306, cluster-сайты 157/306); poison `d->tab_size = 0` в `push_entry` (brd_grid.c:91) сохранить.
`BrdWrap.tab_size` (новое поле — сейчас его нет) + все пять сайтов (brd_wrap.c:341/406/542/1270/1397), `brd_wrap_byte_cell`/`brd_wrap_cell_col`; `wrap_ensure_layout` (win_edit_view.c:206-232) сбрасывает раскладку при `w->tab_size != doc->tab_size` (как при смене `content_version`).
Glyph builder: `win_edit_glyphs.c:32`, `win_edit_ctl.c:697` — из документа.
Семантика сеттера: то же значение — no-op; иначе установить, пометить все строки `BRD_LF_CELLS_STALE|BRD_LF_DERIV_STALE`, `cells = BRD_CELLS_UNKNOWN`, забыть чекпоинты (`brd_deriv_forget_cell`), переprimить `max_cells` (`brd_cells_max_prime` с новым tab size; точный фоновый проход доедет сам), `content_version` не трогать.
**Pane-сеттер `win_edit_set_tab_size(HWND, int)`**: `brd_doc_set_tab_size`; при wrap — `wrap_sync_layout` (сброс/перемер через новый cache-ключ); при BLOCK-каретке пересчитать `caret_col` из `caret_cell` через `col_of_cell` (cell-координата от tab size не меняется); `clamp_scroll`/`ensure_caret_visible`/`update_scrollbar`/invalidate. Wrap и caret_cell — зона панели, не ядра.

**Настройки.** Удалить страницу Defaults: `IDD_SETTINGS_DEFAULTS` **2140** и `IDC_SETTINGS_VSPACE_DEF` **2141** из res/bred4.rc и res/dlg_ids.h («2141/2142» из ред. 1 — опечатка, 2142 не существует). В win_dlg_settings.c: `pages[3]`→`pages[2]`, циклы `i < 3` → `i < 2`, `fill_sections` без «Defaults», все `pages[2]` → `pages[1]`, bound в WM_COMMAND → 2, help-текст Type переписать («values not set here use the language defaults»).
**Геометрия (страница Type занята целиком: label/help до y=38, disabled vspace 40–52, Syntax 52–144, Diagnostics 148–200, низ 204).** Frame `IDD_SETTINGS` 360×240 → **360×276**: listbox и page area по высоте 204→240, кнопки y=218→254. `IDD_SETTINGS_TYPE` → **240×240**: группа «Indentation» 4,40,232,44 — `Tab size:` LTEXT 12,52,40,10, combo 56,50,50,80 (`CBS_DROPDOWNLIST`, 1…16, эффективное значение), `Indent:` combo 148,44,84,80 (Auto/Spaces/Tabs; disabled до E2), `Virtual space` checkbox 12,66,216,10 (переиспользовать ID **2152**, disabled до E3); Syntax-группа 4,88,232,92 и Diagnostics 4,184,232,52 (дети +36 DLU). Новые ID: 2159 `IDC_SETTINGS_INDENT_LABEL`, 2160 `IDC_SETTINGS_TAB_SIZE`, 2161 `IDC_SETTINGS_INSERT_SPACES`. Layout делается один раз.
Модель: в `WinTypeSyntax` поля `int16_t tab_size` (0 = unset), `int8_t insert_spaces` (−1/0/1), `int8_t vspace` (−1/0/1); расширить `highlight_equal`/`win_prefs_equal`/`type_effective_equal`/`win_prefs_effective_equal` (иначе Apply не включится и `settings_apply` выйдет рано); per-type маска — существующий `PREF_HIGHLIGHT` (копирует весь `types[]`); новый сеттер `win_prefs_set_indent_syntax`.
INI `[indent]`: `tab.<ext>@<syntax> = 1..16`, отсутствие ключа = дефолт языка (без `default`-значений); разбор/запись через `type_key_parse`/`type_key_format`, точная запись важнее wildcard `tab.<ext>` (приоритет как в `win_prefs_type_for`). Новая секция обязательна — `parse_type_value` отвергнет числа в `[highlight]`.
Resolver: `win_prefs_indent_for_path_ex(s, path, syntax, BrdIndentPrefs *out)` — effective lang (ручной язык, иначе `auto_lang`, как в `diag_policy_apply` win_main.c:100-108) → `brd_indent_defaults`, поверх override из `win_prefs_type_for`.
Apply: `indent_policy_apply()` рядом с `highlight_policy_apply`/`diag_policy_apply` (win_main.c:71-117); вызывать из `panes_set_doc` (119-128) и `win_main_apply_language_policy` (130-143); в `settings_apply` (667-716) — indent-ветка → `indent_policy_apply`; диалог: init из `win_prefs_type_for` (эффективное значение), collect — «resolve current, write if changed».

**Тесты.** `test_brd_cluster` уже параметризован tab_size; добавить `brd_cluster_walk` с tab 2/8 через документ (`test_brd_grid`), карту при tab≠4, `test_brd_wrap` переносы и сброс при смене tab, `test_brd_doc` `brd_doc_set_tab_size` (инвалидация cells/deriv, max_cells) и indent/outdent при tab≠4, `test_prefs_win32` round-trip `[indent]` + precedence exact>wildcard>default, `test_edit_win32` смена tab size на лету, matrix-sweep: `InvariantSweep` — внешний цикл tab ∈ {2,4,8} (`brd_doc_set_tab_size` после `open_text`), плюс кейсы k_tab/k_outdent под tab=2.

## Этап E2 — insertSpaces (smart Tab)

**Ядро.** `BrdDoc.indent_mode` (`BrdIndentMode`: Auto/Spaces/Tabs, рядом с tab_size) + `brd_doc_set_indent_mode` (кэши не инвалидируются); `brd_doc_indent_spaces(doc, row)` — эффективный стиль строки: явный режим либо детект Auto по текущей и соседним строкам (первый символ ведущих пробелов: space → голос за пробелы, tab → за табы; больше голосов за пробелы → пробелы, иначе табы). `brd_doc_indent_range`: indent вставляет `doc->tab_size` пробелов при эффективных пробелах (одной операцией, prebuilt-blob паттерн сохраняется), иначе литеральный `\t`; outdent без изменений (один таб, иначе до `doc->tab_size` пробелов). Параметры `caret_row/caret_col/deltas/ei` остаются.

**Платформа.** `handle_tab` (win_edit_edit.c:480): Shift+Tab — `indent_lines(outdent)`; STREAM на 2+ строках — `indent_lines`; иначе (один курсор ИЛИ выделение внутри одной строки): при выделении удалить его в группе (`edit_txn_begin` с `open_group`, как `type_cp`), затем `cell = caret_cell >= 0 ? caret_cell : brd_grid_cell_of_col(doc,row,col)`, `n = tab_size - cell % tab_size`, вставить n пробелов одним `brd_doc_insert_bytes` (одна undo-запись; `BrdEditInfo` через txn). При эффективных табах — текущее поведение (`type_cp(0x09)`).

**Настройки.** Комбо `Indent`: Auto/Spaces/Tabs (эффективное значение, явная запись выбора); INI `indent.<ext>@<syntax> = auto|spaces|tabs`; resolve/apply в общем `indent_policy_apply`.

**Тесты.** matrix k_tab/k_outdent — существующие кейсы (AUTO на неотступленных строках = литеральный `\t`) без изменения ожиданий + блоки Spaces (одиночный курсор, выравнивание от клеточной колонки после CJK, замена выделения в одной строке, мультистрочный indent/outdent, одна undo-группа) и Auto (пробельный контекст, табовый контекст, пустой документ); prefs round-trip auto/spaces/tabs; сессионный resolve; sweep tab∈{2,4,8} × spaces/табы.

## Этап E3 — Virtual space за концом строки

Handoff с точками реализации: `docs/notes/handoff_e3_vspace_2026-11-16.md`.

**Представление.** `caret_col` остаётся `== line_len` для виртуальной позиции, `caret_cell` уходит за клетки строки (как BLOCK). Новый pane-хелпер `set_caret_cell(st, row, cell, byte_col, update_goal)` — `byte_col` зарезервирован под следующую задачу (внутрикластерные позиции), в E3 передаётся `line_len`; `set_caret` не меняется (клампит). `EditState.vspace` (флаг панели), эффективен только при выключенном wrap.

**Поведение.** Право на EOL — шаг клеткой (`cell+1`, минимум `line_cells`); Лево из виртуальной — `cell−1`, при `cell <= line_cells` — байтовая колонка через `col_of_cell`, иначе `set_caret_cell`. Up/Down — существующий `goal_cell`; если целевая строка короче и `goal > line_cells` при vspace — `set_caret_cell(row, goal, len)`. Клик правее текста (`cell_of_client_x`) — `set_caret_cell(row, cell, len)`. **End** — один такт: реальный конец текста, виртуальность снимается (VS Code-паритет; второго такта к правому краю окна нет). Рендер: `caret_geom` (win_edit_renderer_d2d.c:1342) — при vspace и `caret_cell >= line_cells` клеточная ветка по образцу BLOCK (clamp в клип); `caret_scroll_cell`/`ensure_caret_visible` (win_edit_view.c:655-694) учитывают `caret_cell`; `max_scroll_h` (468-476) включает виртуальную клетку.

**Материализация (только при действии).** Паддинг (только пробелы) и правка — одной undo-записью через существующие `brd_doc_begin_group_pre`/`brd_doc_end_group` (+`edit_txn`): ввод символа — pad+cp одним `brd_doc_insert_bytes`; paste — pad в длину первого piece блоба + `brd_doc_insert_block`; overwrite на виртуальной позиции = insert (перезаписывать нечего); Tab — pad + пробелы до стопа одним insert (Spaces) или pad-пробелы + литеральный `\t` (Tabs). **Enter — без паддинга**: у виртуальной каретки `caret_col == line_len`, поэтому обычный `brd_doc_enter(doc, row, len)` делит строку по концу текста; байты старой строки не меняются, каретка — в `(row+1, 0)`, виртуальная клетка сбрасывается; каждый Enter — один обычный undo-шаг (N×Enter на виртуальной колонке дают пустые строки, не хвостовые пробелы). Backspace на виртуальной позиции — шаг на клетку влево без правки (и на пустой строке тоже); Delete — склейка со следующей строкой, как Delete в EOL (на последней строке — no-op).

**Селекция — сознательное ограничение.** Выделение байтовое (anchor/caret — byte col, copy/cut/undo/`brd_view_apply_edit` работают с байтами), байта за `line_len` нет. Поэтому Shift-стрелки/драг от виртуальной позиции пинят конец выделения к `line_len`: визуально клетка каретки двигается, но выделение остаётся схлопнутым/прижатым к концу текста; при возврате каретки в текст образуется обычное `[col, len)`. Выделить пустые клетки за EOL стримовым выделением нельзя, фантомные байты не создаются. Клеточное стримовое выделение — переделка представления выделения и копирования, входит в задачи «После E3».

**BLOCK/vertical selection — не трогаем.** BLOCK уже клеточный (`banchor_cell`/`caret_cell`, `exec_block_move` win_edit_move.c:349-381, под wrap выключен :354, `goal_of_caret_impl` BLOCK-ветка, persist через `BRD_VIEW_HAS_CELL`). E3 использует его формулу рендера (caret_geom :1347-1353) как шаблон для vspace-ветки, но не меняет BLOCK-данные/поведение; `brd_view_apply_edit` BLOCK-ветка (:268-272) остаётся, vspace получает отдельную ветку. Регрессия BLOCK — в тестах E3.

**Политика.** Под wrap vspace выключен (прецедент BLOCK): стрелки/клик/End клампятся к EOL. Мульти-панель: `brd_view_apply_edit` (brd_view.c:254-297) для виртуальной каретки сохраняет смещение (`new_line_cells + max(0, old_cell − old_line_cells)`), `caret_col` остаётся `len`. Persist — `BRD_VIEW_HAS_CELL`/`caret_cell` (brd_view_persist.h:15); при restore с vspace off или wrap — кламп. Настройка: чекбокс `Virtual space` (ID 2152, двухтактный, эффективное значение); INI `vspace.<ext>@<syntax> = on|off`; дефолт txt — off, остальные — on.

**Тесты.** Стрелки за EOL и обратно, клик правее текста, ввод/paste/overwrite с материализацией (одна undo-запись, байты точные), **Enter на виртуальной колонке без паддинга** (байты старой строки неизменны, каретка в начале новой, N×Enter → пустые строки без хвостовых пробелов, один undo на Enter), Backspace-шаг и Delete-склейка на виртуальной позиции (включая пустую строку), End возвращает к EOL, wrap-политика, BLOCK-регрессия, persist (debug-seams), matrix invariant sweep (vspace выкл/вкл, под wrap), monkey-последовательности «движение → правка».

## После E3 (очередь этапов)

- **E4 — полный Т13** (REQUIREMENTS.md:38): каретка в любую клетку (не только за EOL), шаг внутри таба (Delphi: таб режется на пробелы при правке), шаг внутри широких символов (CJK/emoji) — модель «клетка+байт» (ARCHITECTURE.md:370). **Закрыт 2026-11-16**: `brd_grid_cluster_at_cell`, стрелки/клик/вертикаль по клеткам, `caret_col` — ближайшая граница (`brd_cmap_byte_at`), ввод/paste/Tab/Enter/overwrite режут таб на пробелы, Delete удаляет кластер под кареткой, persist клетки (включая source-якорь). Решения: Backspace — по ближайшей границе, Delete — кластер под кареткой, overwrite — один кластер (в табе — клетка после разреза).
- **E5 — автоотступ на Enter** — **закрыт 2026-11-16**: новая строка копирует ведущий пробельно-табовый прогон текущей строки байт-в-байт (лимит 4096), если каретка не внутри прогона; cell-first сравнение по клеткам исключает двойной отступ внутри таба; whitespace-only, пустая строка, виртуальная позиция и E4 intra-tab учтены. Split + вставка отступа — одна undo-группа; для wrap передаётся net-уведомление (split читает финальный документ), поэтому отступ не учитывается дважды. Handoff — `docs/notes/handoff_e5_autoindent_2026-11-16.md`; тесты — `test_edit_win32` (E5*), matrix `k_enter_indent`, perf `Edit.MegaEnterAutoIndentCost`.
- **E6 — vertical selection (BLOCK)** — **закрыт 2026-11-17**: прямоугольник остаётся в клетках, байтовые спаны выводятся на месте; copy разворачивает табы в пробелы и добивает короткие строки/виртуальные клетки, cut/delete/ввод/Tab идут одной серией правок на строку (`brd_doc_replace_spans`, одна undo-группа, undo возвращает блок); краевой таб режется на пробелы, частично выбранный wide-глиф исключается; Tab в зоне отступов сдвигает строки, на текстовом прямоугольнике заменяет его шагом, Shift+Tab удаляет шаг слева; мышь Alt+drag/Shift+click клеточная, обычный drag остаётся байтовым; sibling по-прежнему снимает BLOCK; block paste/колоночная вставка — Т14; мега-строки — bounded-спаны без `line_cells`-прохода. Входное состояние и решения — `docs/notes/handoff_e6_2026-11-17.md`.

## После E5 — paste: конверсия отступов (закрыто 2026-11-17)

Не смешивать с E5: поведение вставки меняет существующие paste-тесты и
пользовательскую семантику. Решение автора 2026-11-16 — конвертировать
автоматически, без диалога, но двумя undo-шагами. Реализовано после E6.

- **Целевой стиль — до вставки**: `brd_doc_indent_style()` — explicit mode,
  иначе Auto по строке-приёмнику; false = образцов нет, не конвертировать.
  После вставки не решать: Auto-детект увидит вставленные пробелы.
- **Область**: ведущий пробельно-табовый прогон только тех строк, которые в
  итоговом документе начинаются с col 0. Первая вставленная строка — только при
  вставке в col 0. Внутристрочное выравнивание не трогать.
- **Ширина источника**: исходные табы интерпретировать по `doc->tab_size` —
  исходного tab size в клипборде нет; для «пробелы → табы» это неважно.
- **История**: существующая paste-группа остаётся первой записью; конвертация —
  отдельная запись сразу после. Если отличий нет, второй записи не создаётся.
  Отказ конвертации после успешной вставки — по multi-step-конвенции: вставка
  остаётся, лог/тост.
- **Реализация**: общий core-примитив `brd_doc_convert_indent` поверх
  `brd_doc_replace_spans` (появился в E6): разные `new_len`/байты на строку,
  одна series-запись. Он же пойдёт в Convert Indentation. Пустые/whitespace-only
  строки пропускаются.
- **Тесты**: `Edit.PasteSpacesIntoAutoTabsConvertsInsertedLines`,
  `PasteTabsIntoAutoSpacesConvertsInsertedLines`,
  `PasteMidLineKeepsFirstLineIndent`, `PasteAutoWithoutSamplesDoesNotConvert`,
  `PasteOverSelectionConvertsInsertedLines`,
  `PasteAtVirtualCellConvertsFollowingLines`,
  `PasteIndentConversionUnderWrap`, `PasteIndentConversionMapsSiblingCaret`;
  core `DocFixture.ConvertIndentRowsToSpacesAndTabs`,
  `ConvertIndentNoChangeIsNotAnUndoRecord`,
  `IndentStyleReportsAutoSamples`.

## После E5 — аудит E1–E4 (по важности)

E5 закрыт; аудит выполнен по 2026-11-17, кроме п.6 и части п.8 (детали —
memo.md, записи «Аудит E1–E4»), по убыванию важности:

1. **Per-type override нельзя сбросить** — **закрыто 2026-11-16**: диалог сравнивает выбор с `brd_indent_defaults(lang)`, и значение, равное дефолту, очищает override (`win_prefs_clear_indent_syntax`); запись без остальных настроек удаляется из массива. Не-дефолтное значение по-прежнему пишется только при отличии от эффективного (wildcard-derived значение не пинится). Логика вынесена в `win_prefs_apply_indent_choice`, тест `PrefsFixture.IndentOverrideClear`. Остаток: legacy wildcard-запись не удаляется (затронула бы другие syntax того же ext), поэтому при её наличии «сброс» в диалоге упирается в wildcard-значение.
2. **Wrap + смена tab size** — **закрыто 2026-11-17**: `wrap_sync_layout` захватывает top-row (line + start_cell) до `brd_wrap_set_tab_size`, remap'ит его после `brd_wrap_set_width` и ставит `wrap_anchor`; тест `Edit.WrapTabSizeKeepsTopRow`.
3. **Вертикаль на границах документа** — **закрыто 2026-11-17**: для cell-first каретки (`vspace && caret_cell >= 0`) `bound_jump` сохраняет клетку и goal (`set_caret_cell` без update_goal); обычная каретка сохраняет legacy EOL/col 0, но goal больше не сбрасывается. Тесты `Edit.VSpaceUpOnFirstLineKeepsGoalCell`, `Edit.E4VerticalBoundKeepsIntraCell`; matrix `down-last-bound`/`up-first-bound` без изменений.
4. **Mega-line + vspace** — **закрыто 2026-11-17**: `brd_grid_line_cells_bounded` (budget, seed от checkpoint/landmark; без seed на большой строке сразу false); `cmap_entry_at_cell` не делает полный проход; `caret_is_virtual` использует `caret_voff > 0`; padding в `type_cp`/Tab/overwrite считается из `caret_voff`; `set_caret_cell` использует bounded с fallback от прежней позиции; doc-правки (insert/overwrite/delete/undo) при неизвестных cells не сканируют строку, а оставляют scalar stale для фонового pass. Тесты `GridFixture.BoundedLineCellsRefusesStaleMegaLine`, `DocFixture.StaleMegaLineEditSkipsLineWalk`.
5. **Статус-бар** — **закрыто 2026-11-17**: `win_edit_get_caret` при cell-first каретке (`caret_cell >= 0`, не wrap) отдаёт визуальную клетку, иначе прежнюю символьную колонку; тест `Edit.GetCaretCellColForIntraAndVirtual`.
6. **Sibling intra-клетка** — **закрыто 2026-11-17**: `brd_view_apply_edit` сохраняет `caret_cell`, если ни один шаг цепочки не меняет содержимое строки каретки (правка на другой строке, сдвиг строк); при правке той же строки клетка снимается. Решение автора 2026-11-17 — **оставить как есть**: при F6 каретка оказывается на конце таба, но остаётся внутри него; полноценный пересчёт смещения внутри кластера не нужен. Тест `Edit.E4SiblingKeepsIntraCellOnOtherRow`.
7. **`brd_word.c`** — **закрыто 2026-11-17**: таб обрабатывается до `brd_cluster_next` как non-word кластер (byte_len 1); для остальных кластеров tab width не нужен (передаётся 1), константа `BRD_TAB_SIZE` больше не маскирует реальный размер.
8. **Тестовые пробелы** — **закрыто 2026-11-17**: render `vspace_caret_shape` + `vspace_intra_tab_caret_shape` (insert/overwrite, intra-tab, virtual cell); автоматический `PrefsFixture.DialogIndentControlsCollect` через шов `win_dlg_settings_test_collect_indent` (реальные COMBOBOX/BUTTON); perf `Edit.MegaTabSizeChangeCost` (~0,2 мс, без line_cells walks) и `Edit.MegaEnterAutoIndentCost`; bounded `GridFixture.BoundedLineCellsRefusesStaleMegaLine`, `DocFixture.StaleMegaLineEditSkipsLineWalk`.

E6 (vertical selection) — **закрыт 2026-11-17**, см. «После E3». Остаток: обычный (не Alt) drag и Shift+click без активного блока остаются байтовыми — это отдельная переделка STREAM-выделения, не BLOCK.

## Верификация

Каждый этап: `build.bat Debug` → `test.bat fast` → `gate.bat`; запись в memo.md. Доки: `docs/PLAN.md` (закрыть пункты insertSpaces/Т13-задел, очередь E4–E6), `docs/REQUIREMENTS.md` (поэтапность Т13), `docs/keys.md` (секция `[indent]`, удаление Defaults — E1; строка Tab — E2), `docs/ARCHITECTURE.md` (§каретка: виртуальная клетка; tab size в grid/wrap). В конце каждого этапа — `test.bat full`; Release/ASan — по явному указанию. Ручная приёмка (Delphi-сценарии из docs/notes/vspace.md: ввод на пустой строке в колонке 150, шаг по пустым клеткам и внутри таба/CJK, End одним тактом) — за автором.

Риски: E1 — глобальная инвалидация (флаги + `brd_deriv_forget_cell` + re-prime, теперь включая `brd_cluster_walk`); E2 — ожидания matrix k_tab/k_outdent зафиксированы (spaces off не меняется); E3 — материализация одной undo-группой и байт-в-байт, селекция сознательно байтовая, под wrap vspace выключен; E4 — split таба одной undo-группой (delete+insert), правки изнутри широкого глифа на ближайшей границе, sibling-панель теряет intra-клетку при чужой правке (байтовое выделение).
