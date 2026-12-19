# План: сохранение с повышением прав (Save elevation, UAC)

Статус: предложение, не реализовано. Дата: 2026-12-19.
Основание: backlog `docs/PLAN.md:1384-1390`, аудит `docs/notes/audit_backlog_2026-11-23.md:55-56` (оценка M).

## 1. Цель

Дать пользователю явный путь сохранить текущий документ в файл, который
запрещён ACL текущему процессу, без выхода из редактора и без потери
несохранённых данных. Молчаливое повышение прав запрещено: только по
действию пользователя в диалоге ошибки.

Не входит:

- автоматический retry с `runas` без вопроса;
- повышение прав самого процесса (невозможно) и постоянный elevated-режим;
- запись в файл с атрибутом read-only без явного решения пользователя;
- повышение прав на UNC/сетевых путях (UAC не даёт сетевых credentials);
- long paths >MAX_PATH (отдельный backlog);
- Mac/Linux (там другая модель прав).

## 2. UX

Триггер — только `BRD_FILE_ERR_ACCESS_DENIED` от обычной записи
(`write_and_commit_meta`, `win_main_save.c:137`), причём:

- процесс **не** elevated (`TokenElevation == 0`);
- target — локальный fixed/ramdisk (`win_path_media_class`);
- файл не имеет `FILE_ATTRIBUTE_READONLY` (для read-only показываем
  отдельное сообщение и предлагаем Save As; elevation не поможет);
- предыдущая попытка не была elevated-child (guard от цикла).

Диалог (TaskDialog, `dlg_buttons`, `win_main.c:204`):

```
Cannot save file
<brief-path>: access is denied.

[Save with administrator rights] [Save As...] [Cancel]
```

- **Save with administrator rights** — запрос UAC, затем запись.
- **Save As...** — обычный `save_as_flow()`; пользователь выбирает доступное
  место. Это не автоматический fallback после отказа UAC.
- **Cancel** — документ остаётся dirty, без второго тоста.

Отмена UAC (`ShellExecuteExW` → `ERROR_CANCELLED`) — тихий возврат: документ
dirty, никаких ошибок. Отмена/отказ elevated-child — тост с причиной,
документ dirty.

Успех: те же последствия, что у обычного save: `win_session_save_committed`,
`brd_doc_mark_saved`, `recovery_forget`, `mru_touch_current`,
`doc_ui_refresh`, предупреждения encoding/BOM/EOL.

## 3. Поток

```
doc_save / save_as_flow
  serialize -> bytes, stats
  win_file_write_atomic
    ok -> commit meta, free
    access denied -> offer_elevated_save
       user cancels -> keep dirty
       user chooses Save As -> save_as_flow
       user chooses elevate:
          capture target identity (size/mtime/volume/file index)
          write temp: request.bin + payload.bin
          ShellExecuteExW(self, "--elevated-save <request>", runas)
          wait child (bounded), read result
          ok -> commit meta, recovery forget, free
          changed/write_failed/cancelled -> toast, keep dirty
          cleanup temp dir
```

Родитель блокирует UI на время UAC/записи (`WaitForSingleObject` на UI-потоке):
это обычное синхронное сохранение, редактирование во время ожидания исключено,
гонки `saved_state_id` нет. UAC secure desktop и так забирает ввод. Курсор —
`IDC_WAIT`, `win_modal_enter/leave` вокруг диалога.

## 4. Протокол temp

