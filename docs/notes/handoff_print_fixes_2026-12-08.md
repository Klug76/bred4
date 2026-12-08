# Handoff: аудит и фиксы подсистемы печати

Дата: 2026-12-08. Статус: два аудита дня закрыты (H1–H8 +
пробелы тестов — `audit_print_subsystem_2026-12-08.md`; F1–F25 —
`audit_print_2026-12-08.md`, mac-машина), план фиксов принят автором
(`plan_print_fixes_2026-12-08.md`, включая правку S0 после аудита
исполнимости), стадии **S1 и S2 целиком** сделаны и зелёные на windows
(коммиты `9201f56`, `a9b72bc`, `7d27189`, `5db678e`, `867c640`,
`7150c36`, `e249d3c`, `5b449d3`; гейты — §5). F5 сделан по отдельному
плану `plan_print_f5_direct_clone_2026-12-08.md` (аудит —
`audit_plan_print_f5_direct_clone_2026-12-08.md`). Открыты: S3–S7,
mac-прогон core-правок S2 (включая `brd_snapshot.c`), ручная приёмка.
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

## 2. Что осталось (порядок по плану)

1. **mac-хендофф (S5 + прогон S2)** — все mac-изменения одной партией
   на mac-машине: прогон core-правок S2 (общие TU) + F11
   (`@MainActor`/`precondition`, assert `canSpawnSeparateThread`),
   F12 (честный `abort()` + запасной teardown), F13 + H6–H8 (ключ
   кэша по `BrdPrintGeom`, `geometry=nil`, обработка второго `update`,
   `snapshotVersion` из `brd_print_content_version`, LRU-освежение,
   tabSize в диагностике); мёртвую проверку версии в
   `PrintController.swift` убрать по F16; прогон S2-правок включает
   `brd_snapshot.c` (F5).
2. **S3 — WinRT hardening:** F19 (assert ui_tid + маршалинг
   control-plane), F21 (`preview_mutex` вокруг preview-COM), F22 (одна
   задача на сессию, `Completed` сверяет `IPrintTask*`), F24
   (`try/catch` на COM/wndproc-границах, `unique_ptr` для layout), F6
   (`work_mutex` вокруг снапшота клона в `build_and_publish` — до S6),
   F25 (мелочи по списку аудита).
3. **S4 — GDI liveness/гигиена:** **G1** (задача автора: превью
   следует за `PD_RESULT_APPLY` системного диалога — механизм в
   плане, MSDN-семантика подтверждена; делать поверх/вместе с F14),
   F9 (сброс `cancel`, re-enable IDOK — сессия жива после отмены),
   F15 (teardown без UI-join: bounded wait/reaper, воркер не трогает
   `s` после старта), F17/H4 (копия style/colors в `GdiJobArg`,
   проверки `ResumeThread`/`PostMessage`, CANCELED-маппинг, прогресс
   `WM_APP_PRINT_PROGRESS` постить из воркера либо удалить,
   `_beginthreadex`, контракт failure-пути `PrintDlgExW`).
4. **S6 — архитектурный срез (финальным):** F4 (общий immutable-клон
   под локом клона + wrap per geometry), F2
   (`brd_print_layout_create_snapshot` + `brd_print_layout_measure` с
   hooks отмены/прогресса), F23 (bounded wait на shutdown, `Close` при
   destroy машины). flo — без изменений.
5. **S7 — гигиена/покрытие:** F10 (переформулировать контракт
   `brd_print.h` — мемоизация/потоки, владение DC/layout в GDI),
   импорт-гейт `win_print.cpp` (`check_winrt_imports.cmake` по
   образцу `print_gdi_policy`), автотесты: точное «N / M» на D2D-пути,
   персист `[print]`, серые пункты при пустом документе.

## 3. Ручная приёмка (ждёт разрешения на `bred4.exe`)

- **S1:** закрытие print-окна крестиком во время открытого
  `PrintDlgExW` (не должно падать); смена темы/перекрытие окна во
  время активного задания (превью без текста, печать корректна);
  отмена задания → повторная печать из того же окна (F9 ещё не
  сделан — после S4 кнопка должна снова работать).
- **S4/G1:** Print... → системный диалог → landscape → **Apply** →
  превью становится альбомным; повторный Print... открывает диалог с
  запомненным выбором; Print после Apply печатает альбом; Cancel не
  меняет превью.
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
- **F5/клон печати:** тело клона — только строки без EOL (EOL в
  индексе); `text_bytes` при `content_version == 0` равен телу, при
  `> 0` пересчитывается с EOL — ведёт себя как snapshot-клон, не
  «ремонтировать». `escape_count` клона берётся из live-счётчика без
  пересчёта (Debug `brd_doc_verify` доказывает, Release доверяет).
  Snapshot-счётчик `brd_snapshot_debug_write_count` — тестовый шов.

## 5. Статус гейтов (08.12, дерево `5b449d3`)

Debug: `gate.bat` — **67/67 + perf 4/4**, `/WX`-чисто. Asan:
`build.bat DebugAsan` чистый, `test.bat full Asan` — **67/67**, ошибок
ASan нет. Slow — **2/2** (soak с прямым клоном). F5: red
интеграционного теста подтверждён до смены пути (snapshot-счётчик),
после — print **32/32**, snapshot **9/9**. Release — не запускался (по
указанию; новый Release-путь `FLO_DEBUG_MODE=0` гейтами не покрыт —
предложить в конце S2). mac — не прогонялся (хендофф §2.1). Ручная
приёмка §3 — не выполнялась.
