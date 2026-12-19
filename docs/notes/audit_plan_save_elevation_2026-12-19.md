# Аудит плана: сохранение с повышением прав (Save elevation) — 2026-12-19

**Вход:** `docs/notes/plan_save_elevation_2026-12-19.md` (ред. 1, статус «предложение»).
**Метод:** сверка с кодом HEAD `6879b728` (`win_main_save.c`, `win_main.c`,
`win_cli.[ch]`, `win_file_io.[ch]`, `win_session.c`, `win_log.c`,
`CMakeLists.txt`) и с гейтами/инфраструктурой (`tests/check_fs_policy.cmake`,
`tests/check_test_hermetic.cmake`, `tools/accept_vm/README.md`,
`docs/PLAN.md`, `docs/notes/audit_backlog_2026-11-23.md`).

**Вердикт:** changes-required до начала реализации. UX-рамка и большая часть
точек интеграции выбраны по коду верно, но протокол в ред. 1 даёт
P1-дыры целостности (родитель может пометить документ сохранённым без записи,
дочерний процесс может перезаписать не тот объект), взаимно исключающие
требования по подтверждению и таймауту, и не учитывает жёсткие политики
репозитория (`check_fs_policy`, `check_test_hermetic`, отсутствие тестовой
сборки для `write_and_commit_meta`).

## Подтверждено по коду

- **Точки входа и строки.** `write_and_commit_meta` —
  `src/platform/win32/win_main_save.c:137` (static), сериализация `:153`,
  `win_file_write_atomic` `:170`, `free(bytes)` `:171`, commit-часть `:185-230`.
  Вызовы только из `doc_save` (`:274`) и `save_as_flow` (`:299`); `doc_save`
  проверяет mtime-конфликт до записи (`:238-272`).
- **Диалог.** `dlg_buttons` — `src/platform/win32/win_main.c:204`, TaskDialog с
  `win_modal_enter/leave` (`:224-226`), возвращает `cancel_id` на Esc/close/
  ошибку. `win_modal_enter`/`leave` — только счётчик `g_dlg_depth`
  (`win_main.c:31-39`), который подавляет `activate_disk_check`
  (`win_main_mru.c:195`) и drop (`win_main_drop.c:41`).
- **`win_file_write_atomic`** (`win_file_io.c:230`) действительно возвращает
  `ERROR_ACCESS_DENIED` на read-only target (через `ReplaceFileW`/`MoveFileExW`
  с `prefer_replace_err=true`) и при отказе ACL; hardlink/reparse уходит в
  `win_file_write_bytes_direct` (`:244-261`); отказ во временном файле по
  `ERROR_ACCESS_DENIED` тоже уходит в direct-write (`:294-299`). Классификация
  `ERROR_ACCESS_DENIED`/`ERROR_NETWORK_ACCESS_DENIED` — `win_file_error_kind`
  (`:365-405`).
