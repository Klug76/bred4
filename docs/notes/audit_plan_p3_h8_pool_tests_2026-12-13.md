# Аудит плана P3-H8 (пул и тестовая инфраструктура) (2026-12-13)

**Вход:** `docs/notes/plan_p3_h8_pool_tests_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены
`flo_pool`/vmem-реализации и инициализаторы `VMemOps`, `brd_oom` и его
потребители, `brd_gap`, тайминговые тесты и CMake-регистрация, monkey-харнесс,
`test_brd_doc`/`test_edit_state`, движок и данные реплея, policy-сканы. Рабочие
файлы не менялись.
**Вердикт: approve-with-changes** — направление верное и большинство
построчных фактов подтверждено, но одна правка неэквивалентна (spill-слот),
одна неполна (`alen + blen`), фейковый page_size ломает сам guard, а
replay-кейс «column paste» не проверяет колоночную вставку.

## Blocker

1. **#3: один `g_spilled`-слот не эквивалентен «earliest unrecovered».**
   Контрпример: F1 (MEMORY, seq 10) вытеснен → spill=10; позже F2 (DOC_LIMIT,
   seq 20) тоже вытеснен; для mark 15 нужен DOC_LIMIT (F2), но spill 10 ≤ 15
   игнорируется и ответ NONE. Плюс правило «минимум по seq» навсегда блокирует
   более поздний unrecovered после восстановления раннего. Тест в
   `test_brd_oom` тоже загрязнён: существующие кейсы к моменту нового теста
   уже выдали 11 отчётов, ring вытеснил seq 1-3, spill=1 — новый отчёт не
   попадает в spill, и ответ NONE и со старым, и с новым кодом (тест
   недискриминирующий). **Правка:** заменить кольцо на earliest-pending по
   видам (`first_pending[KIND]` под `g_lock`): отчёт ставит seq, если пусто;
   `recover_since(m)` обнуляет вид, если `first > m`; запрос — минимум
   `first > mark`. Семантика точна (потребители спрашивают только самый
   ранний), O(1). Тест брать от свежего `mark = brd_oom_mark()` (прошлые
   отчёты ≤ mark не мешают).
2. **#4: `brd_gap_create_parts` переполняет `alen + blen` до проверки.**
   `alen=0xFFFFFFF0, blen=0x20` → `len=0x10`, предложенная проверка
   `len > UINT32_MAX-64` проходит, аллоцируется 80 байт, `memcpy` пишет ~4 ГиБ
   за буфер. **Правка:** сначала `alen > UINT32_MAX - blen` (report +
   `slab_put` + NULL), затем сумма и проверка на `+ BRD_GAP_INITIAL`. Тестов
   на create/create_parts не было — добавить оба.
3. **#1: жёсткий `page_size() == 4096` у `posix_vmem` и fault-фейка ломает
   guard.** `posix_vmem.c:21-31` уже использует `sysconf`, и `align_range`
   выравнивает по нему; если новый `VMemOps.page_size` вернёт 4096, на
   64K-ядре guard пропустит пул, а `madvise/mprotect` округлит до 64K —
   A1-1 переедет в тестовый бэкенд. `g_fault_vmem` (`test_flo_pool.c:386-391`)
   должен делегировать `page_size` в `g_fault_base`, а не отдавать константу.
   Отдельный фейк для guard-теста может вернуть 65536.

## Major

4. **#10: «column cut/paste» не тестировал колоночную вставку.**
   `REPLAY_PASTE` всегда `column=false, plain=false`
   (`test_edit_replay.c:194-197`); `CUT` очищает выделение
   (`brd_edit_block.c:487-514,1024-1040`), поэтому кейс вырождался в stream
   paste. **Правка:** новый op `REPLAY_PASTE_COLUMN` через `brd_edit_paste`
   (читает `re_clip_column`, `brd_edit_clip.c:686-692`); кейс — cut блока и
   вставка обратно в исходный угол (round-trip, ожидание = исходный документ).
5. **#10: «движок — оракул» замыкает проверку.** Существующий корпус
   независим (ожидания — git-блобы). Ожидания spike-кейсов надо считать
   вручную; для paste избегать конверсии отступов (`plain=true`) или текста с
   ведущими пробелами/табами. **Правка:** block-delete/undo-redo — вручную,
   paste — новый op `REPLAY_PASTE_PLAIN`.
6. **#6: долг про PASTE_PLAIN/TOGGLE_WRAP неверен.** Обе команды существуют
   (`win_edit.h:124,128`), обрабатываются (`win_edit_edit.c:369-393`), и
   monkey-родители уже ловят `BRED4WM_SET_WRAP`. Долг — только Alt-drag
   (мышиный модификатор) и IME/multi-codepoint чанк. Оба op'а добавить в
   таблицу.
7. **#7: место `brd_cells_recompute_max` load-bearing.** Если вызвать его
   после пометки строки STALE (`test_brd_doc.c:1953-1954`), `cells_known`
   станет true и тест уйдёт с stale-ветки. **Правка:** recompute **до**
   пометки.
8. **#5: strict-twins неблокирующие.** `gate.bat:17` запускает perf с
   `|| echo …`; `TIMING_ASSERT` вне strict печатает и игнорирует. План не
   должен представлять «6/6» как блокирующую проверку — так и записать.
9. **#6: seed-clamp обходится env-путями.** Три monkey-теста пишут
   `m->rng` прямо из `BRED4_MONKEY_SEED`; `=0` снова даёт нулевой xorshift.
   Клампить в общем хелпере и во всех трёх местах.
10. **Пропущенные findings: A1-3/A1-4/A1-5** (гигиена `test_flo_pool`:
    мёртвая commit-ветка, squeeze без frees, непиненная reserved-семантика) —
    H8 всё равно правит файл; включить в план. **A1-9 ownership** (отчёт
    print-воркера приписывается команде пользователя) — не исправлен и не
    отложен; вынести в «Не входит» с обоснованием.

## Minor / nits

11. Ссылки: `FLO_PAGE_SIZE` 28-40 (не 31-40), `flo_pool_create` 704-792,
    `VMemOps` 57-74; `tty_vmem` align 15-28, `mac_vmem` 21-33; fake-ops
    386-391; `monkey_common.c` op-таблица 292+; `test_brd_doc` тест с 1939;
    `test_edit_replay.c` switch 157-203; файла `test_edit_replay.h` нет —
    только `_data.h`.
12. #1: guard-тест должен проверять, что `reserve` **не вызывался**, иначе
    guard после reserve пройдёт тест. Отказ на Windows молча выходит из
    приложения (`win_main.c:1730-1731`) — риск переформулировать.
13. #1: `flo_pool_create` не проверяет `vmem != NULL` — guard теперь первое
    разыменование; добавить `if (!vmem) return NULL;`.
14. #4: `brd_gap_shrink` тоже может переполнить `len + 64 + len/8` —
    guard/документировать; `grep`-имена сайтов `brd_gap.*` подходят.
15. #2: fallback page size лучше известный платформенный (Apple arm64 16K),
    чем 4096; `_Atomic long` — в стиле существующего кода.
16. #3: все обращения к `first_pending` — под `g_lock`.
17. #10: `re_clip_bytes` — глобальный между кейсами, сбрасывать на кейс;
    `SELECT_BLOCK` писать через `brd_view_set_block` (API), учесть ось
    (`blk_c0 == blk_c1 && blk_r0 < blk_r1`); новому файлу нужны extern
    `replay_spike_cases`/count и строка в `check_test_hermetic.cmake`
    `data_only`.
18. #6: валидация по умолчанию — O(ops × байты) на операцию; измерить
    monkey-тесты под TIMEOUT 120.
19. Asan-прогон новых pool/gap путей в плане не был заявлен — добавить
    `test.bat core Asan`.

## Без находок

- #1: сценарий порчи на 16K/64K-страничном ядре реален; 16K flo-страницы на
  4K-ОС безопасны (все смещения кратны 16K от выровненной базы); макрос
  linux-arm корректен для 4K/16K; runtime-guard отсекает 64K; все 5
  инициализаторов `VMemOps` найдены.
- #2: кэши на месте, `sysconf == -1` не обработан; `<stdatomic.h>` разрешён
  (`check_core_pure.cmake:25`, C17); гонка латентная, print-воркер в
  tty/mac-пути отсутствует.
- #3: баг вытеснения реальный, потребители/семантика подтверждены.
- #4: `gap_grow`/`delete`-переполнения реальны, clamp `count > len - pos`
  верен.
- #5: ровно четыре `ASSERT_TRUE_MSG(ms < 2000.0)`, все в `fast;win32`;
  `TIMING_ASSERT` в non-strict печатает; twins поднимут perf до 6.
- #6: `MONKEY_DEFAULT_SEED` ненулевые; seed 0 вырожден.
- #7: `max_cells` в тесте действительно 0; recompute даёт ~70000.
- #8: `EnterSplitsMidLine` — единственный без `es_fail`; `es_type` уже
  проверяет результат.
- #10: отдельный массив spike-кейсов + оба цикла реализуемы; движок умеет
  `SELECT_BLOCK`/`UNDO`/`REDO`; CMake — `target_sources`; block delete/cut
  детерминированы; undo/redo-цепочка укладывается в шаг (seal после шага).

## Внесено в план

Блокеры 1–3, major 4–10, minor 11–19 внесены в
`plan_p3_h8_pool_tests_2026-12-13.md`. Уточнение при реализации блокатора 1:
per-kind `first_pending` отвергнут — он ломает существующий
`KindsAndMarkIsolation` (второй отчёт того же вида после нового mark должен
быть виден). Принят механизм «кольцо 8 + carry 32 вытесненных unrecovered
(FIFO)»: точная семантика в окне до 40 отчётов на команду, граница
задокументирована. #4 получил проверку `alen+blen` и guard `shrink`;
#1 — делегирующий page_size у posix/fault, `vmem != NULL`, тест «reserve не
вызван»; #5 — пометка «twins non-blocking»; #6 — оба op'а и seed-хелпер в
трёх местах; #7 — recompute до пометки stale; #9 — A1-3..A1-5; #10 — новые
op'ы `REPLAY_PASTE_COLUMN`/`REPLAY_PASTE_PLAIN`, ручные ожидания, round-trip
колонок, `data_only` в hermetic; в «Не входит» добавлен A1-9 ownership.
План после правок реализуем как есть.
