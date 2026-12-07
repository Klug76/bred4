# План A′: fallible flo_pool + prepare/commit — 2026-12-07

Реализация A′ по итогам `audit_plan_fallible_pool_2026-12-07.md`
(аудит подхода), `probe_pool_prepare_2026-12-07.md` (замеры) и
решений автора из обсуждения. Аудит самого плана —
`audit_plan_fallible_pool_2026-12-07_2.md`.

## 0. Цель и критерии готовности

**Цель.** Исчерпание flo-пула перестаёт быть `abort`: публичная
мутация возвращает `false`, документ и история остаются в
неизменном состоянии; `abort` остаётся только нарушением инварианта
(аллокация в commit-фазе, порча структуры пула).

**Критерии готовности (DoD).**

1. Все публичные мутации `brd_doc_*` при отказе пула возвращают
   `false`, сериализованный документ и `brd_doc_state_id` не
   меняются; undo/redo при отказе возвращают op на стек.
2. Инъекция отказа на каждой prepare-аллокации даёт этот результат;
   нет утечек prepared-блоков (`flo_live_state` до/после).
3. Commit-фазы не аллоцируют (debug noalloc-guard); в Release
   проверяются O(1)-инварианты пула и magic.
4. Чтение/сохранение/печать не меняют контракт; `brd_doc_line_bytes`
   остаётся infallible (scratch fallback).
5. Производительность: полная компакция 50k блоков/12 МБ не дороже
   +0.8 мс (замер: тёплый обход 0.61 мс в `FLO_DEBUG_MODE=0`);
   prepare-пути без роста числа realloc/moves.
6. Гейты: Debug `ctest -LE perf` 64/64, DebugAsan, UBSan; Windows
   Debug/Release-гейт по правилам проекта; Release — по указанию
   автора.

## 1. Принятые решения

- **Coalescing.** Prepare растит предыдущий payload обычным
  `flo_realloc` до `prev->text_len + text_len`; при отказе после
  prepare — down-realloc обратно до исходного `text_len`
  (infallible). Отдельный `flo_reserve` в первом срезе **не
  вводится**: у пула последний блок владеет всем хвостом, и
  «потолок block_size» требует либо filler-заголовка, либо нового
  поля в `FloHeader`; замер показывает, что realloc+shrink-back
  стоит те же ~3.5 мс на 200k коалесценций. `flo_reserve` остаётся
  кандидатом, если появится второй потребитель.
- **Prepared payload при отказе** освобождается сразу; кэша
  подготовленных блоков нет.
- **Release.** O(1)-инварианты (`left+right==total`,
  `current_header` в области, magic, `data_size <= block_size`) и
  magic на оперируемом блоке — безусловно; `flo_self_test` — только
  `FLO_DEBUG_MODE`.
- **Многошаговые команды и группы undo/redo** остаются частичными
  (как при malloc-OOM, P2 §6.3); тесты фиксируют поведение,
  командный/групповой preflight — backlog.
- **Двухпроходная дефрагментация** без временных массивов и
  сегментного commit (замер: добавка ~12 нс/блок).
- **Пул остаётся однопоточным**; кэши (deriv/wrap/lex/diag) в него
  не переезжают; история в пул не переезжает.
- **`threads.h`-фикс на mac** уже сделан и является предпосылкой,
  не частью A′.

## 2. Архитектура

### 2.1 Слой примитивов пула

Во время миграции существуют два имени на каждую fallible-операцию:

| Fatal (текущее поведение) | Fallible | Кто использует |
|---|---|---|
| `flo_alloc` | `flo_try_alloc` | fatal — непереведённые пути; try — prepare/load |
| `flo_alloc_dynamic` | `flo_try_alloc_dynamic` | try |
| `flo_realloc` | `flo_try_realloc` | fatal — до stage 4; try — reserve/prepare |
| `flo_recalloc` | `flo_try_recalloc` | try |
| `flo_squeeze` | `flo_squeeze` → `bool` | платформа игнорирует/логирует |

`flo_alloc_static` уже возвращает NULL. `flo_free`, down-realloc,
`brd_gap_shrink`, `brd_gap_delete` — infallible и не меняются.