- **`win_path_media_class`** (`win_file_io.c:751`) различает UNC по `\\` и
  mapped drive через `GetDriveTypeW`; `win_path_is_absolute_lexical` (`:556`)
  отклоняет `\\.\`/`\\?\` и drive-relative пути.
- **CLI.** `win_cli_parse`/`win_cli_mode` (`win_cli.c`) расширяемы; режимы
  `EDITOR/PRINT/ERROR` проверяются `test_cli_win32` (`tests/test_cli_win32.c`).
  `wWinMain` — `win_main.c:1711`; фактический разбор CLI — `:1723-1733`, но
  **после** `win_log_init()` (`:1713`), `win_session_init()` (`:1714`) и
  `win_prefs_load()` (`:1716`). Манифест — `res/app.manifest:13`,
  `asInvoker`.
- **Восстановление/лог.** `win_session_save_committed` (`win_session.c:421`)
  обновляет `path/canon/encoding/bom/eol`, baseline `meta.disk` через
  `win_file_stat_ex`, зовёт `brd_doc_mark_saved` и пересчитывает dirty.
  `win_log_init` (`win_log.c:299`) пишет лог рядом с exe.
- **Политики.** `tests/check_fs_policy.cmake` запрещает прямые Win32 FS-вызовы
  вне `fs_owner_paths` и ограничивает вызовы обёрток: в частности
  `win_file_write_atomic` разрешён только `win_file_io.c;win_main_save.c;
  win_print.cpp` (`:141`), `win_file_read_bytes` — только
  `win_file_io.c;win_main.c`; `ShellExecuteExW`, `CreateDirectoryW`,
  `GetTempPathW`, `GetFileInformationByHandle`, `GetModuleFileNameW` и т.п.
  входят в `fs_api_calls`. `tests/check_test_hermetic.cmake` запрещает в
  тестах `TaskDialog`, `MessageBox`, `GetTickCount`, `Sleep`, `SetForegroundWindow`
  и др.
- **VM-стенд.** `tools/accept_vm` — headless-клон golden Win11 (админ/WinAppDriver),
  сценарии S1–S8; стандартного пользователя и интерактивного UAC-стенда в нём
  нет.

## P1 — без исправлений план реализовывать нельзя

1. **Таймаут родителя противоречит подтверждению в child.**
   §5 рекомендует показывать в elevated-child TaskDialog «Continue/Cancel»,
   который ждёт клика пользователя без ограничения, а §9 задаёт родителю
   ожидание 30 с. Если пользователь думает дольше 30 с, родитель показывает
   тост «elevated save did not finish», оставляет документ dirty и считает
   попытку неудачной; child после клика Continue всё равно запишет файл.
   Состояние расходится: файл изменён, а родитель держит dirty и recovery
   со старым содержимым; при закрытии/выборе Discard пользователь может
   потерять данные или получить конфликт при следующем запуске. UIPI не
   даёт не-elevated родителю ни послать сообщение elevated-child, ни закрыть
   его диалог, ни убить его штатно.
   **Требование:** при наличии подтверждения в child родитель ждёт выход
   процесса без таймаута (или таймаут только у child-диалога с его собственным
   `status=cancelled` и выходом); нельзя объявлять неудачу и разблокировать UI,
   пока child может ещё записать target. Если таймаут всё же остаётся,
   определить инварианты: запрет любых действий, меняющих dirty/recovery, до
   выхода child, и невозможность поздней записи после «неудачи» (то есть
   фактически убить/остановить child или не таймаутить).

2. **TOCTOU между проверкой identity и записью + гонка `target_existed=0`.**
   §5 шаг 2 открывает target с `FILE_READ_ATTRIBUTES`, сравнивает baseline и
   закрывает handle; шаг 4 заново открывает target по пути внутри
   `win_file_write_atomic` (создаёт sibling temp, `ReplaceFileW`/`MoveFileExW`
   или direct-write для hardlink/reparse). Между проверкой и записью путь
   можно подменить (hardlink/junction/reparse/другой файл в user-writable
   каталоге) — elevated-child запишет уже другой объект. Для
   `target_existed=0` проверка «файла всё ещё нет» и последующий
   `win_file_write_atomic` тем более не атомарны: если target появился,
   `win_file_write_atomic` его заменит (или удалит чужой temp).
   **Требование:** проверять baseline и писать через один и тот же handle:
   для существующего target открыть его `GENERIC_READ|GENERIC_WRITE` с
   `FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE`,
   `GetFileInformationByHandle(Ex)` сравнить volume/file index/size/mtime,
   держать handle до коммита и использовать его для direct-write (truncate/
   write в этом handle), а для atomic-replace — `ReplaceFileW` при открытом
   handle с share delete (либо после replace проверить identity результата);
   для `target_existed=0` — `CreateFileW(..., CREATE_NEW)` и запись в
   полученный handle без `REPLACE_EXISTING`, `ERROR_FILE_EXISTS` трактовать
   как `changed`. `win_file_write_atomic` по пути для elevated-child не
   годится без отдельного handle-варианта.

3. **Родитель доверяет `result.txt` сильнее, чем можно.**
   §4/§3: родитель читает `result.txt` после выхода child, exit code —
   «только диагностика», отсутствие/порча result = `protocol_error`. Но
   `result.txt` лежит в `%TEMP%` того же пользователя: другой процесс того же
   пользователя может заранее создать/переписать `result.txt` со строкой
   `status=ok`; child с `CREATE_NEW` не сможет записать свой result и выйдет
   с ошибкой, а родитель проигнорирует exit code, прочитает подделанный
   `ok` и выполнит `win_session_save_committed` / `recovery_forget` /
   `dirty=false` — документ считается сохранённым, хотя target не изменён.
   Аналогично можно подменить `request.bin`/`payload.bin` между записью
   родителем и чтением child (см. п. 7), а подтверждение в child показывает
   только путь/размер, но не содержимое payload.
   **Требование:** (а) exit code — обязательный критерий успеха (ok=0,
   changed/write_failed/cancelled/bad_request — свои ненулевые коды);
   (б) после `status=ok` родитель обязан проверить target (identity изменился
   ожидаемо / size == `payload_size` / содержимое совпадает с `bytes` или
   хэшем payload), и только после проверкиcommit+recovery_forget; при
   несовпадении — ошибка, dirty сохраняется; (в) `result.txt` читать строго
   (лимит размера, точный формат) и не принимать пустой/чужой result как
   успех; (г) в §9 честно записать, что случайное имя каталога и `CREATE_NEW`
   не защищают от процесса того же пользователя (он перечисляет `%TEMP%`
   и переписывает файлы) — единственная реальная защита от подмены target —
   подтверждение в child с полным путём (не brief-путём, который может
   скрыть каталог) и проверка результата родителем.

4. **`win_file_identity_get`: «missing» и «ошибка» смешаны, baseline снимается
   поздно.** §6 говорит «missing file → exists=false, не ошибка», но при
   `CreateFileW(FILE_READ_ATTRIBUTES, OPEN_EXISTING)` отказ доступа
   (ACL/traverse, target — каталог, sharing) тоже вернёт ошибку; если
   трактовать её как `exists=false`, существующий файл станет
   `target_existed=0`, и child (тем более с текущим `win_file_write_atomic`)
   перезапишет его без baseline. Кроме того, §3 снимает identity после
   клика пользователя в диалоге elevation: файл, изменённый другим
   процессом, пока пользователь читал диалог, станет новым baseline и будет
   молча перезаписан — противоречит заявленному `changed -> не перезаписывать`.
   **Требование:** `exists=false` только при `ERROR_FILE_NOT_FOUND`/
   `ERROR_PATH_NOT_FOUND`; любые иные ошибки (включая `ERROR_ACCESS_DENIED` и
   каталог) — отказ от предложения elevation с обычным тостом и логом;
   baseline снимать до показа диалога предложения (сразу после неудачной
   записи/проверки конфликта), сохраняя его в `WinElevateOps`/параметрах.
   Read-only проверять по `dwFileAttributes` из того же открытого handle
   target, а не отдельным `GetFileAttributesW` (для symlink он отдаёт атрибуты
   самой ссылки, а не файла, — read-only цель может проскочить guard).

## P2 — существенные замечания

5. **Блокирующее ожидание на UI-потоке.** `WaitForSingleObject` на UI-потоке
   (§3) после закрытия TaskDialog держит message loop (UAC-фаза блокирует
   ожидаемо, но child-диалог/запись/медленный диск — нет): окно получает
   «Not responding»/ghost window, пользователь может убить процесс из
   диспетчера задач, а `WM_CLOSE`, поставленный в очередь, выполнится только
   после возврата. При этом `g_dlg_depth` уже 0 (диалог закрыт), и при
   возобновлении обработки сообщений сработают `activate_disk_check`/drop.
   **Требование:** на время ожидания child (и лучше всего всей последовательности
   предложение → UAC → child) держать `win_modal_enter()` + `EnableWindow(g_main,
   FALSE)` (или отдельный `g_saving`-guard в `WM_CLOSE`/командах/дропе),
   ждать циклом `MsgWaitForMultipleObjectsEx` с обработкой сообщений, не
   редактируя документ; либо вынести ожидание в рабочий поток с modal-progress
   и запретом ввода. `ShellExecuteExW` должен идти с
   `SEE_MASK_NOCLOSEPROCESS`, `lpFile` = абсолютный `GetModuleFileNameW(NULL)`
   (не UNC), `lpParameters` = корректно закавыченный request-путь (в
   `win_main_drop.c:210` уже есть `append_quoted`), затем
   `GetExitCodeProcess`. Учесть `CoInitializeEx(COINIT_APARTMENTTHREADED)` вокруг
   `ShellExecuteExW` (как в `win_dlg_system.cpp`). `ERROR_CANCELLED` от UAC —
   тихий возврат; прочие ошибки запуска — тост с Win32-причиной; таймаут, если
   он останется, — отдельный статус/тост и определённая судьба temp.

6. **CLI/child-режим: порядок и валидация.** `wWinMain` сейчас вызывает
   `win_log_init`, `win_session_init`, `win_prefs_load` до разбора CLI
   (`win_main.c:1713-1723`), поэтому заявление §5 «child не трогает
   MRU/prefs» неверно: prefs успеет прочитаться. Перенести разбор CLI и
   ранний child-путь до `win_session_init`/`win_prefs_load` (или как минимум
   до prefs), определить, нужен ли `win_log_init` в child: elevated-child
   **сможет** открыть лог рядом с exe в Program Files (вопреки §5), а в Debug
   допишет `=== bred4 start ===`/`exit`; лучше не инициализировать лог в
   child или писать только результат. `--elevated-save` должен быть
   взаимоисключающим не только с `--print`/`--printer`, но и с `--out`,
   `--pages`, `--encoding`, style/margin-флагами и позиционным файлом; в
   `test_cli_win32` добавить кейсы (нет значения, лишний аргумент, `--`).
   `win_cli_parse` сейчас выставляет `fatal` только для print-контекста —
   для elevated-ошибок нужен явный fatal/issue-kind, чтобы `MODE_ERROR`
   возвращал 1. В child валидировать request: magic/version/flags, точный
   размер request, `payload_size` == фактическому размеру payload и разумному
   лимиту (включая `> BRD_MAX_FILE_SIZE` с учётом UTF-16-раздутия), NUL
   внутри `target[MAX_PATH]`, `target` — абсолютный lexical путь (не
   `\\.\`/`\\?\`/relative/device), локальный fixed/ramdisk (проверять
   `win_path_media_class` и в child), не каталог, не пустой. Без этого
   elevated-child — произвольный elevated-write по любому пути, который
   просит request (см. п. 7/9).

7. **Temp-протокол и остаточные риски.** `%TEMP%` — не гарантированно
   per-user-private: переменная `TEMP` может быть переопределена на общий/
   мировой каталог, а в `%TEMP%` того же пользователя атакующий процесс может
   читать и менять `request.bin`/`payload.bin`/`result.txt`; `CREATE_NEW` и
   `WCHAR target[MAX_PATH]` тут не защищают. Нужны: CSPRNG
   (`BCryptGenRandom`/`SystemFunction036`) для имени каталога, явная проверка/
   создание с ограниченным DACL (или проверка, что `GetTempPathW` —
   приватный каталог пользователя), лимиты на размеры request/payload/result,
   явная фиксированная сериализация по полям (или `_Static_assert` на layout),
   строгий парсер результата и, желательно, контрольная сумма payload в
   request (ловит порчу, хотя не защищает от того же пользователя). Стартовая
   уборка `bred4-elevate-*` старше суток обязана не следовать reparse point/
   junction (иначе удалит чужие файлы за junction), удалять только известные
   имена протокола и только после проверки атрибутов (`OPEN_REPARSE_POINT`/
   `FILE_ATTRIBUTE_REPARSE_POINT`), каталог — `RemoveDirectoryW` без
   рекурсивного обхода. Payload не шифрован — ок как зафиксированный риск,
   но фраза «наследует ACL профиля» должна стать условием/проверкой, а не
   допущением.

8. **Классификация `ERROR_ACCESS_DENIED` и media-class.**
   `ReplaceFileW`/`MoveFileExW` могут вернуть `ERROR_ACCESS_DENIED` не только
   при ACL/read-only, но и при занятости/антивирусе/временном сбое; после
   получения `ACCESS_DENIED` перед предложением elevation стоит проверить
   цель: атрибуты (READONLY/DIRECTORY/REPARSE), попробовать открыть target на
   запись (`GENERIC_WRITE`, share all) и убедиться, что это именно ACL-отказ,
   а не `ERROR_SHARING_VIOLATION`/`ERROR_LOCK_VIOLATION`; иначе сценарий
   «sharing violation → обычный тост» в VM-тесте №6 может дать ложное
   предложение UAC. `win_path_media_class` трактует любой путь `\\...` как
   REMOTE (`win_file_io.c:754-756`), поэтому нормализованный `\\?\C:\...`
   будет ошибочно отклонён (или, наоборот, требует нормализации до вызова —
   `win_path_lexical`). Проверять media и в родителе, и в child.

9. **Политики сборки и тестируемость.** В таблице §7 нет `CMakeLists.txt`,
   хотя новый `win_elevate.c` и, возможно, `win_file_identity.c` нужно
   добавить в `bred4` и тестовые таргеты (в текущем дереве множество
   win32-тестов перечисляют `win_file_io.c`/`win_cli.c` вручную). Без правок
   `tests/check_fs_policy.cmake` сборка/гейт упадут: `win_elevate.c` нужно
   внести в `fs_owner_paths` и в `wrap_win_file_write_atomic` /
   `wrap_win_file_read_bytes`/`wrap_win_file_stat_ex` (смотря что он зовёт),
   а `win_file_identity.c` — либо оставить внутри `win_file_io.c`, либо
   добавить в владельцев FS. Тестовая часть §8 нереализуема в нынешнем виде:
   `write_and_commit_meta` — static в `win_main_save.c`, который компилируется
   только в приложение `bred4` (нет ни одного тестового таргета с ним);
   `WinElevateOps` с `launch/read_result/identity_get` не позволит проверить
   «parent commit meta, dirty=false» без вынесения оркестровки сохранения в
   тестируемый модуль/таргет (и без шва для temp-каталога/имени/RNG, иначе
   тесты залезут в реальный `%TEMP%` и нарушат `test_hermetic`). Определить
   в §7/§8 конкретный тестовый таргет и состав исходников; учесть запрет
   `TaskDialog`/`GetTickCount`/`Sleep` в тестах (`check_test_hermetic.cmake`).

10. **«Save As…» из диалога elevation теряет выбранный путь.**
    `save_as_flow()` (`win_main_save.c:278`) всегда открывает диалог с
    `g_session.meta.path` (`:280-284`), а при отказе после Save As в
    защищённый каталог `g_session.meta.path` ещё старый. «Save As…» из
    диалога откроет диалог в старом месте, а не на отклонённом пути.
    Нужен вариант `save_as_flow_at(const WCHAR *initial_path)` (или параметр
    пути в `save_as_flow`), который передаёт отклонённый путь в
    `win_dlg_save_as`. Заодно в §7 явно описать, что на access denied
    основной тост `write_and_commit_meta` (`:176-180`) **не** показывается
    до диалога (иначе пользователь увидит тост и диалог), и что `bytes`
    освобождается во всех ветках (cancel/save-as/changed/protocol_error/ok),
    а qpc-метрика `%.1f ms` не включает минуты ожидания UAC (мерить отдельно).

11. **`wWinMain`/лог/`app_shutdown`.** Помимо порядка CLI (п. 6):
    child-путь должен явно решить, вызывать ли `app_shutdown`/`win_log_shutdown`
    (сейчас `atexit` закроет лог, но `flo exit` не напишется, а `app_shutdown`
    трогает prefs/MRU/пул). Не создавать окно, не регистрировать классы, не
    вызывать `SetTimer`, не трогать recovery — ранний return до всего этого
    должен быть проверен по шагам `wWinMain`; учесть, что `win_dark_init` и
    `win_find_set_services` сейчас стоят до активации/восстановления.

12. **VM-приёмка не соответствует `tools/accept_vm`.** §8 перечисляет VM GUI
    шаги через `vm-ui-test`/`tools/accept_vm`, но golden-клон — админский,
    headless, с WinAppDriver; стандартного пользователя, UAC-включённого
    профиля и защищённого каталога `C:\Program Files\Bred4Test\` там нет, а
    UAC secure desktop и elevated TaskDialog нельзя автоматизировать
    SendInput/WAD (это отмечено в §9, но не согласовано с §8). Разделить
    приёмку: (а) автоматизируемая часть — unit/fake-launcher и headless
    child-протокол (можно запускать elevated-child из админской сессии VM
    без UAC); (б) реальный UAC-сценарий — только ручная интерактивная
    приёмка на VM/машине со standard user + UAC on, с чек-листом; либо явно
    добавить подготовку такого стенда в `tools/accept_vm` (новая VM-роль,
    интерактивный вход, создание пользователя/ACL). Сценарий №9 (WM_CLOSE во
    время диалога) сформулировать по конкретному поведению: какой HWND
    закрывается, что ожидается с dirty prompt и `g_dlg_depth`.

## P3 — неточности и редакционные

- **Противоречие по тостам отмены.** §2: «Отмена/отказ elevated-child — тост с
  причиной»; §8: «cancelled/UAC cancel: dirty=true, без тоста». Зафиксировать
  матрицу: UAC `ERROR_CANCELLED` — тихо; child `status=cancelled` (Cancel в
  подтверждении) — либо тихо, либо тост, но одинаково в §2/§8/§9; прочие
  ошибки запуска/`write_failed`/`changed`/`protocol_error` — тост с причиной.
- **Статусы и коды.** §4 перечисляет `ok|changed|write_failed|bad_request|
  cancelled`, §3 — ещё `protocol_error`; определить, кто его выставляет
  (родитель при отсутствии/порче result), и соответствие exit code статусам.
- **Ссылки.** В `docs/PLAN.md` пункт про сохранение без прав — строка 1392
  (не 1384-1390); `win_main.c:1722` — это `brd_oom_set_hook`, разбор CLI
  начинается с `:1723`; остальные ссылки (`win_main_save.c:137/233/278`,
  `win_main.c:204/1711`, `audit_backlog_2026-11-23.md:55-56`) верны.
- **«Предыдущая попытка не была elevated-child».** В формулировке §2 это
  смешивает parent и child: повышенный экземпляр отсекается проверкой
  `TokenElevation != 0`; child-режим вообще не доходит до save-flow. Явно
  записать обе проверки и поведение при неудачном `GetTokenInformation`
  (рекомендую не предлагать elevation, показать обычную ошибку/тост — иначе
  риск цикла).
- **Оценка.** Бэклоговая оценка M занижена с учётом handle-safe записи,
  валидации протокола, UI-wait, тестового шва и ручной UAC-приёмки — ближе к
  M/L; это стоит отразить в §10.
- **Hardlink/reparse.** §6 сохраняет семантику `win_file_write_atomic`, но
  для таких целей elevated-child пишет direct-write (не атомарно): при сбое
  посередине original может быть частично перезаписан. Это паритет с текущим
  поведением, но в §11/§9 стоит повторить, что для hardlink/reparse
  атомарность не гарантируется и при `write_failed` original может быть
  изменён.
- **Формулировка «free bytes в одном месте».** Уточнить, что `bytes`
  удерживается до завершения elevated-записи и освобождается на всех
  выходах, включая отказ пользователя и `Save As`; `st`/`ascii_bytes` нужны
  после записи для предупреждений.

## Открытые решения (§12) — рекомендации

1. **Подтверждение в child:** да, обязательно, не опционально. Без него
   любой процесс того же пользователя запускает `bred4.exe --elevated-save`
   с поддельным request и получает elevated-write после согласия на UAC;
   случайное имя temp-каталога от этого же пользователя не защищает.
   Показывать полный путь target (не brief), размер и (желательно) хэш/
   превью; путь экранировать от управляющих/bidi-символов.
2. **Таймаут:** при подтверждении в child — не таймаутить родителя (ждать
   выход процесса, UI держать в modal-wait с прокачкой сообщений); если
   хочется ограничить — таймаут только внутри child-диалога с
   `status=cancelled`. 30 с на запись без подтверждения — тоже рискованно на
   больших документах/медленном диске/AV; лучше ждать выход процесса.
3. **Read-only:** в v1 только Save As (отдельный диалог/сообщение); «Clear
   read-only and save elevated» расширяет scope и требует отдельной политики.
4. **Шифрование payload:** отложить, но зафиксировать проверку приватности
   `%TEMP%`, CSPRNG-имя и безопасную уборку; `CryptProtectData` — отдельным
   пунктом.
5. **Новый файл в защищённом каталоге:** разрешать, но только через
   `CREATE_NEW` в child (атомарно), с `target_existed=0` и трактовкой
   `ERROR_FILE_EXISTS` как `changed`; не использовать `win_file_write_atomic`
   для создания нового target.

## Минимальные правки плана перед реализацией

- §3: baseline до диалога; handle-based проверка+запись; wait без
  противоречащего таймаута; матрица результатов/тостов; `Save As` с исходным
  путём.
- §4: лимиты и строгий формат request/result (и, желательно, хэш payload);
  exit code обязателен; сериализация по полям; CSPRNG; безопасная уборка
  temp (без reparse-обхода).
- §5: ранний child до `win_session_init`/`win_prefs_load`; не открывать лог;
  полная валидация пути/типа/лимитов; `CREATE_NEW` для нового target;
  handle-вариант записи.
- §6: контракт `win_file_identity_get` (`exists=false` только на
  FILE_NOT_FOUND/PATH_NOT_FOUND; остальное — ошибка); атрибуты read-only из
  handle; запрет каталогов/device-путей/`\\?\`.
- §7: добавить `CMakeLists.txt`, `tests/check_fs_policy.cmake`
  (`fs_owner_paths` и allowlist обёрток), тестируемый модуль/таргет для
  оркестровки сохранения, обновление `test_cli_win32`; убрать
  «write_and_commit_meta тестируется через ops» без вынесения логики.
- §8: разделить автоматическую (fake launcher/headless child) и ручную
  UAC-приёмку; убрать расчёт на headless `accept_vm` для UAC; добавить
  проверку exit code/подделанного result и sharing-пробы.
- §9: честно описать same-user tampering temp и что подтверждение в child
  обязательно; `%TEMP%` ACL — проверять, а не предполагать; cleanup без
  reparse-обхода; описать блокировку UI и «Not responding».
- §10: S1 включить handle-безопасный child и протокол; S2 — UI-wait и
  `Save As` путь; S3 — обязательное подтверждение, политики, CMake/policy,
  ручная приёмка; оценка M/L.
