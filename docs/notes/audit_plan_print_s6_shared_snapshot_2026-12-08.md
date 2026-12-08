# Аудит плана S6 (общий snapshot, measure, shutdown) — 2026-12-08

Объект: `plan_print_s6_shared_snapshot_2026-12-08.md`. Независимый
субагент-аудитор погиб вместе с процессом ZCode (OOM), изменений не
вносил; аудит выполнен по коду заново (self-check с полным обходом
потребителей API). База: `c69673a`. Вердикт: **дизайн реализуем**;
найдены уточнения, все внесены в план.

## Подтверждено по коду

- Потребители старого API: `brd_print_spans.c` (layout_doc),
  `PrintJob.swift` (layout_doc + layout_create от клона),
  `win_print.cpp` (layout_doc снапшота + layout_create),
  `win_print_gdi_window.c` (layout_doc для tab/relayout),
  `win_print_gdi.c` (layout_create), тесты win32/mac. Старый
  `brd_print_layout_create` сохраняется — mac/Swift и GDI-direct
  компилируются без правок; новый API аддитивен.
- Tab-контракт: WinRT `ctx->tab_size = doc->tab_size`; GDI
  `win_print_gdi_tab_size(doc)`; mac geom — doc tab. Тест
  `TabSizeChangesRowCounts` создаёт два layout'а с tab 4/8 через
  convenience-create, т.е. каждый получает приватный snapshot —
  поведение сохраняется, если convenience меняет tab на приватном
  snapshot до measure.
- Сериализация: WinRT `build_and_publish`/`MakeDocument`/`MakePage`
  уже под `work_mutex`; GDI relayout и worker не пересекаются
  (`print_command` недоступен при `job_active`, превью при job не
  рисует текст); mac — main. Общий клон с measure требует одного лока
  на сессию — контракт в шапке.
- Lex/version: snapshot прикрепляет lex из `brd_lex_lang(doc)`;
  relayout от клона раньше наследовал язык через lex клона — эквивалент.
  `content_version` клона копируется F5, snapshot берёт версию
  источника.
- F23: `brd_print_machine_destroy` действительно освобождает `m->ctl`
  без `Close`; `app_shutdown` уничтожает main/сессию/pool без ожидания
  пул-колбэков; WinRT-контекст живёт по shared_ptr до последнего
  колбэка — нужен bounded wait и Close.

## Уточнения (внесены в план)

1. **Convenience-create:** при `g->tab_size != snapshot tab` менять tab
   на **приватном** snapshot (refcount 1) до measure и обновить
   `snapshot->tab_size`; иначе `brd_print_layout_snapshot` отдаст
   неконсистентную табуляцию. `measure` с чужим tab — NULL.
2. **Refcount:** retain — relaxed, release — acq_rel, destroy на нуле;
   последний release может идти с worker-потока (все layout'ы уже
   отпущены). Порядок destroy: file до doc_close, pool последним.
3. **`brd_print_layout_line_bytes`** тоже переводится на snapshot_doc
   (сейчас `l->clone`), иначе поле исчезнет при рефакторинге.
4. **GDI:** `PrintSession.frozen` создаётся в `show`, освобождается в
   `session_free` **после** destroy layout; relayout'ы (`apply_setup`,
   `print_job_from_dialog`) — через новый
   `win_print_gdi_layout_measure(frozen, grid)`. Direct-путь не
   трогаем.
5. **WinRT:** `frozen` создаётся в `show`/`direct`, освобождается в
   деструкторе контекста (последний держатель может быть pool-потоком;
   flo-инвариант соблюдён — layout'ы уже уничтожены teardown'ом).
   `build_and_publish` fallback на `layout_create(src_doc)` только при
   `frozen == NULL` (defensive). Hooks: `cancelled` →
   `ctx->cancel || ctx->closed`.
6. **F23:** `machine_destroy` закрывает `m->ctl` под `m->lock` до
   `Release`; WinRT callback-счётчик охватывает 4 data-метода
   (`GetPreviewPageCollection`/`MakeDocument`/`Paginate`/`MakePage`),
   shutdown ждёт ≤5 с; `win_print_shutdown` вызывается в
   `app_shutdown` после `DestroyWindow(g_main)`, до
   `win_session_destroy`/`flo_pool_destroy`/`win_log_shutdown`. GDI
   shutdown — только abort (teardown окна/handshake уже bounded).
7. **Snapshot copy без hooks:** копия O(T) на UI, как и сегодняшний
   F5-клон; отмена/прогресс — на measure. Зафиксировано как осознанное
   (design §6.1 относится к measure).
8. **Тесты:** добавлены `SnapshotOutlivesSourceDocumentPool`,
   `MeasureRejectsOtherTab`, `MeasureCancels` (в т.ч. F3-latch),
   `LayoutCreateStillOwnsSnapshot`; `SnapshotSharedByLayouts`
   проверяет одинаковый указатель клона, живучесть после destroy
   соседа и release snapshot.
9. **mac:** F4-адаптация Swift (base/extras → snapshot + wraps)
   отложена в mac-хендофф; core-правки требуют mac-прогона
   (`brd_print.*` — общий TU).

## Риски (приняты)

- Tab mismatch → measure NULL: платформы всегда печатают с doc tab;
  тест это фиксирует.
- `machine_destroy` с открытым ctl может блокировать до ~10 с на
  выходе — намеренно (spool не обрезается), только shutdown/последний
  держатель.
- Shutdown-таймаут 5 с: лог, процесс завершается; ОС убивает потоки.
- Release после S6 — только по указанию автора (Release-гейт на
  `9a4faab` уже закрыт, но core изменится).
