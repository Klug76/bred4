# План: Win32 — Release-гейт, GDI `--out`, печатные статусы, `$schema` (этап 4 аудита)

Дата: 2026-12-09. Источник: `docs/notes/handoff_audit_fixes_2026-12-09.md`
(этап 4), аудит проекта 09.12 и аудит этого плана
(`docs/notes/audit_plan_win32_audit_fixes_2026-12-09.md`).
Ритм: план → аудит плана → реализация → гейты → живая приёмка с
разрешения автора. Этап 2 (snapshot v2) закрыт; на этой машине Debug-гейт
дал 69 non-perf + 4 perf (гейт mac-машины этапа 2 — 71/71).

Редакция 2: учтены находки аудита — обход UNC через `//`, невидимость
`UTEST_SKIP` для Release-гейта, гонка тоста из `Completed`, устаревший
pending-счётчик, TOCTOU имени temp, двойной тост, слабые тесты schema.

## 1. Цель и границы

Закрыть четыре пункта этапа 4 аудита:

1. Release-гейт: полный Win32-набор, `--no-tests=error`, skipped не
   считаются успехом.
2. GDI `--out`: не отдавать пользовательский путь в
   `StartDocW/DOCINFO.lpszOutput`; писать sibling temp и коммитить
   rename'ом.
3. Печать: проверять `win_print_show`, тост на ошибки старта,
   `Completed(Failed/Abandoned)`, pending-повтор `SetJobPageCount`.
4. `$schema`: bounded read ≤ 1 МиБ до аллокации, отказ UNC/сетевых
   путей.

Срез: `src/platform/win32` (`win_print_gdi.c`, `win_print_gdi_window.c`,
`win_print.cpp`, `win_print.c/.h`, `win_main.c`, `win_session.c`,
`win_file_io.c/.h`), `gate.bat`, `test.bat`, новый
`tests/check_ctest_skips.cmake`, тесты Win32. Ядро, mac и формат
recovery не меняются.

Не входит: выбор backend'а печати, Release-сборка без явного указания
автора, физический принтер Q10 и ручная приёмка печати (открытые
пункты), ассетные skip'ы render/edit (этап 3), этапы 5–6.

## 2. Решения

### 2.1 Release-гейт

1. **`--no-tests=error`** добавляется в оба блокирующих прогона
   `gate.bat` (Debug и Release, `-LE perf`). Сейчас флаг есть только в
   `test.bat`; при нуле совпадений ctest молча проходит.
2. **Skipped на Release — провал.** Release-прогон пишет
   `--output-junit "%ROOT%build\Release\ctest-junit.xml"`
   (`%ROOT%` обязателен: `gate.bat` не меняет cwd), затем
   `"%ROOT%...\cmake.exe" -DBRED4_CTEST_JUNIT=... -P
   "%ROOT%tests\check_ctest_skips.cmake"` (cmake уже в PATH скрипта).
   Скрипт требует атрибут `skipped="N"` у `<testsuite>` и падает при
   `N != 0`, перечисляя `status="notrun"` кейсы. Формат проверен на
   CMake 4.3: `<testcase ... status="notrun"><skipped .../></testcase>`
   и `skipped="1"` в шапке; `ctest -L no_such --no-tests=error`
   возвращает 8.
3. **Внутренние `UTEST_SKIP` должны быть видны ctest.** `utest_main`
   возвращает только число failed (`tests/utest.h`), поэтому
   `test_file_io_win32` (ADS/hard links) сейчас рапортует Passed, и
   JUnit-проверка его не увидит. Без правки vendored `utest.h`:
   - `test_file_io_win32.c`: `static bool g_skip;` выставляется перед
     двумя `UTEST_SKIP`; `main` возвращает 77 при `rc == 0 && g_skip`
     (шаблон `test_print_win32`);
   - `test_print_gdi_win32.c`: D2D-cross-check (`Page.cross_check_d2d`,
     сейчас печатает «skipped» и возвращает 0) переводится на тот же
     флаг;
   - CMake: `SKIP_RETURN_CODE 77` добавляется обоим таргетам.
   В Debug ctest покажет Skipped (проход), в Release JUnit-проверка
   сделает его провалом. Ассетные skip'ы render/edit не трогаем — это
   этап 3.
