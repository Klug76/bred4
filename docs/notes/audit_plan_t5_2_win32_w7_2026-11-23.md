# Аудит docs/notes/plan_t5_2_win32_w7_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_ctl.c`, `win_edit.h`, `win_session.{c,h}`,
`win_main_{save,mru,recovery}.c`, core `brd_edit_state.c`/`brd_doc.c`,
`tests/test_session_win32.c`, `tests/test_edit_state.c`,
`tests/test_edit_win32.c`. Код не менялся.

**Вердикт.** W7 исполним одним коммитом: core-API persist/reload/goto/
dirty полный и покрыт тестами; win-тела — дубли (persist через
`win_edit_get_view`, reload-анкоры, goto) плюс мёртвый
`win_edit_restore_view_at_source`. Два core-пробела паритета: capture не
обнуляет `h_scroll` под wrap (win делал это в `win_edit_get_view`), а
vspace-cell ветка restore reveal'ит без проверки `focused`. Dirty-правило
меняет один случай (undo до первого save), это уже зафиксировано
master-планом и core-тестом `DirtyHelper`; session-тест надо обновить.

## Подтверждённые факты

1. **Core-API полный.** `brd_edit_capture_persist` (`c:5910`),
   `brd_edit_restore_persist` (`c:5961`), `brd_edit_capture_reload`
   (`c:6122`), `brd_edit_restore_reload` (`c:6148`),
   `brd_edit_reload_anchor_clear` (`c:6186`), `brd_edit_goto_line`
   (`c:708`), `brd_edit_dirty`/`brd_doc_mark_saved` (`c:3329/3337`);
   приватные `es_restore_view` (`c:5790`; focused/wrap reveal),
   `es_restore_source` (`c:5875`) — построчные порты win.
2. **`copy_view`/`restore_view(+cell)` уже на core** (W3b): win-обёртки
   `win_edit_restore_view`/`_at_cell` (`ctl.c:295/304`) = core + tail;
   трогать не нужно.
3. **`win_edit_capture_persist` — дубль через `win_edit_get_view`.**
   `get_view` (`ctl.c:712`) конвертирует v_scroll в логическую строку,
   обнуляет h_scroll под wrap и сбрасывает wrap-поля; core-порт
   (`c:5929-5940`) делает только v_scroll → `h_scroll` под wrap
   сохраняется иначе. `win_edit_get_view` остаётся публичным для
   win_main-снимков.
4. **`restore_source_impl`** (`ctl.c:321`) ≡ core `es_restore_source`
   (`c:5875`); `win_edit_restore_view_at_source` (`ctl.c:356`) не имеет
   вызовов (grep по src/tests пуст) — мёртвый публичный API
   (`win_edit.h:243`).
5. **Vspace-cell ветка.** Win restore (`ctl.c:438-449`) reveal'ит только
   при `focused`; core (`c:5994-5999`) — всегда. Расхождение для
   нефокусированной панели.
6. **Dirty-правило.** Win `note_doc_changed` (`win_session.c:439`) —
   `saved_once || hist.pos > 0`; core `brd_edit_dirty` —
   `has_saved ? content_version != saved_version
   : saved_once || content_version > 0`. Win никогда не зовёт
   `brd_doc_mark_saved`; `has_saved` ставит только tty. Core-тест
   `DirtyHelper` (`test_edit_state.c:1435`) прямо фиксирует
   «undo двигает версию — dirty».
7. **Session-тест фиксирует старое правило.** `EditUndoBeforeFirstSave`
   (`test_session_win32.c:209`): после `undo_all` ожидает clean — с
   core-правилом станет dirty (осознанный diff мастер-плана §3).
   `SaveCommitsAndSticks` (`:228`) ожидания не меняет.
8. **Reload-тесты — оракул.** `ReloadSourceAnchor*`
   (`test_edit_win32.c:7560-7770`): round-trip UTF-8→UTF-16, EOL-анкор,
   пустая строка, wrap-break affinity, clamp, fallback-to-cell; все идут
   через публичные capture/restore.
