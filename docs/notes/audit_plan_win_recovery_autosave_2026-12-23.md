# Аудит плана: Windows — периодический recovery-снапшот

Дата: 2026-12-23. Предмет: `docs/notes/plan_win_recovery_autosave_2026-12-23.md`
(ред. 1). Метод: независимый ревьюер, каждое утверждение плана сверено с кодом
(`win_recovery.c/.h`, `win_main_recovery.c`, `win_main.c`, `win_recovery_spawn.c`,
`win_session.c`, `win_main_save.c`, `tty_recovery.c`, `AppController.swift`,
`brd_snapshot.c`, `test_recovery_win32.c`, `CMakeLists.txt`,
`check_fs_policy.cmake`). Код не менялся.

**Вердикт: changes required.** Найдено 2 блокера и 6 should-fix; все приняты в
ред. 2 плана. Отдельно исправлены фактические неточности плана (N7) и уточнены
риски.

## Блокеры

### B1. Лимит 16/64 МиБ не ограничивает снапшот

План считал накладные расхода «~4 байта/строку». Фактически
`brd_snapshot.c:14` — `SNAP_LINE_SIZE 8`, а размер
(`brd_snapshot.c:121-127`) = `32 + 8·line_count + body_len`. Для 16 МиБ
однобайтовых строк это 16.7M строк → снапшот ~134 МиБ: синхронный `malloc` +
копирование + `FlushFileBuffers` на UI-потоке каждые 15 с. Проверка только по
`brd_doc_text_bytes` (`brd_doc.c:2904`) такое не ловит. Tty после записи
перепроверяет реальный размер и удаляет контейнер (`tty_recovery.c:657-668`),
план этот шаг потерял, хотя заявлял паритет.

**Принято.** Верхняя граница снапшота —
`32 + 8·line_count + brd_doc_text_bytes(doc)`: `text_bytes` включает EOL,
тело снапшота — без EOL, поэтому оценка консервативна. Проверка двухступенчатая:
сначала `32 + 8·lines > cap` (O(1), патологические мега-строчные документы
отсекаются без обхода строк), только затем `brd_doc_text_bytes`. При таком
точном pre-check post-write проверка не нужна; добавляется тест
`snap_len <= bound` на фикстуре. Утверждение «4 байта/строку» исправлено на 8.

### B2. Состояние mutex в редакции 1 было несостоятельным

Четыре перехода ломали инвариант «живой контейнер не захватывается»:

1. `win_recovery_load_ex` брал lock до `malloc`/чтения/`brd_doc_from_snapshot_ex`
   (`win_recovery.c:611-630`); при `NO_POOL`/`NO_MEMORY` (retryable,
   `win_recovery.h:77-80`) lock оставался висеть: `recovery_quarantine_claim`
   только unclaim-ит (`win_main_recovery.c:158-166`), `g_recovery_file` пуст,
   `forget` не сработает — контейнер навсегда «жив» для скана.
2. «Отпустить старое, взять новое» при неудаче нового освобождало защиту
   tracked-контейнера.
3. Освобождение на ENOENT (`win_recovery.c:655-657`) могло снять только что
   взятый lock нового claim: `recovery_install` сначала `load_ex`, потом
   `recovery_forget` (`win_main_recovery.c:113,123`).
4. При `ERROR_ALREADY_EXISTS` `CreateMutexW` возвращает валидный handle;
   без `CloseHandle` проигравший держит объект вечно, и после смерти владельца
   имя навсегда считается живым.

**Принято, явная машина состояний:**
- lock берётся в конце `load_ex`, только после успешного декодирования —
  ни один failure-путь его не теряет; защиту handoff даёт `.claim`-rename;
- если запрошенное имя совпадает с уже удерживаемым (`g_rec_lock_name`) —
  это self-lock, успех без пересоздания (иначе тесты `:416`/`:611`, которые
  грузят tracked-файл в том же процессе, сломались бы);
- новое имя берётся **до** освобождения старого; при конфликте старый handle
  сохраняется;
