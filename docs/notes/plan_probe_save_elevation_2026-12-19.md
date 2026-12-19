# План пробы: save elevation (S0) — 2026-12-19

Статус: ред. 2, выполнена (автоматизируемая часть; ручные UAC/TaskDialog/
symlink шаги — `manual-pending`). Отчёт:
`docs/notes/probe_save_elevation_2026-12-19.md`. Основание:
`docs/notes/plan_save_elevation_2026-12-19.md`,
`docs/notes/audit_plan_save_elevation_2026-12-19.md`, решения grilling
2026-12-19 (Q1–Q25).

## 1. Цель

До реализации фичи снять фактические Win32-коды и права доступа в
пограничных сценариях и закрыть вопрос Q9: может ли не-elevated родитель
перечитать target после успешной записи elevated-child. Проба не меняет
production-код `bred4`; результат — отчёт с числами и обновление решений
плана.

Вопросы:

1. Какие именно `out_err` и на какой стадии возвращает
   `win_file_write_atomic` в каждом сценарии ACL/блокировок (включая оба
   кода `ReplaceFileW`/`MoveFileExW`).
2. Какие права (атрибуты, `FILE_READ_ATTRIBUTES`, чтение содержимого,
   `GetFileInformationByHandle`) есть у не-elevated родителя до и после
   elevated-записи; где read-back невозможен.
3. Работает ли temp-каталог с явным DACL для elevated-child (тот же
   пользователь и over-the-shoulder другой админ-аккаунт), какие у child
   `GetTempPathW`/cwd/окружение, доступен ли абсолютный request-путь.
4. Что возвращает `ShellExecuteExW(runas)` (успех/`ERROR_CANCELLED`/PID/exit
   code), какие `TokenElevation` у процессов, виден ли и на переднем ли плане
   TaskDialog elevated-child относительно отключённого родителя.
