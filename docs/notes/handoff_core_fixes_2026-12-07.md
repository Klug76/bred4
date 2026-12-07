# Handoff: core-аудит и фиксы — 2026-12-07

Снапшот: **P1 (A1–A3) закрыт**, **B1/B2/B4 закрыты**, **C2a
(валидатор `BrdEditInfo`) закрыт**. B3 (`_Atomic`) ждёт
MSVC/Windows-проверки; B5 отложен; C1/C2b/C3/C4/D не начаты.
База: Debug `ctest -LE perf` **62/62**, DebugAsan **50/50**.
Приложение `bred4` не запускалось; Windows/Release не собирались.

Документы: аудит — `docs/notes/audit_core_2026-12-07.md`, план —
`docs/notes/plan_core_fixes_2026-12-07.md`, аудит плана —
`docs/notes/audit_plan_core_fixes_2026-12-07.md`.

## 0. Срезы и коммиты

| Срез | Содержание | Коммит |
|---|---|---|
| Аудит | `audit_core_2026-12-07.md` | `5648e32` |
| План | `plan_core_fixes_2026-12-07.md` | `1fb12f6` |
| A1–A3 | overflow guard, бюджет роста, trim undo | `61f94f6` |
| B1 | TTY viewport `cells+1` | `b1ad6f2` |
| B2/B4 | pool-guard/const, find doc_id, asserts, `set_paste_eol` | `b1abb66` |
| C2a | `brd_edit_info_valid` | `ac2db63` |

## 1. Что сделано

### A1. Replace All overflow guard

- `brd_doc_series.c`: `apply_series_common` считает
  `removed/added/out_len` в `uint64_t`; отказ при
  `out_len > UINT32_MAX` или `> doc->max_bytes`.
- `brd_doc_replace_matches`/`replace_spans`: результат
  `text_before - Σold + count·new` в `uint64_t`, проверка
  `payload_len <= UINT32_MAX`; `row_delta` в `int64_t`, `col_after`
  проверяется на диапазон.
- `series_validate`: `new_total` в `uint64_t`, защита `old_off`.
- Тест `ReplaceAllRejectsOversizedResult` (50 тыс. совпадений ×
  100 КБ → `false`, документ/история не тронуты).

### A2. Бюджет роста

- `BrdDoc.max_bytes` (default `BRD_MAX_DOC_BYTES` = 256 МиБ
  **внутренних** байт), `BrdDoc.pool_floor` (free/64, 64 КиБ…16 МиБ
  при создании документа).
- `doc_budget_exact` — точный cap для bulk-путей; `doc_budget_pool`
  — pool-guard для одиночных правок: при нехватке вызывает trim,
  затем либо разрешает, либо `false`.
- Guard подключён к `insert_bytes`, `insert_block`, `replace_matches/
  spans/block`, `indent_range`, merge/enter/overwrite/delete_range.
- Тестовый шов `brd_doc_debug_set_budget`; тесты в `test_brd_doc`.

### A3. Trim undo

- `BrdHistory`: `base_state_id`, `payload_bytes`, `trimmed_groups`.
- `brd_history_trim_to`: режет целые группы, освобождает payload,
  двигает базу; `brd_doc_state_id` на `pos==0` возвращает базу.
- `brd_doc_trim_history`: не переходит saved-baseline, текущую
  позицию, redo-tail и открытую группу; выбирает минимальное число
  групп под `target_free`.
- `doc_budget_pool` триггерит trim; тесты: без save, saved-baseline,
  save на позиции 0, открытая группа, redo-tail, частичный trim.

### B1. TTY viewport

- `BrdTtyApp.vp_reveal[2]` (`cells = floor + 1`); `app_layout`
  заполняет. Caret/text/paste/cut/tab/move/cmd/finish/restore/
  apply_foreign/goto_line используют `vp_reveal`; `wrap_sync` и
  `set_wrap` — layout-vp `vp`; рендер/хит-тест — `vp`.
