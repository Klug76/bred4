## 2026-11-25 — B2: многострочный шаблон поиска

**Ядро.** `matcher_init` отвергает CR в шаблоне и режет паттерн с LF на сегменты: нулевой пришпилен к концу строки старта (суффикс), средние обязаны совпасть с целыми строками, последний — префикс строки конца; поэтому на строку старта не больше одного кандидата, новый `scan_doc_multiline` идёт по строкам без буфера-окна и копирования документа, однострочный путь не тронут. Пустые сегменты легальны (`"a\n"`, `"\nb"`, `"a\n\nb"`, `"\n"`), fold сравнивает кодпоинты (U+212A → `k`, байтовые длины расходятся), whole word смотрит границы только первой/последней строки, Q1-range требует весь спан внутри, не-перекрытие фильтруется по последнему принятому концу. `BrdFindMatch` стал спаном: `end_row`/`end_col` (однострочный: `end_row == row`, `end_col == col + len`); `brd_find_search`/`brd_find_next` сравнивают старт (вперёд) и конец (назад); `brd_edit_select_match` ставит anchor backward в `(end_row, end_col)` — без этого выделение схлопывалось на первой строке. Замена принимает только однострочные матчи: `brd_doc_replace_matches`/`_block` проверяют инвариант спана, win replace-one отдельно выходит на `end_row != row`.

