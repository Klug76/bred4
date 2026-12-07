# Аудит плана A′ — 2026-12-07 (второй проход)

Проверка `docs/notes/plan_fallible_pool_2026-12-07.md` против кода,
аудита подхода (`audit_plan_fallible_pool_2026-12-07.md`) и замеров
(`probe_pool_prepare_2026-12-07.md`).

## 0. Вердикт

**GO после двух обязательных правок и одного уточнения контракта.**
Архитектура и порядок срезов верные, F1–F10 покрыты, оценки
реалистичны. Найдены места, где формулировка плана может привести к
дыре в commit-фазе или к ложному «состояние не изменилось»:

- **C1.** Резерв массива строк не убирает commit-вызов
  `lines_resize`; в `split_line_at`, `insert_range_content`,
  `apply_replace_block` его нужно **заменить** проверкой capacity
  (debug assert), а не оставлять «no-op». Иначе noalloc-guard
  сработает на собственном commit-вызове.
- **C2.** Совместимость `brd_gap_insert_bytes`/`doc_lines_resize`
  описана верно, но без таблицы call-site'ов и без правила «commit
  не вызывает growing-версии». Нужен явный список: где reserve,
  где shrink, где assert.
- **C3.** Формулировка «при отказе состояние не меняется» для
  `make_flo_header`/`flo_squeeze` неточна: дефрагментация могла уже
  переместить блоки, и `flo_squeeze` может остановиться после
  нескольких успешных шагов. Инвариант — «нет частичной аллокации,
  цепочка валидна», а не «байт-в-байт как было». Это надо
  зафиксировать в плане и тестах.

## 1. Что подтверждено

### 1.1 Покрытие F1–F10

| Находка аудита подхода | Где в плане |
|---|---|
| F1 shrink срезает резерв | Stage 2b: `insert_range_content` delete→insert→shrink |
| F2 lines-рост в commit | Stage 2a/2b/2c: `doc_lines_reserve` до мутаций |
| F3 payload после мутации, coalescing | Stage 1.3–1.5: `BrdHistPrep`, план, push_prepared |
| F4 gap API + create NULL | Stage 1.1: `brd_gap_reserve`, NULL в create |
| F5 doc_new/from_file, TTY | Stage 4: NULL-cleanup, `tty_session_install_new` |
| F6 prepared-утечки | §2.2 cleanup, §4 `flo_live_state` |
| F7 prepare-эффекты | §2.2 «содержимое не меняется»; контракт activation/capacity |
| F8 payload_bytes/trim | §2.2 trim+retry; coalescing realloc+shrink |
| F9 flo_squeeze | Stage 0.1/4: bool, платформа игнорирует |
| F10 Release | Stage 0.3: O(1)+magic; deep self_test Debug |

### 1.2 Решения

- **Coalescing без `flo_reserve`** (realloc до combined + down-realloc
  на отказе) — правильный выбор. Аудит подхода предлагал
  `flo_reserve`, но у пула последний блок владеет всем хвостом:
  «потолок block_size» требует filler-заголовка или нового поля в
  `FloHeader`, а realloc+shrink-back стоит те же ~3.5 мс на 200k
  коалесценций (probe) и не трогает accounting. Замена обоснована.
- **Prepare order structural → history last** — верно и важно:
  после history prepare до push нет аллокаций, поэтому возможная
  дефрагментация безопасна, а coalescing-realloc в push — no-op.
- **Совместимость** (fatal-growing `brd_gap_insert_bytes`/
  `doc_lines_resize` до stage 4) — единственный способ держать
  дерево зелёным: undo/redo ещё не переведены. Noalloc-guard ловит
  пропущенный reserve в debug.
- **Частичные группы/команды** приняты и вынесены в backlog; тесты
  фиксируют поведение.

### 1.3 Замеры

Perf-гейты §0.5 соответствуют probe: тёплый обход 0.61 мс на 50k
блоков, squeeze 2.24 мс (`=0`); prepare-пути без роста realloc/moves.
Doc-level probe (tight 32 МБ: 432 defrag в redo, 21.6 МБ занято)
подтверждает, что отказы будут достижимы, а не теоретичны.

## 2. Обязательные правки

### C1. Commit не должен вызывать growing `lines_resize`