- Probe `TtyApp.RightEdgeCaretStaysVisible`: без `+1` падал,
  с фиксом проходит.

### B2. Pool-guard и const

- Debug (`FLO_DEBUG_MODE > 0`): `brd_doc_insert_bytes`,
  `brd_doc_insert_block`, `brd_history_push` проверяют источник через
  `flo_is_ptr_in_area`; нарушение → `brd_oom_report("api", ...)` +
  `abort`.
- `brd_doc_recount_escapes`, `brd_doc_validate`, `brd_doc_verify`
  принимают `BrdDoc*`; const-касты убраны.
- Generation-токен для `BrdLineBytes` отложен.

### B4. Find doc_id, asserts, paste_eol

- `BrdEditState`: `find_hit_doc_id`/`find_total_doc_id`; freshness
  требует `doc_id` + `content_version`.
- `_Static_assert`: `sizeof(BrdLine) == 16 + 2*sizeof(void*)`,
  `sizeof(BrdOpSelSnap) == 52`.
- `brd_doc_set_paste_eol` (валидирует `BrdEol`); прямые записи в
  win/tty/mac заменены. Тест `PasteEolSetterValidates`.

### C2a. Валидатор EditInfo

- `brd_edit_info_valid` (`brd_view.{h,c}`): одна семья флагов
  (`is_range`/`is_line_prefix`/`is_series`/`is_block`), payload-
  указатели для series/block, next-цепочка ≤64 (цикл → false).
- Debug-вызовы в `brd_view_apply_edit`/`apply_edit_point`; нарушение
  → `abort`.
- Тест `BrdView.EditInfoValidator`.

## 2. Проверка

```sh
cd /Users/gladiator/Documents/work/cpp/bred4
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure     # 62/62
./build.sh DebugAsan
ctest --test-dir build/DebugAsan -LE perf --output-on-failure  # 50/50
```

- B1 probe отдельно: без `vp_reveal.cells += 1` тест
  `RightEdgeCaretStaysVisible` падает.
- Windows-часть (`win_session.c`, `brd_doc_set_paste_eol`) на mac не
  компилируется; нужна Windows-сборка.
- `test_brd_doc_stress` в Debug ~13 с, в ASan ~23 с.
- `bred4` не запускался.

## 3. Инварианты/решения, которые нельзя потерять

- **Cap 256 МиБ внутренних байт.** Загруженный документ выше cap
  открывается и сохраняется, но рост правок отклоняется. Для
  одиночных правок cap **soft**: точная проверка на bulk-путях и при
  давлении на пул.
- **Trim и saved-baseline.** `trim` не переходит `saved_state_id`.
  Если saved стал базой (`saved_pos == 0`), новые группы не режутся
  до следующего save. Без save режется свободно. Открытая группа
  защищена; redo-tail сохраняется.
- **`BrdHistory.payload_bytes`** обновляется в push/coalesce/drop
  redo-tail/discard/free/trim. `BrdDoc.state_id` на pos 0 =
  `base_state_id`.
- **`pool_floor`** вычисляется при создании документа: `free/64`,
  clamp 64 КиБ…16 МиБ; тестовый шов — `brd_doc_debug_set_budget`.
- **B1**: reveal-конвенция = `floor+1`, layout/wrap = `floor`.
  Не передавать `vp_reveal` в `wrap_sync`/`set_wrap`; не передавать
  `vp` в caret/reveal.
- **EI**: `brd_edit_info_valid` — debug-only; `abort` на нарушении.
  Синтетические EIs (`es_wrap_rows_ei`, `es_applied_group_ei`,
  `es_range_ei_len`) проходят валидатор.
- **`brd_doc_set_paste_eol`** — единственный путь для платформ;
  `BRD_EOL_NONE` допустим.

## 4. Известные ограничения/риски

- **Toast для лимита не реализован**: платформа получает общий
  `false`; причина (`"limit"`) идёт в `brd_oom_report`, но UI-текста
  нет. `BrdDoc.last_edit_error` из плана не вводился.