4. **`test.bat full Release`** получает ту же JUnit+skip-проверку для
   `Release`/`ReleaseStatic` (handoff называет этот путь); остальные
   режимы и Debug не меняются. `gate.bat` остаётся авторитетным
   гейтом.
5. Скрипт проверяется синтетическим XML (`skipped="0"` — pass,
   `"1"` — fail, нет атрибута — fail) и реальным `gate.bat release` —
   только по явному указанию автора.

### 2.2 GDI `--out`: temp + rename

6. **WinRT direct уже атомарен**: `win_print_winrt_direct_impl` держит
   байты в IStream и пишет через `win_file_write_atomic`. Не трогаем;
   GUI GDI тоже не трогаем (`PD_HIDEPRINTTOFILE`, `output == NULL`).
7. **GDI direct**: `win_print_gdi_direct` передаёт в job не
   пользовательский `out_path`, а sibling temp
   `<out>.<pid>.<tick>.<n>.tmp`. Новый `win_file_temp_reserve` резервирует
   имя через `CreateFileW(CREATE_NEW)` (цикл до 16 попыток, как
   `win_file_write_atomic`), закрывает пустой файл и возвращает имя.
   `StartDocW` его перезаписывает — проверено пробой: `lpszOutput`
   поверх существующего файла успешно стартует и заменяет старые байты
   (PDF 73946 байт вместо sentinel). TOCTOU закрыт: имя занято нами до
   старта job, чужой файл не затрагивается.
8. После job: `win_file_stat(tmp)` должен дать `exists && size > 0`;
   затем `win_file_temp_commit(tmp, out_path)`. Цель есть —
   `ReplaceFileW(..., REPLACEFILE_IGNORE_MERGE_ERRORS)` (как в
   `write_atomic`), при её отказе — `MoveFileExW(REPLACE_EXISTING |
   WRITE_THROUGH)`; цели нет — сразу `MoveFileExW`. Любая ошибка
   job/stat — `win_file_temp_discard(tmp)` **без второго тоста**
   (`direct_on_dc` уже показал «Printing failed»); ошибка commit —
   discard + один тост.
9. Новые хелперы (объявления в `win_file_io.h`, реализация в
   `win_file_io.c`): `win_file_temp_reserve`, `win_file_temp_commit`,
   `win_file_temp_discard`. Прямых `CreateFileW/MoveFileExW/
   DeleteFileW` в `win_print_gdi*.c` нет — `check_fs_policy` остаётся
   зелёным без исключений.
10. **Ограничения:** swap заменяет файловый объект, т.е. у
    существующей цели не сохраняются hard links/reparse point (в
    отличие от save); для выходного артефакта печати принимается,
    фиксируется в комментарии. Fallback на прямой `StartDocW` поверх
    пользователя не делаем.

### 2.3 Печатные статусы

11. **`win_print_gdi_show`**: тост на стартовые отказы, кроме `busy`
    (окно уже поднято): `CoInitializeEx`, `calloc`/палитра,
    `measure_default`/painter/job_name, `CreateDialogParamW`. Заодно
    исправить утечку: отказ палитры сейчас делает `free(s)` без
    `CoUninitialize` — вызывать `session_free(s)`. Существующие тосты
    (`Print layout failed.`, `Nothing to print.`) остаются.
12. **`win_print_winrt_show_impl`**: тост на реальные отказы старта:
    font, `register_ctl_class`, `new box`, `CreateWindowExW`, source,
    `GetForWindow`, `add_PrintTaskRequested`, `show_handler`,
    `ShowPrintUIForWindowAsync`, `put_Completed`, а также отказы
    `on_print_task_requested` (CreatePrintTask/options/details) и
    catch-блок `win_print_winrt_show` (bad_alloc/exception). `unavailable`
    и `busy` — только лог (пункт меню серый; busy поднимает flyout).
13. **`print_flow`** (`win_main.c`) проверяет результат
    `win_print_show`: при `false` — `win_log(WIN_LOG_WARN, ...)`;
    пользовательский тост даёт backend, дублей нет.
