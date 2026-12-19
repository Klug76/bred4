# Аудит плана pipe S0.2 — 2026-12-19

**Вход:** `docs/notes/plan_probe_pipe_save_elevation_2026-12-19.md` (ред. 1).
**Метод:** сверка с результатами `probe_save_elevation_2026-12-19.md`
(§9–§10), ответами `audit19.12.26_elevated1/2`, планом
`plan_save_elevation_2026-12-19.md`, API Windows/Win7 и фактическими
стендами (host non-elevated admin; VM CI standard/filtered admin).

**Вердикт:** approve-with-changes. Направление и объём S0.2 выбраны верно,
но в ред. 1 есть несколько мест, где прототип мог бы дать ложный зелёный
результат: fake-client/relisten, parent-liveness через
`OpenProcess` из другого аккаунта, Tier2-ACL с explicit deny,
Win7-совместимость `BCryptHash`/`FileIdInfo`, и ручной чек-лист без
точных шагов/ограничений.

## P1 — без исправлений результат S0.2 может быть неверным

1. **Fake-client-first и повторный accept описаны недостаточно.**
   «Отклонить по PID и снова слушать» без конкретики легко реализовать
   неверно: `GetNamedPipeClientProcessId` доступен только на connected
   handle; после `DisconnectNamedPipe` его нужно снова вызвать
   `ConnectNamedPipe` на том же handle (или новом экземпляре с тем же
   именем), а клиентский `CreateFileW`/`WaitNamedPipeW` должен уметь
   получить `ERROR_PIPE_BUSY` и ретраить до deadline. Нужно зафиксировать
   порядок: (a) pipe создан до запуска child; (b) `ConnectNamedPipe` с
   таймаутом; (c) `GetNamedPipeClientProcessId` + сверка с PID из
   `hProcess`; (d) **до** отправки request/payload при mismatch:
   `DisconnectNamedPipe` и повторный `ConnectNamedPipe` в цикле с
   deadline; (e) при совпадении — только тогда I/O. В тесте TP4 явно
   проверить, что fake-клиент не получил ни одного байта request/payload
   (например, его лог/буфер пуст) и что настоящий child после отказа
   успешно подключается.

2. **Parent-liveness из elevated-child через `OpenProcess` не гарантирован
   для over-the-shoulder.** Parent — обычный пользователь (medium IL),
   child elevated-admin может быть **другим пользователем**. `OpenProcess(
   SYNCHRONIZE|QUERY_LIMITED_INFORMATION)` к процессу другого пользователя
   требует `SeDebugPrivilege` (в elevated admin токене он есть, но может
   быть не включён; либо `PROCESS_QUERY_LIMITED_INFORMATION` недостаточно
   для handle/wait). Нельзя закладывать один `OpenProcess`. Нужен
   двухканальный liveness: (a) open parent handle + `GetProcessTimes`
   сверка creation time (если доступ есть), (b) независимая проверка
   разрыва pipe / `PeekNamedPipe`/`ReadFile` с таймаутом на выделенном
   потоке или `GetNamedPipeClientProcessId`/состояние pipe; при явной
   смерти/недоступности parent — `cancelled` без записи, но при
   невозможности открыть процесс (доступ) нельзя немедленно отменять
   нормальный OTS-путь — отмена только по доказанному закрытию pipe/
   истечению окна ожидания. TP7 (synthetic cross-account) должен
   проверить `OpenProcess` под другим админом и pipe-closure fallback; TP5
   — убийство parent в той же учётке. Плюс проверить защиту от reuse PID
   по creation time.

