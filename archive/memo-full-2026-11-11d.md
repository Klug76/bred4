## 2026-11-11 — V7: memo провалов внутри пробельного прогона

**Диагноз (инструментация `state_try_impl`, снята).** Профиль `sample.cpp` в начале сессии: `--profile` 2.39 с, 658 строк ≥1 мс (79 %), 45 строк ≥15 мс (32 %), worst 19.0 мс; худшие — 32–40 пробелов отступа. Временный счётчик на каждую попытку правила (env-гейт, вызовы `match_fast`/`match_caps`, `ins` по prog id) на строке `<40 пробелов> x = 1;` в теле функции: состояние 944, 105 правил, 37 с пробелом в first-set; на каждой из 40 пробельных позиций все 37 пробуются и падают, каждое съедает остаток прогона и умирает на токене после него — ins по позициям 5025 → 1206 (линейно), ~124k инструкций на 46-байтовой строке (~90 % её скана). Это не ширина альтернатив (V3), а повторные попытки с каждой позиции; ведущий `\s*+` есть у 1225/2708 (декларации), 547/1335 (типы), 895/1599 (identifier), 724 и др.

**Правка.** Генератор: `ws_run_safe(ast)` (`tools/gen_lex_vm.py`) — правило пропускаемо после провала в прогоне, если каждая альтернатива либо possessive-циклом `\s*+`/`\s++` (класс ⊇ {09,20}) съедает прогон до конца (продолжение видит один и тот же suffix при любом старте), либо не может начать с байта прогона (zero-width путь не-nullable, первый байт continuation вне {09,20}). Флаг `RULE_WS_RUN` (0x80) в `BrdLexVmRule.flags` — раскладка блоба не менялась (`--check` up to date), simple-программы не затрагиваются. VM: `scan_one_line` считает `ws_end` максимального прогона {09,20}; после `state_try_impl == -1` внутри прогона ставит `ws_skip`, остаток прогона пропускает помеченные правила; memo сбрасывается на pop/push и при выходе из прогона; публичный `brd_lex_vm_state_try` без memo. Покрытие предиката — 93 % ins прогона в состоянии 944; вне memo остались `(?:\s+)?+` и lookbehind-старты (~7 %, это V5).

**Числа (Debug, A/B).** Bench временно собран с `FLO_DEBUG_MODE=2`, memo выключался швом `brd_lex_vm_debug_set_ws_run(false)`: `--profile temp/sample.cpp` 2534.5 → **1381.0 мс** (×1.84), worst 24.75 → **3.85 мс**, пропущено 409 916 попыток; `src/core/brd_doc.c` 2911.5 → **1940.7 мс** (×1.50), worst 19.45 → **6.26 мс**, 469 932; синтетика 40 пробелов 6.02 → **1.57 мс** (×3.8, 3822). Ошибка при первом A/B: `bench_lex` компилируется с `FLO_DEBUG_MODE=0` (CMakeLists), debug-шов в нём не вызывается — «off»-прогон был фактически включённым memo; цифры получены после временной правки строки `bench_lex` на `FLO_DEBUG_MODE=2` (откачена).

