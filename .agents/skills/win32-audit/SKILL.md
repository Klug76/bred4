---
name: win32-audit
description: Аудит Win32-слоя bred4: парность HANDLE/GDI/USER/COM/D2D/DXGI, сохранение без потери данных, WndProc, worker-потоки, clipboard. Запускать по запросу «аудит», «поиск утечек», «ревью win32», после правок render/print/clipboard/save или перед релизом.
---

# Аудит Win32-слоя bred4

Read-only проход по `src/platform/win32/**` и тестам `tests/test_*win32*`. Ищем то, что не видят гейты: парность ресурсов на error-путях, порядок shutdown, реентерабельность UI, lifetime COM/D2D за швом рендерера, целостность сохранения.

Отчёт ценен настолько, насколько ему можно верить: лучше 5 доказанных находок, чем 30 предположений. Вход — запрос пользователя или конец крупного этапа. Выход — `docs/notes/audit_<YYYY-MM-DD>.md` в P1/P2/P3 и запись в `memo/log-windows.md`. Код в этом проходе не меняется.

## Границы

- `src/platform/win32/**` — основной объект; тесты `tests/test_*win32*` и policy-скрипты — по необходимости.
- `src/core/**` — только контракты, которые использует Win32-слой (gap, undo, flo_pool, snapshot). Полный аудит core — отдельный проход; правка в core подчиняется `core_pure` и `core_layers` и обязана собираться на mac/tty.
- mac/tty-линии в этот аудит не входят, кроме случая, когда дефект общий и пришёл из core.
- Win7 — нижняя граница (`_WIN32_WINNT=0x0601`). Рекомендация «взять API Win8+» без runtime-детекта — это дефект, а не фикс.

## Приоритет при ограниченном времени

1. Сохранение и целостность данных.
2. Недоверенный вход: файл, clipboard, drag&drop, argv.
3. Владение ресурсами в горячих путях: `WM_PAINT`, рендерер, ввод.
4. Потоки и колбэки: печать, WinRT, D2D.
5. Остальное: UI-lifecycle, флаги, стиль.

Области, которые не просмотрены, перечисли в отчёте явно.

## Что уже закрыто

Не переоткрывай без доказательства, что гейт этого не ловит:

- `/W4 /WX`, `/utf-8`, `UNICODE`; `TCHAR`, `sprintf`, реестра и `CreateThread` в production-коде нет.
- `fs_policy` — прямые FS-вызовы только у владельцев; `core_pure` — core без `windows.h`; `core_layers` — направление include'ов; `print_gdi_policy` — GDI-бэкенд печати без D2D/WinRT; `print_winrt_imports` — exe без статических WinRT/combase импортов; `test_hermetic` — тесты без реального фокуса/настроек/Sleep.
- `policy_selftest` проверяет сами policy-правила на fake-деревьях.
- ASan/UBSan/TSan — отдельные конфигурации; ASan-гейт уже прогоняется.
- Round-trip, undo/redo, IME-ввод, drag&drop, per-monitor DPI и `WM_QUERYENDSESSION`/`WM_ENDSESSION` в проекте уже есть — проверяй их контракты, а не предлагай внедрение. Известные открытые пункты (например, позиционирование окна IME) сверяй с `docs/PLAN.md`, чтобы не выдать их за новые находки.
- Файл ограничен 256 МиБ, mmap нет, реестра/`ShellExecute`/`DllMain` нет. Проверки под >4 ГБ, SEH вокруг mmap, `RegQueryValue` и DLL-hijacking через cwd в этот аудит не входят.

Нарушение в закрытой области — валидная находка только с конкретным путём, который гейт пропускает (новый API, обход по границе идентификатора, файл вне glob). Иначе это ложное срабатывание.

## Порядок

### 1. Базовая линия

Собери `build.bat Debug` и `test.bat fast` из корня (команды — в AGENTS.md). Зафиксируй точные счётчики и любые падения. Заодно сверь hardening: `/GS`, `/NXCOMPAT`, `/DYNAMICBASE`, `/guard:cf`, `res/app.manifest` (PerMonitorV2, common-controls v6); отсутствие флага — P3, если нет причины.

Готово, когда база записана, дерево чистое, а каждое падение либо воспроизводится на HEAD, либо помечено как блокер аудита.

### 2. Карта владения

Выпиши все точки создания ресурсов в scope по классам: kernel HANDLE, GDI/USER, COM/DX, Global/clipboard, process/thread, file mapping. Для каждой — владелец (структура/функция), парный release и все выходы.

