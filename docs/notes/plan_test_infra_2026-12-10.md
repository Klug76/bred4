# План: тестовая инфраструктура и Release-верность mac (этап 3 аудита)

Дата: 2026-12-10. Источник: `docs/notes/handoff_audit_fixes_2026-12-09.md`
(этап 3) и результаты этапа 4 на Windows (`memo/log-windows.md`,
09.12). Ритм: план → независимый read-only аудит
(`docs/notes/audit_plan_test_infra_2026-12-10.md`) → реализация → гейты.

Редакция 2: два блокера аудита — тихий skip `test_perf_mac` без ассетов
и недоказуемая проверка линковки через `nm`/`otool`; перенос
CMake-целей убран как ненужный (CMake разрешает имена целей на
generate-стадии).

## 1. Цель и границы

Сделать тестовый набор честным: Swift-тесты mac должны линковать
test-ядро с verify-цепочкой (а не production), smoke — не зависеть от
`assert` в `-O`, политики и фильтры ctest — падать при нуле совпадений,
блокирующий набор — не «зеленеть» на отсутствующем ассете. Windows-код
не меняется, кроме общего `test_assets.h`/`utest.h` и CMake.

В срезе: линковка mac Swift-тестов, smoke-assert, `fs_policy_mac` на
`APPLE`, `utest --fail-on-empty`, ассет `assets/perf/sample_minified.js`
в grid-тесте, asset-missing → fail для render/edit, hermetic-скан
`tests/*.h` и клипборд/exec-токены, удаление живого чтения клипборда из
`test_tty_clip`.

Не входит: этапы 5–6 (доки/провенанс/гигиена), живые приёмки, новые
тесты поведения.

## 2. Решения

1. **Mac Swift-тесты → `bred4_glyphs_test`.**
   `bred4_add_test_mac` сейчас линкует production `bred4_glyphs`; в
   Release ядро собрано без `FLO_DEBUG_MODE`, поэтому verify-цепочка
   (`brd_doc_verify`, `brd_alloc_fail_at`, pool self-test) в Swift-тестах
   не работает. Перевести на `bred4_glyphs_test` (он PUBLIC тянет
   `bred4_core_test` с `FLO_DEBUG_MODE=2`). Перенос определений целей не
   нужен: CMake разрешает имя цели на generate-стадии, и текущий
   `build.ninja` уже линкует `bred4_glyphs`, определённый ниже mac-блока.
   `test_perf_mac` оставить на production `bred4_glyphs`: в Release
   режим 2 включает self-test при каждой дефрагментации и искажает
   perf-бюджеты. Для этого `bred4_add_test_mac` принимает флаг `PROD`
   через `cmake_parse_arguments`.

2. **`bred4_mac_smoke` без side-effect в `assert`.**
   `src/platform/mac/smoke/main.swift` делает
   `assert(pool != nil)`, затем разыменовывает `pool`; в `-O` assert
   исчезает. Заменить на явные `guard let`/`if !...` с печатью и
   `exit(1)` (pool, doc, insert, validate). `fatalError` не нужен:
   smoke — ctest-бинарник, код возврата важнее.

3. **`fs_policy_mac` на `APPLE`.**
   Тест сканирует исходники, а не цели; сейчас регистрируется только при
   `BRED4_MAC_SWIFT`, поэтому в Asan/UBSan/TSan-деревьях и Xcode-сборках
   политика не проверяется. Перенести `add_test(fs_policy_mac)` из
   `if (BRED4_MAC_SWIFT)` в `if (APPLE)`; сам скрипт не меняется.

4. **`utest --fail-on-empty`.**
   `utest_main` печатает `Running 0 test cases` и возвращает 0, поэтому
   `--filter=threads.*` с переименованным кейсом молча зелёный. Добавить
   флаг `--fail-on-empty`: после подсчёта `ran_tests` при нуле печатать
   ошибку и возвращать 1. Применить ко всем фильтрованным ctest-записям:
   `test_brd_doc_perf`, `test_brd_doc_threads`,
   `test_render_win32_perf`, `test_render_win32_perf_big`,
   `test_edit_win32_perf`.

