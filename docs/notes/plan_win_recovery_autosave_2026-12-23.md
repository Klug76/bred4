# План: Windows — периодический recovery-снапшот (autosave)

Дата: 2026-12-23. Статус: реализовано 23.12 (аудит —
`docs/notes/audit_plan_win_recovery_autosave_2026-12-23.md`; все блокеры и
should-fix учтены; внешнее мнение по UX учтено — см. «Внешнее мнение»;
приёмка — `docs/notes/acceptance_win_recovery_s10_2026-12-23.md`).

## Цель

Закрыть паритетный пробел Windows в recovery: сейчас контейнер пишется только
в `WM_QUERYENDSESSION` (`src/platform/win32/win_main.c:1369`,
`win_main_recovery.c:175`), поэтому краш, `taskkill /F`, BSOD и пропадание
питания теряют всё несохранённое. На mac и tty периодические снапшоты уже
работают (debounce 3 с; у tty дополнительно жёсткий максимум 15 с; лимиты
16/64 МиБ; снимок при уходе в фон; удаление на save/clean).

Второй мотив — безопасность нового сценария: с периодическими снапшотами живой
`.brd` становится обычным. `win_recovery_claim_next` (`win_recovery.c:703`) не
проверяет, жив ли владелец контейнера, поэтому второй экземпляр при старте
сможет захватить контейнер работающего процесса, восстановить чужой буфер в
своё окно (startup restore — тост, `win_main_recovery.c:216-229`), после чего
два процесса начнут перезаписывать один файл
(`MoveFileExW(REPLACE_EXISTING)`). Без исправления это станет штатным
сценарием «два окна + правка + запуск третьего».

## Текущее состояние (факты)

- `win_recovery_write(doc, info, inout_file[MAX_PATH])`
  (`win_recovery.c:394`) пишет атомарно `.tmp` + `MoveFileExW`; при пустом
  `inout_file` генерирует `rec-<pid>-<tick>-<n>.brd`, иначе перезаписывает
  tracked-файл.
- `g_recovery_file` (`win_main.c:54`) — процессный путь контейнера; очищается
  только `recovery_forget()` после успешного delete (`win_main_recovery.c:11`).
- Единственный production-вызов записи — session end; `recovery_write_if_dirty`
  при чистом документе удаляет контейнер, иначе пишет без лимита размера.
- Удаление: save/Save As (`win_main_save.c:392`), New (`:58`), Open/Reload
  (`win_main.c:667`), Close (`:1361`), Open from Disk удаляет claim
  (`win_main.c:733`), restore другого документа (`win_main_recovery.c:123`).
- Undo-to-clean контейнер не удаляет: dirty пересчитывается
  (`win_main.c:1406-1420` → `win_session_note_doc_changed`), но recovery не
  участвует; файл доживает до следующего session end или Close.
- Каждый edit/undo/redo приходит в UI-поток синхронным
  `BRED4WM_DOC_CHANGED` (`win_edit_edit.c:70-75,939,953,1012`).
- Таймеры главного окна: `SPLIT_RESIZE_TIMER = 1`, `EVICT_TIMER = 2`
  (1 Гц, `win_main.c:1619`), оба — `TIMERPROC`; `WM_TIMER` в `main_wnd_proc`
  не обрабатывается. Тестового шва для таймеров `win_main` нет (тесты не
  компилируют `win_main*.c`).
- `brd_doc_text_bytes(doc)` (`core/brd_doc.c:2904`) — кэш по
  `content_version`; включает EOL.
- Размер снапшота: `32 + 8·line_count + body_len` (`brd_snapshot.c:121-127`,
  `SNAP_LINE_SIZE 8`), `body_len` — байты строк без EOL.
- Тест `test_recovery_win32` линкует `win_recovery.c` + `win_recovery_spawn.c`,
  без HWND; краш имитируется «оставить `.brd` и загрузить его в новой сессии»,
  каталог изолируется `BRED4_RECOVERY_DIR`.
- `fs_policy` запрещает `win_main_recovery.c` прямые FS-вызовы; контейнер —
  владелец FS (`tests/check_fs_policy.cmake:60-71,149-152`).

## Решение

### 1. Политика и решения — чистый модуль

