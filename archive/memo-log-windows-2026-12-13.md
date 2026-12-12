## 2026-12-09 — Pull recovery snapshot v2 и гейт Windows

**Pull.** `e8fff79..c2d5d13`, четыре коммита mac-машины: план/аудит и реализация этапа 2 — snapshot v2 с CRC32 в резервных байтах `[26,32)`, legacy-чтение v1 и v2 без флага, построчный `brd_sesc_audit` (разрыв UTF-8 на стыке строк), EOL-инвариант и запрет `paste == NONE`; `text_bytes` после restore считается по индексу с EOL-единицами; контракты `set_paste_eol`/find/print-tab/`from_file` (guard по `need + flo_block_overhead`); OOM-инвалидация строки в `brd_wrap_line_edited`; multi-step note после удаления в column/block paste; alert карантина в mac recovery; +572 строки тестов.

**Проверка.** Debug-сборка `/WX` чистая, `gate.bat` зелёный: 69/69 non-perf + 4/4 perf; `test.bat fast` 67/67. Поправлен косметический отступ комментария `text_bytes` в `brd_doc.h` (этот pull его сломал).

**Аудит дальше.** Для этой машины остаётся этап 4 (Win32) из `docs/notes/handoff_audit_fixes_2026-12-09.md`: Release-гейт с `--no-tests=error` и проверкой skipped (в `gate.bat` флага нет, в `test.bat` уже есть); GDI `--out` — temp+rename через `win_file_io` вместо `DOCINFO.lpszOutput` с пользовательским путём (`win_print_gdi_job.c:52`); pending-повтор `SetJobPageCount` при неудачном `try_lock` и ошибки старта `win_print_show`; `$schema` — bounded read ≤1 МиБ до аллокации (сейчас `SCHEMA_LOCAL_MAX` проверяется после `win_file_read_bytes`) и отказ UNC/сетевых путей. Этапы 3, 5–6 — mac-машина; открытые приёмки Windows: физический принтер Q10, ручная печать/отмена, реальный `gate.bat release`/ReleaseStatic.

## 2026-12-09 — Этап 4 аудита: Win32 (Release-гейт, GDI `--out`, печатные статусы, `$schema`)

**План и аудит.** Написаны `docs/notes/plan_win32_audit_fixes_2026-12-09.md` (ред. 2) и `docs/notes/audit_plan_win32_audit_fixes_2026-12-09.md`. Независимый read-only аудит плана нашёл три блокера: обход UNC через `//` (`win_path_media_class` видел только `\\`), невидимость внутренних `UTEST_SKIP` для Release-гейта (`utest_main` возвращает только failed, у `test_file_io_win32` нет `SKIP_RETURN_CODE`) и ложный тост из `Completed` после `closed/cancel` (`post_ui` в UI-ветке не проверяет флаги); плюс устаревший pending `SetJobPageCount` без поколения, TOCTOU имени temp, двойной тост на отказе job и слабые тесты schema (пост-проверка 1 МиБ уже была). Проба `StartDocW` в `%TEMP%` (вне репо) подтвердила: `DOCINFO.lpszOutput` поверх существующего файла успешно стартует и заменяет старые байты (PDF 73946 вместо sentinel), поэтому temp резервируется через `CREATE_NEW` и передаётся job.

**Release-гейт.** `gate.bat` гоняет оба блокирующих прогона с `--no-tests=error`; Release пишет `build\Release\ctest-junit.xml`, и новый `tests/check_ctest_skips.cmake` падает при `skipped != 0` (формат JUnit проверен на CMake 4.3: `<testcase status="notrun"><skipped/></testcase>`, `skipped="1"` в шапке; скрипт также падает без атрибута). `test.bat full Release|ReleaseStatic` делает ту же проверку; остальные режимы не тронуты. Внутренние skip'ы стали видны: `test_file_io_win32` (ADS/hard links) и `test_print_gdi_win32` (D2D cross-check) выставляют флаг и возвращают 77, у обоих `SKIP_RETURN_CODE 77`; ассетные skip'ы render/edit — этап 3.

**GDI `--out`.** `win_file_temp_reserve` создаёт sibling `<out>.<pid>.<tick>.<n>.tmp` через `CREATE_NEW` (как `win_file_write_atomic`), прямой CLI-путь отдаёт этот путь в `StartDocW`; после `EndDoc` — `win_file_stat` (exists && size>0) и `win_file_temp_commit` (`ReplaceFileW` с `REPLACEFILE_IGNORE_MERGE_ERRORS`, fallback `MoveFileExW`), ошибка job — discard без второго тоста, ошибка commit — discard + тост. Прямых FS-вызовов в `win_print_gdi*.c` нет, `fs_policy`/`print_gdi_policy` зелёные. Ограничение — swap не сохраняет hard links/reparse у цели (документировано).

