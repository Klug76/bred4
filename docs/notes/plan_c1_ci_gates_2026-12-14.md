# План: C1 — CI-джобы slow/perf/sanitizer (2026-12-14)

Вход: `handoff/handoff-2026-12-14-000829.md` (хвост «CI-джобы
slow/perf/sanitizer»), `docs/notes/plan_p3_h7_ci_tools_2026-12-13.md`,
`memo/facts-macos.md` (CI-разделы), `.github/workflows/*.yml`.
Ритм: план → независимый read-only аудит плана → правки → коммит
«план+аудит» → реализация → серверная валидация → memo.

**Состояние.** Оба core-workflow (`linux-core.yml`, `macos-core.yml`) —
только `workflow_dispatch`, один Debug-джоб `ctest -LE perf`: slow-кейсы
в него входят, perf и санитайзеры не гоняются. Наборы: **Linux 65** =
61 core + 3 slow + 1 perf; **mac 78** = 73 core + 3 slow + 2 perf.
`Linux core` **выключен вручную** на GitHub (`gh workflow list --all` →
`disabled_manually`, последний прогон 46071027558 27.11 — 47/47 зелёный,
1m10s). `macOS core` активен, push/PR выключены (очередь mac-раннеров,
решение автора 19.11). `release.yml` — только теги/вручную; его
windows-джоб гоняет `-L core -LE slow` + policy, linux-джоб — `-LE perf`
(slow входит). `macos-release.yml` — теги/вручную.

**Границы.** C1 не меняет триггеры (push/PR остаются выключены), не
добавляет Windows-джобы и не трогает release-workflow. Цель — ручные
(dispatch) джобы, покрывающие slow, perf и три санитайзера; Linux —
основная площадка (дешевле mac-раннеров), mac — паритет по slow/perf.

## C1A. Linux core — 6 джобов (4 блока + матрица ×3)

`linux-core.yml`, `runs-on: ubuntu-24.04` (пин ради glibc-пола 2.34 у
Debug-артефакта и детерминированного GCC 13; `ubuntu-latest` уже 26.04,
см. Risks), `permissions: contents: read`, pinned
`actions/checkout@…`/`upload-artifact@…` как сейчас, `concurrency` на
workflow (`cancel-in-progress: true`).

| # | Job | Конфигурация | Прогон |
|---|---|---|---|
| 1 | `core` | Debug | `ctest -LE "perf|slow" --output-on-failure --no-tests=error` (61 тест: core+policy+tty, включая `test_render_glyphs`); артефакт `br4-linux-x64`, `if-no-files-found: error` |
| 2 | `slow` | Debug | `ctest -L slow --output-on-failure --no-tests=error` (3: `test_brd_doc_stress`/`test_brd_soak`/`generated_lex_vm`) |
| 3 | `perf` | Debug | `ctest -L perf --output-on-failure --repeat until-pass:3 --no-tests=error` (1: `test_brd_doc_perf`); `continue-on-error: true` **на шаге ctest**, job остаётся блокирующим (падение конфигурации/сборки — красное) |
| 4 | `sanitizers` matrix `include` (`name`+`cmake_opt`), `fail-fast: false` | Debug + `-DBRED4_ASAN=ON` / `-DBRED4_UBSAN=ON` / `-DBRED4_TSAN=ON` | `ctest -LE perf --output-on-failure --no-tests=error` (64 теста, slow входит; TSan ловит `test_brd_doc_threads`) |

- Матрица только через `include` (функции `toUpperCase` в выражениях
  GitHub нет): `{name: asan, cmake_opt: -DBRED4_ASAN=ON}` и т.д.
- Таймауты: core/slow/perf 30 мин, sanitizers 45.
- Санитайзерные джобы собирают Ninja заново; Swift-таргетов на Linux нет.
- ASan LSAN выключен CMake per-test (`bred4_asan_test_env`,
  `ASAN_OPTIONS=detect_leaks=0`); UBSan — `-fno-sanitize-recover=all`;
  TSan — отдельный рантайм. Рантаймы (`libasan8`/`libtsan2`/`libubsan1`)
  есть в образе, apt не нужен.
- Артефакт грузит только `core`; `slow`/`perf`/санитайзеры артефактов
  не грузят, дополнительных permissions не требуется.

## C1B. macOS core — один job, perf-шаг non-blocking

