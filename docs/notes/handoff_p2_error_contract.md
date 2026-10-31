# Handoff: P2 §6.3 — единый контракт ошибок

> Статус: план **утверждён 2026-10-31**, реализация **выполнена 2026-10-31**.
> Гейты: Debug ctest 31/31, ASan 31/31, `/W4 /WX` чисто. Итог и отклонения —
> §10.
>
> Контекст: P1 закрыт; P2 срезы A (`WinSession`) и B (разрез `win_edit.c`),
> разрез `win_main.c`, перенос `render/` и `d2d_com/` под
> `src/platform/win32/` — выполнены; ctest 31/31 в Debug и ASan. Следующий
> пункт аудита — §6.3.

## 1. Принятые решения (2026-10-31)

- Охват: **core + платформа + renderer** (HRESULT/исключения). Структурный
  рефакторинг renderer (§6.4: typed handles, designated init, diagnostics
  seam, кэши) — **вне** этого прохода.
- `brd_history_push*` → **void**; резерв обязателен до первой правки,
  нарушение контракта = `brd_oom_report` + `abort`.
- Мутации документа получают **bool**: `false` ⟺ документ и история не
  изменены, `*ei` обнулён.
- OOM-injection тесты — **полное** покрытие непокрытых путей.
- Фатальный пул остаётся фатальным; graceful-атомарность через `brd_alloc`
  (P1) сохраняется.

## 2. Текущее состояние (инвентаризация 31.10)

### Core
- Атомарность graceful-отказов уже реализована (P1): все fallible-аллокации
  до первой правки; `OomSingleLineEditsAreAtomic`/`OomRangeEditsAreAtomic`
  свипают позиции; undo/redo восстанавливают op при сбое payload.
- Дыры/шероховатости:
  - `brd_doc_overwrite_cp`: `activate_line` (brd_doc.c:832) раньше
    `brd_history_reserve(2)` (:844) — при отказе резерва остаётся активация.
  - `brd_history_push` возвращает bool, но после `brd_history_reserve` его
    false-путь недостижим (payload — фатальный пул). Вызовы в brd_doc.c:779,
    879, 883, 923, 964, 1000, 1034, 1387, 1412, 1585, 1620; почти все
    игнорируются.
  - `brd_doc_insert_external_bytes`: санитайз через plain `malloc`
    (brd_sesc.c:220), не через `brd_alloc`; при OOM — тихий no-op (API void).
  - `brd_doc.c:744-747`: `ei` заполняется до возможного отказа reserve —
    платформа может разослать «фантомную» правку.
  - `delete_range`/`insert_block` проверяют push, но не откатывают документ;
    false после reserve недостижим (кроме контрактного нарушения).
  - undo/redo пишут `*out_pre`/`*out_post` даже при последующем отказе
    (brd_doc.c:1678, 1916).
  - `brd_gap_insert_bytes` всегда true; bool игнорируется в 9 местах.
  - Мёртвые NULL-проверки после фатальных пуловых вызовов: brd_gap.c:71, 98;
    brd_history.c:217; brd_doc.c:437, 490.
  - `brd_doc_validate` в шапке назван allocation-free, но может делать
    scratch-realloc (park-fallback уже есть).
  - OOM-покрытие отсутствует для: merge-веток backspace/delete, многострочного
    delete_range, multi-piece insert_block, outdent/активных строк indent,
    redo всех типов, undo ENTER/MERGE/RANGE/simple, роста истории,
    insert_external_bytes.
- `brd_alloc_fail_at(n)` — ровно один отказ на позиции n, 0 разоружает
  (brd_alloc.c:35-39). Тесты — tests/test_brd_doc.c.

### Renderer
- Нет `HR_CHECK`/`D2D_CHECK`; проверяется только `EndDraw`
  (win_edit_renderer_d2d.c:1150). Device loss — ленивая рекреация target.
- Исключения: `layout_nat`/`fill_nat_metrics` (std::vector) вызываются
  **до** двух существующих try/catch в `brd_dw_draw_grid_text*`
  (win_d2d_wrap.cpp:959, 1002) — `bad_alloc` уходит в C-кадры.
- Не проверяются: `SetWordWrapping`, `SetIncrementalTabStop`, `GetMetrics`,
  `CreateCustomRenderingParams`; `Resize` возвращает void и теряет HRESULT
  (win_d2d_wrap.h:83, win_d2d_wrap.cpp:894).
- WIC encoder chain перезаписывает `hr` на `enc->Commit`, frame/props не
  освобождаются (win_d2d_wrap.cpp:1120-1142).
- PNG: `render_png` в vtable — void; отказ brush-chain молча пропускает
  сохранение; device loss может сохранить частичное изображение.
- Провал `create_device_resources` в `d2d_draw` — молчаливый return.
- Diagnostics в production vtable, typed handles (`typedef void`),
  designated init, кэши — это §6.4, здесь не трогаем.