**Печатные статусы и `$schema`.** GDI-старт: тосты на `CoInitialize`/alloc/measure/dialog, палитра теперь освобождается `session_free` (была утечка `CoUninitialize`); WinRT-старт: тосты на font/ctl/box/window/source/GetForWindow/add handler/ShowUI/put_Completed, `on_print_task_requested` (CreatePrintTask/options) и catch; `print_flow` проверяет `win_print_show` и логирует WARN; `Completed` Failed → тост через `post_ui` только при `!closed && !cancel`, Abandoned/Canceled — лог. `SetJobPageCount` при неудачном `try_lock` ставит atomic pending, session-таймер применяет count из `std::atomic_load(&ctx->current)`, teardown сбрасывает. `$schema`: `win_file_read_bytes_capped` проверяет `GetFileSizeEx` до malloc (1 МиБ), путь нормализуется `win_path_lexical` и проходит allowlist `win_path_media_store_allowed` (FIXED/RAMDISK); `win_path_media_class` понимает `//` как UNC, контракт в заголовке обновлён.

**Гейты.** Debug: 69/69 non-perf + 4/4 perf (`gate.bat`), `test.bat fast` 67/67; DebugAsan: 69/69; Release: 69/69 + `-- release gate: no skipped tests` + 4/4 perf (`gate.bat release` по разрешению автора). `fs_policy`, `print_gdi_policy`, `print_winrt_imports`, `core_layers`, `test_hermetic` зелёные.

**Приёмка и осталось.** Живую приёмку GDI `--out` (headless `--print --printer "Microsoft Print to PDF" --out <temp>.pdf`) автор в чате отложил — сделан только код/тесты; физический Q10, ручная печать/отмена и реальный `gate.bat release`/ReleaseStatic перед публикацией — открытые пункты; этапы 3/5–6 — mac-машина.

## 2026-12-10 — WindowsSandboxServer в wsb-обвязке

**Находка.** В другом проекте исправлена неточность: `WindowsSandboxServer.exe` — долгоживущий broker (живёт после `wsb stop`, PID меняется), а не признак занятой VM; общий `%USERPROFILE%\.wsb\wsb_lock.py` и howto это уже учитывают (`SANDBOX_PROCS`/`TEARDOWN_PROCS` без него).

**У нас.** `tools/accept_print/run-acceptance.ps1` держал broker в `$sandboxProcs`: fail-fast «песочница уже запущена» срабатывал при живом broker, `$alive` не давал заметить выход VM, а `$new` мог убить новый broker-PID. Убрал broker из списка, комментарий поправлен; `sandbox_run.py` — только комментарий (список берётся из общего `wsb_lock`). `README.md` и `AGENTS.md`: маркеры — `WindowsSandboxRemoteSession`/`vmmemWindowsSandbox` (и старые имена), broker — не маркер занятости.

**Проверка.** PowerShell-парсер `run-acceptance.ps1` — parse ok; `wsb_lock.py self-test` — 8/8 PASS; `sandbox_run.py` компилируется. Гейт не нужен: менялись харнес-скрипт и документация, код приложения не тронут.
## 2026-12-10 — Проверка pull 467bd7b (тестовая инфраструктура)

**Дифф.** Fast-forward `6cbaff5..467bd7b`: план/аудит этапа, `utest --fail-on-empty` (exit 1 при нулевом фильтре) в пяти ctest-записях, `asset_exit_code` → 78 и снятый `SKIP_RETURN_CODE 77` у render/edit (77 остался у print/file_io), `test_hermetic` сканирует `tests/*.h` и clipboard/exec-токены, grid-тест ищет ассет через `asset_find_path` и падает жёстко, у mac-тестов флаг `PROD` (`test_perf_mac` на production-ядре, остальные на `bred4_glyphs_test`), `fs_policy_mac` переведён на `APPLE`, smoke на `guard`/`exit(1)`.

**Проверка на Windows.** `build.bat Debug` чисто; `test.bat fast` — 67/67, в т.ч. `test_hermetic` с новыми токенами и `test_brd_grid` с `BRED4_TEST_ASSETS_DIR`; strict perf (`ctest -L perf`) — 4/4; `test_brd_doc --filter=no.such.case --fail-on-empty` → exit 1, `--filter=threads.*` → 0, `--help` показывает флаг; без `assets/perf/sample_minified.js` grid → exit 1, `test_render_win32 --filter=render.sample_minified*` → exit 78 при «OK» у всех кейсов (ctest это падение, не skip) — ассет возвращён, дерево чистое.