`macos-core.yml` остаётся одним блокирующим job (три отдельных job'а
пересобирали бы 491 цель трижды и занимали 3 слота mac-очереди):
- `core`: Debug build → `ctest -LE perf --output-on-failure
  --no-tests=error` (73 fast + 3 slow = 76 блокирующих);
- затем шаг `Perf (non-blocking)`:
  `ctest -L perf --output-on-failure --repeat until-pass:3
  --no-tests=error` (2: `test_brd_doc_perf`, `test_perf_mac_strict`),
  `continue-on-error: true`, `if: always()` — шаг красный при промахе
  бюджета, job/run зелёные; падение сборки/конфигурации остаётся
  красным.
- Санитайзеры на mac не добавляются: core-код покрывают Linux-джобы, а
  Swift/mac-таргеты в Asan/UBSan/TSan-дереве не создаются.

## C1C. Валидация

- Перед правками — `git pull --ff-only` (локальный `main` может отставать);
  после реализации — commit + push, затем сверить
  `git rev-parse HEAD` == `git rev-parse origin/main` (dispatch исполняет
  YAML с `origin/main`, иначе прогон уйдёт по старому workflow).
- `Linux core` сейчас `disabled_manually`; disabled workflow нельзя
  диспатчить, поэтому сначала `gh workflow enable "Linux core"`
  (dispatch-only, автозапусков нет). Включение — отдельное действие,
  согласуется с автором перед прогоном; **конечное состояние — enabled
  для dispatch** (команда обратного disable — в facts).
- `gh workflow run linux-core.yml --ref main`; run id взять из
  `gh run list --workflow=linux-core.yml --limit 1 --json databaseId`,
  затем `gh run watch <id>`. Ожидаются 6 джобов (core/slow/perf +
  asan/ubsan/tsan); при промахе perf-бюджета — **красный шаг и зелёные
  job/run** (не «жёлтый job»). Диагностика — `gh run view <id>
  --log-failed`. Если санитайзер вскроет реальный дефект — фикс в C1 или
  отдельный зафиксированный хвост, джоб не отключается.
- `gh workflow run macos-core.yml --ref main` → один job: блокирующие
  76 + non-blocking perf-шаг.
- Серверная валидация YAML — сам факт запуска (`gh workflow view`,
  `gh run view`); локального actionlint нет.
- Повторный прогон после правок — тот же dispatch; push/PR не включаются.
- Первый прогон может вскрыть pre-existing gcc/mac-проблемы (последние
  CI-прогоны 27.11/18.11, после них landed H6–H8): такие падения
  диагностируются и либо чинятся в C1, либо фиксируются хвостом с
  пометкой в memo.

## C1D. Документация

- `memo/facts-macos.md`: CI-блоки mac и Linux — новый состав джобов
  (Linux 6: core 61 / slow 3 / perf 1 / sanitizers 64; mac один job:
  76 блокирующих + non-blocking perf 2), пин `ubuntu-24.04`,
  enabled-для-dispatch, ID/время прогонов; попутно исправить устаревшее:
  «46/46» → 47/47 в прогоне 46071027558, Ubuntu/GCC в логе, «0 запусков
  Windows release» (был ручной 48772027200), sanitizer-счётчики (mac 66
  с `fs_policy_mac`, Linux 64), «`-Werror` не включён» (включён).
- `memo/facts-common.md:323-325`: `linux-core.yml` — пин 24.04, новый
  split, счётчики (Linux 65 = 61+3+1; исторический 63/63 — 11.12).
- `docs/BUILD_LINUX.md:15,102`: «Ubuntu 24.04» → закреплённый
  `ubuntu-24.04` + glibc-пол 2.34; счётчики 64/64 (65 с perf), ссылка на
  split.
- `memo/log-macos.md`: запись этапа C1 с номерами прогонов и временами.
- `docs/ARCHITECTURE.md` не трогаем: CI-детали живут в facts/handoff.

## Риски

- perf-шаг на shared-раннерах шумит: `--repeat until-pass:3` +
  `continue-on-error` на шаге (как локальный perf-проход); красный шаг
  виден, но job/run зелёные; падение сборки perf-джоба остаётся красным.
- TSan на Ubuntu может дать флейк `test_brd_doc_threads`/slow; per-test
  `TIMEOUT 300` у `test_brd_doc_stress` — первый прогон измерить, при
  нехватке поднять TIMEOUT или вынести стресс из TSan-джоба, а не
  считать таймаут дефектом кода. `fail-fast: false` не отменяет
  остальные санитайзеры.