Быстрые сигналы (grep только указывает, куда смотреть; каждое попадание проверяй руками):

```
CreateFile|FindFirstFile|CreateProcess|OpenProcess|CreateThread|_beginthreadex
GetDC|BeginPaint|CreateFont|CreateSolidBrush|CreatePen|CreateCompatibleBitmap|SelectObject
OpenClipboard|GlobalAlloc|GlobalLock|SetClipboardData
->lpVtbl->Release|->Release\(|QueryInterface|AddRef|CoInitializeEx|CoUninitialize
D2DERR_RECREATE_TARGET|DXGI_ERROR_DEVICE_REMOVED|BeginDraw|EndDraw|Resize
SetWindowLong|GWLP_USERDATA|WM_IME|WM_DPICHANGED|WM_QUERYENDSESSION
```

Проверь контракты ядра, на которые опирается Win32-слой:

- gap buffer: `gap_start <= gap_end <= capacity`, логический индекс против физического, границы 0/size, рост без переполнения;
- undo/redo: история не ссылается на смещения после чужой правки, обрезка redo не течёт, лимит памяти;
- `flo_pool`: хендл/указатель инвалидируется после перемещения или освобождения, «сырой» указатель не живёт через вызов, который может переместить блок;
- snapshot для печати/фона: снимок действительно неизменяем, UI не двигает gap buffer во время чтения.

Готово, когда у каждой точки создания есть владелец и release, а «живёт до конца процесса» — явное решение, а не забытая утечка.

### 3. Трассировка error-путей

Пройди каждый выход каждого создателя: ранний `return`, `goto cleanup`, `WM_CREATE` с `-1`, отмена печати, сбой сохранения, обрыв worker'а. Проверь:

- корректное невалидное значение: `INVALID_HANDLE_VALUE` у `CreateFile`, `NULL` у остальных;
- закрытие ровно один раз, указатель обнулён, use-after-close нет;
- частичная инициализация освобождается в обратном порядке;
- `GetLastError()` читается сразу, до `free`/логирования/форматирования; для COM — `HRESULT`;
- передача владения (`SetClipboardData`, COM) снимает обязанность освобождать — это не утечка;
- размеры перед `malloc`/`GlobalAlloc` не переполняются, буфер завершён нулём;
- инвариант, от которого зависит безопасность памяти, не держится только на `assert`, вырезаемом в Release.

Готово, когда для каждой точки создания учтён каждый выход, включая ошибки в середине цепочки.

### 4. Сохранение и целостность данных

Проверь контракт «выходной файл побайтово идентичен исходному, кроме изменённых строк»:

- round-trip без правок сохраняет BOM, все виды EOL, финальный EOL, невалидные байты UTF-8, NUL-байты и нестандартные кодировки;
- неизменённые строки пишутся из исходных байтов, а не перекодируются из `wchar_t`;
- атомарная запись: temp в той же директории через `CREATE_NEW`, цикл `WriteFile` с учётом `lpNumberOfBytesWritten`, `FlushFileBuffers`, проверка `CloseHandle`, затем `ReplaceFileW`/`MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)`; при любой ошибке temp удаляется, оригинал цел;
- метаданные: readonly/атрибуты, ACL, hard links/симлинки, ADS — выбранное поведение явное и покрыто тестом;
- конкурентный доступ: share modes, детект изменения на диске по размеру/mtime/id перед сохранением, UNC/сетевые пути;
- `WM_QUERYENDSESSION`/`WM_ENDSESSION`: данные не теряются, recovery/autosave не перетирает оригинал и убирает temp;
- чтение: capped size, короткое чтение — не ошибка, файл усечён во время чтения; сужающие касты размеров проверяются даже при лимите 256 МиБ.

Готово, когда путь load → edit → save → shutdown прослежен целиком и любой сбой оставляет оригинал целым.

### 5. UI-поток и жизненный цикл окна

По каждому классу окна: `RegisterClass` → `WM_NCCREATE` → `WM_CREATE` → … → `WM_NCDESTROY` → `UnregisterClass`. Проверь:

- необработанные сообщения уходят в `DefWindowProc`; сообщения до `WM_NCCREATE` и после `WM_NCDESTROY` не разыменовывают состояние;
- `WM_CREATE` с ошибкой возвращает `-1`, `WM_NCDESTROY` — последний и обнуляет `GWLP_USERDATA`;
- `BeginPaint`/`EndPaint` парны на всех ветках `WM_PAINT`;
- `GWLP_USERDATA` через `SetWindowLongPtr`, координаты через `GET_X_LPARAM`/`GET_Y_LPARAM` (они знаковые);
- реентерабельность: `WM_SIZE`/`WM_DPICHANGED`/`WM_SETFOCUS` не перезаходят в разрушенное состояние; `MessageBox`/меню/`DoDragDrop` не крутят сообщения в момент промежуточной мутации документа;
- `SetCapture`/`ReleaseCapture` на всех ветках, `WM_CAPTURECHANGED`; `SetTimer`/`KillTimer`, `CreateCaret`/`DestroyCaret`;
- split-view: отложенный `PostMessage` не доставляет указатель на уже освобождённую панель; нет ping-pong уведомлений;
- shutdown: сначала worker, затем renderer/COM, затем сессия, затем `PostQuitMessage`.

Готово, когда жизненный цикл каждого top-level окна прослежен целиком, включая аварийные пути.

### 6. Потоки, COM и рендерер

- `_beginthreadex` (не `CreateThread`), поток дожидается/отменяется до освобождения общих данных; `TerminateThread` нет; UI — только через `PostMessage`.
- `CoInitializeEx` на каждом потоке, `CoUninitialize` на всех выходах, включая ошибки; квартира соответствует использованию.
- COM-объекты: баланс `AddRef`/`Release`, обнуление после `Release`, `QueryInterface` не течёт; device-independent ресурсы (factory, `TextFormat`) переживают потерю устройства, device-dependent (кисти, битмапы) пересоздаются.
- D2D/DXGI: `EndDraw` с `D2DERR_RECREATE_TARGET` и `Present` с `DXGI_ERROR_DEVICE_REMOVED` ведут к освобождению target-зависимых кэшей; `Resize` не вызывается с `0×0`; `BeginDraw`/`EndDraw`, `PushAxisAlignedClip`/`PopAxisAlignedClip`, `SetTransform` сбалансированы на всех выходах.
- DirectWrite: индексы — UTF-16 code units, преобразование из `size_t` с проверкой диапазона; `HitTestTextPosition`/кластерные метрики проверяют trailing/inside и пустые строки.
- Мост C↔C++: исключения не пересекают `extern "C"`; владение возвращёнными строками/хендлами однозначно; `sizeof` структур согласован.
- Печать: `StartDoc`/`EndDoc`/`AbortDoc` на всех ветках, `AbortProc`, `DeleteDC` только для созданных DC, imageable area и диапазоны страниц, отмена/оффлайн-принтер/закрытие окна, worker не трогает освобождённый документ; runtime-загруженный WinRT-путь не течёт при отмене.

Готово, когда у каждого общего между потоками ресурса есть правило lifetime и владелец shutdown.

### 7. Границы безопасности

Проверь источники недоверенных данных: содержимое файла, путь, аргументы командной строки, INI/MRU, имя DLL, окружение. Для каждой границы: источник → валидация → sink.

- `win_load_system_dll`: абсолютный путь системного каталога, без поиска по cwd/PATH.
- `win_recovery_spawn`: явный `lpApplicationName`, кавычки в `lpCommandLine`, очистка env после спавна.
- Временные/state/recovery-файлы: атомарная замена, уникальное имя, права, очистка при сбое.
- Clipboard: `OpenClipboard`/`CloseClipboard` на всех ветках; `GetClipboardData` не гарантирует NUL — читать с учётом `GlobalSize`, `GlobalLock`/`GlobalUnlock` парны; `(n+1)*sizeof(WCHAR)` без переполнения; владение `HGLOBAL` после `SetClipboardData`.
- Пути: `win_path_canonical`/`GetFullPathNameW`, длинные пути, reparse points, device names и ADS; без конкатенации недоверенных частей.
- Кодировки: `MultiByteToWideChar`/`WideCharToMultiByte` с явными флагами и проверкой размера; никакого `*A` с `wchar_t`.

Готово, когда каждая граница описана и либо имеет проверку, либо помечена как не применимая.

### 8. Верификация и severity

Каждую находку докажи цепочкой вызовов и, где возможно, тестом или ASan-прогоном. Присвой достоверность:

- `CONFIRMED` — путь прослежен целиком, вход и сбой конкретны;
- `LIKELY` — нужное допущение названо;
- `SUSPECT` — не виден вызывающий код/контракт; укажи, что проверить.

Одинаковые баги группируй: одна запись + список локаций. Перед записью проверь, не владеет ли ресурсом другой объект и не держится ли инвариант на `assert`. Существующие тесты герметичны: реальный фокус, клавиатура, настройки и `Sleep` запрещены, автоскролл — по виртуальным часам.