**Внутренняя атомарность (stage 0):**

- `pool_make_flo_header`: сначала commit страниц, затем счётчики и
  `current_header->block_size`; при отказе — нет частичной
  аллокации. Возможная дефрагментация до отказа оставляет цепочку
  валидной (handles обновлены), но раскладка может измениться; это
  не «байт-в-байт как было».
- `pool_realloc_up_inplace`: сначала commit добавленных страниц,
  затем `data_size`/счётчики.
- `pool_defragment`: двухпроходно — собрать chain и `chain_used`,
  commit destination `[head, head+move_now)`, затем `back_ptr`/
  `prev_offset` и memmove. `move_now = min(avail, chain_used)`.
- `flo_alloc`/`flo_try_alloc`: при отказе слота откатить только что
  созданный header (`pool_free_flo_header`).
- `pool_grow_static`: cap/commit → NULL, не abort.
- `flo_pool_create`: первая static-страница → cleanup + NULL.
- `flo_squeeze`: defrag/commit → `bool`. Каждый шаг defrag
  атомарен; при `false` цепочка валидна, но может быть частично
  компактифицирована (ранее успешные шаги не откатываются),
  decommit не выполняется.

### 2.2 Ядро: канонический prepare/commit

Порядок для каждой публичной мутации:

1. Валидация; копирование входов в malloc/стек (blob, spans,
   удаляемый текст).
2. Политика: `doc_budget_exact`/`doc_budget_pool`,
   `brd_history_reserve` (ops-массив).
3. **Структурный prepare:** активация строк, `brd_gap_reserve`,
   `brd_gap_create`, `doc_lines_reserve`. Содержимое не меняется.
4. **History prepare (последним):** новый payload-блок или
   realloc предыдущего под коалесценцию. После этого шага до push
   аллокаций нет; возможная дефрагментация здесь безопасна, commit
   перечитает handles.
5. **Commit:** только мутации/memmove/free; рост запрещён debug-
   guard'ом; down-realloc разрешён.
6. **Push prepared:** запись в уже выделенный payload; coalescing
   realloc — no-op (`size == data_size`); без аллокаций.
7. Cleanup: prepared payload освобождается на любом выходе после
   шага 4, кроме успешного push.

**Повтор при давлении.** Если prepare вернул `false` из-за пула,
один раз вызвать `brd_doc_trim_history` (цель — текущий
`pool_floor + need`) и повторить prepare с нуля; prepared-ресурсы
между попытками освобождаются. Если и это не помогло — `false`.

**Совместимость во время миграции.** `brd_gap_insert_bytes` и
`doc_lines_resize` до stage 4 остаются fatal-growing (вызывают
fatal-обёртки). Переведённые commit-фазы вызывают reserve заранее,
поэтому рост в них — no-op; noalloc-guard в debug превращает
пропущенный reserve в abort в точке. В Release пропущенный reserve —
нарушение инварианта (fatal), но обычное исчерпание до него не
доходит. Непереведённые undo/redo продолжают работать по-старому.

**Commit не вызывает growing-версии.** `lines_resize` в
`split_line_at`/`insert_range_content`/`apply_replace_block` после
переноса reserve **удаляется**: в commit массив строк только
читается/пишется, capacity проверяется assert'ом. Для merge/
delete_range, где массив уменьшается, остаётся `doc_lines_shrink`
(down-realloc infallible). `brd_gap_insert_bytes` в commit не растёт
(debug assert `gap_end-gap_start >= len`). Таблица «prepare/commit»
— в аудите плана §C2.

### 2.3 История

`BrdHistPrep`:

```c
typedef struct {
    void    **handle;   /* новый payload-блок; NULL при коалесценции */
    bool      coalesce;
    uint32_t  old_len;  /* prev->text_len до prepare (для отката)   */
} BrdHistPrep;
```

- `brd_history_prepare(h, pool, type, row, col, text_len, &prep)` —
  общий предикат `hist_should_coalesce` с `push`; при коалесценции
  делает `flo_realloc` до `prev->text_len + text_len`, при новом
  payload — `flo_try_alloc`.