- Linux gcc строже clang: UBSan/`-Werror` могут вскрыть pre-existing
  дефекты; это и есть цель джобов, фикс включается в C1 с пометкой.
- Пин `ubuntu-24.04` фиксирует GCC 13 и glibc 2.34 у артефакта; дрейф
  `ubuntu-latest` (26.04/GCC 15) в C1 не покрывается — отдельный фронт,
  если понадобится.
- Включение `Linux core` — изменение состояния GitHub; без него dispatch
  невозможен. Конечное состояние — enabled для dispatch, команда обратного
  disable — в facts; автозапусков нет (push/PR остаются выключены).
- Mac-раннеры: один job вместо трёх (491 цель собирается один раз);
  push/PR остаются выключены, очередь не переполняется.
- Первый прогон после 27.11/18.11 может дать несвязанные падения
  (H6–H8, новые тесты); они диагностируются и фиксируются отдельно, не
  маскируя C1-гейты.

## Не входит в C1

- push/PR-триггеры (решение автора 19.11), Linux push-триггеры.
- Windows CI: win32-тесты/санитайзеры требуют Windows-раннера и
  `gate.bat`-эквивалента — отдельный фронт.
- Release-workflow и mac-zip.

## Правки после аудита

Независимый аудит — `docs/notes/audit_plan_c1_ci_gates_2026-12-14.md`
(approve-with-changes). Внесено: C1C требует push и сверки
`HEAD == origin/main` перед dispatch (иначе старый YAML); perf —
`continue-on-error` на шаге ctest, а не на job (job остаётся блокирующим,
сборка красная); mac — один job с non-blocking perf-шагом вместо трёх
пересборок 491 цели; Linux пин `ubuntu-24.04` (GCC 13, glibc 2.34);
матрица санитайзеров через `include` с `cmake_opt`; `--output-on-failure`
во всех прогонах; счётчики 61/3/1/64 и 76+2; C1D расширен на
`facts-common`/`BUILD_LINUX` и устаревшие CI-факты; `concurrency`;
первый прогон может вскрыть pre-existing падения — диагностика/фикс или
хвост.

## Результат реализации (2026-12-14)

- Коммиты: `4970516` (план+аудит), `52cb330` (split workflow'ов),
  `20400e8` (GCC-усечение путей в tty-тесте), `3fcbc26` (UBSan-гарды +
  попытка clang-TSan), `20b7c98` (pthread-шим `test_brd_doc` под TSan),
  `f5326e9` (pthread-кэш грамматик под `__SANITIZE_THREAD__`).
  Временные диагностические шаги (`499f7f9`/`a4058cc`/`87c59d3`/
  `0eef263`/`b58dde0`) в финальном workflow отсутствуют.
- **Linux**: прогон 49272849207 — **6/6 success, 3m04s** (core 32 с,
  slow 2m18, perf 22 с, asan 2m14, ubsan 2m14, tsan 2m59); наборы
  61 core / 3 slow / 1 perf / 64 на санитайзер; пин `ubuntu-24.04`
  (GCC 13, glibc 2.34 у артефакта). `Linux core` включён для dispatch,
  push/PR по-прежнему выключены.
- **macOS**: прогоны 49265315109 и 49273453634 (текущий HEAD) —
  success; один job: блокирующие 76 и non-blocking perf 2; очередь
  раннера ~5 мин, сам job ~4m24s.
- **Найдено и исправлено гейтами**: GCC 13
  `-Werror=format-truncation` в `tests/test_tty_file_io.c` (пути через
  `td_path`); UBSan — `memcpy`/`memcmp` с NULL при длине 0
  (`tty_session.c:358`, `test_brd_doc.c:1097`); TSan — слепая зона
  glibc C11 threads: `thrd_create`/`call_once`/`mtx_*` идут во внутренние
  pthread-символы мимо перехватчиков (поток без TSan-состояния →
  SEGV в `__tsan_func_entry`; ложные гонки кэша). Под
  `__SANITIZE_THREAD__` кэш грамматик и тестовые потоки используют
  pthread напрямую; production Linux остаётся на C11 threads.
- **Локальные гейты после правок**: Debug 76/76 + strict perf 2/2;
  DebugAsan 65/65, UBSan 65/65, TSan 65/65; `./build.sh Release`
  зелёный (T1).
