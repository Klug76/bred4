# Аудит плана: тестовая инфраструктура и Release-верность mac

Дата: 2026-12-10. Аудит плана
`docs/notes/plan_test_infra_2026-12-10.md` против кода HEAD `6cbaff5`
(рабочее дерево чистое, кроме untracked-файла плана). Read-only: код,
тесты и сборочные скрипты не менялись; все замечания — к плану.

## Вердикт

Направления плана верны: link-путь Swift-тестов действительно ведёт на
production-ядро в Release, smoke полагается на исчезающий `assert`,
`fs_policy_mac` отсутствует в sanitizer-деревьях, нулевой фильтр ctest
зелёный, grid-тест ищет ассет мимо `perf/`, а `asset_exit_code`
превращает пропажу ассета в skip. Однако в текущей редакции два пункта
дают ложноположительную приёмку: `test_perf_mac` по-прежнему молча
пропускается без ассетов и остаётся в блокирующем наборе, а
предложенная проверка `nm`/`otool` на «production-копию» ядра физически
не может отличить `bred4_core` от `bred4_core_test`. План пригоден
после корректировок; блокеров — два.

## Проверено и подтверждено

- **Порядок CMake не является проблемой.** `bred4_add_test_mac`
  (`CMakeLists.txt:530-540`) и `bred4_mac` (`:466`) ссылаются на
  `bred4_glyphs`, определённый ниже (`:578-592`), и это работает:
  текущий `build/build.ninja` линкует `test_edit_mac` как
  `... | libbred4_glyphs.a libbred4_core.a`. CMake разрешает имена
  целей на generate-стадии, поэтому `target_link_libraries` до
  создания цели не превращает её в plain library. Перенос определений
  выше `if (BRED4_MAC_SWIFT)` не обязателен; если его делать, он
  безопасен после `bred4_core`/`bred4_core_test` (`:334-337`) и не
  ломает `bred4_tty` (`:396`) и Win32-цели.
- **`cmake_parse_arguments` с `PROD` корректен.** Функция принимает
  `name` первым формальным аргументом, `ARGN` содержит только
  `PROD`; вызов `bred4_add_test_mac(test_perf_mac PROD)` валиден.
  `test_perf_mac_strict` (`:555-557`) использует тот же бинарник, так
  что решение о линковке принимается один раз.
- **Дублей символов нет.** `BRED4_MAC_TEST_SOURCES`
  (`CMakeLists.txt:489-528`) — Swift-файлы плюс `mac_vmem.c` и
  `posix_vmem.c`; C-функций ядра там нет, `mac_vmem_ops` и
  `posix_vmem_ops` — разные символы. `bred4_glyphs_test` PUBLIC тянет
  `bred4_core_test`, скомпилированный с `FLO_DEBUG_MODE=2`
  (`:329-337`); сам `bred4_glyphs_test` собирается без явного mode 2,
  но его два файла не используют debug-швы и layout от режима не
  зависит.
- **`FLO_DEBUG_MODE=2` — реальная разница Release.** Production
  `bred4_core_objs` получает mode 2 только для `Debug/DebugStatic`
  (`CMakeLists.txt:324-325`), в Release остаётся дефолт 0
  (`src/core/flo_pool.h:33-39`). `text_verify` определён только при
  `FLO_DEBUG_MODE > 0` (`src/core/brd_doc.c:230-241`), поэтому это
  единственный надёжный дискриминатор линковки: в текущем
  `build/Release/test_edit_mac` символа 0, в `build/test_edit_mac` — 1.
- **Smoke.** В `src/platform/mac/smoke/main.swift` side-effect-вызовы
  действительно в `assert` на строках 5, 8, 15 и 21; других
  side-effect-assert'ов в файле нет. `guard let` для
  `flo_pool_create`/`brd_doc_new` компилируется — те же конструкции
  уже есть в `tests/test_edit_mac.swift:65,86` и
  `tests/test_render_mac.swift:122`. `exit(1)` доступен через
  `AppKit`/`Foundation`; `tests/mac_harness.swift:21-28` использует
  его с одним `Foundation`.
- **`fs_policy_mac`.** Скрипт
  `tests/check_fs_policy_mac.cmake:19-20` только глоб-скан
  `src/platform/mac/**/*.swift` и `file(READ)`; Swift-целей и
  генерённых файлов он не требует. Перенос регистрации из
  `BRED4_MAC_SWIFT` в `APPLE` (`CMakeLists.txt:1346-1354`) работает и
  в Asan/UBSan/TSan-деревьях, где `BRED4_MAC_SWIFT` выключен
  (`CMakeLists.txt:44-48`). Других mac-only policy-тестов с той же
  проблемой нет: `fs_policy_tty` уже под `NOT WIN32`, `core_layers`,
  `print_gdi_policy`, `test_hermetic` безусловны.