- `win_recovery_delete`/`quarantine` освобождают lock только при фактическом
  успехе (`DeleteFileW`/`MoveFileExW`) и только если имя совпадает; ENOENT —
  no-op для lock; при пустом `g_rec_lock_name` — no-op;
- `CloseHandle` на всех ветках конфликта и в `rec_lock_live`-пробе.

## Should-fix

### S1. `recovery_forget` не должен пропускать сброс планировщика

`win_main_recovery.c:14` — ранний `return` при пустом `g_recovery_file`.
Сценарий: набор (active, контейнера ещё нет) → Close → Don't Save →
`recovery_forget` рано выходит → `DestroyWindow` даёт `WM_ACTIVATEAPP(FALSE)`
→ background flush создаёт контейнер для только что отброшенного текста →
следующий запуск его восстанавливает. Вторая ветка: `app_shutdown` уничтожает
окно до `win_session_destroy` (`win_main.c:1660,1664`), документ ещё жив.

**Принято.** `KillTimer` + `sched_reset` переносятся до раннего return; в
`recovery_shutdown` ставится флаг `g_rec_shutdown`, background flush его
проверяет. В приёмку добавлен кейс «Don't Save без контейнера».

### S2. Overflow в арифметике re-arm

План одновременно говорил «`next_ms` отдаёт `min(...)`» и «прошедший дедлайн
даёт `now`». При `next < now` вычитание в `uint64_t` подворачивается, clamp
превращает это в `UINT_MAX` ≈ 49.7 дня — autosave умирает до конца серии
набора, ломая hard-deadline.

**Принято.** `next_ms = max(now, min(due, deadline))`; задержка считается в
знаковом виде с явным `<= 0 → 1`; тесты `next_ms(now > deadline) == now`,
`note_edit` ровно на дедлайне → arm 1 мс.

### S3. Session end нельзя блокировать mutex-конфликтом

Риск-таблица ред. 1: «`CreateMutexW` не удался → запись отклоняется». На
`WM_QUERYENDSESSION` это `ShutdownBlockReasonCreate` (`win_main.c:1373-1382`),
то есть косметическая защита начнёт мешать выключению машины.

**Принято.** Session-end пишет принудительно (`win_recovery_write_forced`,
lock не требуется); блокировка выключения — только при реальной ошибке записи.
Строгий lock остаётся для periodic/background.

### S4. GUI-кейс E в редакции 1 ничего не проверял

На Windows restore — это тост (`win_main_recovery.c:216-229`), а не диалог;
второй экземпляр и без фикса не показывает диалог. Утверждение плана
«покажет Restore unsaved changes?» неверно.

**Принято.** E проверяет наблюдаемое: B стартует с пустым `NoName` (в заголовке
нет пути A), тоста о восстановлении нет, mtime контейнера A растёт, пока A
печатает. Формулировка про «restore в своём окне» исправлена.

### S5. Тесты: пропущены self-load, vacuous delete-release, нет cross-process

`load_ex` теперь берёт lock, поэтому direct `win_recovery_load(tracked)` в
`:416` и `:611` должен остаться рабочим (self-lock). Удаление «проверяет
release» бессмысленно: после delete файла нет и без lock. Второй `write` тем
же именем должен возвращать `true`, а не только «claim не находит».

**Принято.** Self-lock правило покрыто тестами `:416`/`:611`; delete-release
проверяется воссозданием валидного файла по тому же пути после delete (claim
находит); повторный write ассертит `true`; добавлен настоящий cross-process
тест: тест-бинарь запускает сам себя в helper-режиме, child пишет контейнер и
ждёт на named event, parent проверяет, что claim пропускает (реальные
`OpenMutexW`, DACL), затем отпускает child и claim проходит. `Sleep` не
используется, `WaitForSingleObject` разрешён `check_test_hermetic.cmake`.

### S6. Решения тика оставались вне тестов

План выносил в чистый модуль только арифметику; dirty→drop, oversize→pause,
size-ok→write, failure-latch и background-eligibility оставались в
`win_main_recovery.c`, который не компилируется ни одним тестом. Precedent —
`win_drop_policy.c` + `test_win_drop_win32` (`CMakeLists.txt:1104-1110`).

