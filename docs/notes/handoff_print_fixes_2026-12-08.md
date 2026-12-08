# Handoff: аудит и фиксы подсистемы печати

Дата: 2026-12-08. Статус: два аудита дня закрыты (H1–H8 +
пробелы тестов — `audit_print_subsystem_2026-12-08.md`; F1–F25 —
`audit_print_2026-12-08.md`, mac-машина), план фиксов принят автором
(`plan_print_fixes_2026-12-08.md`, включая правку S0 после аудита
исполнимости), стадии **S1–S4 и S6** сделаны и зелёные на windows
(S3 — без отложенного F21; коммиты `9201f56`, `a9b72bc`, `7d27189`,
`5db678e`, `867c640`, `7150c36`, `e249d3c`, `5b449d3`, `f490aee`,
`8f6d738`, `dc49076`, `2247643`, `4b52010`, `ae02bf7`, `2f7f074`,
`aa13cdc`, `de892e2`, `ffd6073`, `56f6840`, `b664d11`, `b3b2f1e`;
гейты — §5). F5 сделан по отдельному плану
`plan_print_f5_direct_clone_2026-12-08.md` (аудит —
`audit_plan_print_f5_direct_clone_2026-12-08.md`); S3 — по
`plan_print_s3_winrt_hardening_2026-12-08.md` (аудит —
`audit_plan_print_s3_winrt_hardening_2026-12-08.md`); S4 — по
`plan_print_s4_gdi_liveness_2026-12-08.md` (аудит —
`audit_plan_print_s4_gdi_liveness_2026-12-08.md`); S6 — по
`plan_print_s6_shared_snapshot_2026-12-08.md` (аудит —
`audit_plan_print_s6_shared_snapshot_2026-12-08.md`). Открыты: F21
(отложен, нужен дизайн-вход), S7, mac-прогон core-правок S2/S6
(включая `brd_snapshot.c`, `brd_print.*`), mac-адаптация F4, ручная
приёмка, повторный Release-гейт после S6.
Ход работ — `memo/log-windows.md` (записи 08.12). Этот файл — вход в
продолжение; порядок и описания стадий — в плане.

## 0. Как пользоваться

- **Читать перед стартом:** этот файл; план `plan_print_fixes_2026-12-08.md`
  (порядок S0–S7, ограничения, flo-инвариант); аудиты с доказательствами
  (`audit_print_subsystem_2026-12-08.md` — win/mac находки H1–H8,
  `audit_print_2026-12-08.md` — F1–F25, их §5 — таблица приоритетов);
  threading-контракт `design_print_threading_2026-12-01.md`; правила —
  `AGENTS.md`, `memo/facts-windows.md`.
- **Решения автора (08.12, в плане):** объём — полный свод обоих
  аудитов; политика правок при открытой печати — «снапшот по открытию»
  для GDI/mac (WinRT — по Т16); архитектурный срез S6 — финальным
  этапом; сквозной CLI-тест печати в ctest **не добавлять** (только
  ручная приёмка).
- **Гейты:** каждый фикс — отдельный коммит; итерации `test.bat fast`,
  конец стадии — `gate.bat`; core-стадии (S2, S6) — ещё
  `build.bat DebugAsan` + `test.bat full Asan`. После core-правок —
  **прогон на mac-машине** (общие TU: `brd_print.*`, `brd_wrap.c`,
  `brd_grid.c`, `brd_oom.*`, `brd_print_row.c`); после pull с mac —
  обязательный win-прогон (`facts-windows.md`). Release/ReleaseStatic —
  только по указанию автора.
- **`bred4.exe`** для ручной приёмки — только с разрешения автора
  (правило AGENTS.md), в том числе в Autonomous mode.
- **flo-инвариант (жёсткое ограничение):** `flo_pool.c/h` не получают
  синхронизации; «один поток в пуле за раз» обеспечивается внешним
  владением/handoff и локами уровня layout/клона. Ядро не должно
  становиться потокобезопасным — параллельные use-функции одного
  layout запрещены контрактом (тест «два потока — один layout» на core
  невалиден, S0 пересмотрен).

