# План: P3-гигиена, пакет H8 — пул и тестовая инфраструктура (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (кластеры «Пул», «Тесты»,
«Policy/гейт»), рабочие заметки аудита `%TEMP%\bred4_audit\notes.md`
(A1-1, A1-3..A1-5, A1-8, A1-9, A1-10, E10-1, E11-3, B2-10, B2-11, A2-9,
C1-6, K3 gaps replay), план этапа в шапке
`plan_p3_h1_docs_dead_2026-12-13.md`, handoff
`handoff/handoff-2026-12-13-211650.md`. H7 отложил сюда тайминговые assert'ы и
реплей-корпус. Независимый аудит плана — `audit_plan_p3_h8_pool_tests_2026-12-13.md`
(approve-with-changes: один spill-слот `brd_oom` не эквивалентен «earliest
unrecovered» и тест загрязнён прошлыми отчётами; `alen + blen` в
`create_parts` переполняется до проверки; фейковый vmem обязан отдавать тот же
page_size, которым выравнивает; «column paste» кейс на деле не колоночный;
strict-twins неблокирующие). Ритм: план → аудит → правки плана → коммит
«план+аудит» → реализация двумя срезами → гейт → memo.

**Разделение среза.**

- **H8A — пул и OOM-журнал:** размер страницы vmem (A1-1), гонка кэша
  page-size и `sysconf` (A1-8), журнал `brd_oom` (A1-9), переполнения
  `brd_gap` (A1-10).
- **H8B — тестовая инфраструктура:** тайминговые assert'ы (E10-1/E11-3),
  monkey-опции (B2-11), вакуумные assert'ы (A2-9, B2-10), гигиена
  `test_flo_pool` (A1-3..A1-5), рукописные replay-кейсы (K3 gaps).