**Осталось и замечание.** Release-прогон Windows не делался (только по указанию автора). Сообщения «... not found, skipping (run from repo/build dir)» в `tests/test_render_win32.c` и `tests/test_edit_win32.c` (17 мест) теперь противоречат поведению: пропажа ассета — падение процесса, а не skip; переименовать при следующем касании этих файлов.
## 2026-12-10 — Сообщения об ассетах и Release-гейт

**Правка.** В `tests/test_render_win32.c` (11 мест) и `tests/test_edit_win32.c` (6) сообщения «... not found, skipping (run from repo/build dir)» заменены на «... not found (missing checked-in asset)»: пропажа ассета — падение процесса (exit 78), а не skip, и сообщение больше не врёт.

**Инцидент с окончаниями.** `test_render_win32.c` в репо LF (соседний `test_edit_win32.c` — CRLF); Serena с `line_ending: crlf` переписала render-файл целиком в CRLF — diff на 3562 строки. Вернул LF через `sed -i 's/\r$//'`, после правки diff — ровно 17 строк. Факт `facts-common.md` про EOL дополнен (LF-исключение в `tests/`).

**Release-гейт (по разрешению автора).** `gate.bat release`: Debug blocking 69/69 + perf 4/4; Release blocking 69/69, `release gate: no skipped tests`, Release perf 4/4; предупреждений/ошибок сборки нет. Debug-бинарь render после `sed` оказался на 4 с старше источника — пересобрал `build.bat Debug` (1 файл + линк) и перепрогнал `test.bat fast` — 67/67; Release-бинари были новее правок.

## 2026-12-11 — Переписанная история, гейт Windows и первая сборка tty в WSL

**Синхронизация.** После prune истории обычный pull не подходил: `git fetch origin` (форс-обновление `1b46ae85...57f92359`, качал около минуты ~100 МБ пака), `git reset --hard origin/main`, `git fetch --tags --force` (теги `v0.2.0`/`v0.2.1` переставлены). Дерево чистое; HEAD после синхронизации — `57f92359`, коммиты этой машины `88183d1f` и `ec2c5788` запушены.

**Регрессия pull'а.** Свежий `047217ff` вместе с удалением `win_path_equal_canonical` заменил сигнатуру `WinPathMedia win_path_media_class(...)` на `bool` (тело и заголовок остались на enum) — MSVC под `/WX` упал `C2371` в `win_file_io.c:741`. Вернул тип: `88183d1f`. Урок для cleanup-коммитов: удаление соседней функции легко задевает первую строку следующей.

**WSL как третья платформа.** Ubuntu-24.04 (WSL2): gcc 13.3, cmake 3.28.3, make/git/python3 есть, ninja нет, 12 CPU. Сборка вне дерева: `cmake -S /mnt/e/cpp/work/bred4 -B $HOME/bred4-build -DCMAKE_BUILD_TYPE=Debug` + `cmake --build $HOME/bred4-build --parallel 12` — объектники в ext4, Windows-дерево не засоряется. Первый прогон поймал GCC-13-только находки под `-Werror`, невидимые clang/mac и MSVC: (1) `tty_prompt.c:820` — `snprintf("%s")` из `mb.buf[4096]` в `print_printer[128]` (format-truncation), заменено явным `memcpy` по `mb->len` с клампом; (2) `brd_diag_tcl.c:266` и `brd_diag_sv.c:509` — `p + 12 <= BRD_DIAG_CKPT_BLOB_MAX` (`uint16_t`+int против `1024u`), каст `(int)`; (3) такое же усечение в `tests/test_tty_app.c:806`; (4) `tests/check_test_hermetic.cmake` без `cmake_minimum_required` на CMake 3.28 умирал по CMP0057 (`IN_LIST` в OLD-режиме) — добавлена строка `cmake_minimum_required(VERSION 3.28)`; на Windows CMake 4.x политику уже не спрашивает, поэтому промах не проявлялся. Всё одним коммитом `ec2c5788`.

**Гейты.** Windows: `test.bat fast` 70/70 (набор вырос: `generated_tables`, `grammars_manifest`, `test_brd_file_types`); `gate.bat` 73/73 blocking + 4/4 perf — до и после правок; отдельно `test_print_win32` 13/13 и `test_recovery_win32` 15/15. WSL: `ctest -LE perf` — 63/63 (11 tty, 9 policy, 3 slow, core 53, ~125 с; `generated_lex_vm` 60 с и `core_layers` 41 с упираются в drvfs). Headless smoke tty-версии: `br4 --print /tmp/br4-smoke.txt --out /tmp/br4-smoke.pdf` → `Print: saved`, PDF 342 951 байт, `%PDF-1.4`. TUI-приёмка br4 (интерактивный терминал) — за автором.

