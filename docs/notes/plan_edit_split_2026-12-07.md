# План: разрез `brd_edit_state.c` (C1)

Источник: `handoff_core_fixes_2026-12-07.md` §5 п.2, `plan_core_fixes_2026-12-07.md` §C1.
Код этим документом не меняется. Цель — механически разделить 6494 строки
на домены без изменения поведения; публичный API `brd_edit_state.h` и
порядок вызовов не трогаются. Оракул — `test_edit_replay` (байтовое
равенство), `test_edit_state`, `test_tty_app`, win/mac edit-тесты.

## 0. Инварианты

- **Один срез — один коммит.** После каждого среза: сборка Debug,
  `ctest -LE perf`, затем следующий срез. В конце C1 — DebugAsan.
- **Только перенос.** Тела функций переносятся байт-в-байт; меняется
  только `static` → внешняя компоновка у общих хелперов. Никаких
  переименований (кроме префиксов, если появится коллизия), переписываний
  и «улучшений по ходу».
- **`brd_edit_state_internal.h`** — единственное место общих объявлений
  между новыми TU. Публичный заголовок не расширяется. Заголовок
  включает `brd_edit_state.h`; новые `.c` включают только его.
- **Имена `es_*` сохраняются.** Внутренние функции становятся
  linkable-символами ядра; это осознанно (альтернатива — giant header с
  `static inline` не нужна).
- **Префикс при выходе наружу.** Любой хелпер, который перестаёт быть
  `static`, получает префикс `es_` (`wrap_on` → `es_wrap_on` и т. п.).
  Причина — плоское пространство имён: `src/platform/win32/win_edit_view.c`
  уже определяет глобальные `wrap_on`, `edit_cell_of_col`, `scroll_to_rows`,
  `scroll_to_cells`, `wrap_caret_cell`, `wrap_caret_visual`, `max_scroll_h`,
  `clamp_scroll`, `col_of_cell`, `ensure_caret_visible`, `sel_snap_of`;
  Win32-приложение линкует их вместе с ядром, и одноимённый глобальный
  символ ядра даст duplicate symbol. Перед каждым срезом — повторная
  сверка имён с `src/platform/win32/*.c`.
- **CMake:** новые файлы добавляются в `BRED4_CORE_SOURCES`; оба
  OBJECT-таргета (`bred4_core_objs`, `bred4_core_test_objs`) подхватят их
  автоматически.
- **Чистый перенос без `#include`-мусора:** каждый новый TU получает
  минимальный набор include; лишние заголовки не добавлять.
- **Окончания строк.** `brd_edit_state.c` — LF. Serena в этом репозитории
  настроена на CRLF и перевернёт файл целиком, поэтому LF-файлы править
  built-in Edit/Write, а после среза проверять
  `git ls-files --eol` и `git diff --numstat`.

## 1. Карта секций и рёбра зависимостей

Секции по маркерам `/* ── ... ── */`; рёбра посчитаны сканером по
определениям и использованиям в `brd_edit_state.c` (x — число ссылок).