## H8A. Пул и OOM-журнал

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/core/flo_pool.c:28-40` (`FLO_PAGE_SIZE`), `:704-792` (`flo_pool_create`); `src/core/flo_pool.h:57-74` (`VMemOps`); `src/platform/{win32,tty,mac}/*_vmem.c`, `tests/posix_vmem.c:21-31`, `tests/test_flo_pool.c:373-391` | `FLO_PAGE_SIZE` = 16K только для Apple arm64, иначе 4K; vmem-слой округляет commit/decommit до страницы ОС (`tty_vmem.c:15-28`, `mac_vmem.c:21-33`). На 16K/64K-страничном Linux arm64 decommit одной 4K-страницы округляется до страницы ОС и гасит живые данные (`MADV_DONTNEED` + `PROT_NONE`) — A1-1; проверки размера нигде нет | Apple Silicon учтён (16K); остальные страничные ядра — нет. Латентно и для тестового `posix_vmem`, если его `page_size` разойдётся с `align_range` | compile-time: 16K и для linux aarch64 (`defined(__linux__) && (defined(__aarch64__) \|\| defined(__arm__))`); новый `VMemOps.page_size` (`size_t (*page_size)(void)`): win — 4096, tty/mac — общий `page_size()` (sysconf), **posix_vmem — тот же `page_size()`, которым выравнивает** `align_range`, фейк `g_fault_vmem` делегирует в `g_fault_base->page_size` (не константа). В `flo_pool_create` до `reserve`: `if (!vmem) return NULL;` и `if (vmem->page_size && vmem->page_size() > FLO_PAGE_SIZE) { brd_oom_report("flo", "page_size_unsupported", os_page, NULL); return NULL; }` — 64K-ядро получает чистый отказ вместо порчи. `static_assert`/комментарий: `FLO_PAGE_SIZE` — степень двойки, runtime-guard — страховка. Обновить все 5 инициализаторов |
| 2 | `src/platform/tty/tty_vmem.c:8-13`, `src/platform/mac/mac_vmem.c:14-19` | `static long sz = 0; if (sz == 0) sz = sysconf(...)` — гонка (C11 UB), `sysconf == -1` не обработан | A1-8; гонка латентная (tty/mac print — main-thread, `tty_print.h:12-13`, `PrintJob.swift:11-13`; win print-воркер использует `win_vmem_ops` с константой), но кэш всё равно UB | `static _Atomic long` (как принятый стиль), relaxed load/store; `sysconf <= 0` → известный размер по платформе (`__APPLE__ && __aarch64__` → 16384, иначе 4096); `<stdatomic.h>` |
| 3 | `src/core/brd_oom.c:6-10,55-98` | кольцо на 8 записей: при 9+ отчётах в одной команде ранний **unrecovered** вытесняется более новыми (в т.ч. recovered) → `brd_oom_unrecovered_since(mark)` возвращает `NONE`, UI молчит о реальном отказе | A1-9; семантика потребителей — «самый ранний unrecovered с seq > mark» (`win_edit_edit.c:23-41`, `tty_app.c:434-445`, `EditState.swift:65-72`). Per-kind `first_pending` не годится: второй отчёт того же вида после нового mark перестаёт быть виден (существующий `KindsAndMarkIsolation` это пинит) | кольцо остаётся, но вытесняемая **unrecovered** запись (не INTERNAL) не теряется: переносится в `g_carry` (32 записи, FIFO, всё под `g_lock`). `recover_since(m)` помечает кольцо и carry, восстановленные carry-записи компактно удаляются; `unrecovered_since(mark)` — минимум по кольцу и carry. Точная семантика в окне до 40 отчётов на команду; дальше теряется самый старый — граница задокументирована. `brd_oom.h` не менять |
| 4 | `src/core/brd_gap.c:44-60` (`gap_grow`), `:133-147` (`brd_gap_create`), `:159-178` (`create_parts`), `:213-220` (`brd_gap_delete`), `:221-233` (`brd_gap_shrink`) | `capacity > UINT32_MAX - add` → `false` без записи в OOM-журнал; в create/create_parts не проверяются `len + BRD_GAP_INITIAL` и (в parts) сам `alen + blen`; `pos + count > len` переполняется при большом `count`; `shrink` считает `len + BRD_GAP_INITIAL + len/8` без проверки | A1-10 | grow-overflow: `brd_oom_report("flo", "brd_gap.grow.overflow", add, NULL)` + false. create: `if (len > UINT32_MAX - BRD_GAP_INITIAL) { report(...); slab_put; return NULL; }`. create_parts: **сначала** `if (alen > UINT32_MAX - blen) { report; slab_put; return NULL; }`, затем `len = alen+blen` и та же проверка на `+ BRD_GAP_INITIAL`. delete: `if (count > len - pos) count = len - pos;`. shrink: при переполнении `new_cap` — не шринкать (return, без порчи). Источник — `"flo"` (класс MEMORY, как size_overflow в flo_pool; контракт H1) |

## H8B. Тестовая инфраструктура

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 5 | `tests/test_mru_win32.c:237,509,554`; `tests/test_recovery_win32.c:381` | `ASSERT_TRUE_MSG(ms < 2000.0, ...)` — жёсткий wall-clock assert в тестах `fast;win32` блокирующего гейта, мимо `TIMING_ASSERT` → флейк на медленных/AV-машинах | E10-1/E11-3; `test_now_ms` — санкционированный шов, строгая проверка должна жить в perf-проходе (`BRED4_STRICT_TIMING=1`) | заменить на `TIMING_ASSERT(ms < 2000.0)`; добавить twins `test_mru_win32_perf`/`test_recovery_win32_perf` (весь бинарник, `ENVIRONMENT BRED4_STRICT_TIMING=1`, `TIMEOUT 120`, метка `perf`). Perf-проход становится 6 тестов; **он non-blocking** (`gate.bat:17`) — в блокирующем гейте промах только печатается; так и записать |
| 6 | `tests/monkey_common.c:12-19` (`monkey_seed`), `:292-...` (`monkey_op`) | валидация (`BRED4_MONKEY_VALIDATE`) — opt-in: без env аудит текста/каретки не выполняется; `seed == 0` даёт вырожденный xorshift; env-переопределение seed в трёх тестах пишет `m->rng` напрямую, обходя clamp | B2-11; `MONKEY_DEFAULT_SEED` ненулевые (0x5EEDBEEF/0x5EED51E5/0x5EEDB10C); `BRED4CMD_PASTE_PLAIN` и `BRED4CMD_TOGGLE_WRAP` существуют (`win_edit.h:124,128`) и обрабатываются (`win_edit_edit.c:369-393`), все monkey-родители уже ловят `BRED4WM_SET_WRAP` | `validate` по умолчанию true (`BRED4_MONKEY_VALIDATE=0` выключает); хелпер `monkey_sanitize_seed(seed)` (`0` → `0x9E3779B9u`) применить и в `monkey_seed`, и в трёх env-переопределениях; добавить в op-таблицу `BRED4CMD_PASTE_PLAIN` (рядом с PASTE, после prime) и `BRED4CMD_TOGGLE_WRAP` (редкий ролл). Долг — только Alt-drag (мышиный модификатор) и IME/multi-codepoint чанк: записать комментарием. Время monkey-тестов вырастет (валидация — O(ops × байты документа)) — следить за TIMEOUT 120 |
| 7 | `tests/test_brd_doc.c:1939-1970` | `max_before = doc->max_cells` равен 0 (from_file не считает), `ASSERT_EQ(max_before, max_cells)` сравнивает 0 с 0 | A2-9; место важно: `brd_cells_recompute_max` чистит STALE и публикует cells, поэтому если вызвать его после пометки строки stale, тест перестанет покрывать stale-ветку | вызвать `brd_cells_recompute_max(doc)` **до** пометки строки stale (`:1953`), затем `ASSERT_TRUE(max_before > 0)` (~70000 для фикстуры); остальные assert'ы без изменений |
| 8 | `tests/test_edit_state.c:1189-1199` (`EnterSplitsMidLine`) | тест не проверяет `es_fail` (соседние Enter-кейсы проверяют) | B2-10; `es_type` уже `ES_EXPECT`-ит результат операции — добавление assert'а не ломает проходящий кейс | добавить `ASSERT_EQ(0, es_fail);` перед `es_close` |
| 9 | `tests/test_flo_pool.c:240-248` (A1-4), `:105-138,219` (A1-5), `:547-577` (A1-3) | A1-4: `TwoMillionLiveAllocations` не освобождает перед squeeze (defrag пропускается), возврат игнорируется; A1-5: семантика «reserved = полный размер» не закреплена; A1-3: `CommitFailure.SqueezeStops…` — мёртвая ветка (дыры 560 B, `pool_commit_pages` выходит раньше) | A1-3..A1-5; H8 всё равно правит этот файл (page_size), поэтому гигиену закрываем здесь | A1-4: освободить половину блоков перед squeeze и проверить результат/факт дефрагментации; A1-5: явные assert'ы на `flo_reserved`-семантику (полный VA-размер); A1-3: переписать кейс на фейковый vmem с отказом `commit` (fault-ops уже есть) — если отказ в этой точке недостижим, удалить кейс с комментарием, а не оставлять мёртвую ветку |
| 10 | `tests/test_edit_replay_data.h:3-5`; `tests/test_edit_replay.c:157-203`; `CMakeLists.txt:988-989` | заголовок обещает рукописные spike-кейсы, которых нет; корпус не содержит `REPLAY_SELECT_BLOCK`/`REPLAY_UNDO`; `REPLAY_PASTE` всегда `column=false, plain=false` — колоночная вставка движком не выражается | K3 gaps; `brd_view_set_block` есть (`brd_view.h:79`), `REPLAY_SELECT` использует API, только SELECT_BLOCK пишет поля напрямую | новый `tests/test_edit_replay_spikes.c` (`replay_spike_cases[]`/count + extern в data-заголовке): (a) **block-delete** — `brd_view_set_block` + `DELETE_SEL`, ожидание посчитано вручную; (b) **column cut/paste round-trip** — SELECT_BLOCK → `CUT` (clip_column=true) → `CARET` в исходный угол → новый op `REPLAY_PASTE_COLUMN` (`brd_edit_paste`, читает `re_clip_column`); ожидание — исходный документ (round-trip, без догадок о правилах колонок); (c) **undo/redo chain** — `INSERT`, `UNDO`, `REDO` отдельными шагами, ожидания вручную; (d) **plain multi-line paste** — новый op `REPLAY_PASTE_PLAIN` (`plain=true`) с `"x\r\ny"` в CRLF-документ, ожидание — литеральная вставка без конверсии отступа. `test_edit_replay.c` гоняет оба массива, сбрасывает `re_clip_bytes` на каждый кейс; `check_test_hermetic.cmake` — добавить `test_edit_replay_spikes.c` в `data_only` (строковые литералы) |

## Не входит в H8

- **E7-6** (похищение owner-слота pin'ов) и **E7-7** (`a_oom` защёлкивается на
  транзиентном realloc) — лексерные P3 вне H1–H8; handoff.
- **A1-9 ownership**: отчёт с print-воркера по-прежнему попадает в журнал и
  может быть приписан пользовательской команде (`win_edit_note_failure`);
  нужна модель владельца mark/потока — отдельное решение, handoff.
- **A1-2** (NULL-слот `flo_alloc_static`), **A1-7** (`brd_alloc_fail_at`
  липнет) — латентно/тестовый шов, при следующем касании.
- **Остальные «вакуумные» тесты C1-6** (sweep-инварианты
  `test_brd_eaw`/`test_brd_width`, random-sweep `test_brd_cluster`) — слабые, но
  реальные инварианты; E7-4 (golden-полы) — отдельный lexer-пакет.
- **Рост git-корпуса реплея** — генератор перегенерирует 50-тысячестрочный
  файл вручную; здесь только spike-кейсы.
- **Полнота policy-списков** и CI-джобы slow/perf/sanitizer — handoff.

## Тесты и проверки

- Windows: `build.bat Debug`, `test.bat fast`, в конце `gate.bat`
  (74 blocking + skip-check; perf-проход **6** тестов, non-blocking).
- Новые/правленые кейсы:
  - `test_flo_pool`: `PageSizeGuardRejectsLargePages` — отдельный фейковый
    `VMemOps` с `page_size() == 65536`; assert: `flo_pool_create` NULL,
    `reserve` **не вызывался** (счётчик в фейке), отчёт в журнале (hook);
    `g_fault_vmem` делегирует `page_size` в базу; `test_vmem_ops()->page_size()`
    совпадает с тем, что использует `posix_vmem` для выравнивания.
  - `test_brd_oom`: `EarliestUnrecoveredSurvivesEviction` — свежий
    `mark = brd_oom_mark()` (seq прошлых тестов не мешают: они ≤ mark),
    отчёт HISTORY (seq mark+1), 10 отчётов DOC_LIMIT (выдавливают HISTORY из
    кольца в carry), `recover_since(mark+1)`, `unrecovered_since(mark)` ==
    HISTORY (старый код: NONE); затем `recover_since(mark)` → NONE.
  - `test_brd_gap`: `CreateRejectsHugeLen` (`len > UINT32_MAX-64` → NULL +
    отчёт + слот слаба возвращён), `CreatePartsRejectsWrappingLengths`
    (`alen=0xFFFFFFF0, blen=0x20` → NULL, без аллокации/переполнения),
    `DeleteClampsHugeCount` (`delete(g,0,UINT32_MAX)` → пустая строка).
  - `test_mru_win32`/`test_recovery_win32`: `TIMING_ASSERT` + perf-twins.
  - monkey: валидация по умолчанию, seed-clamp в env-путях, два новых op'а.
  - `test_edit_state`: `EnterSplitsMidLine` + `es_fail`.
  - `test_brd_doc`: осмысленный `max_before` (recompute до пометки stale).
  - `test_edit_replay`: 4 spike-кейса (block-delete, column round-trip,
    undo/redo, plain multi-line paste).
- Asan: `build.bat DebugAsan` + `test.bat core Asan` — новые pool/gap пути и
  `delete(g,0,UINT32_MAX)`.
- WSL (Ubuntu-24.04): `cmake --build /tmp/b4_h8 --target test_tty_app
  --clean-first` (компилирует `tty_vmem.c`) + `ctest -R 'test_tty_app$'`.
- mac: `mac_vmem.c` — тот же код; проверка на mac-машине (code-only здесь).
- 16K `FLO_PAGE_SIZE` для linux-aarch64 здесь не компилируется (WSL x86_64) —
  code-only, отметить в memo.

## Риски

- #1: `VMemOps.page_size` — новое поле; все инициализаторы обязаны заполнить
  его (0 = «неизвестно» → guard пропускается). 64K-ядро получит отказ создания
  пула: tty печатает «no memory for the document pool», Windows выходит молча
  (`win_main.c:1730-1731`) — это осознанно (лучше чистый выход, чем порча).
- #2: relaxed-атомик достаточен (идемпотентная инициализация), fallback при
  `sysconf <= 0` — известный размер платформы, а не 4096 невпопад.
- #3: carry хранит вытесненные **unrecovered** записи в порядке вытеснения
  (FIFO, 32 шт); при переполнении теряется самый старый. Для потребителей
  («самый ранний unrecovered после mark») этого достаточно в окне до 40
  отчётов; per-kind earliest сознательно отвергнут — он ломает семантику
  «отчёт после нового mark».
- #4: `alen + blen` проверяется до суммы; `slab_put` возвращает слот при
  любом отказе; `shrink` при переполнении просто не сжимает.
- #5: twins неблокирующие — регрессия по времени печатается, но гейт не
  валит; такова текущая конвенция perf-прохода.
- #6: валидация по умолчанию может замедлить monkey до секунд и вскрыть
  реальные баги — чиним код/тест, env-выключатель остаётся аварийным.
- #10: ожидания spike-кейсов считаются вручную (не «движок — оракул»);
  колоночный кейс — round-trip, поэтому не зависит от тонкостей колоночной
  вставки; `REPLAY_SELECT_BLOCK` заменяется на `brd_view_set_block` (API,
  нормализует углы и ось).