**Факты.** WSL-процедура, ловушки GCC 13 и CMP0057 внесены в `facts-windows.md`.

## 2026-12-11 — Linux-ассет в релизе: ubuntu-22.04, tar.gz, единый publish

**Решение автора.** Linux-бинарник tty-версии включается в релиз по тегу вторым ассетом; сборка на `ubuntu-22.04`, заявленный пол glibc 2.35 (Ubuntu 22.04+, Debian 12+), поставка архивом (`tar` сохраняет бит +x), явная строка требований в теле релиза. Тег и версия не трогались.

**Workflow.** `release.yml` переписан на четыре job'а: `version` (resolve + tag-guard; единственный источник версии через `needs.version.outputs.version`), `windows` (ReleaseStatic + core/policy, как раньше), `linux` (ubuntu-22.04, Ninja, `-DCMAKE_BUILD_TYPE=Release`, `ctest -LE perf`, `strip`, `tar -C build -czf bred4-<v>-linux-x86_64.tar.gz br4`, upload-artifact) и `publish` с `needs: [version, windows, linux]` — скачивает оба артефакта (`download-artifact` с `pattern`/`merge-multiple`) и один раз вызывает `action-gh-release` с двумя файлами; публикация только на теге. Один публикатор выбран, чтобы не было гонки на создание релиза и тело. В тело добавлены блок Assets и требования Linux (x86_64, glibc 2.35+, UTF-8, `--print … --out` для PDF, бумага через CUPS `lp`).

**Release-ловушки GCC.** Локальное Release-дерево (`~/bred4-build-release`) вскрыло предупреждения, которых Debug не видел: `-Wformat-truncation` на `snprintf("%s")` из 4-КиБ `mb.buf` в `print_printer[128]` (закрыт раньше), затем `mb_last_dir` (`"%s/"` в буфер того же размера) и `job_title` (имя файла в `title[128]`); плюс `-Wunused-result` на `(void)chdir` в тесте. Первая версия правки `mb_last_dir` копировала NUL вместо добавления слэша — поймал `TtyApp.OpenPathHistoryWalksLastDirAndHistory` в Release (169/170); после исправления Release 63/63, Debug tty 11/11.

**Паковка и совместимость.** `strip` + `tar` проверены вручную: внутри `br4`, режим 755, stripped Release прошёл headless smoke (`Print: saved`). `objdump -T` по Release: максимум `GLIBC_2.34`, то есть заявленный пол 2.35 консервативен; локальная сборка на 24.04 — не доказательство совместимости со старыми дистрибутивами.

**Документация.** `SKILL.md` (`release-windows-tag`) обновлён: два ассета, WSL Release-гейт, проверка tar и glibc, запрет публиковать из build-job'ов; README/README_RU — раздел Linux; факты Windows (версия/релиз, Win7, WSL-блок) поправлены in place.

## 2026-12-11 — Проверка Linux-релиза на Ubuntu 22.04

**Стенд.** Автор поставил WSL-дистрибутив `Ubuntu-22.04` рядом с 24.04. Тулинг: cmake 3.22.1 (ниже требуемых 3.28), ninja и pip отсутствуют, gcc 11.4.0, python3 3.10.12. Поставил официальный CMake 3.31.6 в `~/opt/cmake-3.31.6-linux-x86_64` (curl с GitHub, 52.4 МБ), сборка — Makefiles.

**Прогон.** Конфигурация `-DCMAKE_BUILD_TYPE=Release` из `/mnt/e/cpp/work/bred4` в `~/bred4-build-2204`. Сборка под `-Werror` чистая: GCC 11.4 не дал новых предупреждений, правок Release-предупреждений из предыдущей сессии достаточно. `ctest -LE perf` — 63/63 (~122 с; `generated_lex_vm` 62 с и `core_layers` 41 с упираются в drvfs). Упаковочные шаги повторены вручную: `strip`, `tar -C … br4` (6 502 616 байт, режим 0755); `objdump -T` — максимум `GLIBC_2.34` (заявленный пол 2.35 консервативен), `ldd` — только `libc.so.6` и загрузчик, headless smoke `br4 --print … --out` — `Print: saved`, PDF начинается с `%PDF-1.4`.

