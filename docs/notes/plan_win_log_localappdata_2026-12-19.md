# План: лог Win в LocalAppData, `BRED4_LOG_FILE` и тихий Release — 2026-12-19

**Цель:** убрать файловый debug-лог Win-приложения из каталога exe
(Program Files/read-only/сетевой носитель), дать явный override и не
создавать лог на чистом выходе Release, сохранив Debug-диагностику,
аварийную запись утечек/крашей и приёмочные сценарии.

## Исходное поведение (проверено по коду)

- `src/platform/win32/win_log.c`: app-сборки пишут `bred4_dbg.log` +
  `bred4_dbg.old` (ротация ~10 МБ) в каталог exe (`GetModuleFileNameW`),
  append `_SH_DENYNO`, каждый запрос дублируется в `OutputDebugStringW`.
  `WIN_LOG_TEST` — `bred4_test_dbg.log` рядом с exe, `wb` на первом
  открытии, без ротации и без env-override уровня.
- `win_log_init`: `Debug/DebugStatic` (`_DEBUG`) — `WIN_LOG_DEBUG` +
  стартовые строки; `Release/ReleaseStatic` — `WIN_LOG_OFF`; `BRED4_LOG`
  переопределяет уровень. `crash_filter` всегда пишет `ERROR`.
- `app_shutdown` (`win_main.c:1635-1673`) принудительно поднимает уровень
  до `WIN_LOG_INFO` и пишет `flo exit: ...`; `win_log_shutdown`
  принудительно поднимает до `INFO` и пишет `=== bred4 exit ===`. Поэтому
  ReleaseStatic на каждом чистом выходе создаёт/дописывает `bred4_dbg.log`
  рядом с exe.
- Приёмка читает лог: `tools/accept_win7/verify_run.py` ждёт
  `cli/bred4_dbg.log` и `gui/bred4_dbg.log` с `flo exit: 0`; скрипты
  `accept_win7/guest/{cli_matrix,driver}.ps1` выставляют `BRED4_LOG=info`
  и копируют `C:\testlab\apps\bred4_dbg.log`; `accept_vm/guest/driver.ps1`
  читает `$AppDir\bred4_dbg.log` и для S3/S7 ставит `BRED4_LOG=info`
  (для S1/S5 полагается на принудительную exit-строку); `accept_vm/
  run-acceptance.ps1` забирает `C:\testshare\apps\bred4_dbg.log`.

## Решение

1. **Расположение файлового лога app-сборок:**
   - по умолчанию `%LOCALAPPDATA%\Bred4\bred4_dbg.log`, backup
     `%LOCALAPPDATA%\Bred4\bred4_dbg.old`; путь через
     `SHGetFolderPathW(CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE)` (Win7),
     каталог `Bred4` — через уже имеющийся `win_file_dir_ensure`;
   - `WIN_LOG_TEST` не меняется: `bred4_test_dbg.log` рядом с exe,
     `wb`/без ротации; `BRED4_LOG_FILE` в тестовой сборке игнорируется.
2. **`BRED4_LOG_FILE` (только app-сборки, Unicode env):**
   - непустое значение — явный путь файла; backup `<path>.old`;
     принимается как есть (для скриптов — абсолютный), родительский
     каталог создаётся `win_file_dir_ensure`;
   - пустое/не задано — default; не помещается в буфер, невалиден или
     каталог/файл не открылся — файловый sink отключается (без молчаливой
     подмены на default), `OutputDebugStringW` продолжает работать;
   - путь и backup кэшируются при `win_log_init` (до установки
     `crash_filter`), каталог готовится там же; `ensure_file`/`rotate_file`
     используют кэш, а не повторно резолвят env/shell.
3. **Тихий Release на чистом выходе:**
   - `app_shutdown`: чистый `flo exit: 0 ...` пишется как `WIN_LOG_INFO`
     без принудительного подъёма уровня (Debug и `BRED4_LOG=info+` его
     видят, Release default/`off`/`error`/`warn` — нет). Утечка
     (`live_blocks > 0`) временно поднимает уровень до `WIN_LOG_ERROR`,
     пишет строку `- LEAK` с kinds и восстанавливает уровень; утечка и
     краш пишутся всегда (включая Release default);
   - `win_log_shutdown`: `=== bred4 exit ===` пишется только если файл уже
     открыт (`g_file != NULL`) или уровень >= `WIN_LOG_INFO`; иначе файл
     не открывается и закрывать нечего. `WIN_LOG_TEST`/Debug сохраняют
     прежние строки; `BRED4_LOG=off` глушит обычные записи, аварийные
     (краш/утечка) остаются.