**Семантика.** Golden всех 19 языков без изменений (cpp 99.44/98.4, c_sample 76.22/96.2, md/php и т.д. как были). Новый дифференциальный тест `LexFixture.ws_run_memo_preserves_spans` (спаны с memo и без совпадают, требует skips > 0); `test_brd_lex_a_tables` допускает новый бит (`flags & ~RULE_WS_RUN <= 3`); `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3. Блобы перегенерированы `--all`.

**Attach.** `--attach cpp` (10 МБ md-образной синтетики `make_md`, 1.35M строк по ~7.75 Б) в Debug — 728.9 с (~14 КБ/с); прежняя запись «~23 КБ/с Debug» — другой корпус/сборка, напрямую не сравнивать. В bench добавлен необязательный размер `--attach <lang> [mb]` (BENCH_MB = 10 по умолчанию).

**Файлы.** `src/core/lex/brd_lex_vm.c/h`, `brd_lex_vm_tables.h`, все `types/brd_lex_vm_blob_*.c`; `tools/gen_lex_vm.py`; `tests/bench_lex.c`, `test_brd_lex.c`, `test_brd_lex_a_tables.c`; `docs/notes/plan_vm_perf_2026-11-11.md` (V7 закрыт), `lex_perf.md` §10, `handoff_lex_vm_2026-11-11.md`; memo ротирован в `archive/memo-full-2026-11-11c.md`.
## 2026-11-11 — фикс: подсветка вьюпорта после правки (вытеснение row-хранилища)

**Симптом.** `sample.cpp`, строка 888 `cn->status&=~CN_MALLOC_NAME;`: удаление `~` — «раскраска ломается». Воспроизведено на полном файле через новый `bench_lex --edit`: после prime (скан до 929) строки 885–892 готовы (tier A); после догона до конца файла `ready=0`, `brd_lex_line_view` отдаёт B (n=0/1) — вьюпорт вытеснен из direct-mapped row-хранилища (1024 слота на 2248 строк). Правка лишь делает это видимым: `content_version` сбрасывает RowCache, и вьюпорт перерисовывается из B; без правки экран держал A-раскладки из RowCache. Вытеснение происходит и без правки — после любого фонового скана до конца.

**Правка.** Core: `lexa_republish_rows` (+ `a_scan_row_publish`, вынесен из `lexa_line_spans_impl`) — пересканирует строку из её `pad` и публикует спаны в store; только когда скан-голова остановилась (`a_next_row == line_count`), максимум `max_rows`; фасад `brd_lex_republish_rows`. Платформа: `lex_row_repairable`/`lex_visible_missing`/`lex_repair_visible`; `scan_pending` держит TIMER_SCAN, пока видимые строки ниже watermark отсутствуют в store; `lex_step` при остановленном скане перепубликует их (бюджет `LEX_REPAIR_BUDGET_MS` = 3 мс за тик) и делает один `InvalidateRect`. Paint по-прежнему не запускает VM.

**Тесты.** `DocFixture.republish_evicted_row` (1200 строк INI: строка 0 вытеснена, после republish view == exact); `Edit.LexViewportRepublishedAfterScan` (1500 строк, TIMER_SCAN доводит скан, видимые строки отсутствуют, тики их восстанавливают, инвалидации растут). `test.bat fast` 48/48, `gate.bat` 49/49 + perf 3/3.

**Файлы.** `src/core/lex/brd_lex_a.c/h`, `brd_lex.c/h`, `src/platform/win32/win_edit_input.c`, `win_edit_internal.h`; `tests/bench_lex.c` (`--edit`), `test_brd_lex_a_doc.c`, `test_edit_win32.c`; `docs/notes/lex_a_scheduler.md` §3.1/§5/§6, `handoff_lex_vm_2026-11-11.md`.
## 2026-11-11 — V3: литеральные Alt → префиксное дерево

**Правка.** `Builder.build`: если все альтернативы `Alt` — чистые литеральные последовательности (`Lit`/`Cat`, non-capturing `Grp`; `Cap` не разворачивается, чтобы не делить SAVE), строится префиксное дерево: один CHAR-узел на общий префикс, ветвление по байту. Приоритет сохранён: продолжения узла сортируются по минимальному индексу альтернативы, пустая альтернатива — accept в корне, одинаковые строки схлопываются (captures внутри литералов нет). Код: `literal_seq`, `LitTrie`, `Builder._trie_node`/`_trie_child`.

**Числа (Debug).** ins cpp 167 709 → **147 207** (−12.2 %); блоб cpp comp 631 767 → **578 987**, raw 2 969 512 → 2 723 488 (−8.4 %). `--profile`: `sample.cpp` 1381 → **1036 мс** (×1.33), worst 3.85 → 3.26, строк ≥1 мс 560 → 352; `brd_doc.c` 1941 → **1497 мс** (×1.30), worst 6.26 → 4.47. Прочие языки: html −0.1 %, js −0.2 %, md −4.1 %, php ~0, cs +0.05 % comp. Критерий плана «шагов/байт ≤ ⅓» не достигнут; golden всех 19 языков без изменений.

**Проверки.** `--all`/`--check` (19 up to date); golden 51/51 без изменений (cpp 99.44/98.4, c_sample 76.22/96.2); `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3. Release не снимался (политика автора).