- **Точный live-счётчик текста** не вводился (двухуровневый guard).
  Одиночный ввод может превысить `max_bytes`, пока пул не начнёт
  давить; это осознанный soft cap.
- **`BrdHistory.trimmed_groups`** не выведен в UI; тост «old undo
  lost» не подключён.
- **После trim до saved** история может не резаться до следующего
  save — риск заполнения пула в долгой сессии без сохранения.
- **TTY `brd_edit_swap_doc`** всё ещё получает layout-vp; `set_wrap`
  внутренне клампит/раскрывает по layout-vp (одна клетка на границе).
  B1 исправил основной caret-путь, не все toggle-края.
- **B2 generation-токен** для `BrdLineBytes` не сделан; остаётся
  контракт «вид умирает от любого doc-вызова».
- **`g_doc_id`** не атомарен; `brd_print` creation сейчас UI-only.
  B3 отложен до MSVC-проверки `_Atomic`.
- **Windows-сборка не проверена** после `set_paste_eol` и
  `brd_doc_validate(BrdDoc*)`; Swift/mac собраны.

## 5. Что дальше (рекомендуемый порядок)

1. **B3 — атомики.** Проверить `_Atomic`/`<stdatomic.h>` в VS 18.
   Если поддержки нет — оставить контракт «layout создаётся на UI» и
   не трогать `g_doc_id`; если есть — `atomic_fetch_add` для
   `g_doc_id`, `call_once`/мьютекс для `g_state/g_grammar`
   (`brd_lex_vm_blob.c`), per-`BrdLex` debug-счётчики.
2. **C1 — разрез `brd_edit_state.c`.** 6486 строк, ≈239 функций.
   Первый срез: вынести find-домен (строки ~5578–6013) в
   `brd_edit_find.c`; в `brd_edit_state_internal.h` объявить
   `edit_cell_of_col`, `scroll_to_cells`, `scroll_to_rows`, `wrap_on`,
   `drop_block` и `ES_MATCH_PEEK_CELLS`. Далее — persist, wrap,
   movement, block, clipboard; `brd_edit_core.c` — typing/txn/
   commands/lifecycle. Оракул — `test_edit_replay` + полный
   `test_edit_state`; поведение не менять.
3. **C2b — конструкторы/`BrdEditKind`.** Валидатор уже есть;
   добавить `brd_ei_*`, затем `kind` с `BRD_EI_LEGACY`, мигрировать
   производителей (`es_range_ei*`, `es_applied_group_ei`,
   `es_wrap_rows_ei`, `brd_doc_undo`, series/block, win `range_ei`).
   Не менять undo-payload'ы.
4. **C3 — TTY/win на core-жесты.** TTY: `mouse_select_word/line` →
   `brd_edit_click`, `pane_view_copy` → `brd_edit_copy_view_from` +
   флаги; win: `sel_snap_of`/`WinSelSnap` → `brd_edit_sel_snap`.
   Тесты: tty mouse word/line/drag, win selection/undo, mac block/axis.
5. **C4 — `BrdDoc` подструктуры.** `BrdCellsScan`, `BrdScratch`,
   `BrdLexState`, `BrdDocSizes`; pimpl не делать.
6. **D** — policy-тест слоёв (`check_core_layers.cmake` по образцу
   `fs_policy`), UBSan (`-fsanitize=undefined`, non-MSVC), soak
   (`test_brd_soak`, P3.6c), актуализация ARCHITECTURE/memo.

## 6. Точки в дереве

- `src/core/brd_doc.c` — budget helpers, trim, insert/merge guards,
  `set_paste_eol`, debug checks.
- `src/core/brd_doc.h` — `max_bytes`/`pool_floor`, `BRD_MAX_DOC_BYTES`,
  static assert `BrdLine`, setter/trim API.
