# План этапа 5: policy-харденинг

Дата: 2026-12-13. Вход: `docs/notes/audit_2026-12-11.md` (раздел P3 «Policy-проверки
слепые зоны»), `docs/notes/handoff_audit_fixes_2026-12-12_mac.md` (пункт «Этап 5»),
`handoff/handoff-2026-12-12-234106.md`. Этап не зависит от живых GUI-приёмок этапа 4.
Ритм: план → независимый аудит плана (`docs/notes/audit_plan_stage5_policy_2026-12-13.md`,
поправки внесены) → реализация пакетами.

## S5A. `core_pure` — deny-by-default

**Сейчас** (`tests/check_core_pure.cmake`): ищет три подстроки
(`windows.h|winbase.h|intrin.h`); `<pthread.h>` в `src/core/lex/brd_lex_vm_blob.c:5-31`
(осознанный обход Apple clang) проходит, как и любой другой платформенный заголовок.

**Правка.**
- `cmake_minimum_required(VERSION 3.28)` (нужен `IN_LIST`).
- Разрешающий список angle-include: `stdint.h string.h stdlib.h stdbool.h stddef.h
  stdio.h stdatomic.h limits.h threads.h math.h inttypes.h errno.h ctype.h assert.h`.
  Все 218 файлов ядра проверены: других angle-include нет.
- Исключение по относительному пути `lex/brd_lex_vm_blob.c` — только он может включать
  `<pthread.h>`; путь через `file(RELATIVE_PATH ...)` (прямые слэши на Windows и mac).
- Regex angle-include якорить к началу строки: `(^|\n)[ \t]*#include[ \t]*<([^>]+)>`,
  чтобы комментарии/строки с `#include <...>` не давали ложных срабатываний.
- Quoted-include: резолв как в `check_core_layers.cmake:57-75` — (1) относительно
  каталога файла, (2) после снятия префикса `core/` относительно `src/core`,
  (3) уникальный basename-глоб. Именно так резолвятся 90 из 351 включений вида
  `core/lex/brd_lex.h` (компилятор видит их через `-I src`); простая проверка
  «относительно src/core» завалила бы дерево.
- Containment: после резолва `file(REAL_PATH)` результата обязан быть под
  `REAL_PATH(src/core)`; `../`, абсолютные пути и диск-префиксы отвергаются явно.
  Это закрывает обход `#include "../../../elsewhere.h"`.
- Неразрешимый quoted-include — нарушение. Убрать старый regex.

**Тесты (`policy_selftest`).** fake-ядро: `windows.h` → fail; чужой `<pthread.h>` →
fail; `lex/brd_lex_vm_blob.c` с `<pthread.h>` → pass; `core/ok.h` через префикс `core/` →
pass; `core/nope.h` → fail; `../outside.h` при существующем файле снаружи → fail;
plain allowed header → pass (страховка от сломанного regex).

## S5B. `core_layers` — неразрешимый include не должен молча пропускаться

**Сейчас** (`tests/check_core_layers.cmake:66-74`): если include не найден — `continue()`.

**Правка.** Неразрешённый `"..."`-include — `FATAL_ERROR` с файлом и include. Прототип
строгой проверки проходит реальное дерево (включая generated blobs и miniz).

**Тест.** `policy_selftest`: `core/nope.h` → fail с именем include; `core/foo.h` (файл
есть) → pass. Проверять подстроку сообщения, чтобы `no files found` не считался
ожидаемым провалом.

## S5C. Герметичность тестов: QPC/Sleep/буфер обмена

**Сейчас** (`tests/check_test_hermetic.cmake`): запрещены фокус/клавиатура/settings/
диалоги/Win32-clipboard/`system`/spawn; разрешены QPC и `Sleep(`. Четыре жёстких
`ASSERT_TRUE_MSG(ms < 100.0, …)` (`test_mru_win32.c:240,516,565`,
`test_recovery_win32.c:384`) в fast-гейте дают флейки.

**Правка.**
1. `tests/test_timing.h`: `static inline double test_now_ms(void)` — единственный
   wall-clock seam. **Не** включать `<windows.h>` (макросы `small`/`IN`/`OUT` ломают
   `test_brd_doc.c:2879-2888`, где объявлен `FloPool *small`). Windows-ветка берёт
   декларации QPC из `utest.h` (`utest_large_integer`, `utest_QueryPerformanceCounter`,
   `utest_QueryPerformanceFrequency`; `test_timing.h` включает `utest.h` — include guard
   делает порядок безопасным). POSIX-ветка — `<time.h>` + `clock_gettime(CLOCK_MONOTONIC)`.
   `static inline` обязателен: `test_brd_doc.c` включает заголовок, но не использует
   функцию — иначе `-Wunused-function`/C4505 под `-Werror`/`/WX`.