**Итог.** Linux-job workflow проверен локально в конфигурации, максимально близкой к CI (`ubuntu-22.04`, GCC 11.4, glibc 2.35); реальный запуск workflow остаётся за автором — `workflow_dispatch` без тега сборку и тесты выполнит, публикацию пропустит.
## 2026-12-12 — Полный аудит исходников и тестов

**Проведён независимый аудит всего дерева** (28 срезов, каждый production-модуль и его тесты прочитаны
целиком параллельными аудиторами; старые аудиты/handoff/memo/archive/temp не открывались — контроль
независимости) + мои сквозные проверки: динамические прогоны и верификация находок по коду. Отчёт:
`docs/notes/audit_2026-12-11.md`. Методика: срез = модуль + его тесты; каждая P1 и почти все P2
перепроверены по строкам; ложные срабатывания отброшены.

**Динамическая база до правок чистая**: build.bat Debug ок, `test.bat fast` 70/70 (28.9 с),
build.bat DebugAsan ок, `test.bat full Asan` 73/73 (136.7 с) без сообщений санитайзера.

**Итог: 3 P1, 22 P2, ~130 P3.** P1: (1) читатель recovery-снимков принимает сырые LF/CR в теле строки →
heap overflow в `brd_doc_replace_block` при многострочной Replace All — **подтверждено ASan-репро**
(brd_snapshot.c:343-346 + brd_doc_block.c:439/516-528; вектор — подложенный recovery-файл);
(2) интерактивный tty открывает файлы без no-BOM-детекта (tty_session.c:203, CLI-путь в том же слое
детектирует — образец исправления); (3) bat_row_end усекает логическую строку с `^`-продолжением до
последней физической → ложная диагностика на валидных .bat (brd_diag_bat.c:460). Среди P2: две дыры
сходимости инкрементального лексера (неверная подсветка больших файлов), серия «устаревший checkpoint
производных кэшей», prefs_flush теряет настройки печати, осиротевший GDI-воркер течёт HANDLE/HDC,
битый symlink заменяется файлом, IME-rect зеркален по вертикали, генератор tmparse молча компилирует
битые `\u`-паттерны в неверные матчеры. Крупные дыры покрытия: win_print.cpp + gdi_window и
AppController.swift — ноль тестов; меню/тулбар/статусбар/диалоги — ноль; policy-проверки слепы к
pthread.h в core, QPC в fast-тестах и десятку fs-API.

ASan-репро P1-1 оставлено вне репозитория (C:\Users\admin\AppData\Local\Temp\bred4_audit\repro\);
сценарий regression-теста описан в конце отчёта.
## 2026-12-12 — Исправления P1 из аудита (этап 1)

**Этап 1 аудита закрыт** (план: docs/notes/plan_p1_fixes_2026-12-12.md; отчёт аудита: docs/notes/audit_2026-12-11.md).
Гейты: fast 70/70 после каждого коммита, gate.bat 73/73 + 4/4 perf, DebugAsan full 73/73 без сообщений
санитайзера.

**Правка 1 (9bca4f37):** heap overflow в `brd_doc_replace_block` — проход расчёта размера считал LF
только в тексте замены, сборка режет `out` на каждом LF (включая сырые LF внутри строки; `insert_bytes`
не режет — это легальное API-состояние, diag-фаззи его намеренно создаёт). Фикс: точный учёт
`lf_out = lf_line − lf_removed + nm·lf_rep` в need и в `new_count` раннов. Тесты: replace поверх
LF-строки, матч поверх LF-байта, снимок с LF-телом (test_brd_search.c, test_brd_snapshot.c).
Читатель снимков оставлен принимающим (планировавшийся отказ в читателе отменён — сломал бы recovery
и diag-фаззи). Попутно: **eol-казус** — Serena-правки перезаписали LF→CRLF в трёх файлах (чурн в
коммите), mac-машина независимо восстановила CRLF у test_brd_snapshot.c (755c0bac), LF у остальных
двух пришёл моим amend; force-push 9bca4f37 → конфликт lease с mac-пушем разрешён ребейзом на remote
(в итоге force-push не понадобился, история линейная).

**Правка 2 (2d96f38d):** tty-сессия открывала файлы жёстким UTF-8 — ветка детекта из tty_cli.c
(`brd_detect_no_bom` + `brd_file_hint_for_path`, hint — только тай-брейк) перенесена в
`tty_session_open_file` (reload/prompt/keys наследуют). Тест `TtyApp.OpenDetectsEncodingsWithoutBom`:
cp1251 и UTF-16 LE без BOM.