- `src/core/brd_doc_internal.h` — `eol_units`, `doc_budget_*`.
- `src/core/brd_doc_series.c` / `brd_doc_block.c` — result guards.
- `src/core/brd_history.{h,c}` — base/payload/trim.
- `src/core/brd_edit_state.{h,c}` — find doc ids, reveal-конвенция,
  EI producers.
- `src/core/brd_view.{h,c}` — `brd_edit_info_valid`.
- `src/platform/tty/tty_app.{h,c}` — `vp_reveal`; `tty_keys.c`/
  `tty_prompt.c`/`tty_session.c` — reveal-вызовы.
- `src/platform/win32/win_session.c`, `src/platform/mac/app/MacSession.swift`
  — `brd_doc_set_paste_eol`.

## 7. Команды/правила

- Windows: `build.bat Debug`, `test.bat fast`/`full`; CMake не в PATH
  (путь в `AGENTS.md`). `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`.
- Release — только по явному указанию автора (`gate.bat release`,
  `test.bat full Release`).
- `bred4.exe`/`bred4.app` не запускать без разрешения автора.
- Комментарии в коде — только английский, по делу.

## 8. Обновление 2026-12-07: C1 закрыт

`brd_edit_state.c` разрезан на `brd_edit_core.c` (2060 строк) +
`brd_edit_find.c`, `brd_edit_persist.c`, `brd_edit_block.c`,
`brd_edit_clip.c`, `brd_edit_wrap.c`, `brd_edit_move.c`; общие
объявления — `brd_edit_state_internal.h`. План и аудит —
`plan_edit_split_2026-12-07.md`, `audit_plan_edit_split_2026-12-07.md`.
Коммиты `60aff13`, `60a1cad`, `6e492dc`, `fbdefdf`, `a3abced`,
`08eadf9` и переименование остатка. Публичный API не менялся; перенос
сверен байт-в-байт; Debug 62/62, DebugAsan 50/50. При выходе наружу
хелперы получили префикс `es_` (иначе duplicate symbol с
`win_edit_view.c`). Windows-сборка не запускалась. Следующий пункт —
C2b (конструкторы/`BrdEditKind`); B3 всё ещё ждёт MSVC.

## 9. Обновление 2026-12-07: C2b закрыт

`BrdEditInfo` получил `BrdEditKind kind` и конструкторы `brd_ei_*`
(single/range/prefix/series/block, включая `_len`-варианты); валидатор
проверяет совпадение kind с bool-зеркалами. Мигрированы производители
в `brd_edit_core.c`, `brd_doc_undo.c`, `brd_doc_series.c`,
`brd_doc_block.c`, `brd_doc.c` (prefix) и `win_edit_edit.c`;
одиночные правки `brd_doc.c` оставлены `LEGACY` до C2c. Undo-range
сохраняет наблюдаемый точный `delta_cols` (тест
`RangeUndoRedoReportsByteDelta`). План и аудит —
`plan_ei_kind_2026-12-07.md`, `audit_plan_ei_kind_2026-12-07.md`.
Debug 62/62, DebugAsan 50/50; Windows не собирался. Остались C2c
(снятие `LEGACY`/bool-зеркал), C3, C4, D; B3 — после MSVC.

## 10. Обновление 2026-12-07: C3 закрыт (TTY + win codec)

TTY-мышь переведена на core-жесты: `tty_mouse_hit` даёт `BrdEditHit`,
клики идут через `brd_edit_click` (CLICK/EXTEND/WORD/LINE), drag —
`brd_edit_drag_to`, release — `brd_edit_drag_end`; gutter остался
платформенным (`CLICK_LINE` не двигает каретку). `pane_view_copy` —
`brd_edit_copy_view_from` + display-флаги. Win: `WinSelSnap`/
`snap_encode`/`sel_snap_of` удалены, два вызова — на
`brd_edit_sel_snap`. Осознанно изменились drag после двойного клика
(по словам) и каретка тройного клика (конец слова, core-паритет).
План/аудит — `plan_c3_gestures_2026-12-07.md`,
`audit_plan_c3_gestures_2026-12-07.md`. Debug 62/62, Asan 50/50;
Windows не собирался. Остались C4 и D (B3 — после MSVC).