2. Прямые QPC в `test_*.c` переводятся на `test_now_ms()`: `test_mru_win32.c` (9),
   `test_recovery_win32.c` (3), `test_print_win32.c` (3), `test_edit_win32.c` (6),
   `test_render_win32.c` (29). В `test_edit`/`test_render` `test_timing.h` уже включён;
   остальным добавить. `test_brd_doc.c` использует `clock()` — оставить: его strict
   perf-вход меряет CPU-время, герметичность не нарушена.
3. Четыре жёстких 100 мс-проверки — **не** в `TIMING_ASSERT`: для `test_mru`/
   `test_recovery` нет strict-входа, проверка навсегда стала бы предупреждением. Вместо
   этого ослабить бюджет до 2000 мс (`ASSERT_TRUE_MSG(ms < 2000.0, …)`): сетевой
   probe/claim-скан — секунды, сигнал сохраняется, флейк исчезает; сообщения остаются.
4. `forbidden` дополнить: `QueryPerformanceCounter`, `QueryPerformanceFrequency`,
   `Sleep\\(` (экранирование обязательно — список проверяется через `MATCHES`),
   `OleGetClipboard`, `GetClipboardSequenceNumber`, `EmptyClipboard`,
   `IsClipboardFormatAvailable`. Исключения по относительному пути: `utest.h`,
   `ubench.h`, `test_timing.h` (владельцы QPC), файлы с префиксом `bench_`/`probe_`
   (инструменты, не ctest), `test_edit_replay_data.c` (данные).
5. Сканирование — `GLOB_RECURSE` по `tests/**/*.c|*.h|*.swift`; исключения — по
   относительному пути, не по basename (иначе тест в подкаталоге выпадает из политики).

**Тесты.** `policy_selftest`: fake `tests/bad_test.c` с `QueryPerformanceCounter(`,
`Sleep(` (не `SleepEx(`), `EmptyClipboard(` → fail; fake с `test_now_ms()` → pass;
fake `tests/bench_x.c` с QPC → pass (исключение).

## S5D. FS-policy: владельцы по путям и новые токены

**Сейчас** (`check_fs_policy.cmake`, `_mac`, `_tty`): владельцы матчатся по basename;
файл в подкаталоге выпадает. Win-список не покрывает `CopyFileW/MoveFileW/_wfopen` и др.
Win/mac скрипты молча проходят при пустом glob.

**Правка.**
- Все три скрипта: `file(RELATIVE_PATH rel "<platform_dir>" "<src>")`, сверка с путями.
  Win FS-владельцы: `win_file_io.c`, `win_recovery.c`, `win_recovery_spawn.c`,
  `win_state_file.c`, `win_log.c`, `win_dlg_open.c`, `win_dlg_save.c`,
  `d2d_com/win_d2d_wrap.cpp`. **Отдельный** список `win_path_canonical`:
  `win_file_io.c`, `win_main.c`, `win_recovery.c`, `win_session.c` (не совпадает с
  FS-списком; `win_main.c:518`, `win_session.c:296` вызывают canonical и не являются
  FS-владельцами). Mac: `io/DocLoader.swift` (read); `app/MacSession.swift`,
  `io/FileWriter.swift` (write); `app/AppController.swift` (panels);
  `app/MruStore.swift`, `app/SettingsStore.swift`, `io/RecoveryStore.swift` (state);
  `io/FileState.swift`, `io/FileWriter.swift` (stat). TTY: `tty_file_io.c`.
- Win-токены дополнить (сейчас в `src` нулевые вхождения — prospective):
  `CopyFileW(`, `CopyFileExW(`, `MoveFileW(`, `MoveFileWithProgressW(`, `_wfopen(`,
  `_wfreopen(`, `_wstat(`, `_wstat64(`, `_wmkdir(`, `_wrmdir(`, `_wopen(`,
  `GetTempPathW(`, `GetTempPath2W(`, `GetTempFileNameW(`, `RemoveDirectoryW(`,
  `SetFileAttributesW(`, `SetCurrentDirectoryW(`, `GetCurrentDirectoryW(`,
  `CreateFile2(`, `CopyFile2(`, `FindFirstFileExW(`, `GetFileAttributesExW(`,
  `GetShortPathNameW(`, `GetFileSize(`, `SetFilePointer(`, `SetEndOfFile(`.
  ANSI-варианты (`CreateFileA` и т. п.) остаются документированной дырой deny-list.
- TTY: добавить `readlink(`, `access(`, `fstatat(`, `realpath(`; `open(` уже ловит
  `__open(`/`fopen(` по подстроке.
- Mac: добавить `Darwin.open(`, `Darwin.unlink(`, `realpath(` (покрывают POSIX-путь
  `io/RecoveryStore.swift:536,572`); `open(`/`remove(` не добавлять — совпадут с
  Swift-функциями `open(path:)`/`remove(path:)`.