4. **Тесты и политика:**
   - новый `tests/test_win_log_win32.c`: app-ветка `win_log.c` без
     `WIN_LOG_TEST` + `win_file_io.c` + `shell32`; CTest-сценарии через
     отдельные процессы/режимы:
     * `BRED4_LOG_FILE=<temp>\nested\logs\custom.log`, `BRED4_LOG=info` →
       создаётся цепочка, файл и строки, backup `<path>.old` при ротации
       (уменьшенный `WIN_LOG_MAX_BYTES` для теста);
     * `BRED4_LOG=off` + override → после init/log(INFO)/shutdown файла
       нет (проверка тихого Release-пути и отсутствия принудительного
       shutdown-лога);
     * Unicode-путь override;
     * default LocalAppData-путь в ctest не создаёт реальный профиль —
       проверка через VM/ручной прогон.
   - `tests/check_fs_policy.cmake`: `wrap_win_file_dir_ensure` дополнить
     `win_log.c` (вызов helper из `win_log.c` под `#ifndef WIN_LOG_TEST`).
   - существующие `WIN_LOG_TEST`-тесты не должны требовать
     `win_file_dir_ensure` (в них не линкуется `win_file_io.c`).
5. **Приёмочные скрипты и документация:**
   - `tools/accept_vm/guest/driver.ps1`: на весь драйвер выставлять
     `BRED4_LOG=info` и `BRED4_LOG_FILE=$Log` (с сохранением/восстановлением
     env в `finally`, учесть S3/S7-блоки); `Start-AppEx` наследует env;
     `log-flo` остаётся валидным;
   - `tools/accept_win7/guest/{cli_matrix,driver}.ps1`: в
     `ProcessStartInfo.EnvironmentVariables` добавить
     `BRED4_LOG_FILE=$logPath` рядом с `BRED4_LOG=info`; копирование
     `C:\testlab\apps\bred4_dbg.log` сохраняется;
   - `tools/accept_vm/run-acceptance.ps1` smoke и `tools/sim_session_end.ps1`
     — путь/сообщение о логе привести к AppData/override;
   - `AGENTS.md` (проверка `flo exit`), `docs/ARCHITECTURE.md`,
     `memo/facts-windows.md`, `memo/facts-common.md` (наш недавний факт о
     логах), `tools/accept_*/README.md` — обновить путь и правило
     Release/`BRED4_LOG_FILE` in place; запись в `memo/log-windows.md`.
6. **Документация `win_log.h`:**
   - явно описать default AppData, `BRED4_LOG_FILE`, `.old`, `WIN_LOG_TEST`
     (рядом с exe, env игнорируется), уровни и что clean exit в Release
     молчит, а leak/crash пишутся всегда.

## Verification

- Windows: `build.bat Debug`, `test.bat fast`, новый `test_win_log_win32`,
  `fs_policy`, `policy_selftest`, затем `gate.bat` (Debug ctest + perf).
- WSL не требуется для Win32-правки; проверить, что tty/mac не затронуты.
- VM-приёмка (в рамках `vm-ui-test`/`accept_vm`, с разрешением на запуск
  GUI): ReleaseStatic `S1,S5` с обновлёнными скриптами — лог по
  `BRED4_LOG_FILE`, `flo exit: 0`; отдельно чистый запуск без `BRED4_LOG`
  не создаёт `%LOCALAPPDATA%\Bred4\bred4_dbg.log`; запуск из read-only
  каталога exe (или с ACL без записи) с `BRED4_LOG_FILE`/default AppData
  пишет лог; с `BRED4_LOG=info` без override лог появляется в AppData.
- Проверить, что старый `bred4_dbg.log` рядом с exe больше не создаётся
  app-сборками (кроме тестовых `bred4_test_dbg.log`).