**Договорено.** Per-row инвалидация RowCache — отдельный этап: `span_gen` в row-хранилище + диапазонная инвалидация по правке; границы диапазона задаёт сходимость (`pad`), поэтому блочные комментарии и `#if`/`#ifdef` расширяют его автоматически до повторного совпадения стека.

**Файлы.** `tools/gen_lex_vm.py`, все `src/core/lex/types/brd_lex_vm_blob_*.c`; `docs/notes/plan_vm_perf_2026-11-11.md` (V3 закрыт), `lex_perf.md` §11, `handoff_lex_vm_2026-11-11.md`.
## 2026-11-11 — per-row инвалидация RowCache

**Проблема.** Ключ RowCache рендера включал глобальный `content_version` и bool `lex_a`: любая правка сбрасывала весь вьюпорт, и каждая видимая строка перерисовывалась (в B, пока скан догонял). Для многострочных комментариев и `#if` нельзя просто «инвалидировать правленую строку»: спаны ниже меняются без изменения текста.

**Правка.** Core: `BrdLexRowSpans.gen` (глобальный `BrdLex.a_span_gen`, инкремент в `a_span_store_put`, 0 не выдаётся) + `brd_lex_row_span_gen` (0 = B). Рендер: RowKey = doc_id/row/slice/span_cells/margin/invis/font_version/**span_gen** (глобальный version и lex_a убраны); `invalidate_rows(first,last)` в vtbl освобождает записи диапазона (release layouts, tomb, LRU unlink). Платформа: `win_edit_edit_rows_range` по цепочке `BrdEditInfo` (same-line → строка; `is_line_prefix` → [row, row+delta_rows]; `is_series` → min/max строк серии; `delta_rows != 0` → [row, +∞), нумерация ниже сдвигается); `win_edit_invalidate_edit_rows` вызывается в `notify_doc_note` (активная панель) и `BRED4WM_DOC_APPLY` (соседняя). Лексические изменения ловятся сами: скан переопубликовал строку → новый gen → rebuild; сходимость вернула строку без переиздания → gen тот же → кэш сохранён.

**Многострочные комментарии/`#if`.** Диапазон задаёт сходимость по `pad`, а не строка правки: удалили `/*` — переопубликуются строки до старого `*/` включительно, строка после него сохраняет gen; `#if` — до `#endif`. Если состояние не сходится (незакрытый комментарий/условие) — до EOF, это корректно.

**Тесты.** `span_gen_tracks_publish` (правка → gen 0; после скана новый gen; строка после сходимости сохраняет gen); `invalidate_rows_drops_only_its_rows` (40 строк, диапазон 5–7 → 3 miss / 37 hit; полный диапазон → 40 miss); `span_gen_rebuilds_published_row` (B→A — один miss); `comment_edit_rebuilds_affected_rows` (3 miss / 1 hit, `mid` теряет COMMENT, `int x;` неизменён); `ifdef_edit_rebuilds_affected_rows`; `EditNoteInvalidationRange` (same-line/insert/delete/indent/series/chain). `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3.

**Инвариант.** Любая правка текста обязана пройти через `BrdEditNote` (иначе устареют глифы): все пути `win_edit_edit.c`/`win_edit_clipboard.c`, undo/redo и replace-all уведомляют; замена документа даёт новый `doc_id`, смена языка — перепубликацию с новым gen.

**Файлы.** `src/core/lex/brd_lex_internal.h`, `brd_lex_a.c/h`, `brd_lex.c/h`; `src/platform/win32/win_edit_edit.c`, `win_edit_input.c`, `win_edit_internal.h`, `render/win_edit_renderer.h`, `render/win_edit_renderer_d2d.c`; `tests/test_brd_lex_a_doc.c`, `test_render_win32.c`, `test_edit_win32.c`; `docs/notes/lex_a_scheduler.md` §3.1/§5/§6, `handoff_lex_vm_2026-11-11.md`.
## 2026-11-11 — делимитеры комментариев: comment-цвет вместо пунктуации

**Симптом (target C++).** Набор `/*`: сначала зелёный, через ~0.1–0.3 с серый. Причина не в таймере: после правки строка сначала рисуется B-тиром (весь комментарий — COMMENT, зелёный), затем фоновый скан публикует A; грамматика даёт внешний спан `comment.block.cpp` (kind 1) и capture `punctuation.definition.comment.begin.cpp`, который `scope_class` маппил в PUNCT (9); рендер применяет спаны в порядке эмиссии, последний побеждает — серый.

**Решение.** `punctuation.definition.comment*` → COMMENT (1) в обеих копиях маппинга (`tools/gen_lex_vm.py`, `tools/make_lex_a_golden.py`); golden-фикстуры перегенерированы. Теперь `/*`, `*/`, `//` в A-тире comment-цвета, B и A совпадают — переход не виден. `punctuation.definition.string` не тронут (кавычки остаются PUNCT).