## 1. Сделано (S1 + S2)

**S1 — HIGH-гонки/UAF (зелёные: fast 65/65, gate 67/67 + perf 4/4):**

- **F14** (`win_print_gdi_window.c`): liveness `g_sess != s` до первого
  разыменования `s` после `PrintDlgExW` (print-окно — owned-окно
  выключенного владельца, живёт во время диалога); члены `pd`
  освобождаются только при `SUCCEEDED(hr)`; `close_request` игнорирует
  закрытие при `in_dialog`.
- **F1/H1** (там же): `paint_preview` при `job_active` рисует только
  лист (geometry `setup` — UI-owned), текст страницы не трогает —
  гонка на лекс-скрэтче клона с воркером закрыта.
- **F18** (`win_print.cpp`): `ctx->current` в teardown через
  `std::atomic_store`; все обращения к `current` атомарны.
- **F20/H2** (`win_print.cpp`): promise в `ensure_layout` отдаёт сам
  `shared_ptr<LayoutEntry>`/nullptr; ожидающий возвращает построенный
  entry, не `atomic_load(current)`; лишний `atomic_store` из `Paginate`
  убран.

**S2 — корректность данных (кроме F5; fast 65/65, gate 67/67 + perf
4/4, Asan 67/67):**

- **F3** (red-green): шов `brd_print_debug_wrap_budget(uint64_t)` в
  `brd_print.c`, аксессор `brd_wrap_scan_blocked()`, отказ
  `brd_print_layout_create` при latch по `BRD_WRAP_BYTES_MAX` (estimate-
  строки пагинировались бы неверно). Тест
  `PrintFixture.RefusesLayoutWhenScanLatches` — красный до фикса
  подтверждён прогоном; `test_brd_print` 31/31.
- **F7**: `g_walk` в `brd_wrap.c` (3 поля) и `brd_grid.c` (9 полей) —
  параллельные `_Atomic uint64_t`-структуры внутри .c (публичные
  stats-структуры и читатели не тронуты), записи — relaxed
  `atomic_fetch_add` (15 мест). Остаток B3b закрыт.
- **F8**: `g_hook` в `brd_oom.c` → `_Atomic(BrdOomFn)` (acquire/release)
  + контракт в `brd_oom.h` (report с любого потока, хук — thread-safe
  и только логирование).
- **F16**: политика «снапшот по открытию» задокументирована в
  REQUIREMENTS Т16 и ARCHITECTURE §13 (поведение не менялось).

**F5 — прямой клон печати (S2.2, коммит `5b449d3`; план+аудит
`e249d3c`):**

- `brd_doc_clone_internal` (`brd_snapshot.c`): тело — конкатенация
  строк без EOL (байт-в-байт как blob), индекс `BrdFileLine` из
  `off/len/eol`, метаданные файла из источника (fileless — дефолты),
  `escape_count` — live-счётчик без пересчёта, копирование
  `content_version/paste_eol/is_mixed_eol`, `tab_size` через setter;
  last-EOL проверяется как у restore; OOM-репорт по каждой аллокации.
  `brd_print_layout_create` больше не пишет snapshot: −264 МиБ
  транзиента на 256-МиБ документе, один O(T)-проход.
- Шов `brd_snapshot_debug_write_count()`; `test_brd_print`
  `LayoutCloneMatchesSnapshot` дал red до смены пути (layout писал
  snapshot) и зелёный после. Oracle `DirectCloneMatchesSnapshot` в
  `test_brd_snapshot` (6 кейсов, включая override paste/mixed и
  fileless gap-строки) сверяет прямой клон с эталонным snapshot-клоном;
  `test_brd_soak` клонирует каждую 8-ю итерацию.
- Нюанс: у клона при `content_version == 0` `text_bytes` = тело (без
  EOL), при `> 0` пересчитывается с EOL — ведёт себя как snapshot-клон;
  кэш не «ремонтируется» (см. план §2).

**S3 — WinRT hardening (кроме F21; коммиты `8f6d738`, `dc49076`,
`2247643`, `4b52010`; план+аудит `f490aee`):**