14. **`Completed`**: `Failed` → тост «Printing failed (see
    bred4_dbg.log).» через `post_ui` перед `teardown_async`, но только
    при `!closed && !cancel` (UI-ветка `post_ui` сама не проверяет —
    проверка в обработчике). `Abandoned`/`Canceled` → лог (отмена
    пользователем или смена документа, у смены документа свой тост);
    `Submitted` → `submitted = true` как сейчас. Асинхронный отказ
    `ShowUI` (`status != Completed || !shown`) — лог, не тост:
    закрытие flyout неотличимо от сбоя.
15. **Pending `SetJobPageCount`** без хранения устаревшего счётчика:
    `std::atomic<bool> preview_count_pending` в `PrintJobContext`.
    `Paginate` при неуспешном `try_lock` ставит флаг; при успехе
    применяет счётчик `entry` и сбрасывает флаг. `print_session_tick`
    (рядом с `preview_invalidate_pending`) при флаге берёт
    `copy_preview_target` + `std::atomic_load(&ctx->current)` и
    применяет `brd_print_page_count(current->layout)`, затем сбрасывает;
    нет preview/current — тоже сбрасывает. Teardown сбрасывает. UI не
    блокируется (`try_lock`), устаревший count невозможен: читается
    текущий layout.

### 2.4 `$schema`

16. **Bounded read.** Новый
    `win_file_read_bytes_capped(path, max_len, ...)` в
    `win_file_io.c`: открывает файл, проверяет
    `GetFileSizeEx <= max_len` **до** `malloc`, иначе
    `ERROR_FILE_TOO_LARGE` и `*out = NULL`; чтение/stat/ошибки — как у
    `win_file_read_bytes`, который становится обёрткой с
    `BRD_MAX_FILE_SIZE`. Роста файла после size-check нет: `ReadFile`
    читает ровно проверенный размер.
17. **До чтения — локальность и allowlist.** В `schema_key_for` после
    `schema_local_path`: `win_path_lexical(full, norm)` (нормализует
    `/` в `\`; `false` — отказ), затем
    `win_path_media_store_allowed(norm)` (allowlist `FIXED`/`RAMDISK`);
    иначе ключ не регистрируется, лог. Это закрывает и `\\srv\...`, и
    `//srv/...` (сейчас `win_path_media_class` видит только `\\`, а
    `GetFullPathNameW`/`CreateFileW` понимают `//` как UNC). Сам
    `win_path_media_class` дополнительно учит `//` → `REMOTE` (защита
    для всех вызывающих). Контракт в `win_file_io.h` («callers use this
    only when a file has just been opened or saved») обновляется: класс
    допустим и для pre-open policy-решения по лексическому абсолютному
    пути.
18. Затем capped read с `SCHEMA_LOCAL_MAX` (1 МиБ); пост-проверка
    `blen <= SCHEMA_LOCAL_MAX` остаётся защитой. Документный `head` уже
    ограничен `BRD_LANG_HEAD_BYTES`.

## 3. Файлы

- `src/platform/win32/win_file_io.{c,h}`: `win_file_temp_reserve/commit/
  discard`, `win_file_read_bytes_capped`; `win_file_read_bytes` —
  обёртка; `//` в `win_path_media_class`; контракт media class.
- `src/platform/win32/win_print_gdi.c`: temp-target в
  `win_print_gdi_direct`, stat+commit/discard, один тост на отказ.
- `src/platform/win32/win_print_gdi_window.c`: тосты старта, фикс
  утечки `CoUninitialize` на отказе палитры.
- `src/platform/win32/win_print.cpp`: тосты старта WinRT (включая
  `on_print_task_requested`/catch), `Completed` Failed с гейтом
  `closed/cancel`, pending `preview_count_pending`.
- `src/platform/win32/win_main.c`: проверка `win_print_show`.
- `src/platform/win32/win_session.c`: lexical+allowlist и capped read в
  `schema_key_for`.
- `gate.bat`, `test.bat`: `--no-tests=error`, JUnit и skip-check.
- `tests/check_ctest_skips.cmake`: новый гейт-скрипт.
- `tests/test_file_io_win32.c`, `tests/test_session_win32.c`,
  `tests/test_mru_win32.c`, `tests/test_print_gdi_win32.c`,
  `CMakeLists.txt`: тесты и `SKIP_RETURN_CODE`.