9. **Goto-тесты.** `test_edit_win32.c:6223-6345` (clamp, block axis,
   reveal/h_scroll, wrap-строка).
10. **Потребители.** `win_main_mru.c:27/169`, `win_main_recovery.c:64/182`,
    `win_main_save.c:83/91/188`, `win_main.c:839` — сигнатуры
    `win_edit.h` не меняются (кроме удаления мёртвого
    `win_edit_restore_view_at_source`).

## Находки

### P1 (внесено в план)

1. **h_scroll под wrap при capture.** Core-порт потерял правило
   `win_edit_get_view` (h offset бессмыслен на другой ширине). Добавить
   `out->h_scroll = 0` в wrap-ветку `brd_edit_capture_persist` и
   ожидание в `PersistWrapPinsCaretRow` (tty не задет — wrap нет).
2. **Focused-guard в vspace-cell ветке restore.** Core reveal'ит всегда,
   win — только `focused`. Привести core к win (`if (st->focused)`).
3. **Dirty-правило в win_session.** `note_doc_changed` → `brd_edit_dirty`;
   `save_committed` → `brd_doc_mark_saved` + правило (не ручной false);
   recovery остаётся dirty по определению, install_new/file — clean
   baseline. Session-тест `EditUndoBeforeFirstSave` переименовать и
   обновить ожидания (dirty остаётся true после undo до первого save).
4. **Удаление мёртвого API.** `win_edit_restore_view_at_source` (+decl),
   `restore_source_impl`, `affinity_of` — после перевода persist/reload
   на core вызовов не остаётся.
5. **Goto-vp.** `brd_edit_goto_line` получает reveal-vp
   (`win_edit_viewport`), иначе reveal уедет на клетку (две
   viewport-конвенции).

### P2 (учтено)

6. **Persist/reload tail.** `es_restore_view` уже делает
   wrap-sync/clamp/reveal по focused/wrap; платформенный
   `restore_view_tail` (clamp/ensure/scan/bar/invalidate) идемпотентен,
   bar/invalidate нужны.
7. **`WinEditReloadAnchor`** (`view`+`sticky`) остаётся как есть; core
   `brd_edit_capture_reload` пишет sticky через out-параметр.
8. **`snapshot` в `win_edit_restore_reload_anchor`** не используется —
   сохранить сигнатуру (вызовы в win_main_save передают snap).
9. **`win_edit_get_view`** не трогается: им пользуются
   win_main_save/recovery/mru для снимков до/после reload.
10. **Capture reload** вызывает core-capture (после P1.1 выдаёт
    h_scroll=0 под wrap) — reload-тесты на wrap (`...WrapBreakAffinity`)
    проверяют affinity/src_off, не h_scroll.
11. **install_recovery** остаётся `dirty=true, saved_once=true`
    (восстановленный снимок грязен независимо от версии); правило
    применяется на note/save.
12. **Reload/new документы** — свежий `BrdDoc` (version 0, has_saved
    false), поэтому clean baseline install_new/file не ломается.

### P3 (учтено)

13. **Счётчики.** Новых кейсов нет; session-кейс переименовывается
    (`EditUndoBeforeFirstSaveStaysDirty`), количество не меняется;
    core-тест дополняется.
14. **grep-гейт.** В `src/platform/win32` не должно остаться
    `restore_source_impl`, `affinity_of`,
    `win_edit_restore_view_at_source`; `hist.pos` в `win_session.c`.
15. **`win_edit_ctl.c`** сокращается на ~150 строк; `win_edit.h` — на
    один прототип.
16. **Persist-тесты** (`VSpacePersistRoundTrip`, `E4PersistInsideTab`,
    `Wrap*`-серии) — оракул после перевода capture/restore.
17. **ARCHITECTURE** — фраза о владении persist/goto/dirty.