### Платформа
- Фантомные уведомления: `insert_cp`/`enter`/`backspace`/`delete_fwd` —
  void; после них безусловно идут `wrap_note_edit`, `after_edit`,
  `notify_doc_changed`/`notify_range_changed` (win_edit_edit.c:133-174,
  297, 340-388, 431-434). `delete_selection_ops` очищает selection и шлёт
  range-нотификацию даже при false от `brd_doc_delete_range`.
- `cmd_paste`: может удалить selection и не вставить — частичное изменение
  (multi-step откат в этом проходе не делаем, зафиксировать как ограничение).
- `undo_redo` игнорирует результаты шагов после первого (win_edit_edit.c:463-465).
- Старт: `win_edit_register`/`win_edit_create`/`brd_doc_new` (fallback)/
  `win_toast_init` — без сообщений; `CreateMenu`/`CreatePopupMenu`/
  `CreateAcceleratorTableW` не проверяются.
- Recovery: `GetWindowPlacement` при отказе пишет нулевой placement;
  `SetWindowPlacement` игнорируется; `win_recovery_delete` — void, а
  `recovery_forget` безусловно логирует «dropped»; сбой stat в
  `win_session_save_committed` даёт `exists=false` baseline.
- `SetTimer(TIMER_SCAN)`, `SetWindowTextW(marker)`, `GetScrollInfo` — без
  проверки (marker ломает single-instance activation; GetScrollInfo даёт
  прыжок в 0).

## 3. Этап 1 — Core: API и контракт
Файлы: `src/core/brd_history.{h,c}`, `brd_doc.{h,c}`, `brd_gap.c`,
`brd_alloc.h`, `brd_sesc.c`, `brd_oom.h`.

1. `brd_history_push`, `_push_merge`, `_push_enter`, `_push_prefix` → void.
   Внутри: если ёмкости нет и `hist_grow` не удался —
   `brd_oom_report("malloc", "history.push.unreserved", …)` + `abort()`.
   `brd_history_reserve` остаётся bool; контракт в шапке.
2. `brd_doc.h/.c`: bool для `insert_cp`, `overwrite_cp`, `insert_bytes`,
   `insert_external_bytes`, `backspace`, `delete_fwd`, `enter`. false только
   до первой правки; `ei` обнуляется на входе и при false.
   - `overwrite_cp`: reserve(2) до `activate_line`.
   - `insert_external_bytes`: санитайз через `brd_alloc`; false при OOM.
   - push после мутации — void; убрать проверки его результата.
   - `delete_range`/`insert_block`/`indent_range`: `ei` обнулять на false.
   - undo/redo: out-параметры писать только при успехе.
3. `brd_gap_insert_bytes` → void; убрать проверки в call sites. Удалить
   мёртвые NULL-проверки после фатальных пуловых вызовов. Согласовать
   контракт `brd_doc_max_cells_scan_step` с реализацией.
4. Обновить контрактные комментарии (`brd_doc.h`, `brd_history.h`,
   `brd_alloc.h`, `brd_oom.h`); исправить «allocation-free» у
   `brd_doc_validate`.

## 4. Этап 2 — Платформа
Файлы: `win_edit_edit.c`, `win_main.c`, `win_main_save.c`,
`win_main_menu.c`, `win_main_mru.c`, `win_main_recovery.c`,
`win_session.c`, `win_recovery.c`.

1. `win_edit_edit.c`: проверять bool в `type_cp`, `type_enter`, `backspace`,
   `delete_fwd`; на false — ERROR-лог и ранний выход до `wrap_note_edit`/
   `after_edit`/нотификаций. То же в `delete_selection_ops`, `indent_lines`,
   `delete_word/line`, `cmd_paste`; `undo_redo` — останов группы на отказе.
2. Старт/UI: логировать отказы register/create/brd_doc_new/toast init;
   проверять создание меню и акселераторов.
3. Recovery/сессия: не писать нулевой placement; проверять
   `SetWindowPlacement`; `win_recovery_delete` → bool, «dropped» только при
   успехе; сбой stat в `win_session_save_committed` — WARN + прежний baseline.
4. `SetTimer(TIMER_SCAN)`, `SetWindowTextW(marker)`, `GetScrollInfo` —
   проверять; GetScrollInfo при отказе оставляет прежнюю позицию.
5. Политика логов: ERROR один раз на пользовательски значимый отказ; тост —
   где уже есть канал save/load/copy; OOM при наборе — лог, при paste —
   тост «Cannot paste: out of memory.».

## 5. Этап 3 — Renderer: HRESULT и исключения
Файлы: `d2d_com/win_d2d_wrap.{h,cpp}`, `render/win_edit_renderer_d2d.c`,
`render/win_edit_renderer.h`.

1. `HR_CHECK(hr, what)` — ERROR-лог с кодом/сайтом; `HR_CHECK_ASSERT` — только
   для «невозможных» отказов (не device loss/OOM).