3. **Tier2-ACL: explicit deny пользователю ломает саму идею elevation.**
   Для фикстуры «родитель не читает содержимое, child пишет» нельзя
   ставить `DENY ReadData` SID-у filtered-admin: elevated-admin того же
   пользователя (UAC split token) — тот же SID пользователя, и explicit
   deny применится и к нему; фикстура не даст child записать/прочитать.
   Нужна **allow-only** ACL: `SYSTEM`/`Administrators` — Full,
   `ciadmin` (текущий filtered user SID) — только `FILE_LIST_DIRECTORY |
   FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE` (на каталог) и
   наследуемое `FILE_READ_ATTRIBUTES` (на файлы), без `ReadData`, `WriteData`,
   `CreateFiles`. Тогда filtered admin (`admin_group=0`) видит attrs/
   identity/list, но не читает содержимое и не создаёт; elevated admin
   (`admin_group=1`, BA enabled) проходит через `BUILTIN\Administrators`
   Full. В плане зафиксировать это и ожидаемые `admin_group`/`elevated`
   в логах.

4. **Win7: `BCryptHash`-хелпер и `FileIdInfo` недоступны.** API
   `BCryptHash` появился позже (Win10/новых SDK); для Win7-совместимости
   использовать `BCryptCreateHash` / `BCryptHashData` /
   `BCryptFinishHash` / `BCryptDestroyHash` (Vista+). `GetFileInformation
   ByHandleEx(FileIdInfo)` — Win8+; на Win7 fallback на
   `GetFileInformationByHandle` (volume serial + 64-bit file index). В
   плане явно закрепить оба ограничения и не считать Win11-прогон
   покрытием Win7; optional smoke на `golden-win7-sp1-x64`.

5. **Ручной пункт 3 должен быть исполним и безопасен.** В ред. 1 нет
   конкретных команд/условий: нужен `manual_save_elevation_checklist_2026-
   12-19.md` с: (a) только VM-клон с default UAC `1|5|3|1`, не host;
   (b) отдельный standard user и admin с паролем, интерактивный вход
   standard (VMConnect/RDP/консоль), а не `CreateProcessWithLogonW`;
   (c) сценарии: standard UAC Cancel → `ERROR_CANCELLED`/1223, Continue
   via admin credentials (OTS) с hProcess/PID/pipe, TaskDialog
   foreground/full path/Cancel/Continue, parent kill, DPI/high contrast/
   screen reader/bidi; (d) какие приказы/какие логи; (e) очистка VM и
   проверка восстановления политики. Нельзя засчитывать старую неудачную
   попытку `ConsentPromptBehaviorUser=0` (процесс завис) как проверку
   отмены.

## P2 — существенные уточнения

6. **Framing и типы должны быть реальными, не raw struct.** В S0.2 нужен
   отдельный кодек: явные length-prefixed поля, little-endian,
   `magic "BRD4PIP1"`, version, nonce 16 байт, `target_len`, UTF-16LE
   target NUL, baseline fields, payload size/hash; проверять все длины до
   чтения/аллокации, максимум payload ≤ 512 MiB, отсутствие хвоста,
   `bad_request` при мусоре. Сейчас прототип использовал raw packed
   struct — для S0.2 это только тестовая сериализация; в отчёте отметить
   разницу с production.
7. **Порядок подтверждения и pipe-потока.** Зафиксировать: parent
   отправляет framed request+payload после PID-match; child читает всё в
   память, валидирует, затем открывает/проверяет target и final path,
   показывает TaskDialog; только после Continue пишет target и шлёт result.
   `TDF_CALLBACK_TIMER` действует только пока диалог открыт; auto-close по
   таймауту не должен конфликтовать с result/pipe close. `--confirm=auto`
   — только тестовый флаг, в production его нет. В TP5 добавить auto-close
   таймером и `TDN_CREATED` лог `GetForegroundWindow`, но не выдавать
   программный флаг за визуальную приёмку.
8. **Production-подобная запись в child обязательна в S0.2.** План
   предусматривает проверенный handle/replace/CREATE_NEW/direct; в
   тестах TP3 явно проверить сохранение ACL на `ReplaceFileW` (через
   `GetNamedSecurityInfo`/icacls до/после), MOTW/ADS (streams), hardlink
   (обе ссылки обновлены), symlink/junction (final path, attrs handle,
   invalid read-only), direct-write offset 0 + `SetEndOfFile` (старый
   хвост не остаётся при сокращении), и что sibling temp удалён при
   сбоях. Без этого транспорт проверен, а запись — нет.
