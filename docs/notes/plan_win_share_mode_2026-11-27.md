# План/решение: share mode чтения на Windows — 27.11.2026

Состояние `main` — после W10 (тосты с причиной). Повод:
`C:\Users\admin\AppData\Roaming\UnityHub\logs\cli-log.json` держит
UnityHub: `CreateFileW(GENERIC_READ, FILE_SHARE_READ)` не пускает
чужой write-доступ, хотя мы просим только чтение. Проба: `share=Read`
fail, `share=Read|Write` OK, `Read|Write|Delete` OK, `share=0` fail.

## 1. Решение

**Чтение:** `GENERIC_READ` + `FILE_SHARE_READ | FILE_SHARE_WRITE |
FILE_SHARE_DELETE` — как preview в open-диалоге, `win_state_file` и
recovery. Файл, который другой процесс пишет или держит открытым,
открывается; мы читаем снимок на момент открытия.

**Запись:** не смягчаем. Direct write остаётся `GENERIC_WRITE` +
`FILE_SHARE_READ`; atomic save — temp + `ReplaceFileW`/`MoveFileExW`
без изменения. Пока writer держит файл, Save падает с sharing violation,
оригинал не трогается, temp удаляется. Это ожидаемое поведение: не
перезаписывать живой лог.

**Почему не fallback strict→permissive:** всегда мягкий share — это
стандартное поведение редакторов/вьюеров и уже используется остальными
читателями в win32. Отдельный флаг «файл был занят» не нужен: Save всё
равно упрётся и покажет причину (W10).

## 2. Семантика чтения

- Размер берётся `GetFileSizeEx` до чтения; читается ровно этот объём.
  Если writer дописывает в конец — снимок остаётся прежним.
- Если writer усекает файл во время чтения, `ReadFile` вернёт меньше
  байт; текущий код считает это `ERROR_READ_FAULT` и не открывает
  частичный документ. Это осознанно: не показывать обрезанный файл как
  якобы целый.
- `WinFileStat` берётся с того же handle; mtime может быть новее
  прочитанных байт, если writer успел дописать. Тогда последующий
  disk-changed/reload корректно заметит изменение.
- TTY в такой же ситуации принимает короткий снимок (`len = got`), mac
  Foundation ведёт себя по-своему. Выравнивание этого поведения — не
  этот срез.

## 3. Save

Проверено тестом `AtomicSaveFailsWhileWriterHoldsSharedWrite`: writer
держит target с `GENERIC_WRITE`, share `READ|WRITE` (форма UnityHub);
`win_file_write_atomic` возвращает false (sharing violation/access
denied), оригинал `old`, `*.tmp` не остаётся. Save в GUI покажет
`Cannot save file (the file is in use by another program): <path>`.

Ограничение: atomic replace опирается на share mode чужого handle. Если
writer разрешает ещё и delete, `ReplaceFileW` может пройти; это редкий
случай, и надёжно определить «есть ли другой writer» через Win32 нельзя
без NtQuery-уровня. Для лога UnityHub (share READ|WRITE) Save падает.

**Наблюдение на живом файле (27.11):** Save на `cli-log.json` прошёл.
Проба сразу после: `share=None` OK — holder в этот момент не держал файл
(UnityHub открывает/закрывает лог на операцию), плюс файл успел вырасти
(503295 → 504547, новый lastWrite). То есть «Save падает» — не
безусловная гарантия, а поведение при активном holder без
`FILE_SHARE_DELETE` (ровно этот случай покрыт тестом). Если holder шарит
delete, replace проходит, и writer продолжает писать в старый объект —
для логов приемлемо.

## 4. Тесты

`tests/test_file_io_win32.c`:

- `ReadWriterHeldFileReturnsSnapshot` — writer с share `READ|WRITE`;
  `win_file_read_bytes` успешно читает `payload`, `out_err == 0`.
- `AtomicSaveFailsWhileWriterHoldsSharedWrite` — тот же writer; atomic
  save false, ошибка sharing/access, оригинал цел, temp нет.
- `ReadLockedFileReportsSharingViolation` — holder `share=0`; чтение
  по-прежнему падает (это не лечится share mode).
- Прежние `AtomicSaveFailureKeepsOriginal`, read-only, missing —
  зелёные.

## 5. Другие таргеты (без правок)

**TTY/Linux/mac (tty-таргет):** `open(path, O_RDONLY)` не имеет
`FILE_SHARE_*`; POSIX не требует мандаторного шаринга. Файл, который
другой процесс пишет, открывается; `tty_file_read_bytes` уже принимает
короткий снимок, если файл усекли (`len = got`). `session_set_error`
показывает `strerror(errno)` + номер. Менять нечего: «файл занят» — не
POSIX-ошибка; sharing там advisory (`flock`/`fcntl`), и `open` его
игнорирует. TTY-save делает temp+rename; на POSIX он может пройти, пока
другой процесс держит старый inode, — это другая семантика, не
Windows-баг.

**macOS GUI:** `DocLoader` читает `Data(contentsOf:)` — тоже POSIX open,
без share flags; обычно открывает файл, который кто-то пишет. Но
`try?`/`catch { return nil }` теряют `NSError`, поэтому при реальной
ошибке (нет прав, файл исчез, Foundation не смог прочитать) пользователь
видит общий `Could not open … The file could not be read.` Проброс
`NSError` и общий `BrdFileErrorKind` — отдельный срез mac-линии; в этом
срезе не трогаем.

**Вывод:** Windows-специфичен только `FILE_SHARE_*`. На POSIX чтение
живого файла уже работает; различается консистентность снимка и
поведение save.

## 6. Приёмка

1. `C:\Users\admin\AppData\Roaming\UnityHub\logs\cli-log.json`
   открывается в GUI.
2. Правка + Save → `Cannot save file (the file is in use by another
   program): <path>`; файл на диске не меняется.
3. `test_file_io_win32` — 19 тестов; `gate.bat`, `gate.bat release`,
   DebugAsan — зелёные.
4. В логе открытия нет ошибки; save-лог содержит `err 32/in_use`.
