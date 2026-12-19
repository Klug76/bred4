# План пробы pipe S0.2: elevated save через named pipe — 2026-12-19

Статус: ред. 2 (поправки по
`docs/notes/audit_plan_probe_pipe_save_elevation_2026-12-19.md`).
Основание: `docs/notes/probe_save_elevation_2026-12-19.md` (§10),
ответы `docs/notes/audit/audit19.12.26_elevated1.md`,
`audit19.12.26_elevated2.md`, решение пользователя склоняться к pipe.

## 1. Цель и границы

До production-кода проверить pipe-вариант save elevation в пробнике
`E:\cpp\work\elevate_probe` (вне репозитория): framing/SHA-256,
PID-binding и fake-client-first, production-подобную запись target через
проверенный handle, Tier 1/Tier 2 проверку родителем, сбои/таймауты/
liveness и synthetic cross-account. Код `bred4` не меняется.

Не входит: интеграция в `win_main_save`/UI/`wWinMain`/recovery-journal,
worker/async архитектура приложения, шифрование payload, long paths,
визуальный UAC secure desktop (ручной чек-лист
`docs/notes/manual_save_elevation_checklist_2026-12-19.md`).

## 2. Protocol v2

- **Pipe:** имя `\\.\pipe\bred4-elevate-<128-bit CSPRNG>`
  (`BCryptGenRandom`); SDDL
  `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;<currentUserSid>)`;
  `CreateNamedPipeW(PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
  FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE |
  PIPE_WAIT, maxInstances=1, 64 KiB buffers, default timeout)`. Handle
  overlapped: I/O через `OVERLAPPED`+event с таймаутами.
- **Framing — явный кодек (не raw struct dump):** little-endian поля.
  Request: magic `"BRD4PIP1"`, version 2, flags, nonce[16], parent_pid
  (u32), parent_creation_time (u64), target_len (u16) + UTF-16LE target
  с NUL, `target_existed` (u8), baseline {size u64, mtime u64,
  volume u32, file_index u64}, payload_size u64, payload_sha256[32],
  далее payload. Result: magic/version, nonce[16], status u32, winerr
  u32, payload_size u64, payload_sha256[32], final_target_size u64,
  final_target_sha256[32], final identity {volume u32, index u64,
  id128[16] присутствует при Win8+/FileIdInfo}, reserved.
  Лимиты до аллокации: request <= фиксированный максимум, payload <=
  512 MiB, точные длины полей, target <= MAX_PATH, никакого trailing
  мусора; ошибка → `bad_request`. SHA-256 через
  `BCryptCreateHash`/`BCryptHashData`/`BCryptFinishHash`/
  `BCryptDestroyHash` (Win7-совместимо; не `BCryptHash`-хелпер).
- **Статусы/exit code:** `ok=0`, `changed=10`, `write_failed=11`,
  `cancelled=12`, `bad_request=13`, `not_elevated=14`,
  `verify_failed=15`. Exit code — авторитетный статус; result несёт
  детали/hash/identity. Отсутствие result не превращает `exit 0` +
  успешную Tier 1 проверку в ошибку; для Tier 2 result обязателен.
- Транспортных файлов (`request.bin`/`payload.bin`/`result.txt`) нет;
  на диске только обычный sibling temp записи target.

## 3. Child (pipe-child; production-имя позже)

1. `TokenElevation == 0` → `not_elevated`, exit 14, без чтения
   pipe/payload и без UI.
2. Connect с ретраями `WaitNamedPipeW`/`CreateFileW` (`ERROR_PIPE_BUSY`/
   `ERROR_FILE_NOT_FOUND`/`ERROR_PIPE_NOT_CONNECTED`) до deadline;
   прочитать framed request+target+payload целиком в память;
   проверить magic/version/nonce/лимиты/`payload_sha256`/target
   (абсолютный lexical, локальный fixed/ramdisk, не каталог, не
   device/UNC/relative, `:` после диска/ADS отклонить).
3. Target validation до диалога:
   - `target_existed=1`: открыть `GENERIC_READ|GENERIC_WRITE`, share
     `READ|WRITE|DELETE`; baseline сверка (size/mtime/volume/index;
     Win8+ `FILE_ID_INFO`, Win7 fallback `GetFileInformationByHandle`);
     mismatch → `changed` без записи; read-only атрибут брать из handle
     (symlink скрывает READONLY в `GetFileAttributesW`), reject
     read-only; final path `GetFinalPathNameByHandleW`.
   - `target_existed=0`: проверить отсутствие, final path = resolved
     parent dir + имя.