**Правка 3 (2d1a094d):** bat-диагностика — `^`-продолжения теперь аккумулируются (хвостовой `^`
отбрасывается: он экранирует перевод строки, не следующий символ), логическая строка парсится целиком
со спанами, клампнутыми по длине последней физической строки (образец docker_add); `bat_eof` разбирает
ожидающий буфер. Тесты: if + `) else (` после cont → 0 диагностик; for без закрытия через cont;
FOR %x в cont-заголовке; pending cont на EOF.

**Коррекция аудита** (внесена в отчёт): P1 стало 2 (снимки→replace_block, tty-детект), P2 — 23.
Находка E9-1 «bat: усечение до последней физической строки» была ошибочной — `s->len` сбрасывался
в каждом `row_end`, «усечение» — мёртвый код; реальный механизм (пропуск cont-строки и раздельный
парс) другой, тяжесть P2. Урок для следующих этапов: перед трейсом мультистрочных аккумуляторов
проверять все записи поля (grep по `s->len =`), а не только путь чтения.

**Дальше по плану:** этап 2 — сходимость лексера (clamp `a_old_valid_to`, граница commit_above,
jump на pad[old-1]); этап 3 — checkpoint-гигиена; этап 4 — платформенные P2; этап 5 — policy-харденинг.
## 2026-12-12 — Этап 4 win32 и GUI-приёмка в Hyper-V VM

**Ритм.** После pull mac-этапов 2–4 снята база: Debug 73/73, fast 70/70. План
`docs/notes/plan_stage4_win32_2026-12-12.md`, независимый аудит плана
`docs/notes/audit_plan_stage4_win32_2026-12-12.md` (approve-with-changes: диалог Replace All
app-modal, escape через owned-popup; seam `win_find_debug_enabled` смотрит кнопку, а не виджет;
ширина блока считается int32 — float теряет только старт; fill-тест вакуумный на NULL-буфере; меню
требует DestroyMenu при отказе append и сброса глобалов; VM — L0 через probe, preflight принтера,
порог утечки). Поправки внесены до реализации.

**Пакеты (коммиты).** `1331c4f` prefs: `PREF_PRINT` в маске `win_prefs_flush`; тест ломает
tmp-путь каталогом, flush досохраняет print-биты. `8b07796` find: `F.confirming` +
`EnableWindow(F.self)` вокруг диалога, guard в replace_all/one, seam `win_find_debug_widget_enabled`;
тест с вложенным Replace All из колбэка (pre-fix два диалога). `b399041` D2D: `xa`/`ax` в double +
кламп к клиенту; тесты на клетках 2²⁴+3 (pre-fix x=pl+6cw), за границами вьюпорта и частичном
пересечении. `4c6ef45` D2D: проверка `fill_draw_cl` на record-пути + diagnostics-шов fail_from;
тест на многосегментной строке (pre-fix записывает все сегменты). `37e6cc1` печать:
`win_print_gdi_session_res_release` (CloseHandle+DeleteDC, идемпотентно), вызывается из
worker_finish и session_free; тест на событии/DC (wiring — VM). `2ab7e79` меню: `menu_add_popup` с
DestroyMenu при отказе append, глобалы после успешной вставки, SetMenuItemInfoW только при успехе,
SetMenu-failure чистит bar и все глобалы; pre-fix append(NULL) добавлял пункт (проверено).

**Гейты.** После каждого пакета Debug + fast 70/70. Конец: `gate.bat` 73/73 + perf 4/4, DebugAsan
73/73 без санитайзера. `DebugStatic` собран для чистой VM.

**VM-приёмка (первый прогон).** `tools/accept_vm/` (host + guest driver + capture, README). Клон
`bred4win32-20261212-194929-01` живёт headless (без VMConnect): окна/фокуса на хосте нет. L0 на той
же VM: пробы Workflow B PASS×2. Smoke: старт с doc.txt, 6 меню (60 пунктов, NULL-попапов нет),
открытие каждого меню скриншотом, WAD-attach по `appTopLevelWindow` (/source 21.7 КБ), WM_CLOSE
exit=0, `flo exit: 0`, LEAK нет. Артефакты:
`C:\HyperV\WinRT\projects\bred4win32\results\<vm>\<tag>\`. VM оставлена на день; `-CleanupVm` в конце.

**Эксплуатация.** `admin` добавлен в Hyper-V Administrators (UAC один раз; после перелогина
Hyper-V/PS Direct без UAC — скрипты скилла потеряли `#Requires -RunAsAdministrator`, добавлен
runtime-чек). Hyper-V без WSB-лимита «одна песочница»: параллельные проекты — разные клоны,
ограничение RAM/диск. Скилл дополнен operational rules. Грабли: `FindWindowW` с `$null`-заголовком =
пустая строка (перебор по PID); живой процесс держит лог (закрывать в finally, результат забирать
раньше). Первый smoke упал из-за FindWindowW и оставил процесс — харнесс исправлен.