План говорит «lines-reserve до мутаций», но в коде остаются вызовы
`lines_resize` **после** мутации:

- `split_line_at` (`brd_doc.c:762`) — после delete/shrink/EOL;
- `insert_range_content` (`brd_doc.c:1932`) — после delete/shrink;
- `apply_replace_block` (`brd_doc_block.c:230-231`) — в структурной
  фазе.

Резерв делает эти вызовы избыточными. Их надо **удалить**, а не
оставлять «no-op»: `lines_resize` вызывает `flo_realloc`, и под
noalloc-guard даже in-place realloc с commit страниц нежелателен (а
если резерв неверен — это abort). Правило: в commit-фазе массив
строк только читается/пишется; capacity проверяется assert'ом
(`rows <= lines_capacity`). Для merge/delete_range, где массив
**уменьшается**, остаётся `doc_lines_shrink` (down-realloc
infallible).

Нужна таблица по каждому call-site: `reserve` / `assert` / `shrink`.

### C2. Таблица совместимости gap/lines

Без неё Stage 2 может случайно вызвать fatal-growing версию в
commit-фазе. Требуемая таблица:

| Функция | Prepare | Commit |
|---|---|---|
| `brd_gap_insert_bytes` | `brd_gap_reserve(g, add)` | без роста; debug assert `gap_end-gap_start >= len` |
| `brd_gap_delete` | — | infallible |
| `brd_gap_shrink` | — | down-realloc, infallible |
| `doc_lines_reserve` | рост, bool | — |
| `doc_lines_resize` | — | удалить из commit (C1) |
| `doc_lines_shrink` | — | down, infallible |
| `brd_history_push_prepared` | — | без аллокаций; coalescing `flo_realloc` — no-op |

Для `brd_gap_reserve` нужен и тест с **неприпаркованным** гэпом
(вставка в середину): `gap_grow` двигает right-text и меняет
`gap_end`; reserve обязан сохранить логическое содержимое.

### C3. «Состояние не изменилось» → «нет частичной аллокации»

`pool_make_flo_header` может вызвать `pool_defragment`, который
успеет переместить блоки, прежде чем commit нового блока упадёт.
`flo_squeeze` может остановиться после нескольких успешных
дефрагментаций. В обоих случаях пул **валиден**, handles обновлены,
но раскладка другая. Инвариант отказа:

- блок не выделен/не изменён;
- счётчики и цепочка консистентны (`flo_self_test`);
- все live-handles валидны.

Тесты должны проверять это, а не побайтовое равенство пула.
`flo_live_state` после отказа не растёт.

## 3. Уточнения

1. **`prep_abort` для coalescing.** Down-realloc выполнять только
   если `data_size > old_len`; после abort `payload_bytes` не
   менялся, `data_size == old_len`, live_state как до prepare.
   Если payload блок был перемещён realloc'ом — это нормально,
   содержимое сохранено.
2. **Redo-tail.** `brd_history_push` освобождает redo-payload'ы до
   коалесценции. Prepared-блок не входит в redo-tail (не привязан
   к ops), но тест с непустым redo-tail обязателен: prepare → push
   → хвост освобождён, prepared использован, утечки нет.
3. **Общий код push.** `push_prepared` не должен копировать логику
   `push`; нужен один внутренний `hist_push_commit(h, op, prep)`,
   куда обычный push передаёт `prep=NULL` (payload выделяется им
   заранее/на месте), а prepared — готовый. Иначе предикат
   коалесценции разъедется.
4. **Plan на 2 push'а.** Симуляция должна обновлять `pos`,
   `last_col_end`, `prev->type/text_len/sealed`; `group_marked` не
   влияет на предикат, но `begin_group` не должен сбрасывать
   подготовленный план. Тест: overwrite после серии INSERT и в
   начале документа.
5. **`brd_gap_reserve` overflow.** `capacity + add` в `uint32_t`:
   для докупки до 256 МБ запас есть, но сложение надо проверить;
   при переполнении — false (или `brd_oom_report("limit")`).
6. **`brd_gap_create` sweep.** Проверить все call-site'ы на NULL:
   `activate_line`, `split_line_at`, `insert_range_content`,
   `apply_series_common`, `apply_replace_block`, `indent_range`.
   Часть уже проверяет; нужен тест с `flo_debug_fail_at`.