- **F24**: `hr_guard`-envelope на COM-границах (`MakeDocument`/
  `Paginate`/`MakePage`/`GetPreviewPageCollection`), весь wndproc,
  делегаты, `dispatch_queue`/дренаж teardown; сырой layout —
  `unique_ptr`, машина — RAII до `ctx->machine`; `show`/`direct` —
  внешние try/catch.
- **F19+F22**: control plane на UI (`run_on_ui`/`post_ui`, очередь
  держит только `weak`; args `PrintTaskRequested` — `ComPtr` +
  `canceled` на таймаут; `SourceRequested`/`OptionChanged` читают
  ComPtr'ы, захваченные при подписке; `Completed` сверяет `sender`).
  Одна задача на сессию (`ctx->task`/`job_started`), one-shot
  `job_started.exchange` до `job_begin`; `ui_action`-guard: тик не
  тикает, teardown откладывается на время COM-действия; незакрытый
  `m->ctl` в `brd_print_job_begin*` логируется.
- **F6**: `work_mutex` вокруг `brd_print_layout_create` в
  `build_and_publish`; принятый tradeoff — UI может ждать активный job
  до `Close` (~10 с), снимается S6.
- **F25**: `dims_from_options` логирует HRESULT, `Paginate` — A4
  только при NULL options иначе `E_FAIL`; `read_ranges` отличает
  отсутствие range-опции от COM-ошибок (`E_FAIL` в MakeDocument);
  `closed`-перепроверка перед записью `preview`; локальная копия
  `shared_ptr` в `kPrintDispatch`; гейт — `std::call_once`; F21 —
  комментарий у `preview`.
- **F21 отложен:** мьютекс вокруг preview-COM дедлок-опасен
  (STA-реентерабельность + cross-thread цикл), модель потоков таргета
  не подтверждена. Нужен дизайн-вход (overlap-лог/целевая модель);
  в коде — только комментарий.

**S4 — GDI liveness + G1 (коммиты `2f7f074`, `aa13cdc`; план+аудит
`ae02bf7`):**

- **F9**: `cancel` сбрасывается в `start_job`/`job_finished`;
  `update_ui` включает IDOK при `!busy` (во время job IDOK — Cancel,
  не выключать). CANCELED оставляет окно и сессию переиспользуемой.
- **F17/F15**: `GdiJobArg` — immutable-снимок (style/colors/palette/
  font/job_name); воркер не читает сессию, кроме `cancel`/`orphaned`/
  HWND. Cancel — в `PrintSession`; `g_job_cancel` публикуется CAS-ом
  (один job на процесс), снимается CAS-ом. `_beginthreadex` без
  suspended; прогресс — window-local `job_paint` (1/16 страниц +
  последняя); DONE — 3 попытки. Teardown — bounded wait 2 с; при
  таймауте last-holder handshake (`orphaned` 0/1/2), вечный воркер =
  утечка сессии до выхода процесса, UI не висит.
- **G1**: `PrintSession.dev_mode/dev_names`; диалог получает
  дубликаты handles, на `SUCCEEDED` возвращённые забираются для
  PRINT/APPLY/CANCEL (NULL — старое), на FAILED сессия цела;
  `PD_RESULT_APPLY` → `adopt_apply` (DC из `pd->hDC`/`CreateDCW`,
  локальная `measured`, relayout из клона, `layout+setup` вместе;
  ошибки — старое + тост); `PRINTDLGEXW` — heap,
  `measure_default(owner,…)`, `CoInitializeEx` с балансом.
- Job-loop тесты: `start_doc`/`end_doc`-отказ под cancel → CANCELED
  (GDI-набор 46/46). Окно/диалог в тестах не линкуются.

**S6 — общий snapshot, measure, shutdown (коммиты `ffd6073`,
`56f6840`, `b664d11`, `b3b2f1e`; план+аудит `de892e2`):**

- Core: `BrdPrintSnapshot` (immutable клон + file + pool + version/tab,
  atomic refcount); `create_snapshot`/`measure`/`retain`/`release`/
  `snapshot_doc`/`snapshot_version`/`layout_snapshot`;
  `layout_create` — convenience с приватным snapshot. Один клон на
  сессию, раскладки = wrap per geometry; use-функции всех layout'ов
  одного snapshot сериализуются платформой; measure с чужим tab —
  NULL. Тесты 37/37 (+5).
- WinRT: `ctx->frozen` вместо frozen LayoutEntry; measure под
  `work_mutex` с `cancelled`-hook; LRU хранит только раскладки.
- GDI: `PrintSession.frozen`; начальная раскладка и relayout'ы —
  `win_print_gdi_layout_measure`; direct — convenience-create.
- F23: `machine_destroy` закрывает открытый `m->ctl` (warn + Close);
  WinRT callback-счётчик + `win_print_winrt_shutdown` (abort + wait
  ≤5 с); `win_print_shutdown` в диспетчере, вызов из `app_shutdown`
  до `win_session_destroy`/пула/лога.
- mac не менялся (старый API сохранён); F4-адаптация Swift — в
  mac-хендоффе.

## 2. Что осталось (порядок по плану)

1. **mac-хендофф (S5 + прогон S2/S6 + F4-адаптация)** — все mac-изменения одной партией
   на mac-машине: прогон core-правок S2 (общие TU) + F11
   (`@MainActor`/`precondition`, assert `canSpawnSeparateThread`),
   F12 (честный `abort()` + запасной teardown), F13 + H6–H8 (ключ
   кэша по `BrdPrintGeom`, `geometry=nil`, обработка второго `update`,
   `snapshotVersion` из `brd_print_content_version`, LRU-освежение,
   tabSize в диагностике); мёртвую проверку версии в
   `PrintController.swift` убрать по F16; прогон S2-правок включает
   `brd_snapshot.c` (F5). **Плюс открытый пункт:** выбрать аналог
   sandbox для GUI-приёмки на macOS. Кандидаты: VM на
   Virtualization.framework (Tart/UTM/VirtualBuddy) + XCUITest/
   osascript и `screencapture`; лёгкий вариант — отдельный пользователь
   с fast user switching; `sandbox-exec` отдельного рабочего стола не
   даёт. macOS-гость — только на Apple-железе (лицензия).
2. **S7 — гигиена/покрытие:** F10 (переформулировать контракт
   `brd_print.h` — мемоизация/потоки, владение DC/layout в GDI),
   импорт-гейт `win_print.cpp` (`check_winrt_imports.cmake` по
   образцу `print_gdi_policy`), автотесты: точное «N / M» на D2D-пути,
   персист `[print]`, серые пункты при пустом документе.

## 3. Ручная приёмка (ждёт разрешения на `bred4.exe`)

**Харнес:** `tools/accept_print/` — Windows Sandbox, `run-acceptance.cmd`
(ReleaseStatic по умолчанию), меню сценариев и чек-лист; артефакты —
`temp/accept-print/out` (логи/PDF/скриншоты/result.txt). `-Smoke` —
авто-прогон: скрытый Win32-десктоп (фокус не отбирается), Ctrl+P,
детект WinRT/GDI-окна, скриншоты, CLI direct обоих бэкендов в PDF,
авто-закрытие по PID без модалки. Принтеры хоста проброшены
(`PrinterRedirection=Enable`), для приёмки выбирать PDF, не реальный
принтер; offline-принтер — на хосте. Первый успешный smoke 08.12:
`winrt-print-ui=True`, `gdi-print-ui=True`, `cli-winrt-ok=True`,
`cli-gdi-ok=True`, foreground не изменился. **Правила `AGENTS.md` не
менялись:** запуск — с разрешения; пометка «Windows GUI-приёмку, если
она допустима, выполнять в этом sandbox» — в README харнеса. Windows
Sandbox допускает один экземпляр (MS docs); харнес делает fail-fast, а
другие задачи должны проверять `WindowsSandbox.exe` сами. **macOS-аналог
не выбран** — кандидаты: VM на Virtualization.framework (Tart/UTM/
VirtualBuddy) + XCUITest/osascript, либо отдельный пользователь; нужен
отдельный дизайн (см. §2.1).

- **S1:** закрытие print-окна крестиком во время открытого
  `PrintDlgExW` (не должно падать); смена темы/перекрытие окна во
  время активного задания (превью без текста, печать корректна);
  отмена задания → повторная печать из того же окна (F9 ещё не
  сделан — после S4 кнопка должна снова работать).
- **S3 (WinRT flyout):** тумблеры mono/page-numbers во время
  отрисовки превью (F19); смена бумаги/принтера при активном job
  (F6 — возможна задержка UI, job не портится); 100+ страниц; второй
  Print при активном job отклоняется, первый не страдает (проверить
  поведение ОС на `E_ABORT`); закрытие owner/flyout во время job;
  серия смен бумаги (LRU); следить за зависанием превью (F21 отложен).
- **S4/G1:** Print... → системный диалог → landscape → **Apply** →
  превью становится альбомным; повторный Print... открывает диалог с
  запомненным выбором; Print после Apply печатает альбом; Cancel
  диалога не меняет превью и помнит выбор; **IDOK-Cancel** задания
  (не Close) → кнопка снова «Print...», повторная печать работает;
  закрытие редактора во время печати на offline/сетевом принтере —
  UI не висит (last-holder), процесс выходит; F14 — закрытие окна во
  время `PrintDlgExW` не падает; Apply на не-default принтере
  (DEVNAMES/DEVMODE); прогресс «Page X / Y» виден.
- **S6:** смена бумаги/принтера в WinRT flyout и GDI-окне — превью и
  печать корректны, клон один (память не растёт на клон при каждой
  смене); shutdown с активной печатью — спул не обрезан, UI не висит;
  GDI Apply/Print после S6; прогресс/отмена подготовки layout'а.
- **CLI direct** (exit 0/1, непустой `--out`-PDF) — только вручную
  (решение автора 08.12).
- **F5 (опционально, с разрешения на exe):** 256-МиБ/мега-строчный
  документ → Print…: подготовка не даёт пика «источник + blob + клон»
  (по памяти процесса), пагинация прежняя.

## 4. Ловушки (не потерять)

- `test_print_win32` **не линкует** `bred4_print_fe_objs`; окно печати
  в автотестах не покрыто (политика «тесты не показывают окон») —
  F20/F14/F9/G1/F1 без automated red: defensive-код в фиксах + §3.
- F14/F1/G1 — один участок `print_command`/`paint_preview`: править
  последовательно, не разъезжаться с liveness-проверкой.
- Наблюдаемое изменение F3: документ, упирающийся в бюджет скана,
  теперь **отказывает** (тост «Print layout failed») вместо молчаливой
  неполной печати — это намеренно.
- `pd`-члены после `PrintDlgExW` на отказ — undefined: не
  освобождать (F14 закрепил это комментарием).
- `PD_RESULT_APPLY` = «Apply, затем закрыть без печати» (MSDN,
  проверено 08.12) — настройки в `hDevMode`/`hDC` валидны.
- **F19/маршалинг:** control plane идёт через `run_on_ui`; очередь
  держит только `weak`, args `PrintTaskRequested` — `ComPtr` +
  `canceled` на таймаут (5 с). На практике все control-plane события
  приходят на UI (проба A24), маршалинг — страховка. Не вызывать
  `run_on_ui`/`ensure_layout` под `work_mutex`/`layout_mutex`.
- **F22/job:** `job_started` ставится `exchange(true)` **до**
  `brd_print_job_begin`, снимается только при отказе begin; после
  старта остаётся true до teardown. Вторая задача/второй
  `MakeDocument` отсекаются (`E_ABORT`).
- **F6/tradeoff:** relayout-клон под `work_mutex` может ждать
  активный job до `Close` (~10 с) — принято до S6 (общий immutable-
  клон).
- **F21 — НЕ добавлять мьютекс вокруг preview-COM:** известный
  дедлок (STA-реентерабельность + cross-thread цикл); нужен
  дизайн-вход/overlap-лог. В коде только комментарий.
- **Гейт-метки:** `print_gdi_policy` — `fast;policy`;
  `test.bat win32` его не запускает, в итерациях — `test.bat fast`.
- **GDI job/cancel:** cancel — в `PrintSession`, job получает
  `&s->cancel`; `g_job_cancel` публикуется CAS-ом, один job на
  процесс (orphan-воркер блокирует новый start до выхода). IDOK во
  время job — кнопка Cancel, `update_ui` её не выключает, а только
  включает при `!busy`.
- **GDI teardown:** bounded wait 2 с; при таймауте last-holder
  handshake (`orphaned` 0/1/2), сессию освобождает ровно одна
  сторона; вечный воркер = утечка сессии до выхода процесса (UI не
  висит). `CoUninitialize` — только на UI (в detach-ветке до
  возврата), не в воркере.
- **G1 handles:** диалог получает дубликаты (`hglobal_dup`), на
  `SUCCEEDED` возвращённые забираются для PRINT/APPLY/CANCEL
  (NULL — старое); на FAILED сессия цела, дубликаты могут утечь
  (bounded, осознанно). Apply меряет в локальную `measured` и
  присваивает `layout+setup` только вместе; ошибка — старое + тост.
- **GDI прогресс/DONE:** прогресс — window-local `job_paint`, не чаще
  1/16 страниц; DONE — 3 попытки по 10 мс (очередь не забивается).
- **S6/snapshot:** один immutable-клон на сессию, tab — свойство
  snapshot; `measure` с другим tab → NULL (cells/deriv-кэши клона
  привязаны к одной табуляции); convenience-create делает приватный
  snapshot и меняет tab до measure. Use-функции **всех** layout'ов
  одного snapshot сериализуются платформой (WinRT `work_mutex`, GDI —
  UI/worker не пересекаются, mac — main).
- **S6/refcount:** `snapshot_doc` — borrowed (держать ссылку);
  `layout_snapshot` — retained; последний release может идти с
  worker-потока и уничтожает клон/file/pool (все layout'ы уже
  отпущены).
- **S6/F23:** `machine_destroy` с открытым `m->ctl` логирует и зовёт
  `Close` (может блокировать до ~10 с — намеренно); `win_print_shutdown`
  в `app_shutdown` после `DestroyWindow(g_main)`, до
  `win_session_destroy`/пула/лога; WinRT ждёт data-колбэки ≤5 с.
- **F5/клон печати:** тело клона — только строки без EOL (EOL в
  индексе); `text_bytes` при `content_version == 0` равен телу, при
  `> 0` пересчитывается с EOL — ведёт себя как snapshot-клон, не
  «ремонтировать». `escape_count` клона берётся из live-счётчика без
  пересчёта (Debug `brd_doc_verify` доказывает, Release доверяет).
  Snapshot-счётчик `brd_snapshot_debug_write_count` — тестовый шов.

## 5. Статус гейтов (08.12, дерево `b3b2f1e`)

Debug: `gate.bat` — **67/67 + perf 4/4**, `/WX`-чисто
(`win_print.cpp` компилируется в `bred4_print_fe_objs`). Fast —
**65/65**, slow — **2/2**. Asan: `build.bat DebugAsan` чистый,
`test.bat full Asan` — **67/67**, ошибок ASan нет (фронтенд и окно
GDI в тестах не линкуются; S3/S4/S6 проверены компиляцией). F5: red
интеграционного теста подтверждён до смены пути (snapshot-счётчик),
после — print **32/32**, snapshot **9/9**. S4: GDI-набор **46/46**
(+2 job-loop кейса cancel-маппинга). S6: `test_brd_print` **37/37**
(+5 snapshot/measure-кейсов). Release — **гейт на `9a4faab`** (до S6)
по указанию автора: Debug **67/67 + perf 4/4**, Release **67/67 +
perf 4/4**, `/WX`-чисто; после core-правок S6 нужен повторный
compile-only по указанию. mac — не прогонялся (хендофф §2.1).
Ручная приёмка §3 — не выполнялась.
