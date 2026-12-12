# Аудит плана этапа 5 (policy) — 2026-12-13

Независимый проход по `docs/notes/plan_stage5_policy_2026-12-13.md` против кода и
CMake-механики (read-only, с прототипами скриптов). Вердикт: **approve-with-changes** —
план совпадает с шестью пунктами P3 аудита 2026-12-11, но S5A в исходной формулировке
завалил бы 90 реальных include, S5C содержал build-breaker в `test_timing.h` и терял
четыре тайминговых сигнала, S5D путал список canonical-владельцев. Поправки внесены в
план; ниже — подтверждённое и исправленное.

## Подтверждено

- **S5A allowlist полон.** Все angle-include в `src/core` (218 файлов) — ровно 14
  заголовков из списка плюс один `<pthread.h>`. Нет `# include`, табов, `#if 0`,
  include в комментариях/строках; generated blobs и miniz используют только разрешённое.
- **pthread-исключение:** единственное вхождение — `src/core/lex/brd_lex_vm_blob.c:8`
  под `#if defined(__STDC_NO_THREADS__)` (`:5-31`); `<threads.h>` в `#else`. Диапазон в
  первой редакции плана (`5-14`) устарел.
- **Quoted-include:** 351 вхождение; 261 резолвится от каталога файла, 90 — только через
  `core/`-префикс и `-I src`; 0 неразрешённых, 0 неоднозначных. Строгий
  `check_core_layers` проходит дерево.
- **S5B:** неразрешённый include сейчас `continue()`; strict-версия проходит реальное
  дерево и падает на `core/nope.h`.
- **S5C:** жёстких тайминговых assert ровно четыре (`test_mru_win32.c:240,516,565`,
  `test_recovery_win32.c:384`); QPC — пять test-файлов / 50 вхождений
  (`test_render` 29, `test_mru` 9, `test_edit` 6, `test_print` 3, `test_recovery` 3).
  `Sleep(`/`OleGetClipboard`/`GetClipboardSequenceNumber` в тестах отсутствуют;
  `bench_*`/`probe_*` не ctest. `TIMING_ASSERT` строг только в четырёх perf-входах;
  для mru/recovery strict-входа нет.
- **S5D:** все 17 owner-путей существуют и совпадают с фактическим использованием;
  win-токены из плана имеют нулевые вхождения в `src`; path-прототипы всех трёх
  скриптов проходят дерево. `win_path_canonical` — отдельный список
  (`win_file_io.c`, `win_main.c`, `win_recovery.c`, `win_session.c`), не FS-список.
- **S5E:** skip-capable тесты — три (`test_print_win32`, `test_print_gdi_win32`,
  `test_file_io_win32`); JUnit-формат ctest 4.5.0 (`skipped`, `status="notrun"`)
  разбирается текущим regex; `--no-tests=error` исключает чтение устаревшего JUnit.
- **Selftest-механика:** в `cmake -P` `CMAKE_CURRENT_BINARY_DIR` = CWD, `file(WRITE)`
  создаёт каталоги, `execute_process(RESULT_VARIABLE)` числовой, слэши прямые.

## Поправки (внесены в план)

1. **S5A резолв quoted-include.** «Резолвится внутри src/core» — неверно: 90 include
   вида `core/lex/brd_lex.h` находятся только через `-I src`. Алгоритм как в
   `check_core_layers.cmake:57-75`: каталог файла → снять `core/` и проверить
   `src/core` → уникальный basename. Иначе `core_pure` падает сразу.
2. **S5A containment.** `EXISTS "${dir}/${inc}"` принимает `#include "../../../x.h"`,
   если файл существует; то же у `core_layers`. Нужен `file(REAL_PATH)` + проверка
   «под `REAL_PATH(src/core)`», плюс явный запрет `../`, абсолютных и диск-путей.
   Regex angle-include якорить к началу строки, иначе комментарий
   `/* do not #include <windows.h> */` даёт ложное срабатывание.
3. **S5A `cmake_minimum_required`.** В скрипте его нет; при `IN_LIST` добавить 3.28,
   как в соседних policy-скриптах.
4. **S5C `test_now_ms`.** Обычный `static` ломает сборку: `test_brd_doc.c` включает
   `test_timing.h`, но функцию не использует → `-Wunused-function`/C4505 под
   `-Werror`/`/WX`. Только `static inline`. `<windows.h>` в заголовок не тянуть:
   макросы `small`/`IN`/`OUT` ломают `FloPool *small` в `test_brd_doc.c:2879-2888`.
   QPC-декларации взять из `utest.h` (`utest_large_integer`,
   `utest_QueryPerformanceCounter/Frequency`), `test_timing.h` включает `utest.h`;
   POSIX-ветка — `<time.h>` + `clock_gettime`.
5. **S5C четыре 100 мс-проверки.** Перевод в `TIMING_ASSERT` без strict-входа
   превращает их в вечные предупреждения. Взят вариант аудита: оставить жёсткий assert
   с бюджетом 2000 мс (сетевой probe/claim-скан — секунды), сообщения сохранить.