| Секция | Строки | Внешние зависимости (кроме публичного API) |
|---|---|---|
| helpers | 54–94 | — |
| wrap_impl | 95–299 | `edit_cell_of_col`, `wrap_on` |
| bracket | 300–361 | — |
| caret_goal | 362–490 | `bracket_refresh`, `col_of_cell`, `edit_cell_of_col`, `wrap_on` |
| scroll | 491–559 | `es_wrap_anchor_reseat`, `es_wrap_measure_viewport`, `wrap_on`, margin-макросы |
| reveal | 560–728 | `brd_edit_set_caret`, `clamp_scroll`, `max_scroll_*`, `scroll_to_*`, `wrap_caret_*`, `wrap_on` |
| wrap_public | 729–914 | `caret_in_viewport`, `set_caret`, `clamp_scroll`, `drop_block`, `ensure_caret_visible`, `es_wrap_*`, `scroll_to_rows`, `wrap_caret_visual`, `wrap_on` |
| env | 915–955 | `bracket_refresh`, `caret_in_viewport`, `set_caret`, `clamp_scroll`, `ensure_caret_visible` |
| movement | 956–1398 | `finish_caret`, `set_caret[_cell]`, `col_of_cell`, `col_step_portable`, `drop_block`, `edit_cell_of_col`, `es_block_{collapse_to_cell,move}`, `goal_sync_layout`, `line_len_of`, `wrap_caret_visual`, `wrap_on` |
| snapshot | 1399–1514 | `brd_edit_set_caret` |
| notes | 1515–1538 | `finish_caret`, `set_caret` |
| wrap_note | 1539–1664 | `edit_cell_of_col`, `es_wrap_anchor_reseat`, `wrap_on` |
| range_notes | 1665–1752 | `es_wrap_note_edit` |
| txn | 1753–1886 | `drop_block`, `es_after_edit`, `es_range_delete_ei`, `es_wrap_note_edit`, `notify_doc_*`, `sel_snap_of` |
| typing | 1887–2234 | `col_of_cell`, `drop_block`, `es_after_edit`, `es_block_{axis_*,replace,is_axis}`, `es_txn_*`, `notify_doc_changed`, `sel_snap_of`, `wrap_on` |
| line_cmds | 2235–2354 | `drop_block`, `es_txn_*`, `goal_of_caret`, `sel_snap_of` |
| mouse | 2355–2800 | `finish_caret`, `set_caret[_cell]`, `caret_cluster_strict`, `drop_block`, `edit_cell_of_col`, `es_block_is_axis`, `es_block_set_active`, `es_block_tab`, `es_indent_lines`, `es_line_command_rows`, `es_replace_tab_edit`, `es_txn_*`, `es_type_cp`, `es_wrap_note_edit`, `notify_doc_changed`, `sel_snap_of`, `wrap_on` |
| deletes | 2801–3019 | `finish_caret`, `set_caret[_cell]`, `caret_*`, `col_step_portable`, `drop_block`, `es_after_edit`, `es_*_ei`, `es_delete_selection`, `es_stream_selected_rows`, `es_wrap_note_edit`, `notify_doc_changed`, `sel_snap_of`, `word_move` |
| undo | 3020–3201 | `finish_caret`, `es_after_edit`, `es_*_ei`, `es_snap_has_sel`, `es_wrap_note_edit`, `goal_of_caret`, `notify_doc_note`, `restore_sel_state` |
| escape_nav | 3202–3255 | `finish_caret`, `set_caret`, `drop_block` |
| commands | 3256–3380 | `es_backspace`, `es_block_*`, `es_convert_indent_lines`, `es_delete_*`, `es_find_*`, `es_handle_tab`, `es_indent_lines`, `es_trim_trailing_ws`, `es_type_*`, `es_undo_redo`, `scroll_to_*` |
| seal_misc | 3381–3429 | `bracket_refresh`, `clamp_scroll`, `es_wrap_note_edit`, `goal_of_caret` |
| block | 3430–4925 | `finish_caret`, `set_caret[_cell]`, `drop_block`, `es_block_*` (forward-декларации), `es_block_set_active`, `notify_doc_changed`, `sel_snap_of`, `wrap_on` |
| clipboard | 4926–5320 | `edit_cell_of_col`, `es_after_edit`, `es_block_copy_text`, `es_block_delete`, `es_delete_selection`, `es_paste_cells_from`, `es_txn_*`, `wrap_on` |
| paste | 5321–5577 | `caret_cluster_strict`, `drop_block`, `es_after_edit`, `es_block_paste_rows`, `es_clip_*`, `es_paste_*`, `es_range_*`, `es_txn_*`, `es_wrap_note_edit`, `notify_doc_changed`, `sel_snap_of`, `wrap_on` |
| find | 5578–6013 | `finish_caret`, `set_caret`, `drop_block`, `edit_cell_of_col`, `scroll_to_cells`, `scroll_to_rows`, `wrap_on`, `ES_MATCH_PEEK_CELLS` |
| lifecycle | 6015–6058 | `bracket_refresh`, `goal_of_caret` |
| persist | 6059–6313 | `set_caret[_cell]`, `brd_edit_wrap_sync`, `clamp_scroll`, `edit_cell_of_col`, `ensure_caret_visible`, `es_wrap_*`, `wrap_caret_cell`, `wrap_on` |
| view_entry | 6314–6424 | `bracket_refresh`, `set_caret`, `clamp_scroll`, `ensure_caret_visible`, `es_restore_*`, `es_snap_col`, `es_wrap_*`, `goal_of_caret`, `wrap_on` |
| reload | 6425–6494 | `es_capture/restore_persist`, `es_persist_affinity`, `es_restore_source` |

Вывод: файл уже сгруппирован по доменам; рёбра идут от «листовых»
секций к общим хелперам. Первый срез — `find`: у него нет входящих
рёбер из других секций и всего пять общих зависимостей.