**Дальше.** Второй прогон VM: S2 Replace All, S3 печать/отмена, S4 настройки. Затем core-P2
(`BrdEditInfo.series` и др.) и этап 5 policy.
## 2026-12-12 — VM-приёмка без UAC после перелогина

**Проверка.** После sign-out/sign-in токен `admin` содержит Hyper-V Administrators: `whoami.exe /groups` — группа есть, `Get-VM` без elevation. Полный прогон `run-acceptance.ps1 -Mode all` — без UAC: создан клон `bred4win32-20261212-204230-01` (New-VHD/New-VM/Start-VM не-elevated), L0-пробы PASS×2, smoke PASS (9 шагов: старт, 6 меню/60 пунктов, NULL-попапов нет, WAD-attach, WM_CLOSE exit=0, `flo exit: 0`, LEAK нет). Артефакты — `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261212-204230-01\20261212-204318\`; state `temp/accept_vm/vm-bred4win32.json`; lock снят. VM оставлена Running.

**Вывод.** UAC больше не нужен ни для приёмки, ни для `/pausevm`/`/stopvm`; клон без VMConnect фокус не забирает. Скрипты скилла без `#Requires -RunAsAdministrator` работают как Hyper-V Administrator, PowerShell Direct — тоже.

## 2026-12-12 — VM S2–S4, утечка GetDefaultPrinterW, харнесс