- **`utest --fail-on-empty`.** `utest_main` считает `ran_tests`
  (`tests/utest.h:1829-1838`) и возвращает только `failed`
  (`:1981`); при нуле совпадений это 0. Флаг добавляется аддитивно,
  не ломая `--filter=`/`--list-tests`/`--help`. Все пять фильтров
  непусты и сейчас: `DocPerf*` → `DocPerf.HistoryCapEditCost`
  (`tests/test_brd_doc.c:4938`), `threads.*` → два кейса
  (`:4732,4757`), `render.sample_minified*` → четыре
  (`tests/test_render_win32.c:1674,1753,2690,3214`),
  `render.big_file*` → `:2765`, `Edit.Mega*` → девять
  (`tests/test_edit_win32.c:5806,6922,7009,7057,7094,7145,10458,10493,10524`).
  Кастомные `main` двух Win32-бинарников передают `argc/argv`
  (`tests/test_render_win32.c:3554-3561`,
  `tests/test_edit_win32.c:10577-10581`); `test_brd_doc` использует
  `UTEST_MAIN` (`:4992`).
- **Grid-ассет.** `assets/perf/sample_minified.js` (2 354 056 байт,
  один перевод строки — ноль) и `assets/perf/sample_mega.json`
  отслеживаются git. `asset_find_path`
  (`tests/test_asset_paths.h:13-22`) перебирает `perf/`, поэтому файл
  находится. Текущий `read_file` (`tests/test_brd_grid.c:1050-1074`)
  пробует четыре корня, но без `perf/`; план прав по существу, хотя
  формулировка «только в `assets/`» неточна. Жёсткий
  `ASSERT_TRUE(raw != NULL)` для блокирующего набора уместен: тесты
  не устанавливаются и запускаются из репозитория.
- **Asset exit 78.** `asset_open_or_skip`/`asset_exit_code`
  (`tests/test_assets.h:16-64`) используются только
  `test_render_win32`/`test_edit_win32`; их `main` возвращает
  `asset_exit_code` (`tests/test_render_win32.c:3561`,
  `tests/test_edit_win32.c:10581`). Ctest не знает код 78, поэтому
  блокирующий прогон падает; `check_ctest_skips.cmake:18-36` в этот
  момент уже не выполняется. 77 остаётся у `test_file_io_win32`
  (`:1298`) и `test_print_gdi_win32` (`:1090`) для environment-skip.
- **Hermetic.** В текущих `tests/*.h` нет ни одного из предложенных
  токенов: `system header` в `utest.h:342`/`ubench.h:279` не матчится
  `system\(`; `test_edit_replay_data.h` — рукописные typedef'ы без
  данных. `data_only` для `test_edit_replay_data.c` сохраняется
  (`tests/check_test_hermetic.cmake:50-58`).
- **`test_tty_clip`.** Живое чтение реально есть:
  `tty_clip_exec_set_backend(NULL, NULL)` и
  `(void)tty_clip_exec_read(&bytes, &len)`
  (`tests/test_tty_clip.c:186-191`); результат игнорируется, удаление
  безопасно, stub-проверка шва остаётся.
- **Release-сборка на этой машине возможна.** `build.sh` выбирает
  Ninja при наличии (`build.sh:43-49`), `ninja 1.13.2` и Swift 6.4.2
  в PATH; существующий `build/Release` уже собран Ninja с
  `BRED4_MAC_SWIFT` и содержит `test_*_mac`, `test_perf_mac`,
  `bred4_mac_smoke`; `ctest --test-dir build/Release -LE perf`
  включает Swift-тесты. `./build.sh Release` делает configure +
  `cmake --build` (`:61`), ctest не запускает.

## Блокеры

1. **`test_perf_mac` остаётся тихим skip'ом в блокирующем наборе.**
   `tests/test_perf_mac.swift:13-17` при отсутствии
   `sample_minified.js`/`sample_lang.json` печатает
   `perf assets not found, skipping` и вызывает `MacTest.finish()`,
   который при пустом списке ошибок делает `exit(0)`
   (`tests/mac_harness.swift:21-28`). При этом `test_perf_mac`
   зарегистрирован с меткой `fast;core` (`CMakeLists.txt:551`), то
   есть входит в `ctest -LE perf`; `test_perf_mac_strict`
   (`:555-557`) использует тот же бинарник. План §1 и §7 обещает, что
   блокирующий набор не зеленеет на отсутствующем ассете, но пункт 6
   меняет только `tests/test_assets.h`, которым mac-тесты не
   пользуются: `asset_exit_code` встречается только в двух Win32-
   `main`. **Требуется:** в `test_perf_mac.swift` при отсутствии любого
   из двух ассетов вызвать `MacTest.expect(false, "perf assets")` до
   `MacTest.finish()` (получится exit 1) либо ввести mac-аналог кода
   78; одна правка покрывает и `test_perf_mac`, и strict, так как
   бинарник один. Добавить файл в таблицу §3 плана.