`src/platform/win32/win_recovery_sched.{h,c}`. Ни Win32, ни часов внутри:
время и размеры передаются параметрами, поэтому границы тестируются без
`Sleep` и виртуальных таймеров. Модуль владеет не только арифметикой, но и
решениями (precedent — `win_drop_policy.c` + `test_win_drop_win32`).

```c
typedef struct {
    bool     active;       /* есть правки после последнего снапшота */
    bool     paused;       /* лимит 16 МиБ уже залогирован */
    uint64_t due_ms;       /* debounce-дедлайн */
    uint64_t deadline_ms;  /* жёсткий максимум непрерывного набора */
} WinRecoverySched;

typedef enum {
    WIN_REC_NONE = 0,
    WIN_REC_DROP,          /* документ чист — удалить контейнер */
    WIN_REC_PAUSE,         /* снимок превысил бы cap — не писать, лог один раз */
    WIN_REC_WRITE,
} WinRecAction;

void         win_recovery_sched_note_edit(WinRecoverySched *s, uint64_t now_ms);
bool         win_recovery_sched_should_write(const WinRecoverySched *s,
                                             uint64_t now_ms);
uint64_t     win_recovery_sched_next_ms(const WinRecoverySched *s,
                                        uint64_t now_ms);
void         win_recovery_sched_written(WinRecoverySched *s);
void         win_recovery_sched_failed(WinRecoverySched *s, uint64_t now_ms);
void         win_recovery_sched_size_ok(WinRecoverySched *s);
void         win_recovery_sched_reset(WinRecoverySched *s);
WinRecAction win_recovery_sched_tick(WinRecoverySched *s, bool dirty,
                                     uint64_t text_bytes,
                                     uint64_t line_count, uint64_t now_ms);
WinRecAction win_recovery_sched_flush(WinRecoverySched *s, bool dirty,
                                      uint64_t text_bytes,
                                      uint64_t line_count);
```

Константы: `WIN_REC_DEBOUNCE_MS 3000`, `WIN_REC_HARD_MS 15000`,
`WIN_REC_PERIODIC_MAX (16u << 20)`. Один лимит для periodic и фонового
снимка (внешнее мнение: 64 МиБ на alt-tab дают синхронный столл; session end
по-прежнему без лимита).

Семантика (порт tty-планировщика `tty_recovery.c:538-707`; mac — опорный UX):

- `note_edit`: если `active == false` → `deadline = now + 15 с`;
  всегда `due = now + 3 с`. Undo/redo считаются правкой.
- `should_write`: `active && now >= min(due, deadline)`.
- `next_ms`: `0` при `!active`, иначе `max(now, min(due, deadline))` —
  прошедший дедлайн даёт `now`, а не underflow (аудит S2).
- `written` → `active=false`, дедлайны 0; **`paused` не снимается** (аудит N2).
- `failed(now)` → `due = now + 3 с`, `deadline = max(deadline, due)`;
  серия неудач не превращается в busy-loop.
- `size_ok` снимает `paused`; новый edit при `paused` снова армит `active`.
- Граница снапшота: `32 + 8·line_count + text_bytes` — верхняя оценка
  (EOL входит в `text_bytes`, но не в тело). `tick`/`flush`: `!dirty` →
  `DROP` (+ reset); нет правок/не due → `NONE`; оценка > cap → `PAUSE`
  (ровно один переход, повторных логов нет); иначе `WRITE`.
- Двухступенчатая проверка в контроллере: если `32 + 8·line_count > cap`,
  `text_bytes` не считается вовсе (патологические мега-строчные документы);
  иначе `brd_doc_text_bytes`. При таком pre-check реальный размер снапшота
  гарантированно ≤ cap, post-write проверка не нужна; тест ассертит
  `snap_len <= bound`.

### 2. Таймер и интеграция в контроллере

`src/platform/win32/win_main_recovery.c`, объявления —
`win_main_internal.h`:

- `#define RECOVERY_TIMER 3` (1 и 2 заняты split/evict), one-shot `TIMERPROC`:
  `KillTimer`, затем `recovery_periodic_tick()`, затем `recovery_arm()`.
- `recovery_arm()`: `next = next_ms(now)`; `next == 0` → `KillTimer`, иначе
  задержка в знаковом виде (`next <= now → 1`, верхний кламп `INT_MAX`),
  `SetTimer(g_main, RECOVERY_TIMER, delay, proc)`; возврат `SetTimer`
  проверяется (WARN один раз), `KillTimer` — только при `g_main != NULL`.