2. Проверить `SetWordWrapping`, `SetIncrementalTabStop`, `GetMetrics`,
   `CreateCustomRenderingParams` (фолбэк), brush-chain (лог), WIC encoder
   chain (первый hr, Release frame/props).
3. `brd_d2d_target_resize` → HRESULT; renderer при `D2DERR_RECREATE_TARGET`
   освобождает device resources + InvalidateRect, иные отказы — лог.
   Провал `create_device_resources` — лог.
4. Обернуть throw-capable входы `brd_dw_draw_grid_text` и
   `brd_dw_draw_grid_text_recorded` (включая `layout_nat`/`fill_nat_metrics`)
   в try/catch (...): лог + безопасный дефолт. C-файл try/catch не содержит.
5. PNG: `render_png` в vtable → bool; при ошибке не сохранять частичное
   изображение; Release WIC-объектов; тест проверяет успех.

## 6. Этап 4 — Тесты и приёмка
- `test_brd_doc`: OOM-свип на merge-ветки, многострочный delete_range,
  multi-piece insert_block, outdent/активные строки indent, undo/redo всех
  типов, историю, insert_external_bytes. Инвариант при false: `ei` нулевой,
  `content_version`/`line_count`/`escape_count` не изменились, undo пуст.
- `test_edit_win32`: `OomKeystrokeEmitsNoNotification` — arm seam, послать
  WM_CHAR/Backspace/Delete/Enter, проверить отсутствие `BRED4WM_DOC_CHANGED`
  и неизменность текста; снять arm.
- `test_render_win32`: штатный `render_png` возвращает true.
- Гейт после каждого этапа — целевые тесты; финал — полный ctest Debug
  **31/31** и ASan **31/31**, `/W4 /WX` чисто.

## 7. Этап 5 — Документы
`docs/notes/audit_2026-10-30.md` §6.3/§9 — «Fix (сделан …)»; запись в
`memo.md`; при новом макросе/заголовке — строка в `ARCHITECTURE.md`.
SVN не трогать.

## 8. Риски
- Массовая смена void→bool source-совместима, но проверить все платформенные
  вызовы и тесты.
- push-void с abort: все doc-пути должны резервировать; тесты, вызывающие
  push напрямую, полагаются на внутренний рост (abort только при реальном
  OOM, тесты его не провоцируют).
- OOM-тесты: глобальный seam, после каждого кейса `brd_alloc_fail_at(0)`,
  тесты однопоточные.
- Renderer: try/catch только в C++ TU; не смешивать с §6.4.

## 9. Ссылки
- Аудит: `docs/notes/audit_2026-10-30.md` §3.1 (OOM-атомарность), §3.2
  (history push), §6.3 (контракт), §6.4 (renderer — отдельно), §9.
- Текущий P2-handoff: `docs/notes/handoff_p2_session_win_edit.md`.
- Швы: `brd_alloc_fail_at`, `brd_oom_set_hook`, `WIN_LOG_TEST`,
  `WIN_TOAST_TEST`, `BRED4_MONKEY_VALIDATE`.

## 10. Итог реализации (2026-10-31)

Этапы 1–5 выполнены. Отклонения и уточнения против плана:

- **Undo/redo** вынесены в `undo_apply`/`redo_apply`; публичные обёртки
  пишут `out_more`/`out_range`/`out_pre|post` только после успешного apply.
- **Backspace merge** сохраняет прежний op-тип и `caret_before`; non-merge
  путь по-прежнему пишет DELETE_BACK (не переиспользует delete_fwd).
- **Многошаговые команды** (набор поверх выделения, `cmd_paste`,
  `delete_line`) при отказе шага не откатываются: останавливаются и
  уведомляют только реально применённое. Это зафиксированное ограничение,
  не регресс.
- **`win_recovery_delete` → bool**; `recovery_forget` при отказе удаления
  сохраняет tracking (не логирует «dropped»).
- **stat baseline**: добавлен `win_file_stat_ex` (отличает отсутствующий файл
  от сбоя stat); `win_session_save_committed` при сбое оставляет прежний
  baseline.
- **Placement**: нулевой `showCmd` не применяется; при отказе
  `GetWindowPlacement` поле остаётся нулевым (не «успешный» placement).
- **Renderer**: `HR_CHECK`/`HR_CHECK_ASSERT` определены в
  `win_d2d_wrap.h`; `try/catch` расширен на `layout_nat`/`fill_nat_metrics`.
  `brd_png_canvas_save` при ошибке удаляет частичный файл.
- **Тесты**: `check_oom_atomic` проверяет ei/scalars/history; добавлены
  `OomUndoSweepCoversEveryOp`, `OomRedoSweepCoversEveryOp`,
  `ReserveRefusesGrowthAtCapacity`, `OomKeystrokeEmitsNoNotification`,
  `png_reports_success`.
