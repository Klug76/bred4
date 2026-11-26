# План W10: причина файловой ошибки в тостах — 27.11.2026

Состояние `main` — `a68e0e8`. Повод: `cli-log.json` UnityHub не
открывается, потому что `win_file_read_bytes` просит `FILE_SHARE_READ`
только, а UnityHub держит файл открытым на запись. Это отдельный срез:
сначала показать **причину** ошибки, затем отдельным планом чинить
share mode. Пока share mode не трогаем — иначе визуально проверять
будет нечего.

**Принято 27.11 (уровень 1):** классификатор ошибки — общий
`BrdFileErrorKind` в core (`src/core/brd_file_error.h`), без текстов и
OS-типов. Win-таблица маппит `DWORD -> kind`; тексты и тосты пока
win-локальные. TTY и mac перейдут на тот же enum отдельными срезами
(`tty_file_error_kind`, Swift-маппер `NSError -> kind`), не меняя
win-код.

**Обновление:** share mode чтения сделан отдельным решением —
`docs/notes/plan_win_share_mode_2026-11-27.md`; раздел «пока share mode
не трогаем» ниже относится к моменту написания W10.

## 1. Улика

`C:\Users\admin\AppData\Roaming\UnityHub\logs\cli-log.json`,
503 295 байт, `Archive`, последняя запись 26.11.2026 23:58.
Проба только на чтение:

| Наш share mode | Результат |
|---|---|
| `FILE_SHARE_READ` (текущий код) | FAIL — файл занят |
| `FILE_SHARE_READ \| FILE_SHARE_WRITE` | OK |
| `FILE_SHARE_READ \| FILE_SHARE_WRITE \| FILE_SHARE_DELETE` | OK |
| `0` | FAIL |

То есть UnityHub разрешает `READ|WRITE`; наш строгий share не пускает
его write-доступ. Предпросмотр в диалоге открытия (`win_dlg_open.c:130`)
уже использует `READ|WRITE|DELETE`, поэтому preview может работать, а
фактическое открытие — нет. Пользователь видит только
`Cannot open file: <path>` без причины (`win_main.c:408-411`).

## 2. Цель и границы

Цель: любая неудача open/save/reload, вызванная Win32-ошибкой, даёт
тост с понятной причиной и путём, а лог — с числовым кодом и
символическим тегом. Ошибки декодирования/OOM получают отдельные
понятные тексты.

В границах:

- чтение документа (`win_file_read_bytes`) — все стадии;
- атомарная и прямая запись (`win_file_write_atomic`,
  `win_file_write_bytes_direct`, `win_file_write_parts_direct`);
- open/reload/CLI/DnD/MRU — все идут через `doc_load_enc_err`;
- save/save-as — через `write_and_commit_meta`;
- логирование кодов во всех этих путях.

Вне границ:

- смена share mode (отдельный план после визуальной проверки);
- модальные диалоги Retry/Save As вместо тостов;
- локализация (UI английский, тексты фиксированные);
- предпросмотр в open-диалоге и фоновые recovery/settings-записи —
  только коды в логах, без новых тостов;
- `CommDlgExtendedError` и ошибки выбора пути в диалогах.

## 3. Текущее состояние

| Путь | Что есть | Что теряется |
|---|---|---|
| `win_file_read_bytes` (`win_file_io.c:6`) | `DWORD *out_err` | `doc_load_enc_err` получает код, но в тосте его не использует |
| `win_file_write_parts_direct` (`:95`) | `bool` | код `CreateFile`/`WriteFile`/`Flush` только в логе |
| `win_file_write_bytes_direct` (`:115`) | `bool` | то же |
| `win_file_write_atomic` (`:122`) | `bool` | коды temp/ReplaceFile/MoveFileEx/fallback теряются |
| `write_and_commit_meta` (`win_main_save.c:165`) | `bool` | тост `Write failed: <path>` без причины |
| `doc_load_enc_err` (`win_main.c:408`) | `out_err` | `Cannot open file: <path>` без причины |
| `doc_open_with_recovery` / MRU | `out_err` | MRU использует его только для «файл исчез» |
| `win_file_stat_ex` | `bool` + `WinFileStat` | код ошибки только в логе |
| `win_toast_show_path` (`win_toast.c:249`) | lead + path | правый обрез пути, причины нет |

## 4. Архитектура

### 4.1. Контракт ошибок

- `DWORD` — единственный источник истины; не вводим параллельный enum
  кодов Win32. Стадия (`open/temp/write/replace/move/read`) известна в
  точке отказа и идёт в лог, а не в публичную структуру.
- Все write-API получают `DWORD *out_err` (nullable), как уже сделано у
  `win_file_read_bytes`. На входе `*out_err = 0`; на успехе — 0; на
  отказе — код, который **помешал операции**, а не промежуточный код
  удачного fallback.
- `write_parts_handle` (`win_file_io.c:67`) получает `out_err`:
  `WriteFile`/`FlushFileBuffers`/короткая запись; код захватывается
  сразу, до лога/`CloseHandle` (они могут затереть `GetLastError`).
