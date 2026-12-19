# Аудит плана: лог Win в LocalAppData, `BRED4_LOG_FILE` и тихий Release — 2026-12-19

**Вход:** `docs/notes/plan_win_log_localappdata_2026-12-19.md`.
**Метод:** read-only сверка плана с `win_log.{h,c}`,
`win_main.c`, `win_file_io.{h,c}`, CMake-целями, приёмочными
скриптами `tools/accept_win7`, `tools/accept_vm`, `tools/sim_session_end.ps1`,
`AGENTS.md`, `docs/ARCHITECTURE.md`, memo-фактами и `tests/check_fs_policy.cmake`.

**Вердикт:** approve-with-clarifications. Направление и основные решения
верны; блокирующих P1 в плане не осталось, но при реализации обязательны
перечисленные ниже границы (иначе тесты не слинкуются, VM-приёмка
сломается, а лог в Release всё равно откроется на shutdown).

## P1 — проверить в первую очередь (в плане закрыто, держать явно)

1. **`win_log.c` компилируется в тестовые цели без `win_file_io.c`.**
   `bred4_log_test_objs` линкуется в `test_render_win32`, `test_print_win32`,
   `test_print_gdi_win32`, `test_edit_win32`, `test_monkey_*`,
   `test_find_win32`, `test_toolbar_win32` и др., тогда как
   `win_file_io.c` подключён только в части целей (`test_session_win32`,
   `test_recovery_win32`, `test_mru_win32`, `test_prefs_win32`,
   `test_find_store_win32`, `test_file_io_win32`). Вызов
   `win_file_dir_ensure`/`SHGetFolderPathW` в ветке `WIN_LOG_TEST` даст
   unresolved extern у части тестов. Обязательно держать app-ветку под
   `#ifndef WIN_LOG_TEST`, тестовую оставить на `bred4_test_dbg.log` рядом с
   exe, а `win_file_dir_ensure` вызывать только в app-компиляции; линковка
   `bred4` уже содержит `win_file_io.c` и `shell32`.
2. **VM-приёмка зависит от принудительной exit-строки Release.** В
   `tools/accept_vm/guest/driver.ps1` `BRED4_LOG=info` ставится только в
   ветках S3/S7 (`:970`, `:977`); для S1/S5/S6/S8 `Start-AppEx` идёт с
   унаследованным env, а в конце драйвер ждёт `flo exit: 0` в `$Log`.
   После тихого Release-выхода без обновления скрипта проверка `log-flo`
   упадёт. План уже требует выставлять `BRED4_LOG=info` и
   `BRED4_LOG_FILE=$Log` на весь драйвер с сохранением/восстановлением env;
   внести это в реализацию до прогона.
3. **`tools/accept_win7` читает `C:\testlab\apps\bred4_dbg.log`.** Скрипты
   `guest/cli_matrix.ps1:12,54,108` и `guest/driver.ps1:28,119,479` задают
   `BRED4_LOG=info`, но не `BRED4_LOG_FILE`; при переносе в LocalAppData
   копирование и `verify_run.py` (`cli.log.present`, `gui.log.present`)
   получат пустой/старый файл. Нужно добавить
   `BRED4_LOG_FILE=$logPath` во все `ProcessStartInfo`/`Start-Bred4`.
   Аналогично `tools/accept_vm/run-acceptance.ps1:301` ожидает
   `C:\testshare\apps\bred4_dbg.log` — он совпадёт только если guest
   `driver.ps1` ставит override в `$AppDir\bred4_dbg.log`.

## P2 — уточнения реализации

4. **Порядок `win_log_init` и путь в crash-фильтре.** Сейчас
   `win_log_init` ставит `SetUnhandledExceptionFilter(crash_filter)` до
   уровня и первого `win_log`; `log_paths()` вызывается лениво из
   `ensure_file()`/`rotate_file()` и может попасть в контекст
   `crash_filter`. План требует резолвить env/`SHGetFolderPathW` и готовить
   каталог один раз в `win_log_init` **до** установки фильтра, хранить
   `WCHAR`-путь и backup в static-кэше под `g_log_lock`, а
   `ensure_file`/`rotate_file` используют только кэш. Иначе возможны
   повторные shell-вызовы/аллокации из обработчика краша.
5. **`win_log_shutdown` и `app_shutdown`.** Нельзя оставлять
   безусловные `g_level = WIN_LOG_INFO` / `win_log(...)`:
   - `app_shutdown` (`win_main.c:1650-1662`): чистый `flo exit` —
     обычный `WIN_LOG_INFO` без подъёма; утечка — временно поднять минимум
     до `WIN_LOG_ERROR`, записать строку с kinds, восстановить прежний
     уровень;
   - `win_log_shutdown` (`win_log.c:324-343`): писать
     `=== bred4 exit ===` только если `g_file != NULL` (файл уже открыт)
     или `g_level >= WIN_LOG_INFO`; при этом временно поднять уровень для
     записи exit-строки, если файл открыт, но не открывать файл ради неё.
   Иначе Release default либо всё ещё создаст файл через `atexit`, либо
   потеряет exit-строку после аварийной записи. Проверить `atexit`
   (idempotence через `done`) и что повторный вызов после `app_shutdown`
   ничего не дописывает.