- Non-empty guard: пустой glob — `FATAL_ERROR` во всех трёх скриптах.
- Opportunistic: `check_print_gdi_policy.cmake` — `GLOB_RECURSE` для GDI-файлов.

**Тесты (`policy_selftest`).** `src/platform/win32/sub/evil.c` с `CopyFileW(` → fail;
`win_file_io.c` → pass; `sub/win_file_io.c` → fail; canonical: `win_main.c` → pass,
`sub/win_session.c` → fail; mac: `io/FileWriter.swift` → pass, `app/FileWriter.swift` →
fail; tty: `tty_app.c` с `readlink(` → fail, `tty_file_io.c` → pass.

## S5E. Skip-политика Debug-гейта

**Сейчас:** `gate.bat:8` гоняет Debug-ctest без JUnit; `SKIP_RETURN_CODE 77` у
`test_print_win32`, `test_print_gdi_win32`, `test_file_io_win32` даёт зелёный гейт при
пропуске. `check_ctest_skips.cmake` применяется только к Release/ReleaseStatic.

**Правка.**
- `gate.bat`: Debug-прогон с `--output-junit build\ctest-junit.xml` +
  `check_ctest_skips.cmake`; Release — как сейчас (`build\Release\ctest-junit.xml`).
- `test.bat`: JUnit + проверка скипов для `full` во всех конфигурациях; пути
  `build\ctest-junit.xml`, `build\Release\...`, `build\ReleaseStatic\...`,
  `build\DebugAsan\...` (разные файлы; check читает сразу после своего ctest,
  `--no-tests=error` исключает чтение устаревшего).
- `check_ctest_skips.cmake`: сообщение «release gate» → «ctest gate» (файл теперь общий).
- Все три skip-capable теста могут пропуститься в Debug: нет D2D/D3D11
  (`test_print_win32`), нет D2D-кросс-проверки (`test_print_gdi_win32`), том без ADS/
  hard links (`test_file_io_win32`). Debug-гейт на такой машине красный по дизайну;
  `test.bat fast` остаётся мягким циклом (без JUnit-проверки) — осознанная дыра,
  фиксируется в memo.
- Windows-only правка; mac не проверяет.

## Policy self-tests

`tests/check_policy_selftest.cmake`, ctest `policy_selftest` (`fast;policy`):
- fake-корни `file(REMOVE_RECURSE)` + `file(WRITE)` в
  `${CMAKE_CURRENT_BINARY_DIR}/policy_selftest/<case>/`, абсолютные пути;
- `execute_process` для каждой политики/кейса, проверка rc **и** подстроки сообщения
  (чтобы «BRED4_SOURCE_DIR is not set»/«no files found»/regex-error не считались
  ожидаемым провалом);
- кейсы S5A/S5B/S5C/S5D из разделов выше;
- `check_ctest_skips.cmake`: синтетический JUnit `skipped="0"` → 0; `skipped="1"` +
  `status="notrun"` → fail с именем теста; нет атрибута `skipped` → fail;
- в конце — один `FATAL_ERROR` со списком проваленных кейсов.

## Гейты

- Mac: `./build.sh Debug` + `ctest --test-dir build -LE perf` (75 + `policy_selftest`),
  `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf`.
- Windows: `test.bat win32`, `test.bat fast`, `test.bat full` Debug/Release/Asan,
  `gate.bat`; `policy_selftest` на Windows (проверка `file(RELATIVE_PATH)` и CRLF);
  `test_mru/recovery/print/edit/render` под `/W4 /WX`; D2D-less VM — ожидаемый красный
  Debug-гейт с именем пропущенного теста.
- Документация: `docs/ARCHITECTURE.md` (policy 11, счётчики тестов, JUnit в обоих
  гейтах), заголовочные комментарии policy-скриптов; `memo/facts-windows.md` — после
  Windows-прогона.
- Перед push — `git pull --rebase`.

## Риски

- S5C трогает пять win32-тестов, не компилируемых на mac; риск compile-time, проверка —
  Windows `/W4 /WX`, в первую очередь `test_brd_doc` (заголовок без `windows.h`).
- S5A containment через `REAL_PATH` требует существующих файлов; fake-кейсы selftest
  должны создавать файл снаружи, иначе кейс `../outside.h` вырождается.
- S5E делает Debug-гейт красным на машинах без D2D/ADS — целевое поведение.
- Остаточные дыры deny-list: ANSI-варианты Win32, `_wstat64`-родня, tty `fchmod`,
  mac `Darwin.*` вне добавленных токенов; герметичность сканирует `tests/` рекурсивно,
  но policy-скрипты — только свои деревья.