5. Как ведёт себя безопасная уборка на reparse point/junction и как
   классифицируется `\\?\`/device/UNC в `win_path_media_class`.

## 2. Пробник

Отдельный проект вне репозитория: `E:\cpp\work\elevate_probe\`
(`CMakeLists.txt`, `src/main.cpp`, `scripts/`), сборка VS CMake из
`build.bat`-окружения. Консольный exe (`elevate_probe.exe`), без GUI-окна,
кроме режима проверки TaskDialog.

Точность кодов и сборка:

- В пробник компилируется **фактический** `src/platform/win32/win_file_io.c`
  из checkout (commit hash фиксируется в отчёте), include-пути
  `E:/cpp/work/bred4/src`; предоставляется stub `win_log` (сигнатуры из
  `win_log.h`), флаг `_CRT_SECURE_NO_WARNINGS`. Если фактическая сборка
  оказывается несовместимой, это фиксируется в отчёте и функции копируются
  дословно с указанием hash; молчаливого расхождения нет.
- Зеркальный прогон стадий с теми же операциями: temp open → write →
  `FlushFileBuffers` → `ReplaceFileW` → `MoveFileExW` → direct-write;
  логируются оба кода replace/move, код temp-open и итоговый `out_err`
  фактической `win_file_write_atomic`; результаты сверяются на идентичном
  fixture.
- Кандидатская `WinFileIdentity` (`CreateFileW(FILE_READ_ATTRIBUTES)` +
  `GetFileInformationByHandle`) реализуется в пробнике по проектируемому
  контракту.

Режимы exe:

- `probe run --work <dir> --elevated-helper <path> --payload <file>` —
  сценарии S1–S3/S5 под текущим токеном; лог `probe.log`/`probe.json`
  с колонками «гипотеза/ожидание» и «факт».
- `elevated-write --target <path> --payload <file> [--result <file>]
  [--expect-create]` — helper под elevated/admin токеном: пишет payload
  через `win_file_write_atomic` (или `CREATE_NEW`-режим для A2), логирует
  user, token elevation, session, `GetCurrentDirectoryW`, `GetTempPathW`,
  `%TEMP%`/`%TMP%`, доступ к parent temp-каталогу/target, создаёт result
  `CREATE_NEW`.
- `identity-get --target <path>` — замеры `CreateFileW`/атрибутов/identity.
- `cleanup-test --dir <dir>` — алгоритм уборки на fixture с
  reparse/junction/лишним файлом.
- `token` — печать `TokenElevation`, ошибки `GetTokenInformation`.
- `confirm --target <path> --size <n> [--owner <hwnd>]` — TaskDialog
  elevated-child для проверки видимости/фокуса (ручной/интерактивный шаг).

## 3. Сценарии

Во всех сценариях фиксируется контрольный хэш target до/после probe;
`GENERIC_WRITE`-проба в S2 делается `OPEN_EXISTING` без
`TRUNCATE_EXISTING`/записи и не должна менять атрибуты/байты (кроме
сценариев, где helper пишет).

### S1. Коды записи и identity (ACL/блокировки)

Для каждого сценария: `win_file_write_atomic` `out_err`, стадия, оба кода
replace/move, код/успех direct-write, `GetFileAttributesW` и атрибуты из
handle, `identity-get` (success/error/`exists`), очистка temp-файла,
содержимое/хэш target после попытки.

| ID | Сценарий |
|---|---|
| A1 | Существующий файл в `C:\Program Files\Bred4Probe\` (ACL по умолчанию), non-elevated |
| A2 | Отсутствующий файл в `C:\Program Files\Bred4Probe\`, non-elevated |
| A3 | Файл в user-writable каталоге с явным deny-write ACE (read разрешён), non-elevated |
| A4 | Файл с deny-read+write ACE для пользователя, non-elevated |
| A5 | Read-only файл (`FILE_ATTRIBUTE_READONLY`) в writable каталоге |
| A6 | Locked by writer; отдельные процессы/потоки-держатели с фиксированными share-режимами, handle держится до конца вызова: (a) share READ; (b) share READ+WRITE без DELETE; (c) share READ+WRITE+DELETE; (d) повтор после снятия блокировки |
| A7 | Target — существующий каталог |
| A8 | Hardlink target (две ссылки) |
| A9 | Path через directory junction; отдельно symlink на файл (symlink создаётся elevated-админом в fixture, standard token только пишет/читает через него) |
| A10 | Symlink на read-only файл: `GetFileAttributesW` vs атрибуты из handle |
| A11 | Тот же набор A1/A2/A5 под elevated-admin helper |
| A12 | Новый файл в каталоге с урезанным ACL: (a) traverse/list разрешён, file-read запрещён, create запрещён; (b) каталог админ-only, read файла пользователю недоступен; (c) каталог с create-запретом, но read файла разрешён. Плюс пометки `selectable-in-save-dialog`/`openable-by-editor` |

### S2. Права родителя и Q9 (read-back)

Для elevation-триггерных сценариев (A1, A2-new, A3, A4, A12 и new file в
Program Files после записи helper'ом) не-elevated родитель фиксирует до и
после elevated-write:

- `CreateFileW(FILE_READ_ATTRIBUTES)` — успех/код;
- `CreateFileW(GENERIC_READ)` + чтение и побайтовое сравнение с payload —
  успех/код;
- `GetFileInformationByHandle` (volume/file index/size/mtime);
- `GetFileAttributesW`;
- `GENERIC_WRITE` open probe (без записи/truncate) — успех/код;
- атрибуты/ACL после `ReplaceFileW` (сохранён ли DACL, creation time, ADS/
  MOTW — где применимо);
- пометка `openable-by-editor`/`selectable-in-save-dialog`.

Результат S2 — таблица «сценарий → родитель читает target после записи
(child) да/нет → код ошибки → применимость в реальном сценарии». На её
основании принимается fallback Q9.

### S3. Temp-каталог, DACL, cross-account

- Parent (standard token) создаёт `%TEMP%\bred4-elevate-<random>` через
  `CreateDirectoryW` с явным DACL (current user + SYSTEM + Administrators;
  SDDL пишется в лог), пишет request/payload/result, логирует
  `GetTempPathW` и ошибки.
- Elevated helper (тот же пользователь, где возможно; и отдельный
  admin-аккаунт в VM — имитация over-the-shoulder) читает request/payload,
  пишет result `CREATE_NEW`, логирует доступ, свой `GetTempPathW`/cwd/
  TEMP; проверяется доступ по абсолютному request-пути.
- Проверяется отказ `CREATE_NEW` при заранее созданном result
  (`ERROR_FILE_EXISTS`, child не перезаписывает) и доступ parent к
  созданному child result; parent удаляет файлы/каталог (уборка).
- `cleanup-test`: старый каталог с известными файлами удаляется; каталог с
  лишним файлом — лишний файл не удаляется; заранее созданный junction
  `bred4-elevate-*` на victim-каталог с маркерным файлом — маркер не
  удаляется; reparse-файл внутри не разыменовывается.

### S4. Процесс, UAC, фокус

Автоматически (в VM/PS Direct без UAC-диалога):

- `token`: значения `TokenElevation` у standard token и elevated admin;
- запуск `elevated-write` от admin-helper над стандартным пользователем
  (over-the-shoulder аналог), доступ к temp/target, контекст child.

Ручной интерактивный чек-лист (`manual-pending`, если агент не может
пройти UAC secure desktop):

- `ShellExecuteExW(runas)` из standard user интерактивной сессии:
  Cancel в UAC → FALSE + `GetLastError()==ERROR_CANCELLED`; Continue →
  `hProcess`/PID/`GetExitCodeProcess`, время; child helper пишет контекст;
- `confirm`: TaskDialog поверх отключённого родителя, варианты без owner /
  owner HWND родителя / `AllowSetForegroundWindow`, возврат фокуса.

### S5. Пути и media-class

- `win_path_media_class` для `C:\x`, `\\?\C:\x`, `\\.\C:\x`, UNC в обоих
  слэшах, относительного пути, пустой строки; `win_path_is_absolute_lexical`
  для тех же. В отчёте — вывод для продукта: нормализовать
  `win_path_lexical`/снять `\\?\` до проверки media и валидировать media в
  child.
- `win_file_identity` для missing/access denied/directory.

## 4. Стенды и последовательность

1. **Host (текущий non-elevated token `KLUG\admin`, Users)** — сценарии в
   user-writable fixture-каталоге (`temp\elevate_probe\...`): A3–A10,
   A12, S3 (parent/cleanup), S5. На хосте не запускать UAC-диалог без
   пользователя.
2. **VM `bred4win32-...`** (Hyper-V clone, PowerShell Direct под `ciadmin`
   admin): подготовка `C:\Program Files\Bred4Probe\`; создать локального
   standard user `elevprobe`; non-elevated прогон — через scheduled task с
   `LogonType Password` (без интерактивного рабочего стола, только
   FS/ACL); elevated helper — от `ciadmin` через PowerShell Direct
   (over-the-shoulder аналог). После прогона удалить fixture-каталоги,
   задачи и пользователя `elevprobe`.
3. **Интерактивный UAC/TaskDialog** — ручной чек-лист `shell-run`/
   `confirm` с точными командами; результаты помечаются `manual-pending`
   и не выдаются за автоматические.

Команды сборки/запуска и сырые логи складываются в
`E:\cpp\work\elevate_probe\out\` и копируются в отчёт.

## 5. Отчёт и критерии

Отчёт: `docs/notes/probe_save_elevation_2026-12-19.md`:

- таблицы S1–S5 с колонками «ожидание/гипотеза» и «факт», коды без
  догадок (`n/a` с причиной);
- явный ответ Q9: во всех ли elevation-сценариях родитель читает target;
  если нет — сценарий и рекомендуемый fallback (preflight-отказ /
  CRC+identity child / иной) с обоснованием;
- выводы для guard'ов, temp/DACL, ShellExecuteExW, child-диалога;
- итоговая таблица «что это меняет в плане реализации» (коды guard'ов,
  Q9/fallback, temp, media, ручные шаги);
- список `manual-pending` с командами и шагами.

Критерий завершения S0: все автоматизируемые сценарии дали фактический
результат; ручные UAC-шаги либо выполнены, либо явно перечислены как
pending; решения плана обновлены по результатам.

## 6. Вне пробы

- Изменения кода `bred4`, unit-тесты, UI-интеграция, recovery/MRU.
- Полная ручная приёмка фичи (после реализации).
- Шифрование payload (backlog), long paths.