6. **Путь override и родитель.** `win_file_dir_ensure` принимает каталог,
   поэтому для `BRED4_LOG_FILE` нужен разбор родителя: `C:\foo.log` →
   `C:\` (а не `C:`), UNC `\\server\share\dir\x.log` → `\\server\share\dir`,
   `\\?\...`, относительный путь без разделителя (родителя нет — не
   создавать), хвостовые разделители, длина < `MAX_PATH` с запасом под
   `.old`. Имя backup для override должно быть однозначным (`<path>.old`);
   default сохраняет `bred4_dbg.old`. Всё это покрыть тестом nested-пути,
   иначе `win_file_dir_ensure("C:")`/путь-файл даст ложный отказ.
7. **`BRED4_LOG_FILE` и Unicode/невалидные значения.** Читать через
   `GetEnvironmentVariableW` (не `getenv`), игнорировать в
   `WIN_LOG_TEST`; явно определить пустое значение = default, слишком
   длинное/невалидное/неоткрывшееся = файловый sink выключен, но
   `OutputDebugStringW` продолжает работать (без молчаливого fallback на
   AppData). Проверить, что `win_file_dir_ensure` добавлен в
   `wrap_win_file_dir_ensure` в `tests/check_fs_policy.cmake` с владельцем
   `win_log.c`; `win_log.c` уже в `fs_owner_paths` для `SHGetFolderPathW`.
8. **Каталог готовится в init даже для чистого Release.** Это осознанный
   компромисс: `%LOCALAPPDATA%\Bred4` (или родитель override) создаётся
   при `win_log_init`, но сам `bred4_dbg.log` не создаётся, пока нет
   записи; чистое завершение Release не оставляет файла. Если создание
   каталога не удалось — sink выключается, приложение не падает.
9. **Тесты не должны писать в реальный профиль.** Новый
   `test_win_log_win32` компилирует production `win_log.c` без
   `WIN_LOG_TEST` + `win_file_io.c` + VMEM + `shell32` (и `bred4_core_test`
   для `win_file_io`); режимы лучше запускать отдельными процессами CTest
   (статический `done` в `win_log_shutdown` запрещает переинициализацию в
   одном процессе). Сценарии: override nested-пути + `BRED4_LOG=info`
   (файл/строки/`.old` при малом `WIN_LOG_MAX_BYTES`), `BRED4_LOG=off` +
   override (после init/log/shutdown файла нет), Unicode-путь. Default
   `%LOCALAPPDATA%`-путь в ctest не открывать; его проверить VM-прогоном
   или разовым ручным запуском с чистым `%LOCALAPPDATA%\Bred4`.
10. **Существующие тесты.** `WIN_LOG_TEST`-ветка не должна менять
    `bred4_test_dbg.log`; в Release-тестах без лог-записей новый shutdown
    не создаёт файл — ни один тест не проверяет его содержимое (поиск по
    `flo exit`/`bred4_test_dbg.log`), но стоит прогнать `test.bat fast`
    в Debug и `gate.bat` целиком. `test_hermetic` не запрещает env/temp
    для нового теста, но запрещает `Sleep`/реальный фокус — не добавлять.

## P3 — документация и решения

11. **Выбор `BRED4_LOG=off` при краше/утечке.** План фиксирует: `off`
    глушит обычные записи, но краш и утечка (`- LEAK`) пишутся всегда.
    Это согласуется с текущим `crash_filter` (всегда `ERROR`); закрепить
    в `win_log.h` и acceptance-документации, иначе возможен спор «off
    должен быть полностью тихим». Проверить, что S1/S5-приёмка не ставит
    `off`.
12. **Старые ссылки на путь.** После реализации обновить:
    `AGENTS.md:87` (проверка `flo exit`), `docs/ARCHITECTURE.md:230`,
    `memo/facts-windows.md:27` и связанные записи,
    `memo/facts-common.md` (абзац «Логи диагностики» от 19.12),
    `tools/accept_vm/README.md`, `tools/accept_win7/README.md`,
    `tools/sim_session_end.ps1:164`; исторические `docs/notes` не править.
    `memo/log-windows.md` — запись после проверки.

**Что проверено и чисто:** совместимость Win7 (`SHGetFolderPathW` +
`win_file_dir_ensure`), наличие `shell32`/`win_file_io.c` в `bred4`,
отсутствие обязательных правок tty/mac, лог-тест `test_session_mac` не
затрагивается, `check_fs_policy`/`policy_selftest` — с учётом добавления
`win_log.c` в allowlist, существующие Windows-приёмки читают только
`bred4_dbg.log` и `BRED4_LOG=info`.
**Не просмотрено:** фактический VM-прогон после правок, реальный
read-only `Program Files` (будет проверяться VM/ACL), поведение
`BRED4_LOG_FILE` на сетевом/длинном пути, производительность ротации.