## 11. Обновление 2026-12-07: D1 (слои ядра) закрыт; C4 отложен

`tests/check_core_layers.cmake` фиксирует три слоя
(0 — фундамент, 1 — doc/save/print/view/series/glyphs, 2 — `brd_edit_*`)
и 8 существующих рёбер «вверх» (grid/wrap/deriv/search/bracket/diag/lex
→ `brd_doc.h`, mru → view_persist). Новое ребро вверх роняет ctest
`core_layers`; негативная проверка выполнена на копии `brd_grid.c`.
Гейты: Debug 63/63, DebugAsan 51/51. C4 (`BrdDoc` подструктуры)
отложен: ~1000 обращений к полям по всем слоям ради читаемости, план
сам допускает отсрочку; policy-тест фиксирует направления. Дальше —
D2 (UBSan), D3 (soak), D4 (документация); B3 — после MSVC.

## 12. Обновление 2026-12-07: D2 (UBSan) закрыт

Добавлен `BRED4_UBSAN` (`-fsanitize=undefined
-fno-sanitize-recover=all`, только clang/gcc; Swift-цели не создаются)
и конфиг `./build.sh UBSan` → `build/UBSan`. UBSan сразу нашёл реальную
UB: `FLO_GRANULARITY` был 4, а `FloHeader` требует 8-байтового
выравнивания (`size_t`/указатели) — исправлено на `_Alignof(FloHeader)`;
раскладка блоков изменилась на единицы байт, поведение нет. Больше
срабатываний на core+tty нет. Гейты: UBSan 51/51, Debug 63/63,
DebugAsan 51/51. План/аудит — `plan_ubsan_2026-12-07.md`,
`audit_plan_ubsan_2026-12-07.md`. Остались D3 (soak) и D4
(документация); C4 отложен, B3 — после MSVC.

## 13. Обновление 2026-12-07: D3 (soak) закрыт

`test_brd_soak` (label `slow;core`, env `BRED4_SOAK_ITERS`/`SEED`) строит
детерминированный корпус, гоняет insert/delete/enter/backspace/indent/
replace-all/undo-redo и каждые 8 итераций — save→reload с побайтовым
сравнением; после каждой мутации `brd_doc_validate` + `brd_doc_verify`.
Тест выявил контракт doc-API: колонки байтовые, поэтому случайные
колонки нужно снапить по кластерам, а backspace передавать длину
кластера (`col - brd_doc_col_step(-1)`). Ядро не менялось. Прогнаны
seed 1–12 × 300 итераций. Гейты: Debug 64/64, DebugAsan 52/52,
UBSan 52/52. План/аудит — `plan_soak_2026-12-07.md`,
`audit_plan_soak_2026-12-07.md`. Остался D4 (документация); C4
отложен, B3 — после MSVC.

## 14. Обновление 2026-12-07: D4 закрыт, список исчерпан

`ARCHITECTURE.md` §11 актуализирован: 65 записей ctest, 64 блокирующие
(62 `fast` + 2 `slow`), метки `core` 56 / `policy` 7 / `tty` 9 /
`win32` 1, Asan/UBSan-деревья 52; Win32-линия добавляет свои 18 целей.
`pool_budget.md` §6 фиксирует бюджет роста, trim (A1–A3) и остаток
(UI-тосты, live-счётчик, дефрагментация, Release-детерминизм).
`brd_doc.h`: `max_bytes` помечен как точный на bulk-путях и soft по
давлению пула на одиночных правках; контракты `BrdLineBytes` и
file-ownership в `brd_print.c` уже были на месте. Debug 64/64 после
правок.

**Итог handoff:** C1, C2b, C3, D1, D2, D3, D4 закрыты. Остаются B3
(`_Atomic`, нужна Windows/MSVC-проверка), C4 (`BrdDoc` подструктуры,
отложен как readability-only) и Release-гейт — только по указанию
автора.
