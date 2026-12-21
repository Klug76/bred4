# План: сохранение с повышением прав (Save elevation, UAC)

Статус: ред. 3 — реализовано 21.12 по pipe-варианту (см.
`docs/notes/plan_probe_pipe_save_elevation_2026-12-19.md`); §3–§4
(временные файлы/%TEMP%/CRC32) заменены на named pipe, SHA-256,
PID-binding, Tier 1/Tier 2 проверку и подтверждение child. Код:
`win_elevate.[ch]`, `win_file_io.[ch]`, `win_main_save.c`, `win_cli.[ch]`,
`win_main.c`, тесты `test_elevate_win32`; автоматизированная VM-приёмка S9
(21.12) — PASS, см. `docs/notes/vm_save_elevation_2026-12-21.md`; ручная
UAC secure-desktop приёмка в VM — pending. Дата: 2026-12-19.
Основание: backlog `docs/PLAN.md:1392`, аудит
`docs/notes/audit_backlog_2026-11-23.md:55-56`, аудит плана
`docs/notes/audit_plan_save_elevation_2026-12-19.md`, план и аудит пробы
`docs/notes/plan_probe_save_elevation_2026-12-19.md`,
`docs/notes/audit_plan_probe_save_elevation_2026-12-19.md`.

## 1. Цель и границы

Дать пользователю явный путь сохранить текущий документ в файл, который
запрещён ACL текущему процессу, без выхода из редактора и потери
несохранённых данных. Молчаливое повышение прав запрещено; UAC и
подтверждение elevated-child обязательны на каждом сохранении защищённого
файла (без кэша разрешений).

Не входит:

- автоматический retry с `runas` без действия пользователя;
- постоянный elevated-режим или повышение прав самого процесса;
- запись в read-only target (в v1 только Save As; снятие read-only — позже);
- UNC/сетевые и mapped-remote пути;
- long paths >MAX_PATH;
- Mac/Linux;
- шифрование payload (`CryptProtectData` — backlog, см. §12).

## 2. UX

Триггер — `BRD_FILE_ERR_ACCESS_DENIED` от обычной записи
(`write_and_commit_meta`, `win_main_save.c:137`) при условиях:

- процесс не elevated (`TokenElevation == 0`; ошибка
  `GetTokenInformation` → elevation не предлагается, обычный тост);
