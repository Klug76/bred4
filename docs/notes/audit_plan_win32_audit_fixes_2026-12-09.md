# Аудит плана: Win32 — Release-гейт, GDI `--out`, печатные статусы, `$schema`

Дата: 2026-12-09. Аудит плана
`docs/notes/plan_win32_audit_fixes_2026-12-09.md` (редакция 1) против
кода HEAD `15c6ea6`. Read-only: код и тесты не менялись, все замечания —
к плану. Дополнительно выполнена проба `StartDocW` в `%TEMP%` (вне
репозитория).

## Вердикт

Редакция 1 не реализуема без правок: шесть находок, из них три
блокера. Проверяемая часть состоятельна — JUnit-формат, скип-механика
ctest, цепочка `--out`, политики FS/GDI и `win_path_media_class`
подтверждены. После учёта находок (редакция 2) срез реализуем.

## Блокеры

1. **Обход UNC через `//`.** `schema_local_path` считает абсолютным и
   `//server/share` (`src/platform/win32/win_session.c:116-122`), а
   `win_path_media_class` распознаёт UNC только по `\\`
   (`src/platform/win32/win_file_io.c:661`) и возвращает `OTHER` для
   `//server/share`; `CreateFileW` затем трактует путь как UNC. План
   редакции 1 («UNC отсекается лексически») ложен. Исправление:
   нормализовать через `win_path_lexical` (заменяет `/` на `\`) и
   использовать allowlist `FIXED/RAMDISK`; сам классификатор научить
   `//` → `REMOTE`. Оба варианта слэшей — в тесты.

2. **`UTEST_SKIP` невидим для Release-гейта.** `UTEST_SKIP`
   возвращается из кейса (`tests/test_file_io_win32.c:242,262`), а
   `utest_main` возвращает только `failed` (`tests/utest.h:902-907,
   1981`); у `test_file_io_win32` нет `SKIP_RETURN_CODE`
   (`CMakeLists.txt:1297-1298`). CTest рапортует Passed, JUnit-проверка
   skip не увидит. Исправление: флаг в тесте + возврат 77 из `main`
   (шаблон `test_print_win32`) + `SKIP_RETURN_CODE 77`; то же для
   D2D-cross-check `test_print_gdi_win32`, который сейчас молча
   возвращает 0 (`tests/test_print_gdi_win32.c:1228-1231`).

3. **Тост из `Completed` после закрытия/отмены.** `post_ui` в
   UI-ветке вызывает замыкание без проверки `closed/cancel`
   (`src/platform/win32/win_print.cpp:846-848`), обработчик проверяет
   только `sess` (`1446-1450`). Failed-завершение, пришедшее на UI
   после teardown по смене документа, покажет ложный тост. Исправление:
   гейт `!closed && !cancel` в обработчике до `post_ui`.

## Крупные замечания

4. **Устаревший pending `SetJobPageCount`.** В плане редакции 1
   хранится count: успешный `Paginate` (`win_print.cpp:1146-1155`) не
   очищает более старый pending, и tick (`1709-1752`) может применить
   старое значение после нового layout. Исправление: pending — только
   флаг, count читается из `std::atomic_load(&ctx->current)` в момент
   применения; успешный `Paginate` и teardown флаг сбрасывают.

5. **TOCTOU имени temp.** `win_file_write_atomic` резервирует имя через
   `CREATE_NEW` (`win_file_io.c:204-218`); stat-then-`StartDocW` —
   гонка, pid+tick предсказуемы, `StartDocW` перезаписывает
   существующий файл. Исправление: резервировать temp через
   `CREATE_NEW` (проверено пробой, см. ниже) либо случайный суффикс;
   убрать абсолютное утверждение о безопасности.

6. **Двойной тост.** `direct_on_dc` уже показывает тост на отказ job
   (`win_print_gdi.c:221-222`); внешний путь не должен повторять.
   `win_file_write_atomic` использует
   `REPLACEFILE_IGNORE_MERGE_ERRORS` (`win_file_io.c:247`) — commit
   должен повторить флаг.

7. **Слабые тесты schema.** Пост-проверка `blen > 1 МиБ` уже есть
   (`win_session.c:171-175`), поэтому тест «>1 МиБ не регистрируется»
   проходит и до правки и не доказывает bounded read; несуществующий
   UNC обычно падает быстро, поэтому тест не доказывает отказ до
   чтения. Исправление: unit-тест `win_file_read_bytes_capped`
   (граница/`*out == NULL`/ошибка), unit-тест классификатора для `//`,
   интеграционные тесты — поведенческие.

8. **GDI direct не покрыт.** `test_print_gdi_win32` подменяет
   `win_print_gdi_direct` (`tests/test_print_gdi_win32.c:1643`), а
   `win_print_gdi.c` — сессия — компилируется только в приложение
   (`CMakeLists.txt:647-653,749`). Glue temp → StartDocW → stat →
   commit не проверяется. Редакция 2 фиксирует это как осознанный
   пробел: helper-тесты + живая приёмка.

## Прочие замечания (учтены)

- `gate.bat` cwd-relative путь к `check_ctest_skips.cmake` — только
  `%ROOT%`.
- `test.bat full Release` в редакции 1 оставался skip-слепым, хотя
  handoff называет его; добавлена та же проверка для
  Release/ReleaseStatic.
- Числа «69/69 + 4/4» — это Windows-гейт этой машины, а не mac-гейт
  этапа 2 (71/71); формулировка уточнена.
- `win_print_gdi_show`: отказ палитры делает `free(s)` без
  `CoUninitialize` (`win_print_gdi_window.c:955-962`) — план добавляет
  тост, но не фикс; в редакции 2 — `session_free(s)`.
- Список стартовых тостов WinRT не покрывал `on_print_task_requested`
  (`CreatePrintTask`/options, `win_print.cpp:1399-1424,1465-1478`) и
  catch-блок (`2093-2097`); добавлены.
- «Недоступный принтер даёт тост старта» неверно: `measure_default`
  уходит на номинальную страницу (`win_print_gdi_window.c:880-915`);
  пример из приёмки убран.
- Контракт `win_path_media_class` в заголовке разрешает вызов только
  после открытия/сохранения файла (`win_file_io.h:118-121`) — schema
  вызывает до чтения; контракт обновляется.
- `test_print_gdi_win32` D2D-cross-check возвращает 0 при недоступном
  D2D — невидим для Release; переводится на skip-флаг.

## Проверено и подтверждено

- JUnit на CMake 4.3.1: `<testsuite skipped="1">`,
  `<testcase status="notrun"><skipped .../></testcase>`; пустой прогон
  с `--no-tests=error` — код 8.
- `gate.bat` запускает Release только с аргументом `release`
  (`gate.bat:12`); блокирующие прогоны без `--no-tests=error` (`8,15`),
  `test.bat` с ним (`24`); perf отдельная метка.
- GUI GDI печатает с `output == NULL` (`win_print_gdi_window.c:298,
  640`); `out_path` есть только у CLI direct (`win_main.c:426-428`).
- `win_print_gdi.c` уже включает `win_file_io.h` и зовёт
  `win_file_stat`; FS-владелец — `win_file_io.c`
  (`tests/check_fs_policy.cmake:27-31`), хелперы политику не ломают.
- `win_file_read_bytes` проверяет `GetFileSizeEx` до `malloc` и
  возвращает `ERROR_FILE_TOO_LARGE` (`win_file_io.c:24-35`);
  `SCHEMA_LOCAL_MAX` = 1 МиБ (`win_session.c:140`).
- `test_session_win32`/`test_file_io_win32`/`test_mru_win32` линкуют
  `win_file_io.c` (`CMakeLists.txt:967-973,1289-1294`); media-class
  тесты уже есть в `test_mru_win32`.
- `print_session_tick` уже повторяет `preview_invalidate_pending` через
  `try_lock` (`win_print.cpp:1736-1751`) — шаблон для pending count.

## Проба `StartDocW`

Одноразовая программа в `%TEMP%` (вне репозитория): создан файл с
sentinel, `CreateDCW("WINSPOOL", "Microsoft Print to PDF")`,
`DOCINFO.lpszOutput` = существующий файл. Результат: `StartDoc=2`,
`EndDoc=1`, размер файла 73946 (PDF), sentinel заменён. Вывод: temp
можно резервировать через `CREATE_NEW` — `StartDocW` перезаписывает
свой же пустой файл; отдельный случайный суффикс не нужен.

## Что учтено в редакции 2

Все блокеры и замечания 4–8, плюс `%ROOT%`, skip-проверка в
`test.bat full Release`, `session_free` на отказе палитры, полный
список тостов WinRT, allowlist `FIXED/RAMDISK` вместо denylist,
lexical-нормализация, контракт media class, тест `//` и capped read.