**mac.** Поле поиска принимает `\n` по соглашению поля замены (`\n` → LF, `\\` → `\`, CR отвергается); Cmd+Enter вставляет видимые два символа в оба поля (`FindPanel.cmdReturnFields`). `FindController` получает спан, `selectMatch` выделяет все строки, `EditView.matchRects` режет спан на сегменты по строкам (wrap и no-wrap), `same()` сравнивает конец. Replace/Replace All многострочного матча дают beep и статус «Multi-line: search only» (`ReplaceFailure.multiLineMatch`, `replaceAll` → `-2`), документ не трогается. `test_find_mac.testMultiLinePattern`: literal `\n` и реальный LF дают 2 спана, навигация/wrap/статус, отказ Replace и Replace All с проверкой `content_version` и текста строк.

**tty/win.** TTY-минибуфер при вставке выбрасывает управляющие байты (LF/CR/DEL), tab сохраняется — иначе шаблон стал бы многострочным, а tty-выделение однострочное; ручной `BrdFindMatch` в replace-one получил end-поля (без них новая проверка отвергала замену). Win: guard `end_row != row` в `win_edit_replace_one`; подсветка multi-row матча покажет только первый ряд (достижимо лишь при LF в однострочном combo).

**Проверка.** `test_brd_search` 46/46 (13 новых: сегменты, пустые сегменты, fold и разная байтовая длина, whole word, escapes, Q1-range, next-эквивалентность на сетке, count/capped, CR-отказ, replace-отказ); `test_edit_state` 161/161 (`FindSelectsMultiLineSpan`); `test_find_mac` all ok; `test_tty_app` 140/140; `ctest -LE perf` 55/55; ASan `test_brd_search` 46/46 чисто.

**Числа (Release/M2, 10 МБ генератор, 455 902 стыка).** `MultilineCollect10MB` (capped 20000, total 455 902) — 13.9 мс; `MultilineMiss10MB` (`delta\nzzz`, полный прогон, 0 матчей) — 8.9 мс; `MultilineFoldCollect10MB` (caseless, полный прогон) — 13.7 мс; `MultilineNextFast10MB` (старт из середины) — 6.9 мс, то есть ранг по-прежнему требует префиксного скана, выигрыша «мгновенно» нет.

**Найденные баги по ходу.** (1) В подсчёте сегментов сравнивался указатель в `q->bytes` с концом копии `pat` — `memchr` уходил за буфер, поймано крашем первого же теста. (2) `brd_edit_select_match` для backward ставил anchor в `(row, end_col)` — выделение схлопывалось на первой строке спана. (3) TTY replace-one собирал `BrdFindMatch` вручную без end-полей — строгая проверка спана отвергала замену (`ReplaceOneByOne`).

**Доки.** `docs/notes/handoff_multiline_pattern_2026-11-25.md` (API, семантика, платформы, числа, ловушки, что осталось: замена многострочного шаблона — отдельный core-op); `handoff_win_search_fastpath` — B2-раздел обновлён; `handoff_mac_search_replace_close` §7 помечен закрытым; `PLAN.md` и `REQUIREMENTS.md` (T11) — статусы; `memo/facts-common.md` и `memo/facts-macos.md` — факты и числа. Лог ротирован: старый `memo/log-macos.md` → `archive/memo-log-macos-2026-11-25.md`.
## 2026-11-25 — живая приёмка B2 в mac GUI

**Сценарий.** Release-бандл (`build/Release/bred4.app`, запущен `open -n -a … --args /tmp/bred4_b2_accept.txt`) открыл файл «foo / bar / keep / foo / bar». Cmd+F, в поле поиска набрано `foo`, Cmd+Enter (вставил видимые `\n`), затем `bar`: панель показала `0 of 2`, то есть запрос разобран как многострочный.

**Результат.** Enter — `1 of 2`, выделены строки 1–2 (выделение через разрыв), каретка Ln 2 Col 4; Enter — `2 of 2`, строки 4–5, Ln 5 Col 4; ещё Enter — wrap на `1 of 2`. Все совпадения подсвечены сегментами на обеих строках спана, текущее — синим. Cmd+Opt+F → поле замены, «X», Enter и клик Replace All: статус «Multi-line: search only», документ не изменился (Save disabled, текст `foo/bar/keep/foo/bar`), выделение и подсветка остались. Esc закрыл панель и снял подсветку (выделение осталось), Cmd+Q вышел без промпта, `pgrep -x bred4` пуст.

**Замечание.** Показ панели замены (Cmd+Opt+F) заново применяет запрос и сбрасывает `current`, поэтому первый Enter в поле замены сначала прыгает на первое совпадение и уже потом отказывает — это поведение `presentFindPanel`, не новый дефект.
## 2026-11-25 — T5.3 M0: mac-состояние переехало в core-оболочку

**План и аудит.** `docs/notes/plan_macos_t5_3_2026-11-25.md` + `audit_plan_macos_t5_3_2026-11-25.md`: mac-слой (`EditState*` 3942 строки, 0 ссылок `brd_edit_*`) переводится на `BrdEditState` срезами M0–M8 по образцу T5.2 win32; инвентарь состояния/операций, карта «файл → ядро», пробелы P0–P6, риски (viewpoint-конвенции, dirty, copy-EOL, IME, сборка). Решения автора: copy-EOL LF, `blockPage` в ядро, dirty по правилу ядра, split копирует вид.

**M0 (оболочка).** Umbrella `bred4core.h` получил `core/brd_edit_state.h`; `EditState` держит `UnsafeMutablePointer<BrdEditState>`, `view` — computed над `core.pointee.view`, 57 адресов `&view` заменены на `&core.pointee.view`; env-трамплины `on_caret`/`on_doc_note` (`@convention(c)` + `Unmanaged.passUnretained`); `setFocused` подключён к become/resign/debug-focus, `set_highlight_brackets(false)` (mac не рисует скобки), `set_clip_eol(BRD_EOL_LF)`. `swap_doc` не нужен: `doc` — `let`, open/new создают новую сессию. OOM-hook (P4) отложен до M8.

**P0.** В ядре открыты `brd_edit_sel_snap`/`brd_edit_sel_restore` над внутренними `sel_snap_of`/`restore_sel_state`: `BrdOpSelSnap` де-факто имеет core-layout (его декодирует undo), а mac-кодек был другим — без этого composition/replace-группы сломали бы block-undo. Новый тест `EditState.SelSnapRoundTrip` (stream/block/no-selection, anchor противоположного угла).

**Гейт.** `./build.sh Debug` (после удаления `*.swift.o`), `ctest -LE perf` 55/55, `test_edit_state` 162/162. Perf-бюджеты **пропускаются**: в `assets/perf` нет `sample_lang.json` (используется `test_perf_mac` с M9, не коммитился) — долг тест-инфраструктуры, зафиксирован в плане; не регресс M0.

**Дальше.** M1 — caret/движение/скролл/view на core (`brd_edit_set_caret(_cell)`, `move`, `finish_caret`, `goal_sync`, click/drag), с виртуальными часами для seal и двумя viewport-конвенциями (`coreViewport = cells+1`, `wrapViewport = cells`).
## 2026-11-25 — mac-perf: фикстура sample_lang.json и поиск ассетов

**Проблема.** `test_perf_mac` с M9.8 искал `assets/<name>`, а фикстуры лежат в `assets/perf/`; `sample_lang.json` вообще не коммитился. Тест молча печатал «perf assets not found, skipping» и выходил с успехом — бюджетный гейт на mac не работал.

**Правка.** `asset()` ищет и `perf/`-подкаталог (оба существующих ассета теперь находятся); новый `tools/gen_perf_assets.py` детерминированно генерирует `assets/perf/sample_lang.json` (2964 строки, 264 КБ, pretty-printed JSON, один объект на строку) для `render_vscroll` и `paste_undo`.

**Числа (Debug, strict-бюджеты).** render_hscroll 10.09/12.55 мс (100/250), render_vscroll 23.12/24.33 (100/300), mega_caret 0.02/0.08 (20/100), typing 5.64/6.24 (30/150), caret_move 0.01 (10), typing_undo 5.71 (300), paste_64k 13.39 (150), paste_undo 0.15 (300), lex_scan 203.6 мс (3000); оба перф-теста зелёные.
## 2026-11-25 — T5.3 M1a: caret/скролл/finish на core

**План/аудит среза.** `plan_macos_t5_3_m1_2026-11-25.md` + `audit_plan_macos_t5_3_m1_2026-11-25.md`: M1 разбит на M1a (view/caret/scroll/finish), M1b (движение), M1c (мышь); аудит нашёл P7 (`forceCell` + мега-строки), P8 (двойной finish), P9 (BLOCK h-scroll в `max_scroll_h`).

**M1a.** `setCaret`/`ensureVisible`/`setScroll`/`clampScroll`/`finishCaret` → core; `anchor*`/`banchor*` — computed над core, `goalCell` — get над `brd_edit_goal`; часы `nowUs()`/`tick()`/`advanceClock(ms:)`, `coreViewport` (`cells+1`) и `wrapViewport`; `on_caret` подключён к repaint/status/blink, seal-таймер зовёт `brd_edit_tick` + прежний `sealUndo`; `debugAdvanceMs` двигает базу часов. Настройки `focused`/`clip_eol` — из M0.

**Находки.** (1) `setCaretCell` оставлен Swift-путём целиком: сверх `forceCell` mac не теряет клетку на устаревшей мега-строке (`testMegaLineCellFallbacks`) и возвращает false для неразрешимой клетки — у core такого контракта нет (ставит EOL). Решение об upstream — в M3. (2) Core-баг: `max_scroll_h` учитывал только vspace-клетку, а `caret_scroll_cell` — ещё и BLOCK, поэтому reveal блока клампился в 0; условие расширено до `vspace || sel_mode == BLOCK`, новый тест `EditState.BlockCaretExtendsHorizontalScroll`; mac post-step в `clampScroll` удалён. (3) Тест `test_view_mac`/scroll прошёл без диффов от core-клампа `set_scroll`.

**Гейт.** `ctest -LE perf` 55/55, `test_edit_mac` all ok, `test_edit_state` 163/163, `test_perf_mac`/strict зелёные (render_hscroll 10.6/10.8 мс, vscroll 22.4/22.7, typing 6.1/14.4, caret_move 0.01).

**Дальше.** M1b — `move`/`selectAll`/`clearSelection` на core, удаление Swift-математики движения; оракул movement/goal/collapse/vspace/wrap.
## 2026-11-25 — T5.3 M1b: движение на core

**Правки.** `Move` мапится в `BrdEditMove`; `move` — тонкая обёртка (`syncWrap` + `brd_edit_move` с `coreViewport` и `nowUs`); `selectAll` → `SELECT_ALL`; stream-ветка `clearSelection` → `CLEAR_SELECTION` (BLOCK-ветка остаётся Swift до M3). Удалены `wrapStepHoriz`, `wrapMoveToVisual`, `wordStep`, `collapseSelection` и весь switch движения — `EditState+Movement.swift` сжался с 355 до ~150 строк; `placeCaret` оставлен до M1c.

**Проверка.** Диффов поведения не найдено: `test_edit_mac` all ok (движение/goal/collapse/vspace/wrap), `test_view_mac` all ok, monkey base/block/split all ok, `ctest -LE perf` 55/55.

**Дальше.** M1c — `hitTest` → `BrdEditHit`, stream click/shift/drag на core, `dragEnd` в mouseUp, убрать лишний `finishCaret` после click (P8).
## 2026-11-25 — T5.3 M1c: мышь на core, M1 закрыт

**Правки.** `hitTest(scrollRow:cell:)` разрешает точку прокрутки в `BrdEditHit`: логическая строка и байт-колонка авторитетны, `cell` — только без wrap, `affinity` — край визуальной строки, неразрешимая мега-клетка возвращает nil. `click`/`shiftClick`/`dragTo` (stream) → `brd_edit_click`/`brd_edit_drag_to`, `dragEnd` в `mouseUp`; лишний `finishCaret` после core-клика убран (P8), option-block и block-shift остаются Swift и финишируют сами; `placeCaret`/`extendSelection` удалены.

**Гейт.** `ctest -LE perf` 55/55; `test_edit_mac`/`test_view_mac`/`test_monkey_mac` all ok; perf strict: typing 6.1/6.6 мс (бюджет 30/150), caret_move 0.02 (10), paste_64k 14.0 (150), vscroll 22.7 (100), lex 203 мс (3000). **M1 (caret/движение/скролл/view) закрыт.**

**Итог M1.** `EditState+Movement.swift` сжат с 355 до ~170 строк, вся математика движения/кликов — в core; Swift остались обёртки, hit-test, block-ветки и мега-строковые фолбэки `setCaretCell` (P7 до M3). Побочно в ядре закрыт BLOCK h-scroll (`max_scroll_h`), тест `BlockCaretExtendsHorizontalScroll`.

**Дальше.** M2 — правка/undo на core (`text`/`enter`/`tab`/`cmd`), seal через `brd_edit_tick`, P0-снимки для composition/replace; по ритму — отдельный план/аудит среза.
## 2026-11-25 — handoff T5.3: M0 + M1 закрыты

`docs/notes/handoff_macos_t5_3_2026-11-25.md`: состояние `d3ccd93`, что сделано в M0 (оболочка `UnsafeMutablePointer<BrdEditState>`, computed `view`/anchors/goal, env-трамплины, P0 `brd_edit_sel_snap/_restore`, `set_clip_eol(LF)`) и M1a–c (caret/scroll/finish, движение, мышь на core, hitTest/BrdEditHit, виртуальные часы, `coreViewport`/`wrapViewport`). Инварианты: core-layout снимков (mac-кодек ещё старый — переключить до M2), P7 `setCaretCell` пока Swift (forceCell + мега-строка + отказ), P8 без `finishCaret` после core-клика, viewport cells+1 vs floor, wrap-владение остаётся mac до M6, BLOCK — Swift до M3, `.swift.o` после правок заголовков. Для win: core-фикс `max_scroll_h` учитывает BLOCK-клетку — после pull прогнать `gate.bat`. Осталось M2–M8 + T5.4; проверки и базовые числа — в handoff.

## 2026-11-25 — T5.3 M2: правка и undo на core

**M2a — снимки выделения (P0).** `captureSnapshot`/`restoreSelection`
переведены на `brd_edit_sel_snap`/`brd_edit_sel_restore`; Swift-кодек
(`Snapshot`, `encodeSnapshot`/`decodeSnapshot`, `snapshotBytes`) удалён.
Все платформенные группы — composition/replace, block/axis и clipboard
post-snap — теперь пишут core-layout, который читает `brd_doc_undo`.
Гейт: `ctest -LE perf` 55/55, `test_edit_mac` и monkey зелёные
(`23ee137`).

**M2b — правка на core.** `insertText` (stream) → `brd_edit_text`,
`insertNewline` → `brd_edit_enter`, `insertTab` → `brd_edit_tab`,
`backspace`/`deleteForward`/`deleteSelection` → `brd_edit_cmd`
(DELETE_BACK/FWD), `deleteWordBackward/Forward` → DELETE_WORD_*.
Удалены `insertPlainText`, `insertBytes`, `insertVirtualBytes`,
`overwriteText`, `overwriteOne`, `autoindentPrefix`, `indentRows` и
первая перегрузка `replaceSpan` (осталась одна, для replace/find).
BLOCK/axis-ветки остались Swift до M3: block-текст идёт чанками в
`blockInsert`, Enter — `axisEnter`/`dropBlock`, Tab — прежний
`insertBlockTab`. Мост нотификаций: `handleCoreNote` зовёт
`refreshDirty()`, гасит `wrapScanDone` (core уже смапил правку в
mac-layout через `view.wrap_state`) и проходит цепочку `note->steps`,
вызывая `onEdit` по шагу — split-синхронизация и `testSiblingSync`
живут без изменений; `onEdit` остаётся до M5. Возвраты `insertText` и
`insertTab` считаются по `content_version` (control-only input и
no-op outdent дают `false`, как раньше). `coreViewportNow()` поднят в
`EditState.swift`. `ccc2f5b`.

**Решения автора 25.11.** Tab на mac — семантика ядра: в AUTO-документе
без отступов вставляется литеральный `\t`, в пробельном — пробелы до
стопа; intra-tab/vspace — правила core. Word-delete — паритет с win:
undo не восстанавливает выделение, no-op в начале/конце возвращает
`true`. Обновлены ожидания `testTypingAndUndo`, `testInputSanitizing`,
`testVspace`, `testOverwrite` (два кейса), `testWordDelete` и
key-routing в `test_view_mac`; добавлен кейс «однострочное выделение +
Tab = вставка шага» в `testSmartTab`.

**M2c — undo/redo.** `undo`/`redo` → `brd_edit_cmd(UNDO/REDO)`;
`stepHistory`, `noteHistoryStep` и `restoreSelection` удалены.
Восстановление выделения, dirty и wrap-нота идут через core-нотификацию.
`EditState+History.swift` 322 → 136 строк, `EditState+Editing.swift`
551 → 247. `17ea46e`. **M2 закрыт.**

**Проверки.** `./build.sh Debug` без предупреждений; `ctest -LE perf`
55/55; `test_edit_mac`, `test_view_mac`, `test_find_mac`,
`test_session_mac`, `test_render_mac`, `test_monkey_mac` all ok;
`test_perf_mac_strict` passed (typing 6.09 мс, caret_move 0.02,
paste_64k 14.02, typing_undo 6.37, lex 215.7). Живая приёмка бандла —
по разрешению автора, в M8.

## 2026-11-25 — T5.3: аудит M2 и M3 (block/axis на core)

**Аудит M2.** Повторный аудит по коду нашёл четыре дефекта сверх
исправленного чанка: пошаговый `onEdit` применял цепочку шагов в соседе
дважды (`brd_view_apply_edit` сам идёт по `next`); `BrdEditNote.wrap`
не использовался, а core в `es_txn_finish` клал туда только вставку —
сосед терял удаление выделения; net-запись undo для многострочных
range-групп инвалидировала только `row0` (вторая строка оставалась с
устаревшими breaks); `insertText`/`insertTab` возвращали `false` при
частично применённой правке. Исправлено: fan-out переведён на
note-модель (`onDocNote` → `applyForeignNote` →
`brd_edit_apply_foreign`, `onEdit` удалён раньше M5); core отдаёт всю
цепочку в `wrap` и span-инвалидацию (`es_wrap_rows_ei`) для
многострочных групп; возвраты считаются по `content_version`. Добавлены
`testChunkEdits`, sibling-замена чанком, wrap-undo sibling,
vspace-block-undo. Подробности — `audit_macos_t5_3_m2_2026-11-25.md`.

**M3a — выбор/навигация.** Core получил `BLOCK_PAGE_UP/DOWN`
(`vp->rows`, тест `EditState.BlockPageMoves`); `beginBlock`/`extendBlock`
→ `brd_edit_begin_block`/`extend_block`, `dropBlock` — обёртка над
`brd_edit_drop_block` с сохранением vspace-клетки, `blockMove`/
`blockPage`/`blockHome`/`blockEnd` → `brd_edit_move`; `blockSetActive`
удалён (`e5cdb67`).

**M3b — block/axis правка.** `insertText` (включая BLOCK),
`insertNewline` (ось снимает core), `insertTab` (block/axis по
indent-mode), `backspace`/`deleteForward`/`deleteSelection` → core;
удалены `insertBlockText`/`insertBlockTab`/`blockInsert`/
`blockIndentZone`/`blockOutdentLeft`/`blockPayloadCells` и axis-входы;
`EditState+Axis.swift` ужат до clipboard-хелперов (`isBlockAxis`,
`axisRowInsertSpan`, `axisApply`), `blockDelete` оставлен для
clipboard. Диффы: axis Tab в AUTO — литеральный `\t` (`testAxis`
обновлён). `d9d3811`.

**M3c — уборка.** `blockStarted` удалён из `EditState` и всех путей,
`Movement.move` снимает BLOCK по `sel_mode`; `forceCell` остался только
у `axisApply` (clipboard) — уйдёт в M4. Добавлен Home-по-отступу тест
(ядро схлопывает BLOCK в ось только для многострочного прямоугольника;
однострочный Home — обычное движение). `1761e1d`. **M3 закрыт.**

**Проверки.** `ctest -LE perf` 55/55; `test_edit_state` 164/164;
`test_edit_mac`/`test_view_mac`/`test_find_mac`/`test_session_mac`/
`test_render_mac`/`test_monkey_mac` all ok; strict perf passed. Планы:
`plan_macos_t5_3_m3_2026-11-25.md`, аудит M2 —
`audit_macos_t5_3_m2_2026-11-25.md`, срез для следующей сессии —
`handoff_macos_t5_3_m3_2026-11-25.md`.

## 2026-11-25 — T5.3: аудит M3 и M4 (clipboard на core)

**Аудит M3.** Найден блокер: многобуквенный чанк в BLOCK-прямоугольник
вставлял только первый символ (core печатает по codepoint'ам, первый
заменял прямоугольник и снимал блок). Добавлена core-точка входа
`brd_edit_block_insert` (весь UTF-8 payload: прямоугольник —
`es_block_replace`, ось — `es_block_axis_insert`); mac `insertText` для
BLOCK снова чанкует. Заодно block insert/delete коммитят каретку на
активной строке (`c0 + payload cells` / `c0`), `insertNewline` снимает
прямоугольник платформенным `dropBlock` (vspace-клетка), а
`backspace`/`deleteForward` возвращают `false` на BLOCK-no-op.
CMakeLists восстановлен из `e5cdb67` (M3b перезаписал его LF).
Новые тесты: block chunk typing, caret после block insert/delete,
partial-wide backspace/deleteForward. Гейт: 55/55, 164 core-теста,
monkey, strict perf. Подробности — `audit_macos_t5_3_m3_2026-11-25.md`.

**M4a — бэкенд/env/copy.** Протокол `MacClipboardBackend` (external
UTF-8 + column), env `clip_get/clip_set` (malloc, `free()` в core),
P3-декодер (escape→U+FFFD, CR/CRLF→LF), `copy()`/`cut()`/
`selectedText()` на `brd_edit_copy`; `SystemClipboard` (NSPasteboard +
`vscode-editor-data`) в `MacSession`; `performCopy/Cut` на core;
`writePasteboard` удалён; тест-швы получили memory-`DebugClipboard`.

**M4b — paste.** `pasteText` → `brd_edit_paste_bytes`, `paste(plain:)`
→ `brd_edit_paste`, `performPaste`/`debugPaste` — на core/env. Удалены
paste-движки (`pasteSegments`, `overwritePasteStream`,
`pasteCellsFrom`, `extendEof`, `columnPasteText`, `columnInsert`,
`blockPasteText`, `insertPasteBlock`). Пустой клип без выделения
возвращает `false` (core — no-op success). Все clipboard/column/block/
overwrite/vspace-тесты прошли без изменения ожиданий: индент-конверсия
core на mac-фикстурах не срабатывает.

**M4c — чистка.** Удалены `EditState+Axis.swift` (обе записи CMake,
CRLF сохранён), clipboard-хелперы `Block.swift` (`BlockSpan`,
`blockRowSpan`, `blockBuildSpans`, `applySpansRaw`, `blockPasteFull`,
`blockApplySpans`, `blockSpaces`, `blockDelete`), `pasteRowsBlob`,
`columnInsertPos`, параметр `forceCell`. `isBlockAxis`/
`hasBlockSelection` — алиасы в `Block.swift`, ядро — единственный
источник. **M4 закрыт.** Гейт: `ctest -LE perf` 55/55, `test_edit_state`
164/164, edit/view/find/session/render/monkey all ok, strict perf
passed. План — `plan_macos_t5_3_m4_2026-11-25.md`, срез для следующей
сессии — `handoff_macos_t5_3_m4_2026-11-25.md`.

## 2026-11-25 — T5.3 M4: хвост аудита clipboard

**Блокер.** Split-панель создавала `EditState` без clipboard-бэкенда:
copy/cut/paste во второй панели молча не работали. `EditState.init`
получил параметр `clipboard`; `MacSession` ставит `SystemClipboard`,
`AppController.showSplit` делит бэкенд первой панели. Меню Paste
больше не читает NSPasteboard напрямую — `hasClipboard()`/`canPaste`.

**Герметичность.** Фикстуры view/monkey ставят один memory-`DebugClipboard`
(`debugInstallClipboard`), швы его переиспользуют (copy→paste делят
буфер); добавлен `testClipboardCut`. `selectedText` временно снимает
`env.clip_set` и системный буфер не пишет. `clip_get` защищён от OOM и
размера >4 ГиБ; `vscode-editor-data` проверяет `version == 1`; контракт
`clip_get` в заголовке исправлен (external bytes, sanitize в
`brd_edit_paste_bytes`).

**Контракты.** Пустой клип без выделения и на zero-width оси — `false`
(`emptyPasteNoop`), с прямоугольником — удаление; `cut()` возвращает
`content_version`-результат (частичный wide → `false`). Приняты и
задокументированы: вставка внутрь таба теперь расщепляет таб (core E4),
`forceFull` = core `plain`, `clip_set(len=0)` не затирает буфер,
`canCopy` — совещательный.

**Тесты.** Индент-конверсия (`"\ta"` + `BRD_INDENT_TABS`, клип `"    x"`
→ `"\tx\ta"`, две записи undo), CRLF/CR-копия → LF, empty-paste на оси,
cut через memory-буфер. Гейт: `ctest -LE perf` 55/55 (включая
`test_hermetic`), 164 core-теста, edit/view/monkey all ok, strict perf
passed. Аудит — `audit_macos_t5_3_m4_2026-11-25.md`.

## 2026-11-25 — M5: split и wrap-нота на core

**M5a — wrap-нота.** `noteEdit` (`EditState+History.swift`) теперь
зовёт `brd_edit_wrap_note(core, &ei)` и перевзводит платформенный
`wrapScanDone`; удалён Swift-порт wrap-ноты из `EditState+Persist.swift`
(`wrapNoteEdit`/`wrapReconcile`/`applyWrapEdit`/`seriesField`, 112
строк). `noteEdit` остаётся платформенным мостом для правок через
doc-API (composition/replace): core не публикует ноты для них, win
держит тот же шов (`notify_doc_changed`). Новые тесты
`testCompositionWrap`: composition под wrap растит `totalRows`, cancel
возвращает прежнее; replace под wrap — рост и undo-восстановление.

**M5b — split.** `EditState.copyViewFrom(_:rows:cells:)` →
`brd_edit_copy_view_from` (viewport floor+1, win-паритет).
`AppController.showSplit` копирует вид первой панели после `attach` +
`adjustSubviews`/`setPosition`, затем `refreshAfterForeignEdit`;
вторая панель получает caret/selection/scroll/анкоры/reload-анкоры,
а display-флаги, overwrite и собственный wrap-layout остаются за dst
(`brd_view_assign(..., keep_display=true)`). Тесты `testSplitCopy`:
stream-выделение/scroll/анкоры/goal, независимость панелей, BLOCK,
wrap-вид; monkey split-риг стартует вторую панель с копии вида.

**Гейт.** `ctest -LE perf` 55/55, `test_edit_mac` 41 кейс all ok,
view/find/session/render/monkey all ok, strict perf passed. M5 закрыт;
план — `plan_macos_t5_3_m5_2026-11-25.md`, срез —
`handoff_macos_t5_3_m5_2026-11-25.md`. Код M5 попал в коммит `b1400ab`
(параллельная сессия аудита M4 закоммитила общее дерево) — содержимое
проверено; отдельного M5-коммита кода нет.

**Ловушки.** Split-copy звать только после реальной раскладки: до неё
viewport width=1, clamp обнулит scroll. `brd_edit_wrap_note` работает
с `view.wrap_state` (mac-layout подходит), но platform `wrapScanDone`
и core `wrap_scan_idle` независимы. Swift-порт wrap-ноты не
возвращать; `noteEdit` не удалять.

## 2026-11-25 — M6: dirty, wrap и persist на core

**M6a — dirty.** `EditState.dirty` — computed
`brd_edit_dirty(doc, savedOnce)`; `DocumentDirty.dirty` и
`refreshDirty()` удалены, `noteSaved()` ставит `brd_doc_mark_saved`.
Единственный поведенческий diff: до первого save undo к загруженным
байтам остаётся dirty (win). После save undo к точке сохранения тоже
dirty — `content_version` монотонен, `saved_version` не откатывается;
это совпадает со старым mac (первый вариант плана обещал clean —
ошибка, исправлено в плане и тестах). `testDirty`/`testFind`
обновлены, monkey больше не требует clean после undo без save.

**M6b — wrap.** Core владеет раскладкой и сканом: удалены
`wrapLayout`/`wrapDocId`/`wrapScanDone` и `brd_wrap_destroy` в deinit;
`wrapEnabled`/`wrapLayout` — computed над `view`/`brd_edit_wrap`;
`setWrap`/`syncWrap`/`wrapScanStep`/`wrapScanPending` — обёртки
`brd_edit_set_wrap`/`wrap_sync`/`scan_step` (layout floor, scan
floor+1); платформенные anchor-хелперы и отдельный max-cells-скан
удалены (анкор/max ведёт ядро). Оставлен `measureViewport`: core
меряет лениво на paint, а `totalRows`/скроллбары читают до кадра —
без него `totalRows` показывал оценки (sibling-fixture 3 вместо 4).
Все wrap/sibling/block/vspace-тесты прошли без изменения ожиданий.

**M6c — persist.** `capturePersist(diskOpts:)` →
`brd_edit_capture_persist`, `restorePersist` → core с wrap-viewport
(floor) + `finishCaret` (floor+1); `EditView.capturePersist` собирает
`BrdSaveOpts` из сессии — появился `HAS_SOURCE`. Под wrap persist
хранит логическую строку верха и `h_scroll = 0`, wrapped restore
прибивает каретку к верху (win-контракт). `testWrapPersistence`
обновлён, `testPersistSource` (test_view_mac) проверяет source-анкор
и restore. `goto_line`/reload-анкоры на mac отсутствуют (нет UI) —
N/A.

**Гейт.** `ctest -LE perf` 55/55, `test_edit_mac` 41 кейс, view/find/
session/render/monkey all ok, strict perf passed. M6 закрыт; план —
`plan_macos_t5_3_m6_2026-11-25.md`, срез —
`handoff_macos_t5_3_m6_2026-11-25.md`. M6b+M6c — один коммит
`95f8ce9` (файлы пересекаются), M6a — `bbce9f7`.

**Ловушки.** Две конвенции viewport: раскладка `set_wrap`/
`wrap_sync` — floor, reveal/scan/finish — floor+1. `measureViewport`
после `syncWrap` не убирать, пока scroll extents читаются до кадра.
Persist переносить только после wrap (core-restore подменяет
`view.wrap_state`); `wrap_scan_idle` ядра и платформенный
`wrapScanDone` больше не сосуществуют. `noteEdit` остаётся мостом
doc-API-правок.

## 2026-11-26 — M7: find и diagnostics на core

**Ритм.** Срез сделан по схеме план → аудит → реализация:
`plan_macos_t5_3_m7_2026-11-26.md`,
`audit_plan_macos_t5_3_m7_2026-11-26.md`. Аудит подтвердил границы
(find/replace разделены, `find_live`/`find_state` — N/A) и дал две
major-правки: полнота `findClear` и контракт computed `current`.

**M7a — навигация/подсветка.** `EditState.find`/`findHit`/`findClear`
— обёртки `brd_edit_find`/`_hit`/`_clear`. `FindController.find` целиком
на core: собственный edge/wrap-проход и `brd_find_next` удалены,
`current` — computed из кэш-хита, `rank`/`total` из результата.
`collect` — `brd_find_collect_capped` (кап 20000): `matches` =
`out_count`, `total` = `out_total`; нулевой результат теперь
`collectFresh=true` (раньше каждый F3 пересобирал). `findClear` зовётся
при смене query/flags/range, в `invalidate`, раннем выходе `find` и
после replace: `find_fresh` ядра различает только версию документа.
Платформенные `selectMatch`/`same` удалены; `testMultiLinePattern`
дополнен reveal-проверкой; `bench_search` typing-путь — capped.

**M7b — diagnostics.** `goToDiagnostic` → `brd_edit_cmd`
`NEXT_ERROR`/`PREV_ERROR`, возвращает `Bool`; ручная установка
каретки/селекта удалена, core делает select+reveal+finish (win).
`EditView.gotoProblem` — по bool; тесты читают ожидаемый span
`brd_diag_next` до команды.

**Принятая стоимость.** `brd_edit_find` считает `total` полным
проходом (`brd_find_search`), тогда как старый mac звал
`brd_find_next` (остановка на хите): каждое F3 теперь O(n), win-
паритет. Тесты perf find не меряют; вернуться, если приёмка покажет
проблему.

**Гейт.** `ctest -LE perf` 55/55, `test_find_mac` (8 кейсов + reveal),
`test_edit_mac` 41, view/session/render/monkey all ok, strict perf
passed. M7 закрыт; срез — `handoff_macos_t5_3_m7_2026-11-26.md`.
Коммиты: `46bb077` (M7a), `9c391dd` (M7b).

**Ловушки.** `find_clear` обязателен при любом изменении
query/flags/range — иначе старт/ранг считаются от хита другого
запроса. `current` не кэшировать: версия документа гасит хит.
`out_count` capped-collect — сохранённые, `out_total` — полное число.
`goToDiagnostic` больше не возвращает span.