- `recovery_note_edit()`: `note_edit(GetTickCount64())` + `recovery_arm()`;
  вызывается из `BRED4WM_DOC_CHANGED` после `doc_dirty_recheck`
  (`win_main.c:1416`).
- `recovery_periodic_tick()`: собрать `dirty`, `text_bytes`, `line_count` →
  `win_recovery_sched_tick`; `DROP` → `recovery_drop_current()` + снять
  статус-флаги, `PAUSE` → один INFO
  `recovery: periodic paused: document >16 MiB` + выставить
  `meta.rec_paused` (статус-строка), `WRITE` →
  `recovery_write_current(false)`; успех → `written` + снять
  `rec_paused`/`rec_failed`, ошибка → `failed` + WARN один раз на серию +
  `meta.rec_failed`. Изменение статус-флагов вызывает
  `win_statusbar_set_doc` (см. §4).
- `recovery_write_current(bool forced)` — вынесенный общий хвост:
  `win_session_fill_recovery_info` + `win_edit_capture_persist` активной
  панели + `GetWindowPlacement` + `win_recovery_write[_forced]`. Placement
  пишется и в периодический снимок: после краша окно восстанавливается там же.
- `recovery_write_if_dirty()` (session end) сохраняет семантику (clean →
  drop; dirty → запись без лимита) и вызывает **forced**-вариант: lock-конфликт
  не должен блокировать выключение (аудит S3). Блокировка — только при
  реальной ошибке записи. На успехе `sched_written`.
- `recovery_flush_background()` при `WM_ACTIVATEAPP(wp == 0)`
  (`win_main.c:1552`): `win_recovery_sched_flush` (dirty, тот же cap 16 МиБ) →
  `DROP`/`NONE`/`PAUSE`/`WRITE`; guard `g_rec_shutdown` (аудит S1).
- `recovery_forget()` = `recovery_session_end_unblock()` +
  `recovery_drop_current()`; **`sched_reset` + `KillTimer` выполняются до
  раннего return** по пустому `g_recovery_file` (аудит S1/N1). Drop не трогает
  shutdown block reason.
- `recovery_shutdown()` (из `app_shutdown`, `win_main.c:1654`, до
  `DestroyWindow`): `g_rec_shutdown = true`, `KillTimer`,
  `win_recovery_lock_release`.

Всё синхронно на UI-потоке; reentrancy-guard не нужен (в отличие от mac с
асинхронными событиями). Таймер может сработать внутри modal-loop (Save As,
TaskDialog, Settings): запись атомарная, отмена диалога оставляет корректный
контейнер, завершённый save вызывает `recovery_forget`.

### 3. Liveness контейнера (named mutex)

`win_recovery.c/h`:

- Один owning-контейнер на процесс (модель «один файл = один процесс = одно
  окно», `PLAN.md:147`): static `HANDLE g_rec_lock`, `WCHAR
  g_rec_lock_name/Path`.