- `win_file_write_atomic`:
  - temp open `ERROR_ACCESS_DENIED` → fallback direct; если direct
    упал, вернуть **его** код; если direct успешен — успех;
  - temp write/flush, `ReplaceFileW`, `MoveFileExW` — вернуть код;
  - переполнение имени temp → fallback direct, код из direct;
  - невалидный/пустой путь — `ERROR_INVALID_PARAMETER` (в UI не
    доходит, но контракт полный).
- `win_file_read_bytes`: проверить все выходы (`CreateFile`,
  `GetFileSizeEx`, размер > `BRD_MAX_FILE_SIZE`, malloc, `ReadFile`,
  короткий read → `ERROR_READ_FAULT`), чтобы `out_err` был всегда.

### 4.2. Текст причины

Общий классификатор — `BrdFileErrorKind` в `src/core/brd_file_error.h`
(чистый enum, без текстов и OS-типов). Win-слой маппит
`DWORD -> BrdFileErrorKind` (`win_file_error_kind`) и форматирует
win-текст; TTY/mac позже добавят свои мапперы в тот же enum.

В `win_file_io.c/.h` (рядом с кодами; без нового модуля и без
зависимости `win_toast` от file IO):

```c
BrdFileErrorKind win_file_error_kind(DWORD err);
void win_file_error_text(DWORD err, WCHAR *out, size_t cap);
const char *win_file_error_tag(DWORD err);   /* для логов, NULL = other */
```

Таблица маппинга `код -> kind`; текст — по kind, с числовым fallback
для `BRD_FILE_ERR_OTHER`. Фиксированная английская таблица, без
`FormatMessageW` — иначе текст зависел бы от языка ОС и тесты стали бы
платформенными. Неизвестный код → `system error <N>`.

Минимальный набор:

| Код | Тег | Текст |
|---|---|---|
| 0 | none | unknown error |
| 2 | not_found | file not found |
| 3 | path_not_found | path not found |
| 5 | access_denied | access is denied |
| 8 / 1450 | out_of_memory | not enough memory |
| 19 | write_protected | the disk or file is write-protected |
| 21 | not_ready | the drive is not ready |
| 23 / 30 / 27 | read_error | the file could not be read |
| 32 / 33 | in_use | the file is in use by another program |
| 39 / 112 | disk_full | the disk is full |
| 53 / 59 / 64 / 65 | network | the network path is unavailable |
| 80 / 183 | exists | a file with this name already exists |
| 82 | cannot_create | the file could not be created |
| 87 / 123 / 161 | bad_name | the file name or path is not valid |
| 206 | name_too_long | the file name or path is too long |
| 223 | too_large | the file is too large |
| 267 | is_directory | the path is a directory |
| other | other | system error N |

### 4.3. Композиция сообщения

```c
void win_file_error_message(const WCHAR *lead, const WCHAR *path,
                            DWORD err, WCHAR *out, size_t cap);
```

Формат: `lead (reason): path`, например:

- `Cannot open file (the file is in use by another program): C:\Users\admin\AppData\Roaming\UnityHub\logs\cli-log.json`
- `Cannot save file (access is denied): <path>`
- `Cannot open file (the file is too large): <path>`
- `Cannot save file (not enough memory): <path>` — для serialize OOM.

Причина стоит **до** пути: тост короткий (`TOAST_TEXT` = `MAX_PATH+32`
WCHAR), и если путь не влезает, причина всё равно видна. Для пути
использовать `win_path_brief`: он сохраняет лист, а не обрезает хвост,
как текущий `win_toast_show_path`. Буфер — `WCHAR msg[WIN_TOAST_TEXT_MAX]`
(вынести `WIN_TOAST_TEXT_MAX` в `win_toast.h` вместо приватного
`TOAST_TEXT`); композитор принимает `cap` и сам не переполняет.

### 4.4. Точки подключения

- `doc_load_enc_err` (`win_main.c:389`): на отказе
  `win_file_read_bytes` собрать сообщение с `err` и показать; лог —
  `open failed: <path> (err <N>/<tag>)`.
- Decode: `Cannot decode file (unknown or unsupported encoding): <path>`
  вместо общего `Cannot open file`.
- Line index OOM: `Cannot open file (not enough memory for the line
  index): <path>`; прочие отказы doc create — `not enough memory`.
- `write_and_commit_meta` (`win_main_save.c:165`): `win_file_write_atomic`
  с `out_err`; тост `Cannot save file (<reason>): <path>`; лог с
  кодом/тегом.
- `brd_doc_serialize == NULL`: `Cannot save file (not enough memory):
  <path>` (это не Win32-код).
- Reload/CLI/DnD/MRU: ничего дополнительно — все идут через
  `doc_load_enc_err`; MRU по-прежнему забывает только «исчезнувшие»
  коды (`win_mru_error_is_gone`).
- Recovery/settings/stat: добавить `out_err` в логи там, где это
  дёшево; пользовательских тостов не добавлять.
- `win_dlg_open` preview: не менять (отдельный UI-сюжет).

## 5. Работы