9. **Таймауты/обрывы и cleanup процессов.** Нужны реальные deadline:
   connect pipe (parent/child), I/O pipe, ожидание result, ожидание
   процесса; при timeout parent не убивает elevated child без
   необходимости? Для probe допустимо завершить probe-child по PID для
   очистки, но в логе отметить; production не убивает, а показывает
   «did not finish»/оставляет recovery. В TP5 проверить: child не
   подключается; fake закрывает pipe после заголовка; child убит на
   записи; parent убит во время диалога; exit code mismatch; отсутствие
   осиротевших процессов в VM после теста.
10. **Tier1/Tier2: явные условия и защита от подделки.** Tier2 разрешать
    только если (a) PID pipe-клиента совпал с `hProcess`, (b) result
    nonce/version/magic/status/size/hash валидны, (c) `GetFileInformation
    ByHandleEx(FileIdInfo)`/fallback identity одинаковы у parent
    `FILE_READ_ATTRIBUTES` и child, (d) size и mtime соответствуют
    ожиданию, (e) SHA-256 result == SHA-256 собственного payload. При
    малейшем несовпадении — Tier3 fail-closed. Preflight существующего
    нечитаемого target — отказ до elevation; для new в нечитаемом
    каталоге — Tier2/3 по результату. В TP6 проверить wrong hash,
    wrong identity, отсутствие result, nonce mismatch.
11. **Стенды/скрипты не должны ломать друг друга.** Зафиксировать: в
    `vm_pipe_setup` чистить только свой root (не `C:\testshare\elevate3`
    с exe/скриптами); заканчивать `finally` восстановлением
    `EnableLUA/ConsentPromptBehaviorAdmin/User/PromptOnSecureDesktop` из
    сохранённых значений; удалять test users/tasks/root; копировать логи
    до удаления; не оставлять зависшие probe/powershell процессы (после
    таймаута убивать по PID тестового процесса); после прогона
    проверять `policy_after == policy_before` и пустые фикстуры.

## P3 — редакционные

12. **UI-текст path.** Указать в плане: final path из
    `GetFinalPathNameByHandleW` (VOLUME_NAME_DOS возвращает `\\?\`,
    снимать префикс), requested path — во второй строке при отличии;
    каталог и имя отдельными строками; санитайз bidi/control/zero-width/
    BOM/device/ADS; default Cancel; задержка ~400 мс перед Continue —
    только как опция, не обязательна для S0.2. Визуальная проверка —
    manual.
13. **Ожидаемые статусы/exit codes** перечислить в отчёте таблицей
    (status, exit code, winerr, target written y/n, result over pipe y/n)
    и проверять в TP2/TP5, чтобы не спутать `bad_request`/`write_failed`/
    `cancelled`/`not_elevated`.
14. **TP7 OTS-оговорка.** Synthetic cross-account не заменяет UAC OTS:
    в отчёте явно писать, что `ShellExecuteExW(runas)` hProcess/PID под
    OTS-credentials и `OpenProcess` parent из другого аккаунта остаются
    manual-pending до ручного пункта; в плане — команды ручного
    чек-листа.
15. **Критерии приёмки S0.2.** Добавить: отчёт содержит матрицу
    TP1–TP8 с фактическими значениями; все автотесты без ручных догм;
    manual-pending явно перечислены; VM/политика чисты; если выбран pipe
    — отдельный short-абзац «изменения в основной план S1–S3» (убрать
    temp/DACL/GC/result-файлы, добавить pipe framing/PID/timeout/Tier2/
    worker).

## Итог

План принимается после внесения P1 (1–5) и P2 (6–11) в ред. 2; ручной
чек-лист вынести отдельным файлом и не смешивать с автоматическими
PASS. Только после этого запускать S0.2 в пробнике.