- target — локальный fixed/ramdisk (`win_path_media_class` после
  нормализации `win_path_lexical`; `\\?\`/device/relative отклоняются);
- target не read-only (read-only → отдельное сообщение и Save As);
- target не каталог; атрибуты и read-only берутся из открытого handle;
- baseline identity снят до показа диалога (ошибка `identity_get`, кроме
  `FILE_NOT_FOUND`/`PATH_NOT_FOUND`, прекращает предложение).

Первый раз для target в текущем документе/процессе показывается диалог
(`dlg_buttons`, default Cancel):

```
Cannot save file
<brief-path>: access is denied.

[Save with administrator rights] [Save As...] [Cancel]
```

- **Save with administrator rights** — запуск UAC и elevated-child.
- **Save As...** — `save_as_flow_at(failed_path)` (диалог открывается на
  отклонённом пути, а не на старом пути документа).
- **Cancel** — документ dirty, без второго тоста.
- При обычном mtime-конфликте `doc_save` его диалог показывается как
  раньше до предложения elevation.

После первого **успешного** elevated-save (проверка+commit) для этого
target (в памяти процесса/документа, не в settings) запоминается, что
родительский диалог уже показан: при следующем Ctrl+S на тот же target
родительский диалог не показывается — сразу `ShellExecuteExW(runas)`.
Флаг сбрасывается на новом документе/загрузке/смене пути; при UAC cancel,
Cancel в child, `changed`, `write_failed` или ошибке проверки флаг не
ставится и следующий Ctrl+S снова показывает диалог с Save As.

Подтверждение в elevated-child показывается **всегда** (первое и все
последующие сохранения): полный путь, размер, «replacing existing file» /
«creating new file», Continue/Cancel (default Cancel).

Матрица отмен/ошибок:

- отмена UAC (`ShellExecuteExW` → `ERROR_CANCELLED`) — тихо, dirty;
- Cancel в child-подтверждении (`status=cancelled`) — тихо, dirty;
- `changed` — тост `The file changed on disk and was not saved. Press
  Ctrl+S again to resolve.`, dirty, без авто-открытия конфликт-диалога;
- `write_failed`/`protocol_error`/ошибка запуска/ошибка проверки target/
  `not_elevated` — тост с причиной, dirty;
- общий тост `Cannot save file` при показе диалога elevation не
  показывается.

На время ожидания после выбора действия главное окно отключается
(`EnableWindow(FALSE)`), курсор `IDC_WAIT`, `win_modal_enter/leave` +
busy-guard для `WM_CLOSE`/команд/дропа; ожидание идёт с прокачкой
сообщений (`MsgWaitForMultipleObjectsEx`), ввод не принимается. Блокируется
только сам `ShellExecuteExW(runas)` на фазе UAC. Прогресс-диалога в v1 нет.
Каждое сохранение защищённого файла снова вызывает UAC.

Успех: те же последствия, что у обычного save: `win_session_save_committed`,
`brd_doc_mark_saved`, `recovery_forget`, `mru_touch_current`,
`doc_ui_refresh`, предупреждения encoding/BOM/EOL; только после проверки
target родителем.

## 3. Поток

```
doc_save / save_as_flow
  serialize -> bytes, stats
  win_file_write_atomic
    ok -> commit meta, free
    access denied:
      capture baseline identity до диалога (иначе обычный тост)
      [если target ещё не помечен как показанный — диалог]
        Save As -> save_as_flow_at(failed_path)
        Cancel -> keep dirty
        elevated ->
          temp dir %TEMP%\bred4-elevate-<crc/csprng>
            explicit DACL (user + SYSTEM + Administrators)
          write request (baseline, payload_size, payload_crc32) + payload
          ShellExecuteExW(self, quoted "--elevated-save <request>",
                          runas, SEE_MASK_NOCLOSEPROCESS)
            UAC cancel -> cleanup, keep dirty silently
          modal-wait (MsgWaitForMultipleObjectsEx, main disabled)
          GetExitCodeProcess; read strict result.txt
          require exit==0 && status==ok
          parent read-back target: bytes == bytes (fail-closed)
          mark target as seen (in-memory)
          commit meta, warnings, recovery forget, MRU, UI
          cleanup temp (payload, request, result, dir)
          else: toast, keep dirty
```

Temp-каталог: имя CSPRNG (`BCryptGenRandom`/SystemFunction036), создание
`CreateDirectoryW` с явным DACL; при неспособности создать защищённый
каталог — отказ от elevation. Каталог/файлы удаляет родитель в cleanup;
при неудаче остаются и убираются стартовой уборкой `bred4-elevate-*`
старше 24 часов: только известные имена протокола, без обхода
reparse point/junction, RemoveDirectoryW без рекурсии.

## 4. Протокол

`request.bin` — фиксированная полевая сериализация (без сырого struct
dump), little-endian:

```
char     magic[8]        "BRD4ELV1"
uint32_t version         1
uint32_t flags           bit0 target_existed
WCHAR    target[MAX_PATH] (NUL-терминированный, валидируется)
uint64_t payload_size
uint64_t baseline_size
uint64_t baseline_mtime  (FILETIME as u64)
uint32_t baseline_volume
uint64_t baseline_index  (high<<32 | low)
uint32_t payload_crc32   (brd_crc32_update/final)
uint32_t reserved[3]
```

`payload.bin` — байты `brd_doc_serialize`. `result.txt` — strict ASCII:

```
v1
status=ok|changed|write_failed|cancelled|bad_request|not_elevated
winerr=<число>
```

Exit code обязателен (`ok=0`, остальные статусы — ненулевые). Родитель не
считает успехом отсутствующий/битый result или ненулевой exit; `result.txt`
создаётся child с `CREATE_NEW` и читается с лимитом/строгим форматом.
`bad_request`/`not_elevated` ничего не пишут и не перезаписывают чужой
result. Лимиты: request == точному размеру, payload_size == размеру
payload и в пределах допустимого (с учётом UTF-16-раздутия
`BRD_MAX_FILE_SIZE`).

## 5. Elevated child

CLI: внутренний флаг `--elevated-save <request>`, добавляется
`WIN_CLI_MODE_ELEVATED_SAVE` в `win_cli.h`, поле
`elevated_request[MAX_PATH]` в `WinCliOptions`. Флаг эксклюзивен со всеми
флагами печати/позиционным файлом/прочими опциями (ошибка парсинга,
`fatal`), в usage не выводится. `wWinMain` обрабатывает режим до
`win_session_init`/`win_prefs_load`/`win_dark_init`/создания окна/
`activate_existing`/recovery/лога: child не пишет лог рядом с exe, не
читает recovery, не трогает MRU/prefs.

Порядок child:

1. Проверить `TokenElevation`; если 0 — `status=not_elevated`, exit != 0,
   без чтения payload/диалога.
2. Прочитать/провалидировать request (magic/version/flags/размерство/
   target/лимиты) и payload с проверкой `payload_crc32` целиком в память.
3. Показать подтверждение (полный путь, размер, replacing/creating).
   Cancel → `status=cancelled`.
4. Открыть target:
   - `target_existed=1`: открыть handle с `GENERIC_READ|GENERIC_WRITE`,
     share `READ|WRITE|DELETE`, проверить volume/file index/size/mtime по
     `GetFileInformationByHandle` (baseline); при несовпадении —
     `status=changed`, ничего не писать. Писать через этот же handle
     (direct truncate/write) или атомарно: temp sibling + `ReplaceFileW`
     при открытом handle с share delete, затем проверка; без повторного
     открытия пути `win_file_write_atomic`.
   - `target_existed=0`: `CreateFileW(..., CREATE_NEW)`, запись в
     полученный handle; `ERROR_FILE_EXISTS` → `status=changed`; не
     использовать `win_file_write_atomic`/`REPLACE_EXISTING`.
   - Проверка target пути: абсолютный lexical, локальный fixed/ramdisk,
     не каталог, не `\\.\`/`\\?\`, не пустой.
5. Записать `result.txt` (`CREATE_NEW`); ошибка создания result — ненулевой
   exit (не перезаписывать); выйти с кодом статуса.

## 6. Target identity и запись

`WinFileIdentity` — в `win_file_io.[ch]`:

```
typedef struct {
    bool     exists;
    uint64_t size;
    uint64_t mtime;      /* FILETIME */
    uint32_t volume;
    uint64_t index;      /* nFileIndexHigh<<32 | nFileIndexLow */
} WinFileIdentity;

bool win_file_identity_get(const WCHAR *path, WinFileIdentity *out,
                           DWORD *out_err);
bool win_file_identity_equal(const WinFileIdentity *a,
                             const WinFileIdentity *b);
```

`exists=false` только для `ERROR_FILE_NOT_FOUND`/`ERROR_PATH_NOT_FOUND`;
остальные ошибки (`ACCESS_DENIED`, каталог, sharing) — ошибка, отказ от
elevation. `GetFileInformationByHandle` через `CreateFileW(FILE_READ_ATTRIBUTES,
share all, OPEN_EXISTING)`; атрибуты read-only берутся из того же handle.
Hardlink/reparse: семантика direct-write сохраняется (не атомарно — паритет
с текущим поведением; при `write_failed` original может быть частично
изменён).

## 7. Точки интеграции

| Файл | Что меняется |
|---|---|
| `win_main_save.c:137` | доступ-паттерн: baseline, диалог/флаг seen, orchestration; подавить общий тост до диалога; освобождать bytes на всех ветках; qpc-метрика без времени UAC |
| `win_main_save.c:233/278` | `save_as_flow_at(path)`; конфликт-логика без изменений |
| `win_main_internal.h` | `DLG_BTN_ELEVATE`, прототипы elevate/save_as_at |
| новый `win_elevate.[ch]` | request/result, temp dir + DACL, ShellExecuteExW/wait, verify, cleanup, `WinElevateOps` (launch/read_result/identity_get/temp_root/clock/rng) |
| `win_file_io.[ch]` | `WinFileIdentity`, get/equal; handle-safe write helper для child |
| `win_cli.[ch]` + `win_main.c:1711` | `--elevated-save`, mode, early child до session/prefs/log |
| `win_main.c` | `MsgWaitForMultipleObjectsEx` modal-wait, busy-guard/EnableWindow |
| `CMakeLists.txt` | `win_elevate.c` в `bred4` и тестовый таргет; новые тесты |
| `tests/check_fs_policy.cmake` | `win_elevate.c` в `fs_owner_paths` и allowlist обёрток |
| `tests/check_test_hermetic.cmake` | новые тесты без запрещённых API |
| `docs/ARCHITECTURE.md` | save elevation, CLI mode, protocol, security notes |
| `docs/notes/probe_save_elevation_2026-12-19.md` | отчёт S0, Q9 |

Тестовый шов: оркестровка «write → access denied → offer → elevate →
verify → commit» выносится в тестируемую функцию/модуль с `WinElevateOps`
(fake launch копирует payload/эмулирует changed/cancelled/write_failed/
not_elevated/поддел result; temp_root/clock/rng инжектируются). Production
ops — реальный `ShellExecuteExW` + CSPRNG.

## 8. Тесты и приёмка

S0 (до кода) — проба по отдельному плану/аудиту:
`docs/notes/plan_probe_save_elevation_2026-12-19.md`,
`docs/notes/probe_save_elevation_2026-12-19.md`. Вопрос Q9 (read-back
родителя при недоступном чтении) закрывается по её результатам.

Unit/win32 (hermetic, без реального UAC):

- request/result write/read/validate: magic/version/flags/target/
  payload_size/crc32/baseline; битый/короткий/лишний → bad_request;
- result строгий, exit code mapping, отсутствующий/поддельный result;
- identity: same file; mtime/size/index; missing vs access denied vs
  directory; hardlink/reparse/symlink attrs;
- fake launcher и оркестровка:
  - ok: payload в target, verify проходит, commit meta, dirty=false,
    seen-флаг выставлен;
  - changed/write_failed/cancelled/not_elevated/protocol_error/verify
    failed: target не тронут (или fail-closed), dirty=true, seen не
    выставлен, тост/тихий по матрице;
  - повторный save: первый раз диалог, после ok диалог пропущен,
    child-подтверждение каждый раз (через seam);
- guard'ы: already elevated, read-only (Save As), remote/removable,
  sharing violation без elevation, `\\?\`/device/relative путь;
- temp cleanup: ok/changed/cancelled; занятый handle; stale уборка без
  обхода reparse/junction; CREATE_NEW result; DACL failure;
- CLI: `--elevated-save` эксклюзивность/значение/нет в help;
- `test_cli_win32`, `test_file_io_win32`, `test_hermetic`.

VM GUI (Hyper-V, standard user + UAC on; UAC secure desktop и child-
подтверждение — ручная интерактивная приёмка, не `accept_vm` headless):

1. Program Files fixture: Ctrl+S → первый диалог → UAC → child Continue →
   файл совпадает, dirty снят, recovery пуст, MRU обновлён, temp удалён.
2. Повторный Ctrl+S того же файла → без родительского диалога, сразу UAC;
   child-подтверждение снова показано.
3. Cancel в UAC → тихо, dirty; следующий save снова с родительским
   диалогом (если успеха ещё не было).
4. Cancel в child → тихо, dirty.
5. target изменён другим процессом во время ожидания → `changed`, тост,
   файл не перезаписан, dirty, без авто-диалога.
6. Read-only → нет elevation, есть Save As.
7. Sharing violation → нет elevation.
8. Already elevated → обычный тост.
9. Hardlink/reparse/junction target.
10. `\\?\`/UNC/device → нет elevation.
11. Read-back failure/verification error → fail-closed (после S0).
12. Закрытие окна во время диалога/ожидания: WM_CLOSE не виснет/не
    теряет dirty.

## 9. Безопасность и остаточные риски

- **Same-user tampering**: любой процесс того же пользователя может
  запустить `bred4.exe --elevated-save` или менять файлы в `%TEMP%`.
  Случайное имя каталога и `CREATE_NEW` от этого не защищают; обязательная
  мера — подтверждение в child на каждом сохранении с полным путём, плюс
  обязательный exit code + строгий result + проверка target родителем.
- Payload plaintext в `%TEMP%`; каталог с явным DACL, cleanup; шифрование
  (`CryptProtectData`) в backlog (DPAPI CurrentUser ломает over-the-shoulder,
  Machine scope не защищает от других локальных пользователей).
- UAC secure desktop нельзя автоматизировать SendInput/WAD — ручная
  приёмка.
- Нет таймаута ожидания child: при подтверждении в child таймаут создал бы
  расхождение (файл записан, родитель считает failed); modal-wait с
  прокачкой сообщений, завершение child — единственный выход.
- `ShellExecuteExW` блокирует UI-поток на UAC — ожидаемо для save.
- Read-only атрибуты/ACL не меняются, backup target не делается.
- Hardlink/reparse direct-write не атомарен (паритет).
- На каждое сохранение — новый UAC, без кэша.

## 10. Этапы

1. **S0. Проба** (план/аудит пробы; отчёт; решения Q9).
2. **S1. Протокол и child (headless)**: WinFileIdentity, handle-safe child
   write, request/result/CRC/DACL temp, `--elevated-save`, early wWinMain,
   unit/fake tests.
3. **S2. Parent UX**: диалог первого показа/seen-флаг, Save As с путём,
   ShellExecuteExW, modal-wait, commit/verify, cleanup; fake launcher
   tests; guards.
4. **S3. Безопасность и приёмка**: startup cleanup, test_hermetic,
   `test.bat fast`, `gate.bat`, ручная интерактивная VM-приёмка UAC,
   ARCHITECTURE, memo/backlog.

## 11. Критерии приёмки

- Обычный save не меняет поведение/скорость.
- Elevation только на локальный не-read-only access denied, не-elevated,
  по явному действию; на каждом сохранении — UAC + child-подтверждение.
- After ok: файл побайтово равен serialized bytes, проверен родителем
  (fail-closed), dirty снят, recovery/MRU/UI обновлены, temp удалён;
  первый диалог показан, повторный пропущен (seen in-memory).
- After cancel/changed/failure: файл не изменён (кроме hardlink/reparse
  parity), dirty, причина понятна; seen не выставлен при неуспехе.
- Нет циклов runas, нет молчаливого повышения, нет перезаписи при changed.
- `gate.bat` зелёный; ручная UAC-приёмка в VM пройдена.

## 12. Открытые решения

Закрыто grilling 2026-12-19: Q1–Q25 (см. решения в §2–§9);
единственный ожидающий пункт — **Q9 fallback** для read-back родителя при
недоступном чтении target: решение принимается по отчёту S0
(`docs/notes/probe_save_elevation_2026-12-19.md`). Шифрование payload
вынесено в backlog `docs/PLAN.md`.
