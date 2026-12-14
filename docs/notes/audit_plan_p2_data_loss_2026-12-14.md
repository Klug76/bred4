# Аудит плана: P2 data-loss (2026-12-14)

**Вход:** `docs/notes/plan_p2_data_loss_2026-12-14.md`.
**Метод:** независимый read-only аудит отдельным агентом: план сверен с кодом
(`win_main*`, `win_recovery*`, `win_file_io*`, `brd_snapshot`/`brd_doc`),
тестами и VM-драйвером; рабочие файлы не менялись.
**Вердикт: approve-with-changes.** A и B реализуемы; C не достигает своей цели
(часть OOM всё ещё уходит в `INVALID`); D требует защиты handoff родитель→ребёнок;
S7 в предложенном виде не работает кросс-процессно.

## Блокеры

1. **Core OOM всё ещё карантинится.** `win_recovery_load_ex` ставит `NO_POOL`
   только при `brd_doc_line_array_bytes(lines) > flo_avail(pool)`
   (`win_recovery.c:613-623`). Но `brd_doc_from_snapshot` сам возвращает NULL на
   `calloc`/`malloc` file/lines/raw (`brd_snapshot.c:361-370`), а
   `brd_doc_from_file` — на `brd_calloc` (`brd_doc.c:1100`) и
   `flo_try_alloc_kind` (`:1171-1176`). Все они остаются `INVALID`, и
   `recovery_quarantine_claim` уводит валидный snapshot в `.bad` — ровно та
   потеря, которую чиним. **Правка:** статусный out у core-загрузчика
   (`BrdDocLoadStatus` + `brd_doc_from_snapshot_ex`/`brd_doc_from_file_ex`,
   OK/INVALID/POOL/OOM), `brd_malloc/brd_calloc` в `brd_snapshot.c` для
   инъекции; маппинг OOM→retryable. Открытие/чтение в `win_recovery.c:583-587`
   при ошибках, отличных от not-found, тоже должно быть retryable, а не
   `INVALID`.

2. **`ShutdownBlockReasonQuery` нельзя звать из другого процесса.** MSDN:
   только поток, создавший окно; драйвер S7 — другой процесс, получит
   `ERROR_ACCESS_DENIED`. **Правка:** убрать query из S7; проверять
   `WM_QUERYENDSESSION == 0` плюс INFO-строку приложения о созданном block
   reason (лог читается), а после save — повторный `WM_QUERYENDSESSION == 1`
   (окно больше не блокирует).

## Major

3. **D: owner-first может украсть claim ребёнка.** Claim называется pid'ом
   родителя (`win_recovery.c:769`), путь передаётся ребёнку через env
   (`win_recovery_spawn.c:51`); ребёнок пропускает cleanup
   (`win_main.c:1834-1835`) и делает unclaim после install (`:1839-1841`).
   Если родитель умер, третий экземпляр с owner-first заберёт свежий claim.
   **Правка:** короткий grace (5 мин) для dead-owner claim — 24-часовой баг
   закрыт, handoff защищён; либо ребёнок переименовывает claim под свой pid.
4. **C: политика quarantine не покрыта тестом.** `recovery_quarantine_claim`
   живёт в `win_main_recovery.c`, которого нет в тестовых таргетах
   (`CMakeLists.txt:1262-1266`). **Правка:** вынести keep-vs-quarantine в
   `win_recovery.c` (`win_recovery_status_retryable`/policy) и покрыть
   матрицей статусов; `recovery_quarantine_claim` только вызывает helper.
5. **A: unblock helper не проверен.** S7 проверяет причину до save и не
   проверяет после; `recovery_session_end_unblock` остаётся без теста.
   **Правка:** второй `WM_QUERYENDSESSION` после save (ожидается TRUE) и/или
   INFO-строка; кросс-процессный query не использовать (блокер 2).

## Minor

- **A lifetime.** `WM_DESTROY` обнуляет `g_main` (`win_main.c:1521`) — helper
  должен проверять `IsWindow(g_main)`. Централизовать unblock в
  `recovery_forget` (безусловно, до удаления файла): save, new doc, open/reload,
  WM_CLOSE discard (`win_main_save.c:57`, `win_main.c:629,1324`) иначе оставляют
  stale reason. Unblock после commit, а не после успешного delete.
- **A design.** Retry в `WM_ENDSESSION` не нужен: Create обязан быть до возврата
  из `WM_QUERYENDSESSION`; Vista+ API при `WINVER=0x0601` доступен; handler и
  save — UI-поток.
- **B.** `WinFileCommitOps`/`win_file_commit_temp` допустимы, но проще вызвать
  существующий `win_file_temp_commit` из `win_file_write_atomic` без нового API;
  если оставлять seam — держать его внутренним. `exists` — TOCTOU-подсказка:
  либо документировать, либо вычислять внутри. Тест обязан проверить:
  `exists=false` — только move; replace успешен — move не зван; оба fail —
  оригинал цел, temp удалён; `AtomicSaveFailureKeepsOriginal`, вероятно,
  сохранит `ERROR_SHARING_VIOLATION` (MoveFileExW тоже падает на share-0
  handle), но это надо сверить.
- **C.** Лог `win_recovery.c:620-622` пишет "invalid" для OOM — обновить.
  `out_status` в `recovery_install` контрактно безопасен (callers
  инициализируют и передают non-NULL: `win_main.c:706,1838,1854,1667`), новых
  тостов нет.
- **D.** `touch_now`/mtime claim остаются нужны для grace; pid-reuse
  консервативен; свой переиспользованный pid уже обрабатывает `claim_next`
  (`win_recovery.c:772-775`).
- **S7 детали.** `IDM_FILE_SAVE = 202` (`win_main_internal.h:48-52`), класс
  `Bred4EditCtrl` (`win_edit_internal.h:17`), панели — дети main
  (`win_main.c:1780-1781`); `WM_CHAR` без фокуса работает
  (`win_edit_input.c:1378-1382`), `*` появляется синхронно
  (`win_main.c:1356-1369,745-748`); нужен `SendMessageTimeoutW` с
  `IntPtr`-lp; read-only каталог создавать в `driver.ps1` до `Start-App`
  (харнесс чистит `%LOCALAPPDATA%\Bred4`), существующий каталог проходит
  `dir_ensure` независимо от ACL; снимать deny-ACE перед удалением; S7 после S6;
  обновить header/README; после save `Close-App` чистый, `flo exit: 0`/`LEAK`
  проверяются как обычно.

## Что проверено и чисто

- A: текущее поведение и единственная точка commit — `win_session_save_committed`
  затем `recovery_forget` (`win_main_save.c:188-200`), общая для `doc_save` и
  `save_as_flow`; true = нет dirty/записи — корректно.
- B: fallback/приоритет ошибок совпадает с `win_file_temp_commit:322-339`;
  существующие NTFS success/metadata тесты остаются валидны.
- D: owner-first не ломает `CleanupKeepsLiveClaimReclaimsDead` и
  `FreshClaimSurvivesCleanup`; `REC_STALE_SECS` остаётся для `.tmp`.
- S7: наследование env как у `BRED4_PRINT_BACKEND`; title/edit/command/close
  flow реализуем.