4. Подтверждение: `--confirm=auto` только для автотестов; боевой режим —
   TaskDialog (полный final path без `\\?\`; requested path второй
   строкой если отличается; каталог и имя отдельными строками; размер;
   replacing/creating; Continue/Cancel default Cancel; `TDN_CREATED`
   foreground; `TDF_CALLBACK_TIMER`; в пробе 2000 мс, production
   10 мин). Cancel/таймаут → `cancelled`, exit 12. Таймер действует только
   пока диалог открыт; после Continue неактуален. Санитайз пути:
   control/zero-width/BOM/bidi (U+202A–202E, U+2066–2069, U+200E/F,
   U+061C).
5. Parent-liveness: request содержит parent PID+creation time. Child:
   (a) пытается открыть parent `SYNCHRONIZE|QUERY_LIMITED_INFORMATION` и
   сверить `GetProcessTimes` creation time; (b) независимо детектирует
   закрытие/обрыв pipe (выделенный поток/overlapped read/проверка
   состояния) — при подтверждённой смерти parent или закрытии pipe без
   результата → `cancelled` без записи; при `ERROR_ACCESS_DENIED` на
   `OpenProcess` (over-the-shoulder другой аккаунт) не отменять сразу,
   полагаться на pipe-closure/таймаут; при доступном handle — учитывать
   creation time от reuse PID.
6. Запись target (production-подобно):
   - existing single-link: verified handle + parent directory pin
     (`FILE_FLAG_BACKUP_SEMANTICS`, share R/W без DELETE); temp sibling в
     каталоге target; `ReplaceFileW` (target handle открыт с share
     delete); новый свежий handle — проверить final size/SHA-256/identity.
   - `nNumberOfLinks > 1` или reparse: direct-write через проверенный
     handle: offset 0 → write all → `SetEndOfFile` → Flush (не
     truncate заранее).
   - new: `CreateFileW(CREATE_NEW)` → write → Flush → fresh verify.
   - read-only/каталог/невалидный путь — `write_failed`/`bad_request` без
     записи; temp удалить при сбое.
7. Отправить framed result, close pipe, exit code статуса; ошибка записи
   result → ненулевой exit (parent увидит exit mismatch/timeout).

## 4. Parent (probe pipe-parent, синхронный)

1. Preflight существующего target: `CreateFileW(GENERIC_READ)`; не
   читается — pipe-elevation не предлагать (отказ/Save As); новый target —
   можно.
2. Создать pipe; `ShellExecuteExW(runas, SEE_MASK_NOCLOSEPROCESS,
   lpFile=absolute self, lpDirectory=C:\Windows\System32)`; получить
   `hProcess`/PID; нет handle/PID — ошибка.
3. **Accept loop с deadline:** `ConnectNamedPipe` (overlapped+timeout) →
   `GetNamedPipeClientProcessId` → сравнить с `GetProcessId(hProcess)`.
   При mismatch: **никакого request/payload не отправлять**,
   `DisconnectNamedPipe`, повторный `ConnectNamedPipe` на том же handle в
   цикле до deadline; при совпадении — переходить к I/O. Child после
   `ERROR_PIPE_BUSY` ретраит `CreateFileW`.
4. Отправить framed request+payload (I/O таймауты); прочитать framed
   result (таймаут); проверить magic/version/nonce/status/winerr/size/
   hash; `WaitForSingleObject` процесса, exit code сверить со статусом.
5. Проверка target:
   - **Tier 1:** parent читает target (`GENERIC_READ`) → потоково блоками
     SHA-256/байты против payload.
   - **Tier 2:** parent не читает содержимое, но `FILE_READ_ATTRIBUTES` +
     identity работают → только при PID-verified pipe и валидном
     nonce/result: сверить size/mtime (изменился)/identity из result с
     `FILE_READ_ATTRIBUTES` open, SHA-256 result == SHA-256 собственного
     payload; при любом расхождении/отсутствии result — fail closed.
   - **Tier 3:** fail closed (dirty/unverified).
6. Логи: tier, статусы, exit, коды, времена, отсутствие temp-артефактов.

## 5. Автотесты

- **TP1 happy:** payload 0 / 4 MiB / 16 MiB; existing и new target;
  SHA-256 совпал; `result_valid`; exit 0; target equal; transport temp
  отсутствуют; два последовательных запуска.
- **TP2 framing:** bad magic/version/nonce, короткий/битый заголовок,
  `payload_size > cap` (отказ до аллокации), SHA mismatch, trailing
  байты, оборванный payload/result; child не пишет target при
  `bad_request`; parent возвращает ошибку без зависания.
- **TP3 target semantics:** baseline changed → `changed`, target не
  изменён; read-only; каталог/relative/device/UNC; hardlink (обе ссылки
  обновлены); symlink/junction (handle attrs/read-only symlink/final
  path); `CREATE_NEW`; ACL до/после `ReplaceFileW` сохранён; ADS/MOTW
  (streams) и сокращение файла при direct-write (`SetEndOfFile`); sibling
  temp удалён при сбое.
- **TP4 security:** fake same-user client подключается первым → PID
  mismatch, disconnect/re-listen, **ни одного байта request/payload не
  получено fake-клиентом**, real child затем успешно подключается и
  завершает; чужой standard user не открывает pipe DACL; `pipe-child`
  под standard token → `not_elevated` без чтения pipe; подменённый
  result/nonce отвергнут.
- **TP5 failure/abort/timeouts:** child не подключается → parent timeout;
  fake закрывает pipe после заголовка/на середине payload; parent I/O
  timeout; child убит в диалоге/на записи; parent убит в диалоге → child
  `cancelled` без записи (same-user и проверка fallback); confirmation
  timer 2 с → `cancelled`; exit code mismatch; осиротевших процессов
  после теста нет.
- **TP6 Q9/Tier:** allow-only ACL-фикстура (НЕ explicit deny для user):
  `SYSTEM`/`Administrators` Full; filtered user SID — только
  `FILE_LIST_DIRECTORY|FILE_TRAVERSE|FILE_READ_ATTRIBUTES|SYNCHRONIZE` на
  каталог и наследуемо `FILE_READ_ATTRIBUTES` на файлы, без `ReadData`/
  `WriteData`/`CreateFiles`. Filtered `admin_group=0` видит attrs/
  identity, не читает/не создаёт; elevated `admin_group=1` (BA) пишет
  existing/new. Tier2 проходит по hash/identity/size/mtime; wrong
  hash/identity/nonce/absent result → fail closed; readable Tier1
  compare; существующий нечитаемый — preflight отказ.
- **TP7 synthetic cross-account:** pipe DACL user+BA+SY, admin-helper из
  другого аккаунта подключается, `GetNamedPipeClientProcessId` = его
  PID; проверить `OpenProcess` parent из elevated-другого аккаунта
  (`SeDebugPrivilege`/fallback pipe-closure); отметить в отчёте, что это
  не UAC-OTS и не заменяет ручной пункт.
- **TP8 Win7/API:** `FileIdInfo` Win8+ fallback
  `GetFileInformationByHandle`; `BCryptCreateHash`-путь; отметить
  Win7-доступность `GetNamedPipeClientProcessId`/`BCryptGenRandom`/
  `TDF_CALLBACK_TIMER`; optional smoke на `golden-win7-sp1-x64`.
- **Изоляция стенда:** скрипты чистят только свои фикстуры (не
  `C:\testshare\elevate3` с exe/скриптами); политика
  `ConsentPromptBehaviorAdmin=0` временно, восстановление в `finally`
  (`EnableLUA/ConsentPromptBehaviorAdmin/ConsentPromptBehaviorUser/
  PromptOnSecureDesktop`); удаление test user/task/root; копирование
  логов до cleanup; зависшие probe/powershell процессы завершать по PID
  тестового процесса; после прогона `policy_after==policy_before` и
  чистые фикстуры.

## 6. Ручной пункт 3

Отдельный `docs/notes/manual_save_elevation_checklist_2026-12-19.md`:
VM-клон с default UAC `1|5|3|1`, standard user + admin account,
интерактивный вход standard (VMConnect/RDP/консоль), команды
`uac-test`/`shell-run ... confirm`/`pipe-parent --confirm`, UAC Cancel →
1223, OTS credentials → hProcess/PID/pipe, TaskDialog
foreground/full-path/Cancel/Continue, parent killed в диалоге,
DPI/high contrast/screen reader/bidi, logoff/RDP/switch user; запись
логов/скриншотов, очистка VM и проверка политики. Ручные результаты не
выдаются за автотесты; старая попытка `ConsentPromptBehaviorUser=0`
(завис) не считается проверкой.

## 7. Результат и критерии

Отчёт-дополнение в `docs/notes/probe_save_elevation_2026-12-19.md` (§11)
или `probe_pipe_s0_2_2026-12-19.md`: таблицы TP1–TP8 с фактическими
кодами/hash/identity, статусы/exit codes таблицей, ограничения
Win7/OTS/ручных пунктов, вывод о пригодности pipe для production и
список изменений в основной план S1–S3 (убрать temp/DACL/GC/result-
файлы; добавить pipe framing/PID-check/relisten/timeout/parent-liveness/
Tier2/worker-модель). Критерий: все автоматизируемые TP1–TP7 дали
фактические результаты; ручные пункты явно pending/выполнены; VM и
политика чисты; отчёт не содержит догадок.