2. **Проверка `nm`/`otool` на «production-копию `bred4_core`» ничего
   не доказывает.** План §4 (строки 110-112) предлагает искать в
   `test_edit_mac`/`test_render_mac` production-копию ядра. Статические
   библиотеки не оставляют в исполняемом файле имён библиотек;
   `nm`/`otool -L` покажут только символы, а `bred4_core` и
   `bred4_core_test` экспортируют одинаковый набор. Единственный
   надёжный признак режима 2 — `text_verify`
   (`src/core/brd_doc.c:230-241`), которого в production-ядре Release
   нет: сейчас `nm build/Release/test_edit_mac` даёт 0, а
   `nm build/test_edit_mac` — 1. **Требуется:** заменить проверку на
   `nm build/Release/test_edit_mac | grep text_verify` (и то же для
   остальных не-perf mac-тестов; символ должен быть) и
   `test_perf_mac` (символа быть не должно), либо на поведенческую
   проверку с повреждением документа через debug-шов. Эту же команду
   зафиксировать в §7 как критерий приёмки.

## Неблокирующие замечания

- **Ложная посылка о порядке целей.** Утверждение плана, что
  `target_link_libraries` на ещё не созданный target трактует имя как
  библиотеку, неверно (см. текущий `build.ninja`). Перенос
  `bred4_glyphs[_test]` — лишняя правка; опасности в нём нет, но и
  пользы тоже. Если переносить, то строго после `bred4_core_test`
  (`CMakeLists.txt:336`), иначе `bred4_glyphs_test` упадёт на
  неизвестной цели.
- **`test_perf_mac` в Debug уже с mode 2.** Аргумент «mode 2 искажает
  perf-бюджеты» верен только для Release: production-ядро в Debug
  собирается с `FLO_DEBUG_MODE=2` (`CMakeLists.txt:324-325`). В
  Release решение «оставить production» действительно убирает
  self-test.
- **`test_perf_mac` — не только perf-запись.** Он помечен `fast;core`
  и выполняет содержательные проверки (undo, lex); «perf исключён» из
  таблицы рисков неточно — исключён только strict-прогон.
- **`asset_exit_code` 78 — только Windows.** На mac нет ни одного
  пользователя `asset_exit_code`; mac-блокирующий набор закрывается
  grid-тестом (после правки) и `test_perf_mac` (блокер 1). Формулировка
  плана «blocking-set падает на обеих платформах» относится к разным
  механизмам.
- **`SKIP_RETURN_CODE 77` у render/edit остаётся мёртвым.** После
  перехода на 78 ни один путь этих бинарников не возвращает 77; у
  `test_render_win32_perf`, `test_render_win32_perf_big`,
  `test_edit_win32_perf` свойства 77 тоже остаются
  (`CMakeLists.txt:1046-1050,1110-1113`). Это безвредно, но лучше
  убрать 77 у render/edit, чтобы будущий 77 не стал skip'ом.
- **`test_brd_grid` без `BRED4_TEST_ASSETS_DIR`.** У `test_brd_detect`
  и `test_brd_snapshot` define есть
  (`CMakeLists.txt:882-883,889-890`); у `test_brd_grid` (`:928`) нет.
  `asset_find_path` найдёт файл из `build`, `build/Release`,
  `build/DebugAsan` относительными корнями, но жёсткий fail в
  out-of-tree build-каталоге даст ложное падение. Дешёвое усиление —
  добавить define, как у соседей.
- **`read_file` после замены.** Если оставить неиспользуемую
  `static uint8_t *read_file` (`tests/test_brd_grid.c:1050`), сборка
  теста с `-Werror` (`bred4_warnings_as_errors` в `bred4_add_test`)
  упадёт на `-Wunused-function`; функцию надо удалить.
- **`test_brd_grid` впервые реально выполнится.** Старый тест всегда
  пропускал тело; после правки 2,3-МБ строка пойдёт через
  `brd_grid_ensure_map`/`brd_grid_line_cells`, в том числе в
  Asan/UBSan/TSan. Таймаут 120 с, вероятно, достаточен, но это новый
  расход, которого раньше не было; стоит прогнать sanitizer-наборы.