- `brd_history_prepare_plan(h, pool, ops[], n, plan)` — для
  overwrite (2 push'а): симулирует `pos`, `last_col_end`, поля prev
  без мутации; записывает решение по каждому push'у.
- `brd_history_push_prepared(...)` — потребляет план; при
  расхождении решения с фактическим состоянием — debug assert.
- `brd_history_prep_abort(pool, &prep)` — free нового блока или
  down-realloc до `old_len`; для плана — по всем элементам.
- `brd_history_push` (не prepared) остаётся только для
  непереведённых путей до stage 4; после stage 4 удаляется.

`brd_history_reserve` (ops-массив) остаётся malloc/fallible и
вызывается до prepare. Payload'ы по-прежнему в пуле; ops-массив —
нет.

## 3. Срезы

### Stage 0 — fallible-пул и замерный шов (5–7 дней)

**Файлы:** `src/core/flo_pool.{h,c}`, `tests/test_flo_pool.c`,
`tests/test_vmem.{h,c}` (fault-wrapper), `memo/facts-*`.

- 0.1 `flo_try_*` + fatal-обёртки; атомарность 2.1; `flo_squeeze`
  bool; `flo_pool_create` cleanup.
- 0.2 Двухпроходный defrag; `flo_self_test` после каждой инъекции
  отказа проходит.
- 0.3 Release O(1)-инварианты и magic безусловно; deep self_test —
  Debug.
- 0.4 `flo_debug_fail_at(pool, ordinal)` (под `FLO_DEBUG_MODE`):
  отказ на N-й try-аллокации; down/free не отказывают.
- 0.5 Faulting VMemOps (обёртка над `test_vmem_ops`) для отказа
  commit; тест: отказ commit на alloc/realloc/defrag/slot/create,
  после каждого — `flo_self_test`, пул пригоден для следующей
  успешной операции.
- 0.5a Noalloc-guard: флаг в `FloPool` + debug API
  `flo_noalloc_begin/end`; alloc/up-realloc под guard'ом — abort;
  free/down-realloc разрешены. Нужен тестам reserve-API уже в
  stage 1.
- 0.6 Обновить `probe_pool_prepare` под try/squeeze-bool; числа
  не должны ухудшиться (полная компакция ≤ +0.8 мс на 50k блоков).

**Exit:** `test_flo_pool` зелёный во всех конфигурациях; старые
клиенты не изменились (fatal-обёртки); замеры повторены.

### Stage 1 — reserve-API ядра (5–7 дней)

**Файлы:** `brd_gap.{h,c}`, `brd_doc.{h,c}`,
`brd_doc_internal.h`, `brd_history.{h,c}`, тесты.

- 1.1 `bool brd_gap_reserve(pool, g, add)` — это `gap_grow`,
  возвращающий bool; `brd_gap_create/_parts` проверяют NULL от
  `flo_try_alloc` и освобождают ctrl.
- 1.2 `bool doc_lines_reserve(doc, rows)` (рост) и
  `void doc_lines_shrink(doc, rows)`; `doc_lines_resize` остаётся
  fatal-growing для совместимости.
- 1.3 `BrdHistPrep`/`prepare`/`prepare_plan`/`push_prepared`/
  `prep_abort`; общий `hist_should_coalesce`; тест «prepare не
  меняет историю; push_prepared ≡ push по состоянию».
- 1.4 Тест: redo-tail присутствует → prepare/push не теряет его и
  не освобождает prepared; abort возвращает историю.
- 1.5 Тест: reserve → другое выделение/defrag → insert не растёт
  (для gap/lines); для coalescing — realloc no-op.

**Exit:** аддитивные API покрыты; текущие пути не переключены;
Debug/Asan/UBSan зелёные.

### Stage 2 — конверсия правок (10–15 дней)

**2a. Single-line + structural (4–6 дней).**
`insert_bytes`/`insert_external/cp`, `overwrite_cp`, `backspace`,
`delete_fwd`, `enter`, `split_line_at`, `merge_lines_at`.
- prepare: активация, `brd_gap_reserve`, `doc_lines_reserve`,
  history plan; commit: delete/insert/shrink/memmove без роста;
  `split_line_at` — lines-reserve **до** delete (F2).
- `overwrite_cp`: gap-reserve `new_len`, план на 2 push'а.

**2b. Bulk (4–5 дней).**
`delete_range`, `insert_block`, `delete_range_content`,
`insert_range_content`.
- `insert_range_content`: lines-reserve + резерв row_gap в prepare;
  **delete → insert → shrink** (F1); tail в последний новый гэп — в
  prepare с резервом.
- `delete_range_content`: резерв head на tail_len; shrink уже после
  insert.

**2c. Replace/indent (3–4 дня).**
`apply_replace_block` (lines-reserve в prepare, F2),
`apply_series_common` (гэпы уже готовятся заранее),
`brd_doc_indent_range`, `replace_matches/spans/block`,
`convert_indent`, `trim_trailing_ws`.
- history prepare для payload'ов; commit без роста.

**Общее для 2a–2c:** noalloc-guard вокруг commit; failure-sweep по
каждому публичному API (см. §4); `doc_budget`-trim-retry.
**Exit:** все правки graceful; `test_brd_doc`, stress, soak зелёные;
утечек нет.

### Stage 3 — undo/redo (5–7 дней)

**Файлы:** `brd_doc_undo.c`, `brd_doc_internal.h`.

- Для каждого типа op — структурный prepare (без history prepare,
  push'а нет):
  - ENTER/MERGE — split/merge prepare;
  - INSERT/DELETE — активация + `brd_gap_reserve`;
  - DELETE_RANGE/INSERT_RANGE — `insert/delete_range_content`;
  - PREFIX_RANGE — активация (уже есть) + резерв под undo-outdent;
  - REPLACE_SERIES/SPANS — `apply_series_common`;
  - REPLACE_BLOCK — `apply_replace_block` + lines-reserve.
- При отказе — `brd_history_undo_restore`/`redo_restore`.
- Тесты: failure-sweep по каждому типу; частичная группа
  фиксируется как известное поведение (документ консистентен, op
  восстановлен).
**Exit:** undo/redo всех типов graceful; стресс/soak зелёные.

### Stage 4 — переключение публичного API и документация (3–4 дня)

- `brd_gap_insert_bytes`/`doc_lines_resize` больше не растут в
  commit: проверка capacity (debug assert + Release invariant);
  непереведённых путей нет.
- Убрать fatal-обёртки из публичных путей; `flo_alloc`/`flo_realloc`
  оставить только как invariant-обёртки (или удалить).
- `brd_doc_new`/`brd_doc_from_file` — NULL от аллокации строк →
  cleanup; `tty_session_install_new` проверяет NULL.
- `flo_squeeze` bool — платформа игнорирует/логирует.
- Документация: `ARCHITECTURE` §3, `pool_budget.md`, `brd_oom.h`
  («flo больше не abort'ит на исчерпании»), контракты `brd_doc.h`/
  `brd_gap.h`/`brd_history.h`, `pool_budget` §6 — закрыть
  Release-детерминизм.
- Обновить `probe_pool_prepare`/`probe_doc_pool` под новые API и
  повторить замеры.
**Exit:** DoD §0; полные гейты; Windows-прогон.

### Stage 5 — backlog (не входит в A′)

- Командный preflight многошаговых EsTxn и групповой prepare
  undo/redo.
- Windows-замер commit-failure (4 КиБ страницы) и UX-тосты.
- Перенос истории в пул / кэшей — отдельные решения.

## 4. Тестовая матрица

| Инструмент | Что проверяет |
|---|---|
| `test_flo_pool` | try-API, атомарность, slot/commit/create, defrag, squeeze, reserve-совместимость |
| faulting VMemOps | отказ commit на каждом шаге; self_test; повторное использование |
| `flo_debug_fail_at` | отказ на N-й prepare-аллокации каждого публичного API |
| noalloc-guard | commit-фазы без аллокаций (debug) |
| `flo_live_state` | prepared-утечки после каждого отказа |
| `test_brd_gap` | reserve→insert без роста; reserve→shrink; create NULL |
| `test_brd_history` | план 1/2 push'ей; coalesce prediction; abort/redo-tail |
| `test_brd_doc` | OOM-sweep malloc + pool; состояние/`state_id`; undo/redo restore |
| `test_brd_doc_stress`/`soak` | маленький пул + инъекции; отсутствие порчи/утечек |
| `probe_pool_prepare`/`probe_doc_pool` | perf-гейт §0.5 |
| `test_brd_print` | private pool: отказ клона → NULL layout |
| `test_hermetic` | без окон/настроек/Sleep |

Failure-sweep: для каждого публичного API и типа op перебрать
ordinal от 1 до первого успеха; на каждом отказе — `false`,
сериализованный документ и `state_id` не изменились, `flo_live_state`
не вырос (кроме документированных activation/capacity).

## 5. Риски и митигации

| Риск | Митигация |
|---|---|
| Пропущена аллокация в commit | noalloc-guard в debug + sweep; Release invariant-abort |
| Расхождение предиката коалесценции | общий `hist_should_coalesce` + план; assert |
| Down-realloc не откатывает data_size | `prep_abort` тест: после abort `data_size == old_len`, live_state как до |
| Потеря redo-tail при prepare | prepare не трогает историю; тест с redo-tail |
| F1 shrink срезает резерв | delete→insert→shrink; тест «после reserve shrink не растёт insert» |
| F2 lines-рост в commit | lines-reserve до мутаций; noalloc-guard |
| Падение производительности | probe-гейты: squeeze ≤ +0.8 мс/50k, prepare без роста realloc/moves |
| Windows commit failure | faulting VMemOps + Windows-гейт; отдельный замер |
| Частичные группы/команды | принято; тесты фиксируют; UX-тост — backlog |

## 6. Оценки

| Срез | Оценка |
|---|---|
| Stage 0 | 5–7 дней |
| Stage 1 | 5–7 дней |
| Stage 2a | 4–6 дней |
| Stage 2b | 4–5 дней |
| Stage 2c | 3–4 дня |
| Stage 3 | 5–7 дней |
| Stage 4 | 3–4 дня |
| **Итого** | **29–40 дней (~6–8 недель part-time)** |

После stage 2 уже работает graceful-отказ всех правок; undo/redo
догоняет в stage 3.

## 7. Вне рамок

- Перенос `BrdHistory.ops`/deriv/wrap/кэшей в пул.
- Fallible-чтение, fallible-сохранение, fallible-печать сверх
  существующего NULL-layout.
- Потокобезопасность пула.
- Командный/групповой preflight (stage 5).

## 8. Чек-лист приёмки

- [ ] Все публичные API возвращают `false` при исчерпании пула.
- [ ] F1–F10 закрыты; noalloc-guard чистый.
- [ ] Failure-sweep по всем API и типам op; утечек нет.
- [ ] Undo/redo восстанавливают op; частичные группы
      задокументированы.
- [ ] Release: O(1)-инварианты и magic; deep self_test только
      Debug.
- [ ] Perf-гейты probe выдержаны.
- [ ] Debug/Asan/UBSan/Windows-гейты; Release — по указанию.
- [ ] ARCHITECTURE/pool_budget/brd_oom/comments обновлены.

## 9. Поправки по аудиту плана

Обязательны к исполнению (детали — `audit_plan_fallible_pool_
2026-12-07_2.md`):

1. **C1.** В `split_line_at`, `insert_range_content`,
   `apply_replace_block` commit-вызов `lines_resize` **удалить**
   после переноса reserve; capacity проверять assert'ом. Merge/
   delete_range — `doc_lines_shrink` (down, infallible).
2. **C2.** Держать таблицу «prepare/commit» для gap/lines/history;
   `brd_gap_insert_bytes` в commit не растёт (assert), reserve
   тестировать и на неприпаркованном гэпе.
3. **C3.** Контракт отказа: «нет частичной аллокации, цепочка
   валидна, handles валидны», а не «состояние байт-в-байт». Это же
   для `flo_squeeze` (частичная компакция допустима).
4. `prep_abort`: down-realloc только при `data_size > old_len`;
   после abort `payload_bytes`/`data_size` как до prepare;
   сохранить/переместить блок корректно.
5. Redo-tail: prepared-блок не в redo-tail; тест prepare→push при
   непустом хвосте.
6. Общий `hist_push_commit` для `push` и `push_prepared`, чтобы
   предикат коалесценции не разъехался; план на 2 push'а
   симулирует `pos`, `last_col_end`, `prev`.
7. `brd_gap_reserve`: overflow `capacity+add`, false/`limit` при
   переполнении; NULL-sweep для `brd_gap_create` по всем call-site.
8. `flo_debug_fail_at` считает только try-аллокации/рост/slot;
   down/free не считаются. Faulting VMemOps — по вызову commit.
9. `brd_doc_new/from_file` NULL-cleanup; `tty_session_install_new`
   проверяет NULL; print/snapshot NULL уже обрабатывают.
10. Noalloc-guard — Stage 0 (0.5a), не Stage 2.
11. Fatal-обёртки после Stage 4: оставить как
    `flo_alloc_or_abort`/`flo_realloc_or_abort` для invariant-мест
    или удалить — зафиксировать в Stage 4.
12. Trim+retry: один повтор, только если trim вернул группы;
    prepared между попытками освобождать.
13. В тестовую матрицу добавить: неприпаркованный гэп;
    reserve→shrink→insert; DELETE_BACK prepend; overwrite 2 push'а
    в обе стороны; redo-tail; lines-reserve→split/insert_range/
    replace_block; create NULL; load/print/TTY NULL; undo/redo по
    всем 11 типам; soak/stress с маленьким пулом.

## 10. Статус выполнения (07.12)

**Сделано: Stage 0–4.** Fallible-пул (`try/fatal`, атомарный
alloc/realloc/defrag, O(1)+magic в Release, debug-швы); reserve-API
(`brd_gap_reserve`, `doc_lines_reserve/shrink`); `BrdHistPlan`/
prepare/push/abort с `begin_group`; все публичные правки
(single-line, bulk, replace, indent) и undo/redo на prepare/commit;
`brd_gap_insert_bytes` — capacity-only, `lines_resize` удалён;
`brd_doc_new/from_file` fallible; TTY NULL-doc; документация.

**Trim+retry (07.12).** `doc_pool_retry(doc, need)` отрезает историю
до `pool_floor + need` и возвращает true только если trim снял хотя бы
одну группу; need — реальный размер упавшей аллокации (для
`doc_gap_reserve` — `brd_gap_grow_bytes`, для активации — длина строки,
для history — payload + ops). Повторяется только упавший prepare-шаг
(структурный prepare, `brd_history_prepare_plan`, apply_replace_*),
один раз; уже подготовленные ресурсы сохраняются. Undo/redo retry не
делают: trim во время применения op сдвигает индексы/освобождает
payload, на который смотрит apply. Тест:
`DocPoolPressure.TrimRetryCompletesEdit` (длинная чистая строка,
отсекаемая история, реальное исчерпание пула).

**Отклонения/остаток:** `flo_reserve` не вводился (coalescing —
realloc+shrink-back, обосновано замером); `brd_history_push` и обёртки
оставлены для тестов; pool-sweep не покрывает replace-block отдельно;
нет тестов TTY/print NULL; soak без инъекций пула; retry у undo/redo
отсутствует. Windows-гейт пройден 07.12: Debug 63/63 + perf 3/3,
`test_brd_doc` 141/141 после фикса утечки `BrdFile` в OOM-хелпере;
Release — по указанию. UI-тосты на `false` — backlog.

**Гейты:** Debug `ctest -LE perf` 64/64; DebugAsan 52/52; UBSan 52/52;
`test_brd_doc` 141 (включая `DocPoolPressure.TrimRetryCompletesEdit`),
`test_brd_gap` 22, `test_brd_history` 49, `test_brd_search` 47.