## 2. Срезы

### S1. `brd_edit_find.c` — find/match/reveal (5578–6013, 436 строк)

**Переносится.** `find_fresh`, `find_total_fresh`, `find_start_point`,
`es_match_cells`, `es_match_visible_cells`, `brd_edit_reveal_match`,
`brd_edit_select_match`, `es_find_run`, `brd_edit_find`,
`brd_edit_find_next`, `brd_edit_find_total`, `brd_edit_find_collect`,
`brd_edit_find_live`, `brd_edit_find_state`, `brd_edit_find_hit`,
`brd_edit_find_clear`, `brd_edit_find_total_clear`.

**`brd_edit_state_internal.h` (минимум для S1).**
Пять хелперов снимаются со `static` и получают префикс:
`wrap_on` → `es_wrap_on`, `edit_cell_of_col` → `es_edit_cell_of_col`,
`scroll_to_rows` → `es_scroll_to_rows`, `scroll_to_cells` →
`es_scroll_to_cells`, `drop_block` → `es_drop_block`; все вызовы в
`brd_edit_state.c` переименовываются. `drop_block` в Win32 не
встречается, но префикс даётся для единообразия.

**`ES_MATCH_PEEK_CELLS`.** Единственный потребитель — find (4 ссылки),
поэтому макрос остаётся в `brd_edit_find.c`, а не переезжает в общий
заголовок.

**Include.** `brd_edit_state_internal.h` (тянет публичный заголовок,
`brd_search.h`, `brd_wrap.h`, `brd_view.h`), `<string.h>` (`memset`).

**CMake.** `src/core/brd_edit_find.c` в `BRED4_CORE_SOURCES`.

**Критерий.** `test_edit_state` (find-кейсы), `test_edit_replay`,
`test_tty_app`, `test_edit_win32`/`test_edit_mac` — без изменений;
`brd_edit_state.c` теряет 437 строк; новых предупреждений нет.

### S2. `brd_edit_persist.c` — persist + view entry + reload (6059–6494)

Секции persist/view_entry/reload идут подряд и связаны только между
собой. В internal header добавляются: `es_snap_col`, `es_restore_view`,
`es_restore_view_at_cell`, `es_restore_source`, `es_persist_affinity`,
`es_wrap_anchor_clear`, `es_wrap_anchor_reseat`, `es_wrap_ensure_layout`,
`es_wrap_measure_viewport`, `ensure_caret_visible`, `clamp_scroll`,
`edit_cell_of_col`, `wrap_caret_cell`, `wrap_on`. Публичный
`brd_edit_wrap_sync` уже в заголовке.

**Риск.** `es_restore_view`/`es_restore_view_at_cell` вызываются только
из публичных обёрток в том же TU (`brd_edit_restore_view[_at_cell]`);
внешних потребителей нет. Хелперы без префикса, пересекающиеся с
Win32 (`clamp_scroll`, `ensure_caret_visible`, `wrap_caret_cell`,
`wrap_caret_visual`), переименовать в `es_*`.

### S3. `brd_edit_block.c` — block/axis (3430–4925)

Из верхних forward-деклараций (31–51) десять функций блока уходят в
internal header; из файла удаляются. Внутренние зависимости, остающиеся
в core: `sel_snap_of`, `notify_doc_changed`, `es_block_set_active`
(секция line_cmds). Порядок S3 после S1/S2, до S4: clipboard/paste
вызывают `es_block_copy_text`, `es_paste_cells_from`,
`es_block_paste_rows`.

### S4. `brd_edit_clip.c` — clipboard + paste (4926–5577)

Зависит от блока (S3), txn/range-notes/snapshot, `es_after_edit`.
`es_paste_cells_from` определён в секции block и уже доступен через
internal header.

### S5. `brd_edit_wrap.c` — wrap impl + public wrappers + wrap note

Секции wrap_impl (95–299), wrap_public (729–914), wrap_note
(1539–1664). Зависимости: helpers, scroll (`clamp_scroll`,
`scroll_to_rows`), reveal (`ensure_caret_visible`, `caret_in_viewport`,
`drop_block`), `brd_edit_set_caret`, `es_after_edit` (нет — wrap_note
использует только `edit_cell_of_col` и reseat). После S5 `scroll`
ссылается на wrap-хелперы через internal header.

### S6. `brd_edit_move.c` — helpers + caret/goal + scroll + reveal + movement

