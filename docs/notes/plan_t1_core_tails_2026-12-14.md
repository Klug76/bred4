# План: T1 — core-хвосты P3 (2026-12-14)

Вход: `handoff/handoff-2026-12-14-000829.md` (хвосты H1–H8),
`docs/notes/plan_p3_h8_pool_tests_2026-12-13.md` («Не входит в H8»),
`docs/notes/plan_p3_h1_docs_dead_2026-12-13.md` (§18: пуловые API —
test/bench seams, не удалять), `docs/notes/audit_2026-12-11.md`.
Ритм: план → независимый read-only аудит плана → правки → коммит
«план+аудит» → реализация → mac-гейт → memo.

**Состав T1.** E7-6 (похищение owner-слота pin'ов), E7-7 (`a_oom`
защёлкивается на транзиентном realloc), A1-2 (NULL-слот
`flo_alloc_static`), A1-7 (липкий `brd_alloc_fail_at` при падении
assert'а между arm/disarm), полнота policy-списков (fs win/mac/tty).
Всё — ядро/политики, проверяется mac-гейтом.

## T1. Правки

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/core/lex/brd_lex_a.c:219-253`, `brd_lex_internal.h:36-44,71` (E7-6) | `a_pin_slot` при нехватке слотов возвращает `&a_pins[0]`; комментарий обещает «the oldest key loses its pin» | похищается всегда слот 0, а не самый старый owner: после пин-последовательности 0,1,2,3,4,0 теряется owner4, а не owner1; вытесняется именно защищаемая видимая полоса | `BrdLexPin` получает `uint64_t seq`, `BrdLex` — `uint64_t a_pin_seq`; `lexa_pin_rows_for` ставит `seq = ++a_pin_seq`; `a_pin_slot` при отсутствии free/owner-совпадения выбирает слот с минимальным `seq` (LRU), комментарий приводится к коду; `lexa_release` сбрасывает `a_pin_seq`. Тест: 3000-строчный INI, пять owner'ов с полосами 10-19/300-309/600-609/900-909/1200-1209, повторный пин owner0 → после полного скана полоса owner1 вытеснена (строки 1324-1333), полосы 0/2/3/4 живы; старый код вытесняет owner4 |
| 2 | `src/core/lex/brd_lex_a.c:43-53,329-474,548-577`, `brd_lex.c:44-71`, `brd_lex_internal.h:65` (E7-7) | при отказе `realloc` в `a_buf_ensure` выставляется `a_oom`; флаг не снимается никогда (`scan_pending` false, `scan_failed` true до конца документа) | транзиентный отказ `a_buf_ensure` навсегда отключает tier-A; `n < 0` и `st == 0xFFFF` — детерминированные пределы (cap/stack), их ретрай дал бы полный перескан с row 0 на каждую правку | новое поле `bool a_oom_retry`: `true` **только** на двух отказах `a_buf_ensure` (scan_rows/publish); `n < 0` и `st == 0xFFFF` ставят `a_oom_retry = false` (как сейчас, навсегда); `brd_lex_note_content_change_range` снимает `a_oom`/`a_oom_retry` только при `a_oom_retry`; `lexa_release` сбрасывает оба. VM-классификация не вводится — `brd_lex_vm_debug_cap_oom` debug-only и в Release не компилируется. Шов `brd_lex_debug_fail_a_buf(bool)` под `FLO_DEBUG_MODE > 0` (production Release — no-op, test-objs всегда 2): одноразовый отказ в `a_buf_ensure`. Тест: свежий INI-док, arm → скан даёт `brd_lex_scan_failed` (disarm до assert'ов), правка `brd_doc_insert_cp` → `scan_failed == false`, `scan_pending == true` → доскан → `row_spans_ready(0)`, `valid_to == line_count`; старый код остаётся failed. Release-компиляция core входит в гейт |
| 3 | `src/core/flo_pool.c:880-884,246-289,920-924,1069-1084`, `flo_pool.h:139-151`, `tests/test_flo_pool.c:194-208,560-577` (A1-2) | `flo_alloc_static` кладёт в слот NULL; `pool_alloc_slot` считает NULL свободным и после заворота `current_pp` выдаёт тот же слот повторно | зарезервированный слот виден как свободный (латентно: production-вызовов нет, только тесты); `flo_live_state_kind` deref'ит любой non-NULL слот; `flo_free_handle` на reserved-слоте abort'ит | слот резервируется sentinel-значением `FLO_SLOT_RESERVED` (приватный `((void *)(uintptr_t)1)`); `flo_alloc_static` кладёт его через `pool_alloc_slot`; `flo_live_state_kind` пропускает sentinel (не блок); `flo_try_alloc_dynamic` при отказе оставляет sentinel, при успехе перезаписывает; `flo_free_handle` освобождает неиспользованный reserved-слот (не leak) без `flo_free`; header-комментарии фиксируют контракт. API не удаляется (H1 §18). Тесты: `StaticDynamic`/`AllocDynamicFailureLeavesSlotEmpty` — `*slot != NULL` (старый код NULL), `flo_live_state` 0 после резерва/1 после dynamic; **`StaticSlotIsNotReused`** — зарезервировать первый слот, затем ≥4096 `flo_alloc_static` (заворот `current_pp` и на 512-слотах 4K-страницы, и на 2048 слотах 16K): ни один адрес не равен первому (старый код падает); `StaticSlotCanBeReleased` — `flo_free_handle` на reserved-слоте освобождает его |
| 4 | `src/core/brd_alloc.h:18-22`, `tests/test_brd_doc.c:3635-3637,3661-3663`, `tests/test_brd_history.c:80-82`, `tests/test_brd_view.c:741-743` (A1-7) | в четырёх местах `brd_alloc_fail_at(k)` → `ASSERT` → `brd_alloc_fail_at(0)`; при падении assert'а возврат из теста оставляет процесс-глобальный шов взведённым | следующая тестовая функция получает чужой отказ аллокации и падает не по своей причине; это и есть «липкость» (остальные ~20 сайтов разоружаются до assert'ов) | переставить: захватить результат в переменную, `brd_alloc_fail_at(0)`, затем `ASSERT`; в `brd_alloc.h` дописать контракт шва (process-global, one-shot, разоружать до assert'ов). Код-онли: сценарий наблюдаем только при намеренно падающем assert'е; дискриминация — сам факт отсутствия arm-before-assert по статическому обходу всех сайтов |
| 5 | `tests/check_fs_policy.cmake:70-120`, `tests/check_fs_policy_mac.cmake:80-110`, `tests/check_fs_policy_tty.cmake:48-62`, `src/platform/win32/win_dlg_system.cpp:77`, `win_file_io.c:55,190`, `RecoveryStore.swift:262,287`, `tty_file_io.c:101,236,438,461` (policy-полнота) | списки токенов не покрывают реально используемые FS-API: win — `SHCreateItemFromParsingName` (system-диалоги, модуль вне `fs_owner_paths`), `GetFileInformationByHandle` (owner `win_file_io.c`); mac — `resourceValues(` (Foundation-stat в `RecoveryStore`); tty — `fsync`/`flock` (owner `tty_file_io.c`) | новый модуль может позвать эти API и пройти политику: файл-владелец не требуется, токен не ловится; `win_dlg_system.cpp` — панель выбора файла, но вне owner-списка | добавить ровно реальные пробелы: win `SHCreateItemFromParsingName(`, `GetFileInformationByHandle(` + owner `win_dlg_system.cpp` (полный owner, как `win_dlg_open/save.c`); mac `resourceValues(` в read_calls (владелец — `state_owners`, RecoveryStore уже там); tty `fsync(`, `flock(`. `attributesOfItem`/`fdatasync`/`fcntl` **не добавляются**: в коде платформ не используются, `fcntl` к тому же overbroad (терминальный `O_NONBLOCK`). `policy_selftest` — pass/fail на каждый из пяти токенов: win `sub/evil.cpp` fail / `win_dlg_system.cpp` pass, `GetFileInformationByHandle` в `sub/evil.c` fail / `win_file_io.c` pass; mac `app/AppController.swift` fail / `io/RecoveryStore.swift` pass; tty `tty_app.c` fail / `tty_file_io.c` pass (для fsync и flock отдельно) |
| 6 | `src/core/lex/brd_lex.h:181-185,216-218`, `docs/notes/lex_a_scheduler.md:17`, `src/platform/win32/win_lex_notice.c:12-14` (контракты E7-6/E7-7) | публичный заголовок обещает «stays on tier B until the next attach» и что пин снимается только публикацией чужой строки; `win_lex_notice` держит `fail_doc` навсегда | после E7-7 транзиентный отказ снимается правкой (контракт заголовка неверен); при >4 owner'ах пин снимается и на `pin_rows_for`; после восстановления реальный предел не покажет тост | обновить комментарии `brd_lex.h` (pin eviction LRU; `scan_failed`: allocation-отказ ретраится на следующей правке, cap/stack — latch) и таблицу scheduler §6; в `win_lex_notice_check` сбрасывать `fail_doc`, когда `brd_lex_scan_failed` false (тост после реального предела снова возможен). Win32-проверка `test_lex_notice_win32` — на Windows-гейте после pull, пометка в memo |

## Тесты и гейты

- mac: `./build.sh Debug`; блокирующий
  `ctest --test-dir build -LE perf --output-on-failure` (76 кейсов из 78
  ctest); strict-perf
  `ctest --test-dir build -L perf --output-on-failure --repeat until-pass:3`.
- **Release-компиляция core обязательна** (блокер аудита):
  `./build.sh Release` — production `bred4_core_objs` без `FLO_DEBUG_MODE`;
  мак-гейт Debug этого не видит. Достаточно сборки, полный Release-прогон
  не входит.
- Новые/правленые кейсы:
  - `test_brd_lex_a_doc`: `pin_fifth_owner_evicts_oldest` — 3000 строк,
    пины owner0..4 (10-19/300-309/600-609/900-909/1200-1209), затем
    повторный пин owner0, **до проверок** `!scan_failed` и
    `valid_to >= line_count`; строки 300-309 вытеснены, 10-19/600-609/
    900-909/1200-1209 живы (полосы включительные). `a_oom_retry_after_edit`
    — arm шва, скан → `scan_failed` (disarm до assert'ов), правка
    `brd_doc_insert_cp` → `!scan_failed`, `scan_pending`, доскан →
    `row_spans_ready(0)`, `valid_to >= line_count` (watermark может быть
    `line_count + 1` из-за `pad` следующей строки); шов сбрасывается в
    `UTEST_F_SETUP/TEARDOWN(DocFixture)` рядом с `set_doc_max`.
  - `test_flo_pool`: `StaticDynamic`/`AllocDynamicFailureLeavesSlotEmpty`
    (reserved non-NULL, live_state 0/1), `StaticSlotIsNotReused` (≥4096
    резервов, ни один не равен первому), `StaticSlotCanBeReleased`.
  - `test_brd_doc`/`test_brd_history`/`test_brd_view`: переупорядочены
    четыре arm/assert/disarm-сайта (без новых кейсов).
  - `policy_selftest`: pass/fail на пять новых токенов (win SHCreate/
    GetFileInformationByHandle, mac resourceValues, tty fsync/flock).
  - `test_lex_notice_win32`: кейс «после восстановления снова тост» —
    на Windows-гейте (T1 его не гоняет).
- Дискриминация (снять фикс → кейс падает): E7-6 (owner1/owner4),
  E7-7 (`scan_failed` после правки; проверять именно состояние, не
  возврат `scan_all`), A1-2 (`StaticSlotIsNotReused`), policy
  (selftest-кейсы до добавления токенов). A1-7 — code-only, см. таблицу.
- Windows-гейт — после pull на Windows: policy-правки, `win_lex_notice`,
  `test_lex_notice_win32`; пометка в memo/handoff.

## Риски

- E7-6: `seq`-счётчик uint64, переполнение нереально; вытеснение LRU
  меняет только выбор жертвы при >4 живых owner'ах (в продукте 2 панели
  + tty).
- E7-7: ретраится **только** отказ `a_buf_ensure`; cap/stack-пределы
  остаются защёлкнутыми, поэтому полного перескана на каждую правку нет.
  После правки транзиентный сбой даёт одну повторную попытку; при
  устойчивой нехватке памяти скан снова останавливается (busy-loop нет).
  Шов — no-op в production Release (`FLO_DEBUG_MODE=0`), активен в
  test-objs (всегда 2); Release-компиляция проверяется отдельно.
- A1-2: sentinel `1` не должен deref'иться; проверены `pool_alloc_slot`,
  `pool_free_slot`, `flo_free`, `flo_free_handle`, `flo_live_state_kind`,
  dynamic-путь, `pool_grow_static`/defrag, `flo_pool_destroy`;
  `flo_self_test` слоты не перебирает (утверждение старого плана
  исправлено). Отброшенный reserved-слот теперь освобождается
  `flo_free_handle`, скрытой утечки в exit-отчёте нет.
- A1-7: перестановка не меняет семантику успешных прогонов; при отказе
  шов теперь разоружён до assert'а.
- Policy: `win_dlg_system.cpp` становится полным owner'ом (панель);
  `GetFileInformationByHandle`/`resourceValues`/`fsync`/`flock` уже
  используются только владельцами, политика начнёт это закреплять.
  `fcntl` сознательно не добавлен (терминальные флаги), `fdatasync`/
  `attributesOfItem` не используются — future-proof без кейсов.
- `win_lex_notice` сброс `fail_doc` меняет Win32-файл, который T1 на mac
  не компилирует: проверка `test_lex_notice_win32` — на Windows-гейте
  после pull, риск ограничен тостом.

## Не входит в T1

- A1-9 (ownership отчёта print-воркера) — нужна модель владельца
  mark/потока, отдельное решение.
- E15-2/E15-3/E15-5 (win32-рендер) — Windows-машина.
- CI slow/perf/sanitizer, E7-4 (golden-полы), рост replay-корпуса,
  E24-1 per-cluster — следующие пакеты.

## Правки после аудита

Независимый аудит — `docs/notes/audit_plan_t1_core_tails_2026-12-14.md`
(approve-with-changes). Внесено: E7-7 ретраит только `a_buf_ensure`
(debug-only VM-классификация убрана, Release-блокер снят; cap/stack
latch; тест проверяет `scan_failed`/`pending`/`row_spans_ready`, не
возврат `scan_all`); шов под `FLO_DEBUG_MODE` + сброс в fixture
teardown; A1-2 получил тест реальной повторной выдачи (`StaticSlotIsNotReused`,
≥4096) и освобождение reserved-слота через `flo_free_handle`; policy
ограничена фактическими пробелами (5 токенов, `fcntl`/`fdatasync`/
`attributesOfItem` не добавляются) с pass/fail на каждый; E7-6-тест
ужесточён (scan_failed/valid_to, проверка строк 300-309); контракты
`brd_lex.h`/scheduler и сброс `fail_doc` в `win_lex_notice` добавлены
с отложенной Windows-проверкой.

## Результат реализации (2026-12-14)

- Коммиты: `6573181` (план+аудит), `0dd974f` (pin LRU + a_oom retry),
  `35d8dc7` (reserved-слот + alloc-disarm), `e60a9b9` (policy + notice),
  `acf2c69` (sentinel вне size-override для `test_flo_pool_silent`).
- Дискриминация: старый `a_pins[0]` — `FAIL pin_fifth_owner_evicts_oldest`;
  без снятия `a_oom_retry` — `FAIL a_oom_retry_after_edit`; NULL-слот —
  `FAIL StaticSlotIsNotReused`; снятие токенов — `policy_selftest` падает
  на `fs_mac_resource_bad`, `fs_win_shcreate_bad`, `fs_tty_fsync_bad`.
- Гейт: `./build.sh Debug` зелёный; блокирующий ctest **76/76** (policy
  11/11, tty 11/11); strict-perf 2/2 (`--repeat until-pass:3`);
  `./build.sh Release` — 540 шагов, зелёный (Release-компиляция core).
- Отложено на Windows: policy-кейсы `win_dlg_system.cpp`/
  `GetFileInformationByHandle`, `test_lex_notice_win32` (новый кейс
  `scan_limit_notice_reappears_after_recovery`), общий Windows-гейт.