5. **Grid-тест мегастроки.**
   `tests/test_brd_grid.c` ищет `sample_minified.js` локальным
   `read_file` только в `assets/`, а файл лежит в `assets/perf/` →
   тест печатает skip и зеленеет. Перевести чтение на
   `asset_find_path` (`tests/test_asset_paths.h` уже ищет `perf/`) и
   сделать отсутствие ассета жёстким `ASSERT_TRUE(raw != NULL)`: ассет
   в репозитории, его пропажа — сломанный checkout, а не среда.

6. **Asset-missing ≠ environment skip.**
   `asset_exit_code` (`tests/test_assets.h`) возвращает 77, и
   `test_render_win32`/`test_edit_win32` объявлены с
   `SKIP_RETURN_CODE 77` — отсутствие отслеживаемого ассета в Debug
   считается skip. Вернуть для ассетов отдельный код 78 (не в
   `SKIP_RETURN_CODE`), чтобы blocking-set падал; 77 остаётся
   environment-skip'ам (`test_file_io_win32` ADS/hard links,
   `test_print_gdi_win32` D2D). Release-гейт Windows (`check_ctest_skips`)
   продолжает ловить 77.
   На mac тот же класс закрывает `test_perf_mac`: при отсутствии любого
   из `sample_minified.js`/`sample_lang.json` он печатает skip и зовёт
   `MacTest.finish()` (exit 0), хотя помечен `fast;core` и выполняет
   содержательные проверки. Заменить на
   `MacTest.expect(false, "perf assets")` до `finish()` — exit 1 и в
   blocking, и в strict (бинарник один).

7. **`check_test_hermetic` — шире.**
   Сканировать и `tests/*.h` (сейчас только `.c` и `.swift`), добавить
   C-токены клипборда/exec: `OpenClipboard`, `GetClipboardData`,
   `SetClipboardData`, `CloseClipboard`, `popen\(`, `system\(`,
   `execl`, `execv`, `posix_spawn`. Токены с `\(`, чтобы комментарии
   `prod (popen)`/`pbcopy/xclip` не давали ложных срабатываний.
   Убрать из `tests/test_tty_clip.c` живое чтение через production
   backend (`tty_clip_exec_set_backend(NULL,NULL)` + `read`): остаётся
   только stub-проверка шва. `test_edit_replay_data.c` уже в
   `data_only`-исключении.

## 3. Файлы

| Файл | Изменение |
|---|---|
| `CMakeLists.txt` | `PROD` в `bred4_add_test_mac`; `fs_policy_mac` на APPLE; `--fail-on-empty` в 5 фильтрах; `BRED4_TEST_ASSETS_DIR` для `test_brd_grid`; убрать мёртвый `SKIP_RETURN_CODE 77` у render/edit |
| `tests/utest.h` | флаг `--fail-on-empty`, help, return 1 при 0 |
| `src/platform/mac/smoke/main.swift` | явные проверки вместо assert |
| `tests/test_perf_mac.swift` | отсутствие ассета — `MacTest.expect(false)`, не skip |
| `tests/test_brd_grid.c` | `asset_find_path` + жёсткий fail; удалить неиспользуемый `read_file` |
| `tests/test_assets.h` | `asset_exit_code` → 78, комментарий |
| `tests/check_test_hermetic.cmake` | `tests/*.h`, клипборд/exec-токены |
| `tests/test_tty_clip.c` | убрать live read production backend |
| `memo/log-macos.md`, `memo/facts-common.md`/`facts-macos.md` | итоги этапа |

## 4. Проверка

- `./build.sh Debug`; `ctest -LE perf`: счётчик не изменился (новых
  кейсов нет); `fs_policy_mac` появился в `build/DebugAsan`
  (`CTestTestfile.cmake`), где `BRED4_MAC_SWIFT` выключен.