**Принято.** Чистый модуль владеет решениями:
`WinRecAction win_recovery_sched_tick(s, dirty, text_bytes, line_count,
now_ms)` → `NONE|DROP|PAUSE|WRITE`; `win_recovery_sched_flush(s, dirty,
text_bytes, line_count)` → `NONE|DROP|PAUSE|WRITE`. Тик в контроллере —
`switch (action)` + вызов write/delete/лог. Латчи `paused`/failure живут в
sched и тестируются литералами.

## Notes

- **N1.** `recovery_forget` начинается с `recovery_session_end_unblock`
  (`win_main_recovery.c:13`): undo-to-clean давал бы ложный лог
  `endsession: unblocked`. **Принято:** delete выносится в
  `recovery_drop_current()` без unblock; `forget` = unblock + drop.
- **N2.** `written` не должен снимать `paused`: иначе документ 16–64 МиБ
  логирует pause после каждого background-flush. **Принято:** `paused` снимает
  только `size_ok` (документ реально стал меньше лимита).
- **N3.** Hash по имени файла мог склеить контейнеры из разных
  `BRED4_RECOVERY_DIR`. **Принято:** hash по полному каноническому пути в
  нижнем регистре.
- **N4.** Пропуск живого контейнера меняет Open: второй экземпляр откроет
  копию с диска без подсказки. **Принято:** INFO-лог при пропуске; поведение
  (дисковая копия) описано в плане; toast не добавляем — это штатное
  поведение двух независимых экземпляров, а не ошибка.
- **N5.** Оценка «десятки мс» была оптимистичной: запись fsync-bound
  (`win_file_io.c:197`, `MOVEFILE_WRITE_THROUGH`), плюс flatten активной
  строки в `brd_doc_line_bytes` (`brd_doc.c:1312-1325`) на однострочном
  документе. **Принято:** риск переформулирован (сотни мс на медленном
  `%LOCALAPPDATA%`), добавлен замер в perf-проход; лимит и debounce остаются.
- **N6.** `Local\` не видит объекты другого сеанса того же SID (RDP+консоль) —
  это возвращает ровно ту порчу контейнера, которую фиксим. **Принято:**
  mutex в `Global\`: для mutex привилегия `SeCreateGlobalPrivilege` не
  требуется (проверка касается file-mapping объектов), DACL по умолчанию
  пускает тот же SID. Squatting имени другим пользователем может приостановить
  periodic (session end пишет принудительно) — отметить в фактах.
- **N7.** Фактические правки: 8 байт/строку, а не 4; жёсткий максимум 15 с
  есть только у tty, у mac — чистый debounce 3 с; `win_prefs` mutex —
  `win_prefs.c:24` (не `win_state_file.c:101`), и это реальный Wait-lock, а не
  маркер существования; restore — тост, не промпт; в списке delete-сайтов
  добавить `win_main.c:733` (Open from Disk удаляет claim).
- **N8.** Таймер: проверять возврат `SetTimer` (WARN один раз), `KillTimer`
  только при `g_main != NULL`, контракт `next_ms` (0 = не армить, при
  `now_ms == 0` edit даёт 3000, а не 0), reentrancy-guard не нужен —
  `recovery_write_current` не качает очередь сообщений.

## Проверено, действий не требует

Непрерывный набор: абсолютный `deadline` переживает переармирование на каждый
keypress, `should_write(14999)==false`, `(15000)==true`. `RECOVERY_TIMER 3`
свободен (`win_main_split.c:11`, `win_main.c:1619`; `WM_TIMER` в
`main_wnd_proc` не обрабатывается). Undo/redo приходят в
`BRED4WM_DOC_CHANGED` (`win_edit_edit.c:70-75,939,953,1012`). Ни один тест не
компилирует `win_main*.c`. Новый чистый модуль допустим в `bred4` и
`test_recovery_win32`; `CreateMutexW`/`OpenMutexW` не входят в FS-policy,
`win_recovery_sched.c` не делает I/O. Запись `.tmp` + `MoveFileExW` остаётся
атомарной, частичный контейнер скану не виден. Сбой `brd_doc_snapshot`
оставляет состояние согласованным.