**Второй VM-прогон.** `run-acceptance.ps1 -Mode smoke -Scenarios S1,S2,S3,S4,S5` на
`bred4win32-20261212-204230-01`: 27/27 PASS, артефакты
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261212-204230-01\20261212-214034\`.
S2: виджет поиска открыт WM_COMMAND 405, паттерн/замена через WM_SETTEXT + CBN_EDITCHANGE
(кросс-процессный `GetWindowText` пуст — читать только `WM_GETTEXT`), Replace All и кнопки
диалога — реальными кликами мыши; reentry во время app-modal TaskDialog — posted FC_REPLACE_ALL
при disabled виджете, второго диалога нет; Cancel не меняет файл, Replace даёт ровно 20 замен,
Ctrl+Z возвращает исходник (сверка байтами после Save). S3: GDI-бэкенд, прогрев + 5 циклов окна
печати, превью и счётчик страниц, флажок Syntax colors реальным кликом; HANDLE 351→351 (d=0),
GDI 95→93 (d=-2). S4: View→Line Numbers, `settings.ini` с `show_line_numbers=0` и print-ключами,
после рестарта галочка на месте. S5: WM_CLOSE exit=0, `flo exit: 0`, LEAK нет.

**Утечка печати.** Первый S3 дал +3 kernel-HANDLE (Event) за цикл открытия/закрытия окна печати
(GDI стабилен). Диагностика: типы хендлов через `NtQuerySystemInformation`/`NtQueryObject`, затем
WPR-профиль Handle + `xperf -a dumper` по ETL (стек winspool.drv→netprofm→sechost→combase).
Источник — `GetDefaultPrinterW`, которую `measure_default` звал каждую сессию (плюс заведомо
провальный `PrintDlgExW(PD_RETURNDEFAULT)` без принтера); в окружении без принтера spooler-путь
оставляет 3 Event на вызов. Фикс: `default_printer_name()` — однократный кеш имени на процесс,
`PrintDlgEx` только при наличии дефолтного принтера, иначе сразу номинальная A4. После фикса
dHandle=0. Проверено также, что COM-апартамент, тема диалога, фокус edit и GDI-шрифт к утечке
отношения не имеют (диагностические сборки).

**Харнесс.** `guest/driver.ps1` получил сценарии S2–S4 (реальные клики, fallback на WM_COMMAND,
`WM_GETTEXT`, сверка файла после Save), прогрев и per-cycle счётчики; `Save-Result` теперь ставит
FAIL по упавшим шагам (раньше писал PASS при exit 1); `run-acceptance.ps1` — параметр
`-Scenarios`, фикстура doc.txt с 20 вхождениями `alpha`. README обновлён.

**Гейты.** fast 70/70, `gate.bat` 73/73 + perf 4/4, DebugAsan 73/73, DebugStatic для VM.

**Не проверено.** Job-путь печати и стресс orphan-воркера: принтера в golden нет (фича
Print to PDF Enabled, но пакета prnms009 в DriverStore нет, `Add-PrinterDriver` его не находит);
golden не трогали. Для полного S3 нужно восстановить драйвер в образе или ставить принтер в клоне.

## 2026-12-12 — Проверка PDF-принтера для VM

**Как есть.** В клоне `Add-PrinterDriver -Name 'Microsoft Print To PDF'` и `Add-Printer -DriverName
'Microsoft Print To PDF' -PortName 'PORTPROMPT:'` падают: пакета `prnms009` нет ни в DriverStore, ни
в `C:\Windows\INF` (в store есть 002–005, 007, 008, 010–015), хотя фича
`Printing-PrintToPDFServices-Features` числится Enabled.

**Восстановление.** Скопирован пакет с хоста (Win11 24H2, `DriverVer 10.0.26100.4484`) в клон и
выполнен `pnputil /add-driver C:\testshare\prnms009\prnms009.Inf /install` (Published Name oem0.inf).
После этого `Add-PrinterDriver -Name 'Microsoft Print To PDF'` — OK, `Add-Printer ... -PortName
PORTPROMPT:` — OK. CLI `bred4.exe --print doc.txt --printer "Microsoft Print to PDF" --out pdf` —
exit 0, PDF 51 580 B (GDI direct). Полный S1–S5 с принтером: 27/27 PASS, S3 window 5 циклов (4
страницы), dHandle=0, dGdi=2, s3-job — PDF 51 580 B. Golden не трогали, принтер стоит только в клоне.

**Харнесс.** S3 при наличии принтера запускает CLI print и проверяет непустой PDF, иначе skip;
README обновлён. Для golden: восстановить пакет prnms009 (или переустановить фичу с источником),
затем Add-PrinterDriver/Add-Printer — клоны унаследуют очередь.

## 2026-12-12 — VM-прогон с принтером в golden

**Golden.** Пользователь восстановил пакет prnms009 и очередь Microsoft Print to PDF и зафиксировал
образ (golden Off, `golden.vhdx` read-only, mtime 22:17). `/stopvm` удалил старый клон, следующий
прогон создал свежий.

**Прогон.** Клон `bred4win32-20261212-222611-01`, S1–S5: 27/27 PASS, артефакты
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261212-222611-01\20261212-222657\`.
S3: printers=1, окно печати 5 циклов (4 страницы), dHandle=0, dGdi=-6; s3-job — CLI
`--print doc.txt --printer "Microsoft Print to PDF" --out` через GDI direct: exit 0, PDF 51 580 B.
S2 — реальные клики Replace All/диалога, 20 замен, undo; S4 — prefs + рестарт; S5 — exit 0,
`flo exit: 0`, LEAK нет.

**Вывод.** Job-путь печати в VM теперь покрыт (без skip), счётчики стабильны. VM оставлена Running.

## 2026-12-13 — Приёмка core-P2 на Windows: гейт с Release и устаревший win32-тест

**Приём pull.** `73313505` (core-P2 с mac) чистым fast-forward, 19 файлов. Первый `gate.bat release` упал на Debug-этапе: `Edit.E4DeleteRemovesClusterUnderCaret` (`tests/test_edit_win32.c:9539`), гейт до Release не дошёл. Старый Release-бинарник от 10.12 тест проходил — регрессия от CP2, а не от сборки.

**Диагноз.** `test_edit_win32.c` мак не трогал (Windows-only файл), поэтому смена семантики Backspace внутри кластера из CP2 до него не доехала. Диагностика в тесте: после undo каретка на границе таба (`caret_cell=-1`), `CHAR_RIGHT` → `col=1 cell=2` (строго внутри таба), `DELETE_BACK` удаляет весь таб → `ab`. Старый тест ждал `\tb` (удаление `a` слева от offset) — поведение до CP2; новое закреплено `EditState.BackspaceInsideTabDeletesTab` в `test_edit_state.c`.

**Фикс теста** (`1d67873a`). Сценарий разделён: после undo сразу `DELETE_BACK` на левом краю таба → `\tb`, `caret_col=0` (исходная проверка «cluster left of the edge»); затем undo, `CHAR_RIGHT` внутрь таба (`caret_cell=2`), `DELETE_BACK` → `ab`, `caret_col=1`, `caret_cell<0` (новая кластерная семантика). `test_edit_win32` 348/348.

**Гейт.** Повторный `gate.bat release` зелёный: Debug 73/73 + perf 4/4 (non-blocking), Release 73/73 с `check_ctest_skips` + perf 4/4. Asan в этот прогон не входит.

**Урок.** win32-тесты mac не гоняет, поэтому после core-правок Windows-машина обязана прогнать хотя бы `test.bat fast` до закрытия этапа (так и записано в handoff).