- Линковка test-ядра: единственный надёжный маркер режима 2 —
  `text_verify` (`brd_doc.c` определяет его только при
  `FLO_DEBUG_MODE > 0`). В Release-сборке
  `nm build/Release/test_edit_mac | grep text_verify` непусто для
  не-perf Swift-тестов и пусто для `test_perf_mac`; в Debug символ есть
  у всех.
- `test_perf_mac` без ассетов: временно переименовать
  `assets/perf/sample_minified.js` → exit 1 (не 0) и в blocking, и в
  strict; вернуть файл.
- `test_brd_grid --filter=grid.sample_minified*` без ассета — fail
  (переименовать `assets/perf/sample_minified.js` в temp и вернуть;
  запускать только этот бинарник).
- `test_brd_doc --filter=no.such.case --fail-on-empty` → exit 1;
  `--filter=threads.*` → exit 0 при непустом наборе;
  `--help`/`--list-tests` — exit 0.
- `check_test_hermetic` — OK; временно вставить `OpenClipboard(` в
  `tests/test_assets.h` — fail (проверка чувствительности); комментарий
  `prod (popen)` в `test_tty_clip.c` не срабатывает.
- Smoke: code-review `guard`/`exit(1)`; автоматизировать «сломанный
  инвариант» без debug-шва нельзя, это остаётся ручной приёмкой.
- Windows: `test.bat fast` — asset-тесты не затронуты; `gate.bat
  release` (по разрешению автора) — 0 skipped.

## 5. Гейты

- Debug `ctest -LE perf` + strict perf.
- DebugAsan/UBSan/TSan — те же наборы (Swift-целей там нет;
  `fs_policy_mac` теперь есть и в них).
- Release mac (`./build.sh Release`, `ctest --test-dir build/Release
  -LE perf`) — только по явному разрешению автора; проверить, что
  verify-цепочка активна и skipped-тестов нет (JUnit + `check_ctest_skips`
  или ручная проверка `ctest` вывода).
- Windows Release — на Windows-машине, если автор попросит.

## 6. Риски

| Риск | Мера |
|---|---|
| `bred4_glyphs_test` медленнее ломает таймауты Swift-тестов | таймаут 120 с с запасом; perf исключён |
| `FLO_DEBUG_MODE=2` меняет поведение Swift-тестов | это и есть цель verify-цепочки; прогнать весь Debug-набор |
| перенос CMake-таргетов ломает порядок | цели — чистые static lib на core; собрать Debug/Asan |
| `--fail-on-empty` ломает валидный пустой фильтр | применяется только к 5 записям, где кейсы обязаны быть |
| asset 78 в Release выглядит как падение | так и задумано: ассет в репо |
| hermetic-токены ловят данные/комментарии | токены с `\(`, `data_only` сохранён |
| smoke с `exit(1)` без сообщения | печатать стадию перед выходом |

## 7. Приёмка

- [ ] Swift-тесты (кроме perf) линкуют test-ядро: `text_verify` есть в
      Release-бинарниках, у `test_perf_mac` его нет.
- [ ] `test_perf_mac` без ассетов — exit 1, не 0.
- [ ] `bred4_mac_smoke` использует явные проверки, не `assert`.
- [ ] `fs_policy_mac` есть в Debug/Asan/UBSan/TSan.
- [ ] Пустой фильтр ctest — красный; реальные фильтры — зелёные.
- [ ] Grid-тест мегастроки находит `assets/perf/sample_minified.js`;
      без ассета — fail.
- [ ] Asset-missing в render/edit — fail (78), environment skip — 77.
- [ ] hermetic сканирует `tests/*.h`, клипборд/exec-токены ловит;
      `test_tty_clip` не читает живой клипборд.
- [ ] Debug/Asan/UBSan/TSan зелёные; Release mac — по разрешению.