6. **S5C токены.** `"Sleep("` — невалидный CMake-regex, нужно `Sleep\\(`. Список
   clipboard дополнить `EmptyClipboard`, `IsClipboardFormatAvailable`. `OleGetClipboard`/
   `GetClipboardSequenceNumber` — prospective (в дереве нет). `clock()` не токенизировать:
   `time(` ложно совпадёт с `creation_time(`; `test_brd_doc` меряет CPU-время под
   strict-входом.
7. **S5C рекурсия.** `check_test_hermetic.cmake` глобит только `tests/*.c|h`; тест в
   подкаталоге выпадает. Перейти на `GLOB_RECURSE` + относительные пути для сканирования
   и исключений (`utest.h`, `ubench.h`, `test_timing.h`, `bench_*`/`probe_*`,
   `test_edit_replay_data.c`).
8. **S5D canonical.** Переиспользование FS-списка завалит `win_main.c`/`win_session.c`;
   нужен отдельный path-список canonical (см. выше).
9. **S5D токены.** Подтверждены пары без substring-коллизий (`MoveFileW(` vs
   `MoveFileWithProgressW(`, `GetFileAttributesW(` vs `...ExW(`, `_wfopen(` vs
   `_wfreopen(`); добавлены `_wopen(`, `_wstat64(`, `CopyFile2(`, `GetTempPath2W(`,
   `GetFileSize(`, `SetFilePointer(`, `SetEndOfFile(`. ANSI-варианты остаются
   документированной дырой deny-list.
10. **S5D mac.** «Swift-путь широкий» неверно для POSIX: `io/RecoveryStore.swift:536`
    использует `Darwin.open(`, `:572` `realpath(`. Добавлены `Darwin.open(`,
    `Darwin.unlink(`, `realpath(`; `open(`/`remove(` не добавлять — совпадут с
    Swift-функциями `open(path:)`/`remove(path:)`.
11. **S5D tty.** `readlink(` (`tty_file_io.c:139`) не покрыт; добавлены `readlink(`,
    `access(`, `fstatat(`, `realpath(`. `dup2` в exec-файлах — fd-level, вне политики.
12. **S5D non-empty guard.** `check_fs_policy.cmake` и `_mac` молча проходят при пустом
    glob; добавить `FATAL_ERROR` (и в `_tty`), иначе fake-корень selftest даёт зелёный
    вакуумный прогон.
13. **S5E формулировки/риски.** Пропуск возможен у всех трёх skip-capable тестов
    (D2D/D3D11, D2D-кросс-проверка, том без ADS/hard links), а не только D2D.
    Сообщение `check_ctest_skips.cmake` — «release gate» → «ctest gate». JUnit-файлы
    per-config (`build\`, `build\Release\`, `build\ReleaseStatic\`, `build\DebugAsan\`).
    `test.bat fast` остаётся без JUnit-проверки — осознанная мягкая петля.
14. **S5E документация.** Обновить `docs/ARCHITECTURE.md` (policy 11, счётчики,
    JUnit в обоих гейтах) и заголовки policy-скриптов; `memo/facts-windows.md` — после
    Windows-прогона.
15. **Selftest.** Нужны кейсы: prefix-`core/` pass, `../outside.h` fail, `core/nope.h`
    fail с текстом, canonical pass/fail, mac owner path pass/fail, tty `readlink`,
    JUnit-парсер (0/1/нет атрибута). Проверять rc **и** подстроку сообщения; чистить
    fake-корень; один ctest, аккумулирующий провалы.
16. **Opportunistic:** `check_print_gdi_policy.cmake` — `GLOB_RECURSE` (top-level glob
    теряет backend в подкаталоге). `check_winrt_imports`/`check_generated_tables` вне
    шести пунктов аудита — не трогаем.

## Тесты

- Кейсы S5A/S5B/S5C/S5D/S5E из плана — по одному fake-кейсу на правило, плюс
  положительные контроли (иначе `FATAL_ERROR "no files found"` неотличим от нарушения).
- Windows-only: пять QPC-файлов, `gate.bat`/`test.bat`, `test_now_ms`; обязательна
  сборка `test_brd_doc`, `test_mru_win32`, `test_recovery_win32`, `test_print_win32`,
  `test_edit_win32`, `test_render_win32` под `/W4 /WX`; прогоны `test.bat win32/fast/full`
  и `gate.bat`; `policy_selftest` на Windows (RELATIVE_PATH/CRLF).
- Mac: полный Debug + DebugAsan, policy_selftest.

## Риски

- S5C — compile-time риск в пяти win32-тестах и в `test_timing.h`; mac-гейт ловит
  только `test_brd_doc`, остальное — Windows.
- S5E делает Debug-гейт красным на D2D-less/ADS-less машинах — по дизайну.
- Остаточные дыры deny-list (ANSI Win32, `_wstat64`-родня, tty `fchmod`, mac
  `Darwin.*`) документируются, но не закрываются в этом этапе.