Каталог: `%TEMP%\bred4-elevate-<pid>-<tick>-<rand>\`, создаётся `CreateDirectoryW`
с `CREATE_NEW`-семантикой; имя непредсказуемо. Внутри:

- `request.bin` — фиксированная структура (без парсера):
  ```
  char     magic[8]      "BRD4ELV1"
  uint32_t version       1
  uint32_t flags         bit0 target_existed
  WCHAR    target[MAX_PATH]
  uint64_t payload_size
  uint64_t baseline_size
  uint64_t baseline_mtime  (FILETIME as u64)
  uint32_t baseline_volume
  uint64_t baseline_index  (high<<32 | low)
  uint32_t reserved[4]
  ```
- `payload.bin` — ровно те байты, которые родитель получил от
  `brd_doc_serialize` (encoding/BOM/EOL уже применены).
- `result.txt` — пишет child, ASCII:
  ```
  v1
  status=ok|changed|write_failed|bad_request|cancelled
  winerr=<число>
  ```

Родитель читает `result.txt` после выхода child; exit code — только
диагностика. Отсутствующий/битый result = `protocol_error`.

Временный каталог удаляется родителем в `finally` (payload → request →
result → каталог). Если удаление не удалось (child ещё держит handle), файлы
остаются; добавляем стартовую уборку `bred4-elevate-*` старше суток
(отдельная маленькая функция, не трогает чужие temp).

Payload не шифруется в v1: каталог в per-user `%TEMP%`, наследует ACL профиля.
Если документ чувствительный, это остаточный риск; `CryptProtectData` —
опция на будущее, не в первом срезе.

## 5. Elevated child

CLI: внутренний флаг `--elevated-save <request>`. Добавить
`WIN_CLI_MODE_ELEVATED_SAVE` в `win_cli.h`, поле `elevated_request[MAX_PATH]`
в `WinCliOptions`; `win_cli_mode` возвращает новый режим. Флаг эксклюзивен:
с `--print`/`--printer` — ошибка. В usage/help не выводится.

В `wWinMain` (`win_main.c:1711`) обработать режим **до** `win_dark_init`,
создания окна, `activate_existing` и recovery cleanup: child не создаёт
окно, не читает recovery, не трогает MRU/prefs. Он:

1. читает request, проверяет magic/version/размеры/payload;
2. при `target_existed` открывает target с `FILE_READ_ATTRIBUTES` и сравнивает
   volume serial/file index/size/mtime с baseline; при `target_existed=0`
   проверяет, что target всё ещё отсутствует;
3. при несовпадении — `status=changed`, ничего не пишет;
4. читает payload, вызывает `win_file_write_atomic(target, bytes, len, &err)`;
   child elevated, поэтому ACL-барьер снят; read-only/занятость вернут свою
   ошибку и `status=write_failed`;
5. пишет `result.txt` (создаётся `CREATE_NEW`, не перезаписывает чужой файл),
   выходит с 0/1.

Child не использует `win_session`, не делает `brd_doc_mark_saved`, не пишет
восстановление. Логи — в result; `win_log` может не открыть лог рядом с exe
(Program Files), это не ошибка.

**Подтверждение в child (решение требует подтверждения).** Рекомендую
показывать elevated-child короткий TaskDialog: «Bred4 will save <path> with
administrator rights (N bytes). Continue?» / Continue / Cancel. Это защита от
того, что другой процесс того же пользователя запустит `bred4.exe
--elevated-save` с поддельным request и попросит пользователя подтвердить
UAC: пользователь увидит целевой путь. Цена — второй клик после UAC. Если
считаем это лишним, фиксируем остаточный риск в разделе 9 и не показываем.

## 6. Проверка target и целостность

Добавить в `win_file_io` (или отдельный `win_file_identity.[ch]`):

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

`GetFileInformationByHandle` через `CreateFileW(FILE_READ_ATTRIBUTES,
share all, OPEN_EXISTING)`; missing file → `exists=false`, не ошибка.
`win_file_stat` (size/mtime) остаётся для UI; identity — для elevated
handoff. Для hardlink/reparse child пишет через тот же
`win_file_write_atomic`, поэтому семантика replace/direct сохраняется.
Read-only атрибут child не снимает: это отдельный явный сценарий.

## 7. Точки интеграции

| Файл | Что меняется |
|---|---|
| `win_main_save.c:137` `write_and_commit_meta` | разделить serialize и write; на access denied вызвать `elevate_offer_and_save(path, bytes, len, stats, enc/eol/bom)`; commit meta после успеха; free bytes в одном месте |
| `win_main_save.c:233` `doc_save` | без изменений по логике конфликтов; ошибка доступа приходит из write |
| `win_main_save.c:278` `save_as_flow` | тот же путь; для нового path baseline `exists=false` |
| `win_main_internal.h` | `DLG_BTN_ELEVATE = ...`, прототип `elevate_*` |
| новый `win_elevate.[ch]` | протокол request/result, temp dir, identity baseline, `ShellExecuteExW(runas)`, wait, cleanup, тестовый launcher seam |
| `win_file_io.[ch]` | `WinFileIdentity`, get/equal |
| `win_cli.[ch]` + `win_main.c:1722` | `--elevated-save`, mode, ранний child-путь |
| `win_log.c`/result | child пишет result; лог не обязателен |
| `docs/ARCHITECTURE.md` | раздел сохранения и CLI: elevated mode, temp protocol, security notes |
| `docs/third_party.md` | не требуется (без новых зависимостей) |

Тестовый шов: `WinElevateOps` с указателями
`launch(request, &exit_code, &err)`, `read_result`, `identity_get`;
в тестах подменяем launch на fake, который копирует payload в target или
эмулирует `changed/cancelled/write_failed`. `write_and_commit_meta` вызывает
`win_elevate_save(..., ops)`; production ops — реальный `ShellExecuteExW`.

## 8. Тесты

Unit/win32 (без реального UAC):

- request write/read/validate: magic, version, target, payload size,
  target_existed, baseline roundtrip; битый/короткий request → bad_request.
- result write/read: ok/changed/write_failed/cancelled; отсутствующий result →
  protocol_error.
- identity: same file; изменённый mtime/size/index; missing→exists flag;
  hardlink/reparse (если доступно).
- fake launcher:
  - ok: payload копируется в target, parent commit meta, dirty=false;
  - changed: target не изменён, dirty=true, ошибка changed;
  - write_failed: target не изменён, dirty=true, Win32 reason в тосте;
  - cancelled/UAC cancel: dirty=true, без тоста.
- no elevation when `TokenElevation` (через debug seam);
- read-only: диалог elevation не предлагается, предлагается Save As;
- remote/removable path: elevation не предлагается;
- sharing violation: elevation не предлагается, обычный тост;
- temp cleanup: после ok/changed/cancelled каталог удалён; при занятом
  handle — остаётся и убирается на старте;
- `test_hermetic`: новых UI/окон в тестах нет, child mode не создаёт окно.

VM GUI (Hyper-V, `vm-ui-test`/`tools/accept_vm`, standard user, UAC on):

1. Открыть файл в `C:\Program Files\Bred4Test\` (создан заранее админом),
   изменить, Ctrl+S → диалог → Save with administrator rights → UAC →
   Continue в child → файл на диске побайтово равен ожидаемому, dirty снят,
   recovery пуст, MRU обновлён, temp удалён.
2. Cancel в UAC → документ dirty, файл не изменён, без второго диалога.
3. Cancel в child → файл не изменён, dirty.
4. Пока висит UAC/child, изменить target другим процессом (или заранее
   подложить): child `changed`, файл не перезаписан, parent dirty.
5. Read-only target → нет предложения elevation, есть Save As.
6. Файл, занятый writer’ом (sharing violation) → нет elevation.
7. Уже elevated запуск: access denied → обычный тост, без runas.
8. Hardlink/reparse target: elevated save сохраняет семантику
   `win_file_write_atomic`.
9. Закрытие окна с этим диалогом: WM_CLOSE не виснет, dirty prompt корректен.

## 9. Безопасность и остаточные риски

- **Главный риск**: любой процесс того же пользователя может запустить
  `bred4.exe --elevated-save <свой request>`; пользователь увидит UAC от
  Bred4 и может согласиться. Elevated child не может достоверно доказать, что
  request создал именно текущий экземпляр Bred4. Меры: (1) никогда не
  повышать молча; (2) случайное имя temp-каталога; (3) рекомендация —
  подтверждение в child с целевым путём и размером; (4) отказ на
  remote/read-only/уже elevated; (5) result и request создаются `CREATE_NEW`,
  не перезаписывают чужие файлы. Если подтверждение в child не делаем — риск
  фиксируется как принятый.
- Payload в `%TEMP%` содержит текст документа; каталог per-user, удаляется;
  шифрование — опция будущего.
- UAC secure desktop нельзя автоматизировать SendInput’ом: живая приёмка
  elevation — только ручная (VM с интерактивной сессией).
- Timeout ожидания child (предлагаю 30 с): по истечении — тост «elevated save
  did not finish», документ dirty, temp не удаляем сразу (child может ещё
  писать); стартовая уборка позже. Не убивать elevated child без явной
  необходимости.
- `ShellExecuteExW` с `runas` блокируется на UAC; UI на это время не
  обрабатывает сообщения — это ожидаемо для save. Не показывать прогресс-диалог
  в первом срезе.
- Не менять атрибуты read-only и ACL; не делать backup-копию target.
- Не поддерживать UNC/сетевые пути: UAC не даёт сетевых credentials.

## 10. Этапы

1. **S1. Протокол и child (headless).** `WinFileIdentity`, request/result,
   temp dir, `--elevated-save`, child write; unit-тесты на fake payload.
2. **S2. Parent UX.** `DLG_BTN_ELEVATE`, диалог, `ShellExecuteExW`, wait,
   commit meta, cleanup; fake launcher tests; read-only/remote/sharing guards.
3. **S3. Безопасность и приёмка.** Child confirmation (если принято), startup
   cleanup, `test_hermetic`, `test.bat fast`, `gate.bat`, ручная VM-приёмка
   UAC, документация `ARCHITECTURE.md`, запись в memo.

## 11. Критерии приёмки

- Обычный save не меняет поведение и скорость.
- Elevation предлагается только на локальный не-read-only access denied,
  только не-elevated процессом, только по явному действию.
- After ok: файл побайтово соответствует serialized bytes, dirty снят,
  recovery/MRU/UI обновлены, temp удалён.
- After cancel/changed/failure: файл не изменён, документ dirty, причина
  понятна; original не повреждён.
- Нет циклов `runas`, нет молчаливого повышения, нет перезаписи target при
  changed.
- `gate.bat` зелёный; ручная UAC-приёмка в VM пройдена.

## 12. Открытые решения

1. Показывать ли подтверждение в elevated child (рекомендую да; +1 клик).
2. 30 с timeout child: тост и оставить temp или ждать бесконечно.
3. Read-only: только Save As или добавить явное «Clear read-only and save
   elevated» (второй вариант расширяет scope).
4. Шифровать payload (`CryptProtectData`) в v1 или отложить.
5. Разрешать elevation для нового файла в защищённом каталоге (Save As) или
   только для уже существующего target. Рекомендую разрешать оба, с
   `target_existed=0` и проверкой, что файл не появился.