Секции helpers (54–94), caret_goal (362–490), scroll (491–559), reveal
(560–728), movement (956–1398). Зависит от блока (S3: `es_block_move`,
`es_block_collapse_to_cell`) и wrap (S5). Публичные `brd_edit_set_caret`,
`brd_edit_set_caret_cell`, `brd_edit_finish_caret`, `brd_edit_reveal_caret`,
scroll-обёртки остаются в публичном заголовке без изменений.

### S7. `brd_edit_core.c` — остаток

env setters, snapshot, notes, range_notes, txn, typing, line_cmds, mouse,
deletes, undo, escape_nav, commands, seal_misc, lifecycle. После S1–S6
~2900 строк. Дальнейшее дробление (typing/deletes/commands/mouse в
отдельные TU) — отдельный необязательный шаг, не входит в критерий C1.

## 3. Проверка после каждого среза

```sh
cd /Users/gladiator/Documents/work/cpp/bred4
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
git diff --numstat          # ожидание: только перемещённые строки
git ls-files --eol <файлы>  # LF не перевёрнут в CRLF
```

Точечно: `ctest --test-dir build -R 'test_edit_state|test_edit_replay|test_tty_app'`.
В конце C1: `./build.sh DebugAsan` и
`ctest --test-dir build/DebugAsan -LE perf --output-on-failure`.

**Скан коллизий (перед каждым срезом).** Имена всех хелперов, теряющих
`static`, сверить с глобальными определениями `src/platform/win32/*.c`;
совпадение → префикс `es_`, иначе Windows-линковка упадёт на duplicate
symbol (mac-гейт этого не увидит).

**Критерий выхода C1.** Ни один тест не изменил ожиданий; replay
совпадает байт-в-байт; `brd_edit_state.c` содержит только S7-секции;
публичный заголовок не изменён (кроме, при необходимости, комментариев).

## 4. Риски и откаты

- **Ошибка переноса** ловится компиляцией (неизвестный символ) и replay.
  При расхождении — откат одного среза (`git revert`), файл остаётся
  рабочим.
- **Порядок срезов** выбран по рёбрам; менять местами S3/S4 нельзя
  (clip зависит от block), S5/S6 можно менять только вместе с
  объявлениями.
- **CRLF-ловушка Serena** — см. §0; после каждого среза проверять eol.
- **Win32-сборка** не проверяется на mac; перенос не меняет
  платформенных вызовов, но окончательная проверка — `build.bat Debug`
  на Windows-машине.

## 5. Что не входит

- Переименование `es_*` и смена публичного API.
- Дробление S7 сверх перечисленного.
- C2b (конструкторы/`BrdEditKind`), C3 (TTY/win на core-жесты) — после
  C1, отдельными планами.

## 6. Статус (2026-12-07)

C1 выполнен полностью, срезами S1–S7; после каждого среза сборка,
`ctest -LE perf` и проверка байтового равенства переноса (скрипт
сравнивал результат с HEAD после тех же переименований). Итог:

| Срез | Файл | Строк | Коммит |
|---|---|---|---|
| S1 | `brd_edit_find.c` | 442 | `60aff13` |
| S2 | `brd_edit_persist.c` | 444 | `60a1cad` |
| S3 | `brd_edit_block.c` | 1507 | `6e492dc` |
| S4 | `brd_edit_clip.c` | 662 | `fbdefdf` |
| S5 | `brd_edit_wrap.c` | 524 | `a3abced` |
| S6 | `brd_edit_move.c` | 859 | `08eadf9` |
| S7 | `brd_edit_core.c` (переименование остатка) | 2060 | этим коммитом |

`brd_edit_state_internal.h` — 101 строка. Публичный `brd_edit_state.h`
не менялся. Гейты: Debug `ctest -LE perf` 62/62, DebugAsan 50/50.
Переименованные при выходе наружу хелперы: `es_wrap_on`,
`es_edit_cell_of_col`, `es_scroll_to_rows/cells`, `es_drop_block`,
`es_clamp_scroll`, `es_ensure_caret_visible`, `es_wrap_caret_cell/visual`,
`es_goal_of_caret`, `es_bracket_refresh`, `es_col_of_cell`,
`es_col_step_portable`, `es_sel_snap_of`, `es_notify_doc_changed`,
`es_caret_cluster_strict`, `es_word_move`. Windows-сборка не
запускалась; link-коллизии исключены сверкой с `win_edit_view.c`.
Следующий пункт handoff — C2b (конструкторы/`BrdEditKind`).
