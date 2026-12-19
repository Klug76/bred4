# Отчёт пробы save elevation (S0) — 2026-12-19

**Вход:** `docs/notes/plan_probe_save_elevation_2026-12-19.md` (ред. 2),
`docs/notes/audit_plan_probe_save_elevation_2026-12-19.md`,
`docs/notes/plan_save_elevation_2026-12-19.md`.
**Пробник:** `E:\cpp\work\elevate_probe\` (вне репозитория, console exe,
статический CRT, компилируется фактический
`src/platform/win32/win_file_io.c` из HEAD `b0d58c68` + stub `win_log`).
**Логи:** `E:\cpp\work\elevate_probe\out\host4\` (host) и
`out\vm3\` (VM).

## 1. Стенды

- **Host:** `KLUG\admin`, filtered non-elevated: `token_ok=1 elevated=0
  admin_group=0 session=1`, temp `C:\Users\admin\AppData\Local\Temp`.
  Сценарии A3–A10/A12/S3/S5 в user-writable каталоге.
- **VM (Hyper-V clone `bred4win32-20261219-153927-01`):**
  - standard user `WIN-2H1MNBH5924\elevprobe` (создан локально, не admin):
    `elevated=0 admin_group=0 session=1`, temp
    `C:\Users\ELEVPR~1\AppData\Local\Temp`, cwd `C:\testshare\elevate`;
    запуск через `CreateProcessWithLogonW` из сессии 1 (`run-as`).
  - elevated admin `ciadmin` через PowerShell Direct (аналог
    over-the-shoulder): `elevated=1 admin_group=1 session=0`, cwd
    `C:\Users\ciadmin\Documents`, temp `C:\Users\ciadmin\AppData\Local\Temp`.
- Fixtures VM: `C:\Program Files\Bred4Probe\` (ACL Program Files, Users RX),
  `restricted_create` (elevprobe deny write на каталог; чтение файлов
  разрешено), `restricted_no_read` (elevprobe: список/обход разрешён, deny
  `ReadData` с `ObjectInherit` на файлы, create запрещён), `C:\ElevateWork`
  (рабочий каталог standard user).
- Пробник и фикстуры после прогона удалены из VM; пользователь `elevprobe`
  и задача-обёртка удалены.

**Отклонения/ограничения прогона:**
- Temp-каталог в S3 создавался в рабочем корне (`work\bred4-elevate-*`), а
  не в реальном `%TEMP%` (чтобы логи и фикстуры лежали рядом); проверялся
  явный DACL, а не ACL `%TEMP%`. `GetTempPathW` обоих пользователей
  зафиксирован в логах.
- Elevated-helper запускался через PowerShell Direct (`session 0`), а не
  через UAC/`ShellExecuteExW`; это проверяет межпользовательский доступ к
  файлам/DACL, но не интерактивный desktop/UAC.
- Symlink-файл/A10 (symlink на read-only) не проверены: host non-elevated не
  имеет `SeCreateSymbolicLinkPrivilege`, в VM symlink-фикстура не
  создавалась. Junction проверен.
- Интерактивный `ShellExecuteExW(runas)` (UAC cancel/continue, PID/exit
  code) и TaskDialog elevated-child (видимость/фокус/возврат фокуса) —
  **manual-pending** (см. §6).
- Первый прогон с `icacls /deny ...:(W)` показал, что простой `W` включает
  `READ_CONTROL`/`SYNCHRONIZE` и блокирует чтение; дальнейшие файловые ACL
  строились через .NET `FileSystemAccessRule` с гранулярными правами.

## 2. S1. Коды `win_file_write_atomic` по стадиям

Формат: `actual` — результат фактической функции (`out_err`, kind/tag);
стадии — зеркальный прогон на идентичном fixture (оба кода
`ReplaceFileW`/`MoveFileExW` и direct-ветка). Все успешные записи дают
`temp_leftover_count=0`; исходный `target` после ошибок не изменён.

| ID / сценарий | Где | actual | temp open / write | replace / move / direct | Примечание |
|---|---|---|---|---|---|
| A1 PF existing | VM standard | `err=5`, kind=3 access_denied | 5 (temp) → direct: open 5 | replace/move не достигнуты | pre: attrs ok, read ok, write_open=5 |
| A2 PF new | VM standard | `err=5`, kind=3 access_denied | 5 (temp) → direct: open 5 | — | pre: not found (err=2) |
| A3 deny write (granular `WriteData, AppendData, WriteAttributes, WriteExtendedAttributes`) | host | `ok`, err=0 | 0 / ok | replace=0 | Save проходит через `ReplaceFileW`, DACL (deny write) сохраняется: post read_equal=1, write_open_err=5 |
| A3b deny write+delete (granular + `Delete`) | host | `err=5`, kind=3 | 0 / ok | replace=5, move=5 | pre read_ok=1, write_open=5; target не изменён |
| A3b тот же ACL, но каталог work даёт пользователю `F` (включая FILE_DELETE_CHILD) | VM standard | `ok`, err=0 | 0 / ok | replace=0 | post read_equal=1, write_open_err=5; `ReplaceFile` удаляет/заменяет child по праву каталога |
| A4 deny read+write (`ReadData, WriteData, AppendData, WriteAttributes, WriteExtendedAttributes`) | host | `ok`, err=0 | 0 / ok | replace=0 | pre read_err=5, attr_open ok, identity ok; post read_err=5, size=1048 — запись состоялась, DACL сохранён |
| A4b deny read+write+delete | host | `err=5`, kind=3 | 0 / ok | replace=5, move=5 | pre: attrs/identity ok (`FILE_READ_ATTRIBUTES`), read_err=5, write_open=5; target не изменён |
| A4b тот же ACL, каталог work с `FILE_DELETE_CHILD` | VM standard | `ok`, err=0 | 0 / ok | replace=0 | post read_err=5 (ACL сохранён), size=1048 |
| A5 read-only (`FILE_ATTRIBUTE_READONLY`) | host + VM | `err=5`, kind=3 | 0 / ok | replace=5, move=5 | attrs handle/GetFileAttributesW=0x21; temp удалён |
| A6 lock: holder share READ (host) | host | `err=32` (in_use) | 0 / ok | replace=32, move=5 | не access_denied |
| A6 lock: holder share READ+WRITE (host + VM) | host, VM | `err=32` (in_use) | 0 / ok | replace=32, move=5 | после release повтор: `ok`, replace=0 |
| A6 lock: holder share READ+WRITE+DELETE (host) | host | `ok`, err=0 | 0 / ok | replace=0 | — |
| A7 target — каталог | host | `err=5`, kind=3 | temp open 0 / ok | replace=5, move=5 | `identity_get` → err=5 (не `exists=false`!), temp удалён; guard обязан отсечь каталог |
| A8 hardlink target | host | `ok`, err=0 | — | direct (in_place=1), open=0 | оба имени содержат новые байты (read_equal=1) |
| A9 path через junction | host + VM | `ok`, err=0 | 0 / ok | replace=0 | реальный target обновлён (read_equal=1) |
| A12a create-denied каталог (deny `WriteData, AppendData`) | host | `err=5`, kind=3 | temp 5 → direct open 5 | — | pre: missing err=2 |
| A12a PF `restricted_create\new.txt` | VM standard | `err=5`, kind=3 | temp 5 → direct open 5 | — | после admin create: read_equal=1, write_open=5 |
| A11 elevated admin write (PF existing/new, restricted dirs, admin target) | VM admin | `ok` (atomic / create-new) | — | — | child читает/пишет; ACL после replace у PF сохранён; deny-read ACL сохраняется |

**Выводы S1:**
- `ERROR_ACCESS_DENIED` (5) приходит из двухместной ветки temp→direct (PF
  existing/new, protected dir) и из обеих веток replace/move (read-only,
  deny write+delete в каталоге без DELETE_CHILD).
- Sharing/lock даёт `ERROR_SHARING_VIOLATION` (32), kind `in_use` — в
  `ACCESS_DENIED` не превращается.
- Файловый deny-write/read ACL сам по себе часто **не** приводит к отказу
  `win_file_write_atomic`: `ReplaceFileW`/`MoveFileExW` заменяют файл, если
  позволяют права на каталог/DELETE, и сохраняют старый DACL. Это важно для
  Q9: после успешной записи родитель может остаться вообще без права чтения
  (A4/A4b/A12), а не только без права записи.
- Target-каталог и read-only дают err=5; оба случая обязаны быть отсечены
  guard'ами до предложения elevation (каталог — проверка attrs/identity;
  read-only — атрибут из handle/GetFileAttributesW).
- Hardlink/junction сохраняют существующую семантику direct/replace.

## 3. S2. Права родителя до/после elevated-записи (Q9)

VM: standard user `elevprobe`, admin helper `ciadmin` пишет, затем standard
читает обратно и сравнивает с payload (1048 байт, FNV-1a `56CAE489D1393E7A`).

| Target (до записи) | attrs/identity | read до | admin write | read после | write_open после | Применимость |
|---|---|---|---|---|---|---|
| `C:\Program Files\Bred4Probe\target.txt` | attrs 0x20, identity ok | ok, 24 байта | ok (replace) | ok, equal=1 | err=5 | реальный документ, открытый до сохранения |
| `...\new.txt` (new) | missing (err=2) | err=2 | ok (CREATE_NEW) | ok, equal=1; attrs 0x20, identity ok | err=5 | Save As в Program Files |
| `...\restricted_create\new.txt` (new) | missing | err=2 | ok (CREATE_NEW) | ok, equal=1; write_open=5 | err=5 | каталог с запретом create, но наследуемым read |
| `...\restricted_no_read\existing.txt` | attrs 0x20, identity ok, attr_open ok | **err=5** | ok (replace) | **err=5**; attrs/identity/attr_open ok | err=5 | документ мог быть открыт только до смены ACL; файл недоступен на чтение |
| `...\restricted_no_read\new.txt` (new) | missing | err=2 | ok (CREATE_NEW) | **err=5**; attrs/identity/attr_open ok | err=5 | гипотетический Save As в каталог, где наследуемый ACL запрещает чтение файлов; выбор через диалог не подтверждён (листинг из-под standard user в логе пуст) |
| `C:\ElevateWork\work\admin_write_deny_wd_a.txt` (standard create с deny write+delete) | attrs ok | read ok, write_open=5 | ok (replace админом) | ok, equal=1 | err=5 | ACL (deny write+delete) сохранён, read разрешён |

**Ответ Q9:** read-back родителя **не гарантирован**. Есть реальные ACL, где
не-elevated родитель может открыть атрибуты/identity (`FILE_READ_ATTRIBUTES`,
`GetFileInformationByHandle`), но не содержимое (`GENERIC_READ` →
`ERROR_ACCESS_DENIED`=5), при этом elevated-child успешно пишет файл
(`restricted_no_read`: existing и new; аналогично A4/A4b на host).
Вариант «просто fail-closed после записи» означает: файл уже изменён, а
родитель не может подтвердить commit и остаётся dirty; вариант «доверять
CRС/identity child» слабее по безопасности (result в `%TEMP%` того же
пользователя). Выбор fallback — на обсуждение; до него S0 для Q9
оставляет решение открытым.

## 4. S3. Temp-каталог, DACL, cross-account

- **Первый прогон без `(OI)(CI)`** (SDDL
  `D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;<elevprobeSid>)`): elevated
  admin-helper смог создать `result.txt` в каталоге, но **не смог прочитать**
  `request.bin`/`payload.bin` (`request_read_ok=0 err=5`,
  `payload_read_ok=0 err=5`); файлы не унаследовали явные ACE. Вывод:
  `(OI)(CI)` в SDDL обязательны.
- **Исправленный SDDL**
  `D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;<elevprobeSid>)`:
  - host4 / vm3 standard parent: `mkdir_ok=1 err=0`, request/payload созданы,
    same-user child читает ok (22/1048 байт), создаёт result `CREATE_NEW`
    ok; повторный `CREATE_NEW` → `result_err=80` (`ERROR_FILE_EXISTS`).
  - VM cross-account (admin `ciadmin` в другом logon/session): читает
    request/payload из каталога standard user (ok, hash совпал), создаёт
    `result.txt` ok; standard parent затем читает `result.txt` ok (22 байта),
    повторный `CREATE_NEW` → err=80.
- Контекст child под admin: `user=ciadmin`, `elevated=1 admin_group=1`,
  `session=0`, cwd `C:\Users\ciadmin\Documents`, temp
  `C:\Users\ciadmin\AppData\Local\Temp`; parent standard:
  `session=1`, temp `C:\Users\ELEVPR~1\AppData\Local\Temp`. Абсолютный
  request-путь обязателен; чужой профиль/темп автоматически не доступен.
- **Уборка (host4):** старый каталог `bred4-elevate-old` с request/payload/
  result удалён полностью (`remove_dir ok`); `young` пропущен по возрасту
  (`age_secs=0.0`); каталог с `keepme.txt` пропущен (`unknown_child`, файл
  сохранён); junction `bred4-elevate-junction` (attrs 0x2410,
  `FILE_ATTRIBUTE_REPARSE_POINT`) пропущен, marker в victim-каталоге
  сохранён; при `older-than-sec 0` junction2 также пропущен (`skip=reparse`).
  Алгоритм уборки из плана работает на этих фикстурах.

## 5. S4/S5. Токены, процессы, пути

- `TokenElevation`: standard `elevated=0 admin_group=0`, elevated admin
  `elevated=1 admin_group=1`, host filtered admin `elevated=0 admin_group=0`;
  `token_err=0` везде.
- Elevated helper через PowerShell Direct (`session 0`) успешно писал
  PF-файлы и создавал новые (CREATE_NEW), читал/писал в DACL-каталоге
  standard user. Это подтверждает межпользовательский доступ, но не
  заменяет проверку интерактивного UAC/`ShellExecuteExW`.
- **Media / путь (`win_path_media_class`, `win_path_is_absolute_lexical`):**

| Путь | abs | lexical_ok | lexical | media |
|---|---|---|---|---|
| `C:\x.txt` | 1 | 1 | `C:\x.txt` | 0 FIXED |
| `\\?\C:\x.txt` | 0 | 1 | `C:\x.txt` | 2 REMOTE |
| `\\.\C:\x.txt` | 0 | 1 | `\\.\C:\x.txt` | 2 REMOTE |
| `\\server\share\x.txt` | 1 | 1 | `\\server\share\x.txt` | 2 REMOTE |
| `//server/share/x.txt` | 0 | 1 | `\\server\share\x.txt` | 2 REMOTE |
| `relative.txt` / empty / `\Windows\x.txt` | 0 | 1 | зависит от cwd | 4 OTHER |

  Вывод для реализации: перед `win_path_media_class` нормализовать путь
  `win_path_lexical` (снимает `\\?\`, приводит слэши); в child отклонять
  `win_path_is_absolute_lexical == false` и device/relative/UNC; не
  полагаться на media class для `\\?\C:\...` (сейчас это REMOTE).

## 6. Manual-pending

Не выполнялись автоматически из-за UAC secure desktop / headless:

1. `ShellExecuteExW(runas)` из интерактивной standard-user сессии:
   Cancel UAC → `FALSE` + `ERROR_CANCELLED`; Continue → PID/exit code;
   дочерний процесс получает request/result через temp.
2. `confirm` (TaskDialog elevated-child): видимость/передний план поверх
   отключённого родителя, варианты owner/`AllowSetForegroundWindow`,
   возврат фокуса.
3. Symlink-файл и symlink на read-only (A9/A10).

Команды для ручного прогона (на интерактивной standard-user VM/машине с
UAC on):
- `elevate_probe.exe shell-run --exe C:\testshare\elevate\elevate_probe.exe --args "--elevated-write --target <path> --payload <payload>" --wait`
- `elevate_probe.exe confirm --target <path> --size <n>`

## 7. Что это меняет в плане реализации

1. **Q9/fallback:** нужен явный выбор; read-back не гарантирован. Рекомендация
   после пробы — оставить fail-closed, но добавить preflight существующего
   target (`GENERIC_READ` открытие до предложения elevation): если родитель
   не может читать существующий target, не предлагать elevated-save (обычный
   отказ/подсказка Save As); для нового файла при невозможности read-back
   после child оставаться fail-closed (файл записан, но commit не делается,
   dirty, тост «written but could not be verified»). Альтернатива — в
   узком случае принимать CRC+identity от child, но это ослабляет защиту от
   same-user подделки result. Требует решения пользователя.
2. **Temp DACL:** SDDL обязательно с `OICI`:
   `D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;<userSid>)`; проверить
   cross-account тест; без inheritance child не прочитает payload.
3. **Guard'ы:** проверять target не каталог (иначе err=5 выглядит как
   access denied), read-only по attrs handle/GetFileAttributesW;
   `identity_get` различать `ok/exists/err`; ошибка 5 при directory не
   должна вести в elevation.
4. **Семантика `win_file_write_atomic`:** file-level deny-write/delete ACL
   может не давать err=5 (ReplaceFile/MoveFileExW разрешены правами
   каталога); это не новый баг, но учитывать в классификаторе и тестах.
5. **Пути/media:** нормализация `win_path_lexical` до media class; child
   валидирует `win_path_is_absolute_lexical` и media сам.
6. **Протокол:** `CREATE_NEW` для result подтверждён (err=80 на дубль);
   `not_elevated`/exit code остаются по плану; temp-корень/QA-тесты должны
   проверять cross-account доступ и отсутствие OI-ошибки.
7. **Уборка:** no-reparse/no-unknown и age-фильтр подтверждены; оставить
   в реализации как проверено.

## 8. Критерий S0

Автоматизируемая часть S0 выполнена; ручные UAC/диалог/symlink пункты
помечены `manual-pending` и не выдаются за PASS. Пауза перед реализацией:
решить Q9-fallback (и при необходимости уточнить manual-приёмку).

## 9. Дополнительные проверки после ответов audit19.12.26_elevated1/2

**Стенд:** host5 (`E:\cpp\work\elevate_probe\out\host5`) и VM-прогон
`vm_adv2` (`out\vm_adv2`): standard user `elevprobe` в session 1
(`CreateProcessWithLogonW` из задачи ciadmin), filtered-admin ciadmin в
session 1 (`RunLevel Limited`), elevated child через `ShellExecuteExW(runas)`
при временной политике `ConsentPromptBehaviorAdmin=0`; политика до/после
`1|5|3|1`, VM после прогона очищена (Root/Src/user/tasks отсутствуют).

1. **`ReplaceFileW` с открытыми handle (host5 + VM standard).**
   Все три варианта прошли: (а) target открыт `GENERIC_READ|GENERIC_WRITE`,
   share `READ|WRITE|DELETE`; (б) плюс открыт handle каталога
   (`GENERIC_READ`, `FILE_FLAG_BACKUP_SEMANTICS`, share `READ|WRITE`, без
   DELETE); (в) только каталог-пин, target закрыт. `replace_ok=1`, target
   после replace содержит новые байты (`equal_new=1`). Удержанный target
   handle после replace продолжает указывать на старый объект
   (`size=20`, старый index) — его нельзя использовать для post-verify;
   проверять надо свежим handle/новым открытием. Direct-write: запись с
   offset 0 + `SetEndOfFile` даёт ровно 10 байт и совпадение.
   `GetFinalPathNameByHandleW(..., VOLUME_NAME_DOS)` возвращает путь с
   префиксом `\\?\` — для показа его надо снимать.
2. **Symlink/junction и read-only (VM standard).**
   - `link_normal.txt` → `real\normal.txt`: `GetFileAttributesW` даёт
     `0x420` (`REPARSE_POINT`), атрибуты из handle — `0x20`; final path —
     `\\?\...\real\normal.txt`; `win_file_write_atomic` уходит в
     direct/in-place через symlink (`save: linked target, writing in
     place`), `ok`, read_equal=1, сама ссылка остаётся, индекс не меняется.
   - `link_ro.txt` → `real\ro.txt` (read-only): `GetFileAttributesW` **не
     показывает** `READONLY` (`0x420`), атрибуты из handle — `0x21`
     (`READONLY`); write → `err=5`, target не изменён. Guard read-only по
     `GetFileAttributesW` ошибочно предложил бы elevation; проверять
     атрибуты по handle обязательно.
   - Junction `jdir\normal.txt` → final path `\\?\...\real\normal.txt`,
     итоговый компонент не reparse (`attrs=0x20`), путь проходит.
   - `deny_rd.txt` (deny `ReadData` для пользователя): attrs/handle/identity
     работают, final path ok; `GetFileInformationByHandleEx(FileIdInfo)` на
     handle, открытом с `FILE_READ_ATTRIBUTES`, успешен (`fid_ok=1`,
     `fid_vol=1A82894B82892BF7`, low32 = `0x82892BF7` = volume serial из
     `GetFileInformationByHandle` 2190027767; 128-bit `fid_id0=...`).
     `FileIdInfo` — Win8+, на Win7 нужен fallback на 64-bit index.
3. **`ShellExecuteExW(runas)` и pipe-PID-binding (auto-approve UAC, VM).**
   При `ConsentPromptBehaviorAdmin=0` (задача ciadmin `RunLevel Limited`,
   session 1, token `elevated=0 admin_group=0`):
   - `ShellExecuteExW` с `SEE_MASK_NOCLOSEPROCESS`, `lpVerb=runas`,
     `lpFile` = абсолютный self exe, `lpDirectory=C:\Windows\System32` →
     `shell_ok=1`, `hProcess` валиден, `GetProcessId=6708`, elapsed 78 ms.
   - elevated child: `elevated=1 admin_group=1 session=1`, читал/писал
     маркер/лог; `WaitForSingleObject` → 0, `GetExitCodeProcess=7`
     (совпало с ожидаемым), child log существует.
   - Named pipe (`PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED|
     FILE_FLAG_FIRST_PIPE_INSTANCE`, SDDL
     `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;<userSid>)`): created ok,
     child подключился, `GetNamedPipeClientProcessId == PID из hProcess`
     (`pid_match=1`), обмен «G»/«C» прошёл (запись 'C' ребёнком вернула 232
     из-за раннего закрытия pipe родителем — это не проверка протокола, а
     только PID-binding).
   - **Стандартный auto-deny** (`ConsentPromptBehaviorUser=0`) в этом
     стенде не сработал: `ShellExecuteExW` из standard-процесса
     заблокировался (в логе нет `shell_ok`, процесс снят по таймауту
     90 с). Этот путь не проверен; UAC cancel/`ERROR_CANCELLED` остаётся
     manual-pending (как и over-the-shoulder с другим админ-аккаунтом:
     PID-binding и hProcess для него ещё не подтверждены).
4. **Что это меняет:**
   - Handle-безопасная схема `verify → ReplaceFileW` с открытым target
     handle и directory pin технически работает на Win11/NTFS, но
     удержанный handle — старый объект; post-verify только свежим handle.
   - `GetFinalPathNameByHandle` даёт `\\?\` — нормализовать для текста;
     symlink подтверждает необходимость handle-атрибутов для read-only и
     показа final path.
   - `FileIdInfo` работает без read data, но Win7-совместимость требует
     fallback.
   - `hProcess`/exit code/PID-bound pipe **работают** при auto-approved UAC
     same-user admin; для standard-user cancel и over-the-shoulder это
     всё ещё **manual-pending** — до проверки нельзя считать PID-binding
     подтверждённым для всех UAC-путей.

## 10. Pipe-вариант (прототип в пробе, VM `vm_pipe`)

**Стенд:** filtered admin `ciadmin` в session 1 (задача `RunLevel Limited`,
`elevated=0 admin_group=0`), `ConsentPromptBehaviorAdmin=0`; elevated child
через `ShellExecuteExW(runas)`. VM после прогона очищена, политика
восстановлена `1|5|3|1`.

**Прототип:** parent `pipe-parent` создаёт `\\.\pipe\bred4-elevate-pipe-
<BCryptGenRandom 128-bit>` (`PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
FILE_FLAG_FIRST_PIPE_INSTANCE`, 64 KiB buffers, DACL
`D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;<userSid>)`), запускает self через
`ShellExecuteExW(runas, SEE_MASK_NOCLOSEPROCESS)`, проверяет
`GetNamedPipeClientProcessId == GetProcessId(hProcess)`, передаёт по pipe
request (target/size/hash) + 4 MiB payload, читает result обратно; child
читает request+payload в память, сверяет hash, пишет target и отправляет
result (status/winerr/size/hash). В прототипе child пишет через
`win_file_write_atomic` (не production handle-verify путь), без TaskDialog.

**Результат (все шаги успешны):**

- `BCryptGenRandom` → `0x00000000`, 128-bit имя pipe; pipe создан
  (`pipe_create_ok=1`).
- `ShellExecuteExW` → `shell_ok=1`, `hProcess` валиден, `child_pid=5416`,
  elapsed 109 ms; child токен `elevated=1 admin_group=1 session=1`.
- `ConnectNamedPipe` overlapped: `connect_err=997` (`ERROR_IO_PENDING`) →
  подключение; `client_pid=5416`, `pid_match=1`.
- `request_write_ok=1`, `payload_write_ok=1` (4 194 304 байт, FNV-1a
  `E1AE682BE53585EE`); child `req_read_ok=1`, `payload_read_ok=1`,
  `hash_match=1`, `atomic_ok=1`.
- Child вернул result: `status=0`, `winerr=0`, size 4 194 304, hash
  `E1AE682BE53585EE`; parent `result_read_ok=1`, `result_valid=1`;
  `WaitForSingleObject` → 0, `exit_code=0`; target `read_ok=1`,
  `target_equal=1`.
- На диске нет `request.bin`/`payload.bin`/`result.txt` (pipe transport);
  временный sibling target создаёт только обычный atomic-write.

**Что pipe-прототип не проверял (manual-pending):** TaskDialog
подтверждения и таймауты/`parent-liveness`, отмену UAC, standard-user
`ERROR_CANCELLED` и over-the-shoulder с другим админ-аккаунтом, атаку
«поддельный клиент подключился первым» (сервер должен отклонять по PID и
продолжать слушать), production handle-verified запись и отсутствие
утечек/гонок при обрыве pipe. Результат подтверждает транспорт/PID-binding
для auto-approved same-user UAC; выбор temp vs pipe остаётся за
пользователем.