## 4. Тесты

- **`test_file_io_win32` +3**: temp-цикл (path резервирует файл, commit
  в новую цель/поверх существующей, discard, отсутствующий discard —
  no-op); capped read (9 байт с cap 8 → `false`,
  `ERROR_FILE_TOO_LARGE`, `*out == NULL`; cap 9 → те же байты;
  `win_file_read_bytes` не изменился); skip-флаг возвращает 77.
- **`test_session_win32` +2**: `$schema` на файл > 1 МиБ не даёт
  локальной схемы; `$schema` с UNC (`\\` и `//`) не даёт локальной
  схемы. Это поведенческие проверки; отсутствие чтения доказывается
  unit-тестом классификатора (ниже) и порядком «классифицируй → вернись
  до read» в коде.
- **`test_mru_win32` +1**: `win_path_media_class`/`media_store_allowed`
  для `//srv/share/x` — `REMOTE`/false (герметично, без I/O); `\\` уже
  покрыт.
- **`test_print_gdi_win32`**: D2D-cross-check → skip-флаг + 77;
  end-to-end GDI `--out` требует реального printer DC и покрывается
  живой приёмкой (CLI headless Print to PDF), а не ctest; glue
  (temp → StartDocW → stat → commit) остаётся непокрытым unit-тестом —
  осознанный пробел, компенсируется helper-тестами и приёмкой.
- **`tests/check_ctest_skips.cmake`**: синтетические XML (0/1/нет
  атрибута); в ctest не регистрируется (gate-only).
- `test_hermetic`, `fs_policy*`, `check_print_gdi_policy`, `core_layers`
  — без новых исключений; тесты не читают настройки/реестр/сеть.

## 5. Гейты

1. `build.bat Debug`, затем `gate.bat` (69 non-perf + perf),
   `test_hermetic`, `fs_policy`, `check_print_gdi_policy`,
   `core_layers`.
2. `build.bat DebugAsan`, затем `test.bat full Asan` (известен флейк
   `sample_minified_h_scroll_frames` — повтор).
3. Release — только по явному указанию автора: `gate.bat release`,
   JUnit skip-check, `/WX` на агрегате; ReleaseStatic — по указанию.
4. **Живая приёмка (с разрешения автора, AskUserQuestion):**
   - CLI headless GDI: `BRED4_PRINT_BACKEND=gdi bred4.exe --print
     --printer "Microsoft Print to PDF" --out <temp>.pdf`; файл
     валиден, рядом не осталось `*.tmp`, в логе нет `was not written`,
     старый файл по тому же пути заменён;
   - WinRT flyout: печать и отмена; `Completed` в логе; Failed-тост —
     при воспроизводимом сбое (иначе только лог);
   - физический Q10 — открытый пункт, не блокирует этап.

## 6. Риски

- **Skip-проверка на Release** падает на машине без D3D/ADS — это
  намеренно; Release-гейт требует полного стека, фиксируется в
  комментарии `gate.bat`. `test_file_io_win32`/`test_print_gdi_win32`
  теперь возвращают 77 только при skip-флаге, поэтому Debug не
  ломается.
- **Тост из `Completed`**: только `post_ui`, гейт `!closed && !cancel`;
  иначе после teardown по смене документа был бы ложный тост.
- **`GetDriveTypeW`** для буквы mapped drive читает mount manager, не
  сеть; вызывается только по пользовательскому `$schema`, не в
  горячем пути.
- **`win_file_temp_commit`** не сохраняет hard links/reparse у цели —
  документированное ограничение; на сетевой шаре после отказа
  `ReplaceFileW` пробуется `MoveFileExW`.
- **JUnit XML** зависит от CMake 4.3 (проект пинует); скрипт падает,
  если атрибута нет, а не молча проходит.
- **GDI direct** не покрыт end-to-end в ctest (нет printer DC в
  тестах) — приёмка обязательна.

## 7. Приёмка

ctest/full и DebugAsan зелёные; политики без исключений; CLI GDI
`--out` не оставляет temp и пишет файл; Release-гейт (по указанию)
проходит с нулём skipped; логи `bred4_dbg.log` содержат новые строки
ошибок/коммита; факты и лог Windows обновлены.