7. **`brd_doc_new/from_file`.** `FLO_ALLOC_RESERVE` → try; при NULL
   `free(doc)` (file остаётся у вызывающего). `brd_doc_from_file`
   guard по `flo_avail` оставить как fast path, но NULL после alloc
   проверять. `brd_print`/snapshot уже обрабатывают NULL.
8. **`tty_session_install_new`** — проверить NULL от `brd_doc_new` и
   не устанавливать NULL-doc; win-пути уже проверяют.
9. **`flo_debug_fail_at` ordinal.** Определить, что считается:
   только `flo_try_alloc`/`flo_try_realloc` (рост) и
   `pool_grow_static`; down/free не считаются. Иначе sweep будет
   пропускать точки. Добавить debug-счётчик успешных try-операций.
10. **Faulting VMemOps.** Отказ commit на N-м вызове; проверять
    `flo_self_test` после отказа и возможность следующей успешной
    операции. Учесть, что commit может вызываться для уже
    закоммиченного диапазона (idempotent) — инъекция должна
    срабатывать на конкретном вызове, а не на диапазоне.
11. **Fatal-обёртки после stage 4.** Решить явно: оставить
    `flo_alloc`/`flo_realloc` как invariant-обёртки для тестов и
    внутренних мест или удалить. План допускает оба варианта —
    зафиксировать один (рекомендация: оставить под именем
    `flo_alloc_or_abort`, чтобы обычные имена не провоцировали
    fatal-путь).
12. **Noalloc-guard** добавить в Stage 0 (флаг в `FloPool` + API),
    а не в Stage 2: он нужен для тестов reserve-API уже в Stage 1.
13. **`flo_squeeze` false.** Платформа игнорирует; в тестах
    проверить, что после false пул валиден и `flo_live_state` не
    врёт.
14. **Trim+retry.** Один повтор; между попытками освободить
    prepared; если `brd_doc_trim_history` вернул 0 групп — не
    повторять (иначе бессмысленный цикл). Порог retry — тот же
    `pool_floor + need`.
15. **Perf-гейты.** `probe_pool_prepare` обновить под try-API и
    `flo_squeeze` bool; `probe_doc_pool` — под новые пути. Сравнивать
    `=0` и `=2` отдельно; doc-level в Debug включает self_test, для
    гейта использовать счётчики/moves, а не абсолютные мс.

## 4. Чего не хватает в тестовой матрице

Добавить к §4 плана:

- reserve → **неприпаркованный** гэп → insert;
- reserve → shrink → insert (F1) для `insert_range_content`;
- coalescing DELETE_BACK (prepend) и INSERT (append);
- overwrite: 2 push'а, первый коалесцирует, второй нет; и наоборот
  (первый новый, второй не может слиться с DELETE);
- redo-tail присутствует на момент prepare/push;
- lines reserve → split/insert_range/replace_block без commit-роста;
- `brd_gap_create` NULL на каждом call-site;
- load/refuse: `brd_doc_from_file` NULL при `flo_debug_fail_at`;
  `brd_print_layout_create` NULL; `tty_session_install_new` NULL;
- undo/redo failure по каждому из 11 типов op + restore;
- soak/stress с маленьким пулом и инъекцией (без abort);
- Release-сборка: O(1)-проверки и magic (по указанию автора).

## 5. Оценки и порядок

Порядок Stage 0→4 верный. Оценка Stage 2 (10–15 дней) может быть
оптимистичной: failure-sweep по 15 публичным API и 11 типам op —
это основная трудоёмкость. Реалистично **30–42 дня** суммарно
(~6–8 недель part-time), что совпадает с верхом оценки плана.
Stage 2a можно сдать отдельно (single-line), это даст ранний
graceful-отказ для набора текста.

## 6. Итог

План готов к исполнению после C1–C3 и уточнений §3.1–3.6
(prep_abort, redo-tail, общий push, план на 2 push'а, overflow,
NULL-sweep). Ни одна правка не меняет архитектуру: это уточнения
контракта commit-фазы и тестового покрытия. После них — Stage 0.

**Статус поправок.** C1–C3 и уточнения §3.1–3.6 внесены в §9 плана
(`plan_fallible_pool_2026-12-07.md`); повторный аудит не требуется,
обязательны только тесты из §4. Вердикт: **GO, начинать со Stage 0.**