**W10.1. Проброс кодов.** `win_file_io.h/.c`: `out_err` у трёх
write-функций и `write_parts_handle`; аудит всех выходов
`win_file_read_bytes`; успех всегда обнуляет код; обновить 3
production-вызова и тесты.

**W10.2. Текст и композиция.** `win_file_error_text`,
`win_file_error_tag`, `win_file_error_message`; `WIN_TOAST_TEXT_MAX` в
`win_toast.h`; `win_path_brief` для пути.

**W10.3. Load/save.** `doc_load_enc_err`, `write_and_commit_meta`;
отдельные тексты decode/serialize OOM; причина в тосте, код/тег в логе.

**W10.4. Логи.** В `win_file_io.c` все отказы с кодом и стадией:
`save: temp open failed`, `save: replace failed`, `save: move failed`,
`write failed`, `flush failed`, `open failed`. Код захватывать до
`CloseHandle`/`win_log`.

**W10.5. Тесты.** См. §6.

**W10.6. Доки/гейт/приёмка.** `docs/PLAN.md` (backlog-пункт «причина
файловой ошибки»), `memo/facts-windows.md`, `memo/log-windows.md`;
`gate.bat`, `gate.bat release`, DebugAsan; визуальная проверка на
`cli-log.json` **до** фикса share mode.

## 6. Тесты

`tests/test_file_io_win32.c` (headless, только temp-файлы):

- `ErrorTextMapsCommonCodes` — точные строки для 2/3/5/32/33/112/223.
- `ErrorTextUnknownCarriesCode` — `system error 12345`.
- `ErrorMessagePutsReasonBeforePath` — точный короткий путь и причина.
- `ErrorMessageBriefsLongPath` — результат < cap, содержит лист и
  причину, NUL-терминирован.
- `ReadMissingFileReportsNotFound` — `out_err == ERROR_FILE_NOT_FOUND`.
- `ReadLockedFileReportsSharingViolation` — holder с `share=0`;
  `out_err == ERROR_SHARING_VIOLATION`.
- `AtomicSaveLockedTargetReportsSharingViolation` — расширить
  `AtomicSaveFailureKeepsOriginal`.
- `DirectWriteLockedFileReportsSharingViolation`.
- `AtomicSaveReadOnlyFileReportsAccessDenied` — `FILE_ATTRIBUTE_READONLY`.
- `WriteSuccessClearsOutErr` — sentinel на входе, 0 на успехе.

Интеграция тоста через `win_main` не тестируется напрямую (нет такого
target); проверяется чистый композитор + визуальная приёмка. Тексты
тостов не сравнивать с локализованными сообщениями ОС.

## 7. Риски

- **Порядок:** сначала W10 и визуальная проверка, только потом share
  fix. После share fix файл UnityHub откроется, и ошибку «занят» можно
  будет воспроизвести только holder'ом с `share=0`.
- **GetLastError:** не логировать и не закрывать handle до захвата
  кода; в `write_parts_handle` сохранять первый код.
- **Fallback atomic save:** ошибка temp open `ACCESS_DENIED` не должна
  попасть в результат, если direct-запись удалась; при неудаче direct
  вернуть код direct.
- **Длина тоста:** причина первой, путь через `win_path_brief`;
  иначе длинный путь съест причину.
- **Тесты:** существующие сообщения не проверяются, но новые точные
  строки фиксируют формат; неизвестные коды не должны зависеть от ОС.
- **Save на живой лог** после share fix всё равно, скорее всего, упадёт
  на `ReplaceFileW`/`MoveFileExW`: это ожидаемо, но тост теперь скажет
  причину. Менять write-семантику в этом срезе нельзя.

## 8. Связь со share-mode fix

W10 даёт наблюдаемость; отдельный план затем:

1. `win_file_read_bytes`: share `READ|WRITE|DELETE` (или минимум
   `READ|WRITE`) — как preview и остальные читатели;
2. регресс-тест: writer-handle с `share=READ|WRITE` не мешает чтению;
3. решение по save: strict write share оставить (безопасно) или
   отдельный read-only/shared-режим документа;
4. повторная визуальная проверка: файл открывается; при попытке Save
   на живой лог — понятная причина.

## 9. Решения

- Формат сообщения: `lead (reason): path` — рекомендую.
- Общий `BrdFileErrorKind` в core; win-маппер и win-тексты — принято
  (уровень 1).
- Таблица текстов в `win_file_io`, без нового модуля — рекомендую; если
  захочется переиспользовать в диалогах, выделить `win_file_error.c`.
- Тосты, не диалоги, в этом срезе — по постановке задачи.
- `WIN_TOAST_TEXT_MAX` вынести в `win_toast.h`, чтобы композитор и
  тост имели один бюджет.

## 10. Готово, когда

- На `cli-log.json` open даёт тост
  `Cannot open file (the file is in use by another program): <path>`,
  а лог — `err 32/in_use`.
- Missing file, read-only file, locked save, disk full (эмуляция
  таблицей) дают свои причины; неизвестный код — `system error N`.
- Длинный путь не скрывает причину и лист файла.
- `gate.bat`, `gate.bat release`, DebugAsan зелёные; счётчики
  `test_file_io_win32` обновлены.