- **P1** — порча памяти/UAF/double free, потеря данных, зависание/дедлок, вектор безопасности, исчерпание GDI/HANDLE в штатной работе (покрывает CRITICAL/HIGH общего чек-листа).
- **P2** — утечка или пропущенная проверка на error-пути, неверный shutdown, реентерабельность, переносимость x64/Win7, нарушение Unicode/кластеров без потери данных.
- **P3** — гигиена и усиление защиты без прямого сценария.

Готово, когда у каждой находки есть `file:line`, путь срабатывания, достоверность, объяснение «почему тесты это не ловят» и минимальный фикс; отброшенные кандидаты перечислены с причиной.

### 9. Отчёт

Пиши `docs/notes/audit_<YYYY-MM-DD>.md` по формату прошлых аудитов: scope, методика, динамическая база, затем P1/P2/P3. Для каждой записи — `[SEVERITY][CONFIDENCE]`, локация, суть, сценарий сбоя, направление фикса, верификация. В конце:

- «Что проверено и чисто»;
- «Не просмотрено»;
- таблица `severity × confidence` и счётчики;
- ТОП-3 шага с оценкой S/M/L;
- 3–5 тестов/инструментов, закрывающих найденные классы.

Добавь запись в `memo/log-windows.md`. Готово, когда отчёт записан, счётчики сходятся с разделами, а в логе есть запись. Правки кода — отдельный проход после подтверждения: каждая с regression-тестом и гейтом.

## Карта горячих мест

| Класс | Файлы | Что смотреть |
|---|---|---|
| Сохранение | `win_main_save.c`, `win_file_io.c`, `win_session.c`, `win_recovery*.c` | round-trip, атомарная замена, метаданные, end-session, recovery |
| Kernel HANDLE | `win_file_io.c`, `win_state_file.c`, `win_recovery*.c`, `win_print_gdi_window.c`, `win_dll.h` | `CreateFileW`/`FindFirstFileW`/`CreateProcessW`, `INVALID_HANDLE_VALUE`, закрытие на всех ветках |
| GDI/USER | `win_gdi_canvas.c`, `win_gdi_page.c`, `win_find.c`, `win_print_gdi*.c`, `win_chrome.c`, `win_toolbar.c`, `win_statusbar.c` | `SelectObject` restore до `DeleteObject`, тип DC, `BeginPaint`, меню/иконки/шрифты |
| COM/DX | `d2d_com/win_d2d_wrap.cpp`, `win_d2d_print.cpp`, `win_print.cpp`, `win_print_gdi_window.c`, `win_dlg_system.cpp` | `AddRef`/`Release`, `CoInitializeEx`, device loss, swap chain, target-кэши |
| Clipboard/Global | `win_edit_clipboard.c` | владение `HGLOBAL`, `OpenClipboard`, `GlobalSize`/`GlobalLock` при чтении |
| Файлы/пути | `win_file_io.c`, `win_state_file.c`, `win_dlg_open.c`, `win_dlg_save.c`, `win_prefs.c`, `win_mru.c`, `win_find_store.c` | share modes, temp-очистка, длинные пути, UTF-16/UTF-8, INI-экранирование |
| Процессы/DLL | `win_recovery_spawn.c`, `win_dll.h`, `win_cli.c` | явный exe, кавычки, env handoff, системный путь DLL, отсутствие shell |
| UI-сообщения | `win_main.c`, `win_edit_input.c`, `win_edit_view.c`, `win_find.c`, `win_print_gdi_window.c` | `DefWindowProc`, lifecycle, DPI, реентерабельность, capture/caret, shutdown |
| Потоки | `win_print_gdi_window.c`, `win_print.cpp`, `d2d_com/` | join/cancel, отсутствие UI из worker'а, lifetime снимка, атомики |

## Инварианты, которые нельзя ломать фиксом

- Рендерер за `EditRendererVtbl`: оконный код не включает D2D/DWrite-заголовки.
- Швы `BrdEditEnv`/`VMemOps`: владение и потоковый контракт каждого метода проверяются на `NULL` и соблюдаются вызывающим.
- Win7 — база: Win8+/WinRT — только runtime-детект, без статических импортов.
- GDI-бэкенд печати остаётся чисто GDI (policy `print_gdi_policy`); D2D-печать — отдельный путь.
- Core — чистый C17 без `windows.h`; платформенные API туда не переезжают.
- Тесты герметичны: швы фокуса/модификаторов, виртуальные часы, без `Sleep`.