**Проверки.** Golden все 21 дампа без изменений (cpp 99.44/98.4, c_sample 76.22/96.2, остальные как были); обновлены ожидания `json_kinds`, `multiline_comment`, `render.style_recording`; новый `render.comment_delimiters_use_comment_style`; `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3. Блобы перегенерированы (`--all`, `--check` 19/19).

**Файлы.** `tools/gen_lex_vm.py`, `tools/make_lex_a_golden.py`, все `src/core/lex/types/brd_lex_vm_blob_*.c`, `tests/assets/lex_a/*.gold`, `tests/test_brd_lex.c`, `tests/test_render_win32.c`, `docs/notes/lex_a_golden.md`.
## 2026-11-11 — тройная перекраска начала файла (вытеснение вьюпорта в активном скане)

**Симптом.** Строки `#include ...` в начале cpp-файла меняют цвет 2–3 раза после открытия.

**Диагноз.** Prime публикует верхние строки (A). Скан уходит дальше; после ~1024 строк слоты direct-mapped store перезаписываются, и видимые строки вытесняются. Любой paint между тиками (блик каретки, WM_PAINT) пересобирает их как B — а B рисует `#include` иначе (препроцессор/строка против nested punct/keyword/string A-тира). Ремонт (`lex_republish_rows`) запускался только после остановки скана, поэтому B держался до конца прохода, затем A. Регресс-тест воспроизвёл: в цикле `WM_TIMER TIMER_SCAN` на одном из тиков `brd_lex_row_spans_ready` для видимых строк = 0, хотя скан ещё идёт.

**Правка.** `lexa_republish_rows` теперь переиздаёт строки **ниже скан-головы** (`row < a_next_row`): они уже просканированы в текущем проходе; строки на голове и под ней не трогаем (под правкой их стек ещё старый). `lex_step` вызывает `lex_repair_visible` в каждом тике, включая тики активного скана, сразу после `lex_scan_budget`, и делает один `InvalidateRect`, если ремонт что-то опубликовал или watermark пересёк вьюпорт. `lex_prime` ремонтирует после prime. Тест переписан: `Edit.LexViewportKeptPublishedDuringScan` — на каждом тике активного скана файла >1024 строк видимые строки остаются published.

**Проверки.** `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3. Golden и VM не затронуты.

**Файлы.** `src/core/lex/brd_lex_a.c/h`, `src/platform/win32/win_edit_input.c`, `tests/test_edit_win32.c`, `docs/notes/lex_a_scheduler.md` §3.1/§5/§6, `handoff_lex_vm_2026-11-11.md`.
## 2026-11-11 — пиннинг видимой полосы (к фиксу тройной перекраски)

Ремонт в каждом тике не гарантирует восстановление всей полосы за один тик на cpp: строка до 3.9 мс Debug, бюджет `LEX_REPAIR_BUDGET_MS` = 3 мс; при массовом вытеснении (скан-голова прошла +1024 строки) часть вьюпорта могла оставаться B до следующих тиков. Добавлен пиннинг: платформа зовёт `brd_lex_pin_rows(doc, vtop, vbot+1)` в `lex_prime`/`lex_step`, а `a_span_store_put` не перезаписывает слот, если в нём лежит строка из пин-диапазона, а новая строка вне него. Видимая полоса больше не вытесняется сканом — B-кадра нет по построению; ремонт остаётся для строк, попавших в store до пиннинга, и для прокрутки в вытесненные области (пин обновляется в следующем тике). Пины сбрасываются в `lexa_release` (attach/detach).

Тест `DocFixture.pin_keeps_viewport_rows`: 1200 строк INI, pin 10..19, полный скан — строки 10..19 остаются published, строка 0 (не пиненная) вытесняется строкой 1024. `test.bat fast` 48/48, `gate.bat` 49/49 + perf 3/3.

Файлы: `src/core/lex/brd_lex_internal.h`, `brd_lex_a.c/h`, `brd_lex.c/h`, `src/platform/win32/win_edit_input.c`, `tests/test_brd_lex_a_doc.c`, `docs/notes/lex_a_scheduler.md` §3.1/§5/§6, `handoff_lex_vm_2026-11-11.md`.
## 2026-11-11 — PHP: имя родителя после extends было без спана

**Симптом.** `assets/3_in_1.php`, строка 50 `final class Button extends BaseComponent`: `BaseComponent` не подсвечивался; при вводе текста в строке 49 (пока строка рисуется B-тиром) становилось «лучше».

**Причина.** Грамматика даёт `entity.other.inherited-class.php` (внутри `class-extends` → `inheritance-single`), а `scope_class` его не знал → kind 0 → спан не эмитится. B-тир красит слово как идентификатор, отсюда «лучше» во время набора.

**Правка.** `entity.other.inherited-class*` → 6 (TYPE) в `tools/gen_lex_vm.py` и `tools/make_lex_a_golden.py`; блобы и golden-фикстуры перегенерированы. Регресс-тест `php_inherited_class_kind` (BaseComponent → K_TYPE). `support.class` не трогали (`php_new_content_delimiters` фиксирует PLAIN).

**Проверки.** Golden 51/51 без изменений (php 100.00/99.6, html 100/100); `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3.

**Файлы.** `tools/gen_lex_vm.py`, `tools/make_lex_a_golden.py`, все `src/core/lex/types/brd_lex_vm_blob_*.c`, `tests/assets/lex_a/*.gold`, `tests/test_brd_lex_a_doc.c`, `docs/notes/lex_a_golden.md`.
## 2026-11-11 — PHP/C++: class-декларация красилась одним цветом (storage vs type)

**Симптом.** `3_in_1.php`, строка 50 `final class Button extends BaseComponent`: вся строка одним цветом; при вводе текста в строке 49 (B-тир) раскраска на миг становится «правильной», после скана снова один цвет.

**Причина.** A-маппинг складывал в kind 6 и storage-ключевые слова (`final`, `class`, `extends`), и имена типов (`Button`, `BaseComponent`): `storage.modifier`/`storage.type.class`/`entity.name.type.class`/`inherited-class` — все 6. B-тир различает keyword (3) и идентификаторы, отсюда «лучше» при вводе. Дополнительно cpp `class` шёл через динамический scope `storage.type.$0.cpp`, который не разворачивается; в oracle vscode-textmate он развёрнут в `storage.type.class.cpp` (иначе падала метрика class в golden).

**Правка.** `scope_class` (обе копии — `gen_lex_vm.py`, `make_lex_a_golden.py`): `storage.modifier*` (кроме `pointer`/`reference`/`array`/`lambda`) → 3; `storage.type.{class,struct,union,enum,interface,trait,function,const,modifier}` → 3; `storage.type.$0/$1` → 3. Остальные `storage.*` (`primitive`/`built-in`/`template`/`integral`/`cast`) и имена типов (`entity.name.type/class`, `support.type`, `entity.other.inherited-class`) → 6. Блобы и goldens перегенерированы.

**Результат.** Строка 50: `final/class/extends` kind 3 (keyword), `Button/BaseComponent` kind 6 (type). C++: `class ... public ...` → 3, `int` → 6. Golden 51/51 без изменений (cpp 99.44/98.4, php 100.00/99.6). Обновлены ожидания `js_kinds`, `language_switch` (переведён на JSON→JS: вендоренные JS/TS одинаковы), `hlsl_cbuffer`, `haxe/as3/cpp_key_constructs`, `nested_span_styles`. `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3.

**Файлы.** `tools/gen_lex_vm.py`, `tools/make_lex_a_golden.py`, все `src/core/lex/types/brd_lex_vm_blob_*.c`, `tests/assets/lex_a/*.gold`, `tests/test_brd_lex.c`, `tests/test_brd_lex_a_doc.c`, `tests/test_render_win32.c`, `docs/notes/lex_a_golden.md`.
## 2026-11-11 — однократный глюк подсветки при открытии (повторный attach после прайма)

**Симптом.** Один раз при открытии `sample.cpp` испортилась раскраска `#include`; 5–6 попыток повторить не дали.

**Причина.** `panes_set_doc`: сначала `win_edit_set_doc` для панелей (внутри `lex_prime` сканирует видимую полосу), затем `highlight_policy_apply` — он вызывал `brd_lex_attach` даже когда язык уже совпадал с установленным при `win_session_install_file`. `brd_lex_attach` делает `lexa_release` + сброс watermark/store, поэтому засканированное A-состояние терялось уже после прайма; до следующего тика TIMER_SCAN вьюпорт рисовался B-тиром (у `#include` B даёт keyword/строку вместо preproc). Видимость зависела от тайминга первого кадра — отсюда «один раз из шести».

**Правка.** `highlight_policy_apply` не переаттачивает язык, если `brd_lex_lang(doc)` уже равен целевому (`policy == 1` — конкретный язык, `policy == 2` — NONE); в `panes_set_doc` политика применяется **до** `win_edit_set_doc`, чтобы прайм шёл уже с финальным языком.

**Проверки.** `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3. Прямого теста на win_main-порядок нет (модуль приложения не линкуется в ctest); регрессия ловится повторным прогоном открытия вручную.

**Файлы.** `src/platform/win32/win_main.c`.
## 2026-11-11 — верхние строки остаются B после прыжка в вытесненную область

**Симптом (повтор).** При правках в `sample.cpp` далеко ниже `#include` строка `<stdlib.h>` и include-блок ниже потеряли A-раскраску (preproc) и остались в B-цветах.

**Причина.** `TIMER_SCAN` взводился только из явных событий (`win_edit_set_doc`/`win_edit_lex_refresh`/edit-note) и самоподдерживался в `scan_step_timer`. После завершения фонового скана и ремонта низа таймер выключался; прыжок (Ctrl+Home) в область, чьи строки были вытеснены из 1024-слотового store, таймер не взводил — `brd_lex_line_view` отдаёт B, а `lex_visible_missing` никто не проверяет. Строки оставались B навсегда до случайного события. Пиннинг/ремонт помогали только когда таймер уже шёл.

**Правка.**
1. `WM_PAINT` после отрисовки вызывает `scan_timer_sync(st)`: кадр, показавший viewport, взводит ремонт, если видимые строки отсутствуют в store.
2. В quiet-window (`scan_step_timer`) ремонт видимых строк выполняется, если core-скан не активен: прыжок чинится в первом тике (~15 мс), а не после 120 мс; тяжёлый скан по-прежнему отложен.
3. Тестовый шов `win_edit_debug_scan_timer`. Тест `Edit.LexViewportAfterEditFarBelow`: 1500 строк, viewport уводится вниз до вытеснения верха, правка, `win_edit_lex_refresh` (таймер выключен), Ctrl+Home, `WM_PAINT` → таймер взведён, тики перепубликуют верх.

**Проверки.** `test.bat fast` 48/48; `gate.bat` 49/49 + perf 3/3.

**Примечание.** Предыдущая правка порядка `panes_set_doc`/`highlight_policy_apply` (attach до прайма, без повторного attach) остаётся полезной, но этот симптом вызван не ею.

**Файлы.** `src/platform/win32/win_edit_input.c`, `win_edit_ctl.c`, `win_edit.h`, `tests/test_edit_win32.c`, `docs/notes/lex_a_scheduler.md` §3.1/§6, `handoff_lex_vm_2026-11-11.md`.
