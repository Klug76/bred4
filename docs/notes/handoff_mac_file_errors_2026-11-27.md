# Handoff: mac — причины файловых ошибок (`BrdFileErrorKind`) — 27.11.2026

Состояние `main` — `809186b`. Для win-линии закрыты два среза: тосты с
причиной файловой ошибки (W10) и share mode чтения. Ядро получило общий
классификатор `BrdFileErrorKind`; mac-линия может подключить его к
`NSError` и убрать общие alert'ы. TTY в этом срезе не нужен (см. §5).

## 1. Что забрать pull'ом

- `src/core/brd_file_error.h` — новый чистый header, только enum
  `BrdFileErrorKind` (NONE, NOT_FOUND, PATH_NOT_FOUND, ACCESS_DENIED,
  CANNOT_CREATE, IN_USE, DISK_FULL, READ_ONLY, TOO_LARGE, BAD_NAME,
  NAME_TOO_LONG, READ_FAILED, WRITE_FAILED, DEVICE_NOT_READY, NETWORK,
  OUT_OF_MEMORY, EXISTS, IS_DIRECTORY, OTHER). Без OS-типов, текстов и
  I/O; `core_pure` проходит.
- win-эталон для паритета текстов: `win_file_error_kind`/`_tag`/`_text`/
  `_message` в `src/platform/win32/win_file_io.c`; формат тоста
  `lead (reason): brief path` (причина до пути), тесты —
  `tests/test_file_io_win32.c` (`FileError.*`, `IoFixture.*`).
- Смена C-раскладок нет, но pull → пересборка обязательна; stale
  `*.swift.o` не требуется удалять (новый header не включён в bridging
  до вашего шага, §2).

## 2. Задача mac: проброс `NSError` → kind → причина в alert

Сейчас ошибка теряется в двух точках:

- `src/platform/mac/io/DocLoader.swift`: `try? Data(contentsOf:)` → nil,
  `AppController` показывает `Could not open … The file could not be
  read.`;
- `src/platform/mac/app/MacSession.swift`: `save` делает
  `catch { return nil }` → `Could not save … Check the path and
  permissions.`

Шаги:

1. `src/platform/mac/bridging/bred4core.h`: добавить
   `#include "core/brd_file_error.h"` (после этого обычная пересборка
   Swift).
2. Маппер `NSError -> BrdFileErrorKind` (Swift, одно место — например
   `src/platform/mac/io/FileErrors.swift`). Источники кода:
   `NSCocoaErrorDomain` (`NSFileReadNoSuchFileError` 260,
   `NSFileReadNoPermissionError` 257, `NSFileReadTooLargeError` 262,
   `NSFileWriteNoPermissionError` 513, `NSFileWriteOutOfSpaceError` 640,
   `NSFileWriteVolumeReadOnlyError` 642, `NSFileWriteFileExistsError`
   516, …) и underlying `NSPOSIXErrorDomain` (`ENOENT`, `EACCES`,
   `EROFS`, `ENOSPC`, `EFBIG`, `ENAMETOOLONG`, `EISDIR`, `EBUSY`,
   `ETXTBSY`). Неизвестное → OTHER.
3. `DocLoader.load` возвращает `Result<Loaded, NSError>` (или `throws`),
   `MacSession.open`/`save` пробрасывают дальше; `AppController` в
   `showError` показывает причину по kind. Тексты повторить win-фразы
   для паритета: "file not found", "access is denied", "the file is in
   use by another program", "the disk is full", "the disk or file is
   write-protected", "the file is too large", "the file name or path is
   too long", "the file could not be read/written", "not enough memory",
   unknown → `system error <N>` (по коду). Не использовать
   `localizedDescription` как основной текст — он локализован по системе.
4. Формат сообщения — `Could not open "name" (reason).` в
   `informativeText`; `messageText` не менять. Путь целиком не обязателен
   (alert и так показывает имя), но пусть текст причины совпадает со
   словами win.

## 3. Тесты

- `tests/test_session_mac.swift` или новый `test_file_errors_mac`:
  missing file → NOT_FOUND; файл в каталоге без права записи → save
  ACCESS_DENIED; неизвестный код → OTHER. Mac-only, headless через
  `DocLoader`/`MacSession` без NSAlert.
- Проверки: `./build.sh Debug`, `ctest --test-dir build -LE perf`,
  `test_edit_mac`/`test_session_mac` — по `memo/facts-macos.md`.

## 4. Share mode — mac ничего не делает

Windows-случай (`FILE_SHARE_*`, файл занят другим процессом) на POSIX не
воспроизводится: `Data(contentsOf:)` открывает файл, который кто-то
пишет; «file in use» на mac почти не встречается (`ETXTBSY`/`EBUSY` —
редкость). TTY-save/mac-save (temp+rename) может пройти, пока другой
процесс держит старый inode, — это нормальная POSIX-семантика, не баг.

## 5. TTY — опционально, вне среза

`tty_file_read_bytes`/`tty_file_write_atomic` уже отдают `out_errno`, а
`session_set_error` показывает `strerror(errno)` + код — пользовательская
причина уже есть. Переход на `BrdFileErrorKind` (теги в логах, паритет
категорий) можно сделать позже отдельным мини-срезом; сейчас не блокер.

## 6. Порядок

1. Pull, сборка, зелёный базлайн.
2. Bridging include + маппер + `Result`/`throws` в `DocLoader`/
   `MacSession`.
3. `AppController` alert с причиной; тексты по §2.3.
4. Тесты §3; гейт; живая приёмка alert'ов (по правилу mac-копии —
   только с разрешения автора).