- Имя: `Global\Bred4Recovery-<fnv64-канонического-пути-в-нижнем-регистре>`.
  `Global\` выбран вместо `Local\` сознательно: `Local\` не видит объекты
  другого сеанса того же SID (RDP + консоль), а это вернуло бы ровно ту порчу
  контейнера, которую фиксим. Для mutex `SeCreateGlobalPrivilege` не
  требуется (проверка касается file-mapping объектов). DACL по умолчанию
  пускает процессы того же пользователя; чужой пользователь может squat-нуть
  имя — periodic тогда встанет на паузу, session end всё равно пишет
  (documented limitation).
- `CreateMutexW(NULL, FALSE, name)` — mutex используется как маркер
  существования, не как Wait-lock: смерть процесса закрывает handle и снимает
  защиту автоматически, abandoned-состояния нет.
- **Self-lock:** если запрошенное имя равно `g_rec_lock_name` — успех без
  пересоздания (нужно для `load_ex` tracked-файла в том же процессе).
- **Acquire-new-before-release-old:** при смене имени сначала берётся новое;
  при неудаче старый handle сохраняется (аудит B2).
- `win_recovery_write`: после выбора `final` — acquire; занято → отказ с
  ERROR. `win_recovery_write_forced` (только session end) пишет без lock.
- `win_recovery_load_ex`: acquire в **конце**, после успешного декодирования,
  на базовое имя (`claim_base()` для `.claim`); failure-пути lock не держат.
  Занято чужим → `WIN_RECOVERY_LOAD_IO` (retryable, claim вернётся в
  namespace).
- `win_recovery_delete`: release только при фактическом успехе
  `DeleteFileW`/ENOENT-как-успех **не** освобождает (аудит B2), и только если
  имя совпадает; `g_rec_lock_name` пуст → no-op. `quarantine` — release только
  при успешном rename и совпадении имени.
- `win_recovery_claim_next`: перед чтением заголовка пропускать файл, если
  `rec_lock_live(path)` (OpenMutexW; `ERROR_ACCESS_DENIED` = жив; handle
  закрывается на всех путях). Свой tracked-файл тоже пропускается — правильно.
  При пропуске — INFO-лог (аудит N4): Open во втором экземпляре откроет
  дисковую копию, это штатное поведение двух экземпляров, не ошибка.
- `win_recovery_cleanup`: тот же пропуск.
- `win_recovery_lock_release(void)` — public: тесты (имитация смерти) и
  `app_shutdown`.
- Обновить контракт в шапке `win_recovery.h`: модуль владеет liveness-lock.

Handoff: `claim_next` lock не берёт, `win_recovery_spawn` передаёт child'у
**claim**-имя (невидимо для `*.brd`-скана), child берёт lock при `load_ex`;
parent lock не держит.

### 4. UI восстановления: маркер, время, статус-строка

Из внешнего мнения приняты три наблюдаемых сигнала (тост остаётся):

- `RecoveryInfo` получает `uint64_t time_ft` (FILETIME снимка);
  `read_header_handle` уже читает его опционально, `win_recovery_load_ex`
  заполняет поле. `win_session_install_recovery` сохраняет его в
  `WinDocMeta.recovered_time_ft` и ставит `recovered = true`;
  `win_session_install_file`/`install_new`/`save_committed` сбрасывают
  `recovered` и время.
- Заголовок (`update_title`, `win_main.c:262`):
  `"%ls%ls (recovered) - Bred4 ..."` при `meta.recovered`; `*`-маркер dirty
  не меняется. Маркер живёт до первого Save.
- Тост (`recovery_toast`, `win_main_recovery.c:216`): для одного
  восстановленного документа — `Restored unsaved changes from HH:MM: path`
  (локальное время из `time_ft`; при сбое форматирования — прежний текст).
  Для fan-out нескольких окон — прежнее `Restored N unsaved document(s).`
- Статус-бар, часть 5 (`win_statusbar_set_doc`, `win_statusbar.c:109`),
  приоритет: `changed on disk`/`file deleted` > `recovery failed` >
  `recovery off: large file` > пусто. `meta.rec_paused` ставится на PAUSE
  (>16 МиБ), `meta.rec_failed` — на ошибке записи; оба снимаются успешным
  снимком или уходом в clean. Новая часть не добавляется — используется
  растягиваемая последняя.
- Контейнер остаётся plaintext под ACL профиля (как mac/tty); шифрование —
  вне этапа, зафиксировать в фактах.

### 5. Интеграция в win_main

- `BRED4WM_DOC_CHANGED` (`win_main.c:1406`) → `recovery_note_edit()` после
  `doc_dirty_recheck()`.
- `WM_ACTIVATEAPP` (`win_main.c:1552`), ветка `wp == 0` →
  `recovery_flush_background()`.
- `app_shutdown` (`win_main.c:1654`) → `recovery_shutdown()` до
  `DestroyWindow`/`win_session_destroy`.

## Что не входит

- Opt-out/настройка интервала: как на tty, поведение безусловное.
- Асинхронный/фоновый writer: снапшот и запись синхронные на UI.
- Дедупликация нескольких recovery на один путь, fan-out O(N²), split/
  selection/undo в контейнере, различение NoName-окон — прежний backlog.
- Изменение формата контейнера (`REC_VERSION 4` не трогаем).
- Win7-специфика: код не зависит от рендерера.
- Шифрование контейнера: plaintext под ACL профиля, как mac/tty.
- Кнопка `Save As...` в диалоге disk-conflict (`doc_save`): сейчас Cancel +
  Save As вручную; отдельный срез save-flow.
- Нотификация «в другом окне есть несохранённые изменения»: mutex
  предотвращает захват, открывается дисковая копия, пишется INFO-лог.

## Тесты

`tests/test_recovery_win32.c` (hermetic, без `Sleep`, время — литералы):

- Политика:
  - `note_edit(0)` → `next = 3000`; `should_write(2999) == false`,
    `(3000) == true`;
  - набор каждые 2 с → `should_write(15000) == true`, `(14999) == false`;
  - `next_ms(now > deadline) == now` (нет underflow, аудит S2);
  - `note_edit` ровно на дедлайне → arm 1 мс;
  - `written` → `next == 0`; `failed(3000)` → due 6000,
    `should_write(3000) == false`;
  - `pause` → `active=false, paused=true`; `note_edit` снова армит;
    `size_ok` снимает `paused`; `written` **не** снимает `paused`;
  - `tick`: чисто → `DROP`; oversize → `PAUSE`; в пределах лимита → `WRITE`;
    `flush`: тот же cap 16 МиБ, `active||paused`, `g_rec_shutdown` снаружи;
  - границы снапшота: `32 + 8·lines + text` ровно по лимиту / +1; тест
    `brd_doc_snapshot` на фикстуре: `snap_len <= bound`.
- Liveness:
  - `write` → `claim_next` не находит (свой lock);
  - `load_ex` tracked-файла в том же процессе работает (self-lock) —
    покрывает существующие `:416`/`:611`;
  - `win_recovery_lock_release()` → `claim_next` находит;
  - повторный `write` тем же именем возвращает `true` и lock не пересоздаёт;
  - `write` A, затем B → A больше не залочен, B пропускается;
  - delete-release не vacuous: после delete воссоздать файл по тому же пути →
    `claim_next` находит;
  - `cleanup` пропускает залоченный файл (даже с испорченным заголовком);
  - cross-process: тест-бинарь запускает сам себя в helper-режиме, child
    пишет контейнер и ждёт на named event, parent проверяет claim-skip,
    отпускает child, claim проходит (реальные `OpenMutexW`, DACL).
- Существующие кейсы: `win_recovery_lock_release()` после `write` там, где
  тест имитирует смерть процесса и claim-ит файл (≈8 мест); `:351/384/440/463`
  ассертят `false` — не трогаем.
- UI-состояние (без HWND, `test_session_win32`): `install_recovery` ставит
  `recovered` и `recovered_time_ft`; `save_committed`/`install_file`/
  `install_new` сбрасывают; `brd_doc_snapshot`-время доезжает из
  `win_recovery_load_ex` (проверить на контейнере в `test_recovery_win32`).
- Perf: снапшот+запись 16 МиБ, щедрый `TIMING_ASSERT`; замер в perf-проходе.

CMake: `win_recovery_sched.c` в `bred4` (`CMakeLists.txt:797`) и в
`test_recovery_win32` (`:1302`).

## GUI-приёмка (Hyper-V, `tools/accept_vm`)

Новый сценарий S10 (exe запускается только после отдельного разрешения
пользователя по AGENTS.md):

- A. Открыть файл, набрать текст, подождать 4 с → в
  `%LOCALAPPDATA%\Bred4\Recovery` есть `rec-*.brd`; `Stop-Process -Force`,
  перезапуск с тем же путём → startup restore (тост со временем снимка),
  в заголовке `*… (recovered) - Bred4 …`, текст совпадает; Save → маркер
  исчез, `*` тоже.
- B. Набрать, 4 с, Ctrl+Z до clean (заголовок без `*`), 4 с → контейнера нет;
  kill → перезапуск без тоста и без маркера `(recovered)`.
- C. Набрать, сразу активировать другое окно (<3 с), kill → перезапуск →
  текст восстановлен (background flush).
- D. Набрать, 4 с, Ctrl+S, kill → перезапуск без тоста, контейнера нет.
- E. **Don't Save без контейнера:** набрать, сразу Close → Don't Save (дебаунс
  не истёк) → kill → перезапуск без тоста (аудит S1).
- F. Экземпляр A dirty с контейнером; запуск B без аргументов → B стартует с
  пустым `NoName` (в заголовке нет пути A), тоста о восстановлении нет,
  mtime контейнера A растёт, пока A печатает (аудит S4).
- G. Штатный выход → `flo exit: 0`, без LEAK; S7 (end-session/block) остаётся
  зелёным.
- H. Статус-строка: read-only `BRED4_RECOVERY_DIR` + набор → `recovery failed`;
  вернуть права, набрать → статус гаснет после успешного снимка. Документ
  >16 МиБ, набор → `recovery off: large file`; после уменьшения ниже лимита и
  успешного снимка — гаснет (крупный файл можно не гонять, если S10 уже
  длинный: тогда только read-only кейс).

Логи: `recovery: wrote`, `recovery: periodic paused`, `recovery: dropped`,
`recovery: claimed`, `recovery: skipped live container`. После kill строки
exit нет — ожидаемо.

## Риски

| Риск | Мера |
|---|---|
| Снапшот O(doc) + `FlushFileBuffers` (`win_file_io.c:197`) + `MOVEFILE_WRITE_THROUGH`; на медленном/сетевом `%LOCALAPPDATA%` это сотни мс, плюс flatten активной строки | лимит 16 МиБ по точной верхней оценке, debounce 3 с, perf-замер; при жалобах — поднять debounce/снизить лимит |
| Таймер в modal-loop | запись атомарная, ≤16 МиБ; при жалобах — gate по `g_dlg_depth` |
| Два сеанса одного SID | `Global\` mutex видит их; squat имени чужим пользователем → periodic пауза, session end пишет |
| Тесты, ожидающие claim сразу после write | `win_recovery_lock_release()`; это и есть модель «процесс умер» |
| Lock удерживается после смены документа | `recovery_forget` → `win_recovery_delete` → release; все install/open/new/save идут через forget |
| `CreateMutexW` не удался (squat/ресурсы) | periodic/background не пишут (ERROR в лог); session end пишет forced |
| `recovery_forget` при пустом имени | сброс sched/kill timer стоят до раннего return; `g_rec_shutdown` закрывает окно teardown |
| Статус-строка в узком окне обрезает `recovery off: large file` | часть 5 растягиваемая; при нехватке ширины Win32 обрезает хвост, состояние всё равно видно по началу строки; отдельную часть не добавляем |
| Контейнер plaintext (сетевой/USB-файл попадает в профиль) | документировать; ACL профиля, как mac/tty; шифрование — backlog |

## Внешнее мнение (23.12)

Отзыв по UX/трудным нюансам (независимый ревьюер). Принято:
- silent restore оставляем (промпт на старте — решение до просмотра текста);
- persistent-маркер `(recovered)` + время снимка (не полагаться на тост);
- статус-строка `recovery off: large file` / `recovery failed` вместо
  молчания;
- фоновый cap = periodic (16 МиБ), session end — без лимита;
- save-time disk-conflict остаётся главной страховкой (уже реализована,
  baseline из контейнера);
- `Global\` mutex, access-denied = live; sidecar `.lock` отклонён — лишний
  файловый lifecycle/cleanup при том же эффекте;
- live-skip в Open: дисковая копия + INFO-лог, без отдельного уведомления.

Не принято/backlog: кнопка Save As в конфликте, hash в baseline (P3
size+mtime), шифрование контейнера, отказ от тоста, удаление
background-триггера.

## Результат (23.12)

- Код: `win_recovery_sched.{h,c}` + CMake; `win_recovery.c` (mutex, forced
  write, `time_ft`, skip-live); `win_main_recovery.c` (таймер 3, tick/flush,
  drop, статус, тост); `win_main.c` (note_edit, activateapp, shutdown,
  `(recovered)`); `win_session.{h,c}` (флаги); `win_statusbar.c` (часть 5).
- Тесты: `test_recovery_win32` 37/37 (политика, границы, liveness,
  cross-process child, cleanup skip), `test_session_win32` 41/41
  (`InstallRecoveryRoundTrip` + `SaveClearsRecoveredFlag`); `test.bat fast`
  80/80; `gate.bat` Debug **83/83** + perf **6/6**.
- GUI-приёмка: S10 в Hyper-V, финальный `DebugStatic` — **PASS 24/24**
  (два прогона), `flo exit: 0` ×5, LEAK 0; скриншот `s10a-restored`
  подтверждает `*… (recovered)` и тост со временем.
- Документация: `ARCHITECTURE.md` (раздел recovery), `PLAN.md` (backlog →
  СДЕЛАНО), `memo/facts-windows.md`, `memo/log-windows.md`.

## Отклонения (заполняется в ходе реализации)

- нет
