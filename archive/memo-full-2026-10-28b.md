
## 2026-10-28 — Recent: сокращение путей

**Меню.** `brief_path` заменён на `win_mru_brief_path` (`WIN_MRU_BRIEF_CHARS` = 64): сохраняются корень (`C:\`, `\\server\share\`) и имя файла, середина — `...` (логика как `DT_PATH_ELLIPSIS` в тостах); слишком длинное имя режется по хвосту. Тест `MruBrief.KeepsRootAndLeaf` (drive/UNC/длинное имя). Debug `/W4` чисто, ctest 26/26. История до этой записи — `archive/memo-full-2026-10-28.md`.

## 2026-10-28 — кодировка в Recent (settings v2)

**Формат.** `settings.ini` → `version=2`; запись: `used_ft ... v_scroll encoding path`, encoding = `-1` (auto) или `BrdEncoding` 0..5. v1 не читается: старый файл отвергается, список один раз сбрасывается. Парсер: строго v2, 7 полей до пути; невалидный encoding → auto; неизвестная версия → отказ. Атомарность/merge не менялись.

**Семантика.** `DocMeta.mru_encoding` — запрошенная кодировка: load → `enc_auto ? auto : enc` (`enc_auto` фиксируется до автодетекта), recovery → `save_encoding`, Save/Save As → фактическая enc, Reload As доезжает через capture. `mru_open_entry` передаёт сохранённое значение в `doc_open_with_recovery` (auto → `BRD_DET_AUTO`); recovery приоритетнее. Auto не «замораживается» в детектированное значение.

**Проверки.** Debug `/W4` чисто, ctest 26/26: v2 roundtrip CP1251/auto, invalid→auto, merge с encoding, отказ v1-файла с самовосстановлением в v2, capture обновляет кодировку. `bred4.exe` не запускался: ручная приёмка (Open CP1251 → Recent, Auto, Reload As, Save As) ждёт разрешения.

## 2026-10-28 — Recent: 16 записей, метки 0-9/a-f

**MRU.** `BRD_MRU_CAP` 10 → 16; пункты меню нумеруются `0..9`, затем `a..f` (новейший — `0`). Диапазон команд `IDM_FILE_MRU_FIRST..LAST` (310..325) расширился автоматически; формат `settings.ini` не менялся — cap это политика, а не формат. Тесты cap/merge обновлены. Debug `/W4` чисто, ctest 26/26.

## 2026-10-28 — аудит fallback битых байтов (escape/×)

**Как устроено.** Внутреннее представление — UTF-8 + escape'ы U+DC00–U+DCFF (`brd_wtf8.h:10-28`), один escape на исходный байт; UTF-16 декодируется юнитами: валидная пара — кодпоинт, непарный суррогат — два escape'а, нечётный хвост — один (`brd_wtf8.c:150-188`). Escape — отдельный кластер в 1 клетку (`brd_cluster.c:52-56`); `brd_grid_slice_to_utf16` подставляет `×` U+00D7 и marker=4 (`brd_grid.c:364-394`), рендер рисует marker!=0 тускло. Отдельно `win_main.c:540-542` проверяет `len & 1` для UTF-16 и показывает тост; это единственная «детекция» на уровне UI. Save в ту же кодировку пишет сырой байт, в другую — `?` со счётчиком (`brd_save.c:52-69`); copy и статус-бар дают U+FFFD (`win_edit.c:880`, `win_edit.c:2609-2610`).

**Найдено (код не менялся).** (1) Диагностика — прокси по чётности: битый UTF-8, чётный UTF-16 с непарным суррогатом (`41 00 00 D8` → два `×`, ноль тостов) и force-UTF-16 на бинарнике тостов не дают; preview диалога открытия декодирует слайс 64 КБ и может показать фантомный `×` на обрыве; recovery-путь тост не показывает. (2) Один `×`/marker=4 означает и escape, и «валидный узкий кластер не влез в сетку» (`brd_render_coerce_cells`); `brd_grid.h:76` всё ещё пишет «4 = escape (always)»; экран `×`, статус и copy — U+FFFD, save — сырой байт или `?`; ZWSP-цикл в renderer (`win_edit_renderer_d2d.c:389-390`) мёртв, т.к. single_unit требует len==1. (3) Правка после нечётного хвоста: `41 00 41` + ввод `B` + Ctrl+S в UTF-16 даёт `41 00 41 42 00` → после перезагрузки `A` + U+4241 + `×`; «same encoding = byte-exact» верно только пока escape остаётся последним. (4) `detect_binary` для UTF-16 всегда false, в т.ч. force. (5) `brd_wtf8_decode` всегда malloc'ит 3× raw вне пула (peak raw+3×). (6) Кодек — не WTF-8, а surrogateescape; настоящие WTF-8-последовательности отвергаются, инвариант «escape только из decode» держится соглашением. (7) Тесты: платформенное условие тоста не покрыто, нет теста save-after-append, PNG-кейс env-gated; план обещал glyph_count, реализован single_unit+ширина.

**Рекомендации.** Считать escape'ы в decode (`BrdFile.escape_count`/`odd_tail`) и вести тосты от факта, а не от `len & 1`; разделить marker escape/overwide; закрыть правку после хвоста (запрет вставки после escape или предупреждение при save); UTF-16-aware binary detection; убрать безусловную 3× аллокацию. SVN и код не трогались.

## 2026-10-28 — escape/fallback P1: диагностика и удаление overwide

**Кодек.** `brd_wtf8_decode` получил необязательный `uint32_t *escape_count` (счётчик в существующем `emit_escape`, без второго прохода и без `decode_ex`); 17 вызовов обновлены механически (`brd_file.c` — `&escape_count`, тесты — `NULL`). `BrdFile` получил `escape_count` и `odd_tail` (чётность тела после BOM), `brd_file.c` заполняет их при загрузке; `win_main.c` больше не считает `len & 1`.

**is_binary.** Для UTF-16 детект не отключён: после декодирования `detect_binary_utf16` смотрит реальный NUL-скан по внутреннему тексту, долю control-байтов (кроме `\t\r\n`) и escape'ов с абсолютным порогом; одиночный хвост/суррогат не делает файл бинарным. Для UTF-16 `is_binary` идёт только в статус `bin`, без нового тоста; для байтовых кодировок прежний тост.

**Снимок.** `BRD_SNAPSHOT_VERSION` 2, заголовок 32 байта, поля `odd_tail`/`escape_count`; старой совместимости нет, тест на отказ v1 не писался (v1-файлов не существует). `win_recovery.c` минимум 32.

**UI.** Пятая часть статус-бара: `×N` при `escape_count > 0` (после первой правки — `×` без числа), `bin` при `is_binary`; `layout_children` на 5 частей. `win_edit_get_char_at_caret` возвращает `U+DCxx`, статус показывает `byte 0xXX` вместо ложного `U+FFFD`. `Odd file size` переведён на `file->odd_tail`.

**Overwide.** Удалены `brd_render_coerce_cells`, `cp_is_format`, `BrdCoerceCells`, `coerce_cells_policy` и PNG-кейс `odd_malayalam`; `coerce_segment` снова берёт map_cells для широких кластеров и `lround(w/cell_w)` с потолком 2 для узких. `×` снова означает только недекодируемый байт. Старый эталон `odd_malayalam_final.png` → `archive/odd_malayalam_final_pre_p1_2026-10-28.png`; входные 3 байта остаются в `temp/` как репро P3. Известное ограничение — валидный узкий кластер, который шрифт шейпит шире клетки, снова может занимать 2 клетки/наезжать; политика ширины скриптов — P3.

**Save.** `BrdSaveStats.odd_tail_shifted`: для UTF-16 отслеживается нечётный run escape-байтов, после которого идёт реальный юнит; один предупреждающий тост при сохранении (байты точны, но при следующей загрузке текст после escape переинтерпретируется). Правка не блокируется — bin-файлы остаются редактируемыми.

**Preview.** `brd_file_detect_bom` сделан публичным (используется загрузкой и превью); `brd_file_slice_complete_len` обрезает 64-КБ слайс до полной UTF-8-последовательности/UTF-16-юнита. Обрезка только если файл больше прочитанного слайса; невалидная последовательность, не похожая на обрыв, остаётся.

**Тесты/доки.** Debug `/W4` чисто (только прежние C4996/C4100 в `test_brd_doc.c`), ctest 26/26. Добавлены `LoadDiagnostics*`, `Utf16BinaryDetection`, `SliceCompleteLen`, `LoadDiagnosticsRoundTrip`, `OddTailUnchangedIsNotFlagged`, `OddTailAppendIsFlagged`. Аудит — `docs/notes/audit_2026-10-28.md`; обновлены `PLAN.md`/`ARCHITECTURE.md`/`handoff_acceptance_m5_continue.md`. `bred4.exe` не запускался; SVN не трогался.

## 2026-10-28 — escape/fallback P2: live-счётчик, Search-меню, clipboard, is_binary

**Счётчик.** `BrdDoc.escape_count` — живой; инициализируется из `BrdFile.escape_count`, меняется дельтами в `insert_bytes`/`overwrite_cp`/`backspace`/`delete_fwd`/`delete_range_content`/`insert_range_content` и single-line undo/redo. Статический `count_escapes_in` ищет точный паттерн `ED B0..BF 80..BF`; `brd_doc_recount_escapes` — O(n) oracle для тестов. Snapshot v2 пишет `doc->escape_count`; статус-бар `×N`/`bin` теперь live и обновляется из `BRED4WM_DOC_CHANGED`; `g_load_version` удалён.

**Навигация.** `brd_doc_find_escape` (forward/backward, без wrap, текущий escape пропускается), команды `BRED4CMD_NEXT/PREV_UNDECODABLE`, новое верхнеуровневое меню `&Search` (File → Search → Debug) с двумя пунктами без hotkeys; F3 не занята. Пункты серые при `escape_count == 0`; `exec_find_escape` ставит каретку/anchors и делает reveal, при отсутствии — тост `No undecodable byte found.`.

**Clipboard.** Политика `U+FFFD` закреплена тестом через `win_edit_debug_clip_units` (escape + CRLF + emoji); byte-exact private-format — backlog.

**is_binary.** `Utf16BinaryProbe` читает первые 64 КБ `test_core.exe` (только чтение, без запуска) и проверяет `is_binary`; текстовые кейсы остаются не-бинарными, пороги менять не пришлось.

**Проверка.** Debug `/W4` чисто (прежние C4996/C4100 в `test_brd_doc.c`), ctest 26/26. Новые тесты: `EscapeCounterEditsAndUndo`, `EscapeCounterBlockAndLineOps`, `FindEscapeForwardBackward`, `LiveEscapeCountRoundTrip`, `ClipboardUnitsMapEscapesToFffd`, `Utf16BinaryProbe`. Доки: audit note §7, PLAN/ARCHITECTURE. `bred4.exe` не запускался; SVN не трогался.

## 2026-10-28 — handoff P3: ширина скриптов

Создан `docs/notes/handoff_p3_width_policy.md` для следующей задачи: заменить удалённую overwide-подмену нормальной политикой ширины (рекомендация — таблица скриптов в core, Malayalam первым шагом), плюс P3 backlog: многоюнитовые кластеры, 3× память декодера, имя/инвариант `brd_wtf8`, поиск по `×`, тестовый шов тостов, доки. Зафиксированы repro `temp/odd_malayalam.bin` (3 байта, force UTF-16 LE), старый эталон в `archive/odd_malayalam_final_pre_p1_2026-10-28.png`, текущее состояние P1/P2 (Debug `/W4`, ctest 26/26).
## 2026-10-28 — P3: core-таблица ширин (без DirectWrite)

**Политика.** Вместо Malayalam-specific таблицы — общий консервативный классификатор `brd_width_cells` (`src/core/brd_width.c/h`): явный список 1-клеточных диапазонов (латиница/Latin-1/Ext-A/B, IPA, combining, греческий, кириллица и расширения, общая пунктуация, стрелки, математика, letterlike, геометрия, рамки/блоки, половинные катаканы, невидимки); всё остальное — 2 клетки. EAW W/F всегда 2; переоценка (Malayalam/Indic/Arabic, `2600–27BF`, редкие supplemental-блоки, private-use/unassigned) намеренная.

**Кластеризация/рендер.** `brd_cluster_next` берёт `cells` из `brd_width_cells`; половинная катакана + дакутэн получает 2 клетки в core; TAB/ESCAPE/RI/ZWJ/VS16 не менялись. Рендерер больше не измеряет ширину: `coerce_segment`/`GetClusterMetrics` для ширины удалены, spans заполняются из карты (`left = first_cell*cell_w`, `width = cells*cell_w`); DirectWrite остаётся только для шейпинга/отрисовки. `BrdClusterMetrics`/`brd_dw_text_layout_cluster_metrics` удалены как мёртвый код.

**Тесты/проверка.** Новый `test_brd_width` (точечные + sweep 0..10FFFF); `test_brd_cluster`: Malayalam U+0D0A → 2, половинная катакана + дакутэн → 2; `test_brd_grid`: odd_malayalam-репро (U+0D0A + escape) — карта 2+1, `max_cells 3`, `col_of_cell`; `test_render_win32`: `aഊb` — 2-клеточный слот, клики/EOL/`max_cells` согласованы; `stress_noncanonical_sequences` обновлён: отдельный ZWJ держит 1 клетку (старое измерение раздувало до 2). Debug `/W4` чисто (только прежние C4996/C4100 в `test_brd_doc.c`), ctest **27/27**. PNG: `temp/malayalam_pre.png` (наезд) → `temp/malayalam_post.png` (2 клетки, `b` виден); строка `→ ≤ ™ € ■` осталась узкой. `bred4.exe` не запускался; SVN не трогался. Известное ограничение: baseline/fallback-роутинг неподдерживаемых скриптов не менялся — Malayalam остаётся в `FONT_BASE`, возможен подъём базовой линии сегмента.
## 2026-10-28 — P3-фикс: точная таблица покрытия ширин

**Причина.** Блочный 1-клеточный whitelist не соответствует покрытию Consolas: `U+2460–2473` (`①–⑩`) есть, `U+2474+` (`⑴`…) нет; `U+2153–215E` (дроби) есть, `U+2160+` (`Ⅰ`…) нет; `U+200C/200D/FEFF/FE0F` в шрифте есть, но `show_invisibles` заменяет их на `U+FFFD`, которого в Consolas нет (fallback ≈1.7 клетки). Ромбики и `⑴⑵⑶`/`Ⅰ–Ⅴ` наезжали на соседей.

**Решение.** `tools/gen_width_table.py` (fontTools: cmap + hmtx, cell advance по `M`, `round(advance/cell) == 1`) сгенерировал `src/core/brd_width_table.c/h`: 2482 кодпоинта, 114 диапазонов. `brd_width_cells`: baseless invisibles → 2; emoji-модификаторы → 2; EAW W/F → 2; Grapheme_Extend → 1; halfwidth `FF61–FFDC`/`FFE8–FFEE` → 1; таблица → 1; иначе 2. `brd_invis.c/h` — общий `brd_invis_base` для `brd_grid.c` и `brd_width.c`; `brd_cluster_next`/рендерер не менялись.

**Тесты/проверка.** `test_brd_width` samples/sweep обновлены; `standalone_invisibles` → 2; новый `number_forms_and_enclosed` (`2160`/`2474` → 2, `2460`/`2153` → 1); `invisible_clusters_hold_cells` → ширины `{1,2,1,2,1}`; `stress_noncanonical_sequences` — ZWJ снова 2; новый `render.width_regressions` читает реальные foo3/foo4, ищет строки по содержимому (смешанные EOL), проверяет line cells 16/57, step widths и слоты; `BRED4_PNG_ROW` для PNG. Debug `/W4` чисто (прежние C4996/C4100 в `test_brd_doc.c`), ctest **27/27** (один прогон `sample_minified_two_pane` дал 501.09 ms при пороге 500 — тайминговый шум, повтор 367 ms / 29 passed). PNG: `temp/foo3_invis.png` — ромбики 2 клетки, `b`/`c` видны; `temp/foo4_numbers.png` — `①–⑩` узкие, `⑴⑵⑶` и `Ⅰ–Ⅴ` по 2 клетки. `bred4.exe` не запускался; SVN не трогался. Per-font таблицы (Cascadia/Courier) и Win7-проверка — backlog/M8.
## 2026-10-28 — P3.3/P3.4: точный декодер, escape-инвариант, вынос глифов, brd_sesc

**P3.3 (память декодера).** `brd_sesc_decode` (бывший `brd_wtf8_decode`) теперь делает счётный и записывающий проходы одним кодом, аллоцирует ровно `need + 2` с нулевым padding; `BRD_WTF8_DEC_MAX` удалён. Добавлен `bench_decode_mem_win32` (не ctest): 256 MiB ASCII — private +256 MiB (было +768), peak 515 MiB (было ~1027); 3×-выход (invalid UTF-8 / CP box) по-прежнему ~1 GiB, это неизбежно; CP1251 box 256 MiB ~3.5 s. `test_brd_sesc` проверяет точные размеры и аллокацию (CRT checkpoint).

**P3.4.1 (escape-инвариант).** Добавлены `brd_sesc_audit` и `brd_doc_validate/verify`: канонический UTF-8, только `ED B0..B3 80..BF` как escape'ы, сверка `escape_count`. `count_escapes_in` сужен с `ED B0..BF` до `ED B0..B3`. Snapshot всегда пересчитывает счётчик из тела и отвергает невалидное тело (recovery логирует отказ). Добавлен `brd_doc_insert_external_bytes`: внешний UTF-8 санитизируется, суррогаты/escape'ы/битые байты → U+FFFD; trusted `brd_doc_insert_bytes` сохраняет escape'ы. Debug-проверки: load (decode→encode round-trip), save, snapshot, вставки; `ASSERT_ESCAPES` дополнен validate. `win_edit_debug_set_selection` теперь снапит колонки к границе кластера — InvariantSweep больше не рвёт UTF-8.

**P3.4.2 (глифы).** `brd_grid_slice_to_utf16` и `BrdSliceCluster` удалены из core; выбор глифов/`dim` перенесён в `src/render/win_edit_glyphs.c` (`BrdDisplayCluster`), core отдаёт cells/kind/byte offsets. Новый `test_render_glyphs` (ctest 28-й). PNG `malayalam`, `foo3`, `foo4` до/после выноса совпали байт-в-байт.

**P3.4.3 (имя).** `brd_wtf8` переименован в `brd_sesc` (`brd_sesc.c/h`, `test_brd_sesc`, suite `sesc`); `BRD_ESC_*` сохранены; текущие доки — «UTF-8 + surrogateescape (PEP 383)», endpoint `ED B3 BF`. Исторические audit/legacy-заметки оставлены как есть.

**Проверка.** Debug `/W4` чисто (только прежние C4996/C4100 в `test_brd_doc.c`), ctest **28/28**, monkey зелёные. `bred4.exe` не запускался; SVN не трогался. Для переименованных файлов автору нужен `svn add`/`svn rm`; новые файлы — `tools/gen_width_table.py`, `src/core/brd_width_table.*`, `src/core/brd_invis.*`, `src/core/brd_sesc.*`, `src/render/win_edit_glyphs.*`, `tests/test_render_glyphs.c`, `tests/bench_decode_mem_win32.c`, `assets/malayalam.txt`.
## 2026-10-28 — P3-хвосты: план сохранён

**План.** Создан `docs/notes/handoff_p3_tails.md`: P3.2 (общие multi-unit кластеры) — backlog для целевых языков/emoji/CJK с триггером «реальный наезд»; per-font/Win7 — backlog/M8; P3.5 (поиск/замена, видимый `×`) — отложено до M7; Stage 2 (configurable glyph policy, D3D/GDI hooks) — backlog; P3.6b закрыт на numeric-уровне (`test_render_win32`/`test_render_glyphs` в ctest, PNG manual); P3.6c soak — backlog. Активные работы следующей задачи: P3.6a toast-шов (`WIN_TOAST_TEST`, тесты block-copy/no-escape) и P3.7 доки/backlog.

**Состояние.** Код в этом шаге не менялся; последняя проверка — Debug `/W4`, ctest 28/28. `bred4.exe` не запускался, SVN не трогался.