- **`png_dump_when_requested`.** `test_render_win32` вызывает
  `asset_open_or_skip` и для опционального `BRED4_PNG_ASSET`
  (`tests/test_render_win32.c:1429-1430`). При `BRED4_PNG=1` и
  отсутствующем пользовательском ассете весь бинарник теперь вернёт
  78, а не 77; это осознанная цена, но стоит упомянуть в комментарии
  `test_assets.h`.
- **`check_ctest_skips` на mac не подключён.** План §5 допускает
  «JUnit + check_ctest_skips или ручную проверку». `build.sh` ctest не
  запускает, mac-гейта с JUnit нет; на mac ctest-skip'ов сейчас нет,
  но и автоматической проверки «skipped == 0» тоже. Для этапа 3 это
  не блокер, но приёмочный пункт остаётся ручным.
- **`fs_policy_mac` в Debug уже есть.** Проверка §4 «присутствует в
  Debug-дереве» ничего не доказывает: тест там был и до правки
  (`BRED4_MAC_SWIFT` включается в Debug). Доказывать надо на
  `build/DebugAsan` (сейчас записи нет).
- **Smoke-критерий неавтоматизируем.** «Падает с кодом 1 на сломанном
  инварианте в `-O`» нельзя проверить без шва, ломающего документ:
  smoke всегда создаёт валидный документ. Нужен либо временный
  debug-патч, либо env-переключатель; иначе приёмка остаётся
  code-review.

## Тестовые корректировки

- **Grid-регрессия не красная на старом коде.** Старый тест с
  ассетом печатает skip и возвращает 0; новый тест с ассетом
  выполняется и тоже возвращает 0. Различие видно только при
  отсутствии ассета, а это ручной rename. Для настоящей регрессии
  нужен постоянный ctest-кейс с `BRED4_TEST_ASSETS_DIR`, указывающим
  на пустой каталог, и `WILL_FAIL`, либо отдельный `--filter`-кейс,
  проверяющий, что тело выполнилось (счётчик/побочный assert).
- **`test_perf_mac`.** После правки блокера 1 добавить проверку:
  запуск с пустым/временным `BRED4_TEST_ASSETS_DIR` (или переименование
  `assets/perf`) должен давать exit 1, а не 0; это единственный
  способ увидеть разницу со старым кодом.
- **`--fail-on-empty`.** Ручной `test_brd_doc --filter=no.such.case`
  хорош как smoke, но не как гейт. Стоит добавить ctest-кейс
  `WILL_FAIL` с этим вызовом и проверить, что `--help`/`--list-tests`
  по-прежнему возвращают 0 (иначе флаг сломает генерацию списка).
- **Asset 78.** Проверка «переименовать ассет и вернуть» должна быть
  либо ctest-кейсом с `WILL_FAIL` и пустым `BRED4_TEST_ASSETS_DIR`,
  либо явно остаться ручной; иначе регрессию никто не поймает.
  Учесть, что `test_brd_grid` и `test_brd_detect` используют тот же
  `sample_minified.js`; при ручном rename запускать только
  `-R test_brd_grid`.
- **Smoke.** Для приёмки нужен способ сломать инвариант: например,
  env-переменная, подменяющая `mac_vmem_ops`/размер пула, или
  временный патч; иначе «код 1 в `-O`» не проверяется.
- **`fs_policy_mac`.** Проверять наличие теста в
  `build/DebugAsan/CTestTestfile.cmake` (сейчас `fs_policy_mac` там
  нет), а не в Debug, где он уже есть.
- **Проверка линковки.** Использовать `text_verify`, а не
  «production-копию»: для каждого не-perf mac-теста символ должен
  присутствовать в Release-бинарнике, для `test_perf_mac` — нет.
  Полезно также сравнить с Debug, где он есть у всех.
- **Hermetic-чувствительность.** Тест с временной вставкой
  `OpenClipboard(` в `tests/test_assets.h` корректен, но после него
  файл надо вернуть; заодно проверить, что комментарий
  `prod (popen)` в `tests/test_tty_clip.c` не срабатывает.
- **`test_tty_clip`.** После удаления live read проверить, что
  `tty_clip_exec` не используется другими кейсами этого бинарника и
  что stub-состояние не влияет на `StoreSeam`/`LargePayloadRoundTrip`.

## Итог

`Plan needs corrections: two blockers`. После исправления
`test_perf_mac`-skip'а и замены недоказуемой `nm`-проверки на
`text_verify` план реализуем в заявленном объёме; остальные замечания
и тестовые корректировки не меняют архитектуру среза.
