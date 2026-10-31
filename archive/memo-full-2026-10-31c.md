## 2026-10-31 — P2 A: WinSession (единый владелец состояния документа)

**Модуль.** `src/platform/win32/win_session.{h,c}`: `WinSession` владеет `BrdFile*`/`BrdDoc*` и `WinDocMeta` (path/canon/mru_encoding/encoding/bom/eol_policy/disk/notified_changed/saved_once/dirty). Инварианты: `doc->file == file`, освобождение doc → file, замена только через `win_session_install_{new,file,recovery}` — новое создаётся до вызова, старое закрывается внутри; `win_session_save_committed` фиксирует path/encoding/BOM/EOL/disk и снимает dirty; `win_session_fill_recovery_info` отдаёт session-половину `RecoveryInfo`; `win_session_disk_matches` сравнивает свежий stat с загруженным. UI (title/status/marker) остался в win_main (`doc_ui_refresh`), pending view/placement — тоже.

**Dirty: отступление от handoff.** Чистый предикат `saved_once || hist.pos > 0` из §4 handoff сразу после Save даёт true — история не очищается, и это вернуло бы `*` в заголовке, enabled Save и prompt при закрытии только что сохранённого файла. Поэтому dirty — поле сессии с единственным писателем: `note_doc_changed` применяет правило 24.10 (до первого save — по `hist.pos`, после — sticky), install/save ставят его явно. Поведение 24.10 сохранено; `test_session_win32` фиксирует и post-save clean, и sticky после undo к нулю.

**win_main.** Удалены `g_file`/`g_doc`/`g_meta`, `DocMeta`, `free_doc`, `meta_after_load`, `meta_after_new`; осталось `static WinSession g_session`. Загрузка/новый/save/recovery переведены на install/save/fill; `doc_dirty_recheck` → `note_doc_changed` + `update_title` по флагу перехода; `app_shutdown` → `win_session_destroy`; `panes_set_doc(g_session.doc)` остаётся у контроллера. `doc_id` не трогали — core выдаёт новый на каждый `BrdDoc`. `fs_policy` разрешил `win_path_canonical` в `win_session.c` (владелец canon), сообщение политики обновлено.

**Тесты.** Новая цель `test_session_win32` (без HWND: `win_session.c` + `win_file_io.c` + `win_log.c` + VMEM, `WIN_LOG_TEST`, TIMEOUT 30): 7/7 — new clean; edit/undo до первого save; save sticky; install_file (path/enc/bom/disk, нормализация `/`→`\`, disk_matches до и после дописывания); install_recovery (dirty при `hist.pos == 0`, paste_eol); round-trip `fill_recovery_info`; NoName; замена документа и destroy (`flo_live_state` = 0). Нюанс: `out_more` у `brd_doc_undo` означает незавершённую группу, а не пустую историю — helper крутит undo до `hist.pos == 0`.

**Проверки.** Debug `/W4 /WX` — чисто. `ctest -j1`: 31/31, 47.52 s; ASan `build/DebugAsan`: 31/31, 66.63 s; core_pure и fs_policy зелёные. `docs/ARCHITECTURE.md` — win_session в карте platform; handoff P2 помечен: срез A закрыт, следующий B. Ручная приёмка `bred4.exe` (title `*`, Save enabled, prompt внешних изменений, recovery, Save As/Reload/New/MRU) — ждёт разрешения автора. `memo.md` ротирован (>40 КБ): старый лог — `archive/memo-full-2026-10-31b.md`. SVN не трогался.
## 2026-10-31 — wrap: тоггл на проскролленном конце файла терял каретку

**Симптом.** sample_lib.xml (13093 строки), каретка у последних строк, Alt+Z: каретка исчезает из вида. Лог: `key: Alt+vkZ (pane 0, caret 13088:0 goal 0 scroll 0:13067)`; следующие кадры — `rows +27`, `rows +30`.

**Причина.** `win_edit_set_wrap` при включении сбрасывал `wrap_anchor` и не ставил его заново: `v_scroll` переводился в визуальный ряд по оценкам (неразмеренные строки = 1 ряд), затем `ensure_caret_visible` считал ряд каретки по тем же оценкам и не скроллил, а первый же `wrap_measure_viewport`/paint измерял строки между верхом и кареткой — каждая разворачивалась в десятки рядов, и каретка уезжала за низ вьюпорта. Тот же класс бага, что фиксы 29–30.10 (ресайз: `wrap_anchor` в `wrap_sync_layout`; Open Recent: верх = ряд каретки + `wrap_anchor_reseat`), но тоггл остался без якоря.

**Фикс (`win_edit.c`, `win_edit_set_wrap`, ветка `on`).** Если каретка была в старом вьюпорте, перед reveal синхронно измеряются строки `top..caret_row` через `brd_wrap_ensure_line` (не больше `visible_rows` штук); верхний логический ряд закрепляется `wrap_anchor` (line=top, row=0) — `wrap_anchor_apply` в TIMER_SCAN удерживает контент, пока скан уточняет строки выше, `scroll_to_rows` перецепляет якорь, если reveal всё-таки сдвинул вид. Для каретки вне вьюпорта поведение прежнее (вид не прыгает).

**Тест.** `Edit.WrapToggleNearDocEndKeepsCaretVisible`: 200 строк × 5000 «a», Ctrl+End, тоггл — каретка в вьюпорте сразу и после полного фонового скана. Проверено, что без фикса тест падает (фикс временно откатывался).

**Проверки.** `test_edit_win32` 119/119; полный ctest Debug 31/31 (47.44 s) и ASan 31/31 (67.69 s); `/W4 /WX` чисто. SVN не трогался. Ручная перепроверка автора на sample_lib.xml — за ним.
## 2026-10-31 — P2 B: разрез `win_edit.c` на четыре TU

**Что.** `win_edit.c` (3760 строк) разрезан механически, без изменения поведения и публичного `win_edit.h`: `win_edit_internal.h` (EditState, макросы/константы, enums, прототипы cross-TU), `win_edit_view.c` (geometry/scroll, wrap-glue, caret/goal, selection, wrap invalidation), `win_edit_edit.c` (delete-selection, after_edit, cross-pane notify, typing/delete, undo/redo, clipboard/paste, movement, block, command execution), `win_edit_input.c` (mouse, timers, `edit_proc`, `window_dpi`), `win_edit_ctl.c` (registration/creation, set_doc, wrap/DPI, public API, debug seams). Границы — прежние секционные комментарии; исходный файл удалён.

**Связи.** 40 функций, вызываемых из соседних TU, переведены из `static` во внешние и объявлены в internal header (плюс `pos_suffix`, `kill_seal`, `edit_proc`); внутренние остались `static`. `WRAP_SYNC_*` перенесён в header (нужен input-обработчику WM_SIZE). CMake: во всех пяти целях (`bred4`, `test_edit_win32`, `test_edit_matrix_win32`, оба monkey) `win_edit.c` заменён списком четырёх TU.

**Проверки.** Debug `/W4 /WX` чисто; `test_edit_win32` 119/119; полный ctest Debug 31/31 (54.36 s) и ASan 31/31 (67.21 s); matrix, оба monkey, render зелёные. Доки: ARCHITECTURE (карта platform), комментарий в `win_edit.h`, `docs/keys.md`. SVN не трогался.
## 2026-10-31 — каталоги render/ и wrap/ переехали под platform/win32

**Перемещение (SVN, сделано автором в UI).** `src/render/` → `src/platform/win32/render/` (vtable `win_edit_renderer.h`, `win_edit_renderer_d2d.c`, glyph-policy `win_edit_glyphs.{c,h}`); `src/wrap/` → `src/platform/win32/d2d_com/` (`win_d2d_wrap.{h,cpp}` — единственный C++ TU). Мотив: правило ARCHITECTURE «весь Win32 — в platform/win32» стало верным; `wrap` в проекте означает word wrap, каталог переименован в `d2d_com`.

**Правки.** Корень include по-прежнему `src`: обновлены 6 include-строк (`win_edit_internal.h`, `win_edit_renderer.h`, `win_edit_renderer_d2d.c`, `test_render_win32.c` ×2, `test_render_glyphs.c`) и 13 путей в CMake (`bred4_glyphs` + renderer/wrap в шести целях). `ARCHITECTURE.md`: карта каталогов и путь glyph-policy. `fs_policy` переведён на `GLOB_RECURSE` (иначе перенесённые подкаталоги выпадали из скана); рендерер и d2d_com файловых вызовов не содержат, политика зелёная.

**Проверки.** Debug `/W4 /WX` чисто; полный ctest 31/31 (47.73 s), ASan 31/31 (67.16 s). SVN-перемещения сделаны автором; include/CMake/доки и тесты — этот проход.
## 2026-10-31 — P2: разрез `win_main.c`

**Что.** `win_main.c` (1881 строка) разделён по плану: контроллер `win_main.c` (1047 строк) + `win_main_save.c` (224: save/new/reload, dirty prompt, commit, reload с сохранением вида), `win_main_menu.c` (185: меню, акселераторы, статус-бар/EOL-сводка), `win_main_mru.c` (162: MRU UI + activate_disk_check), `win_main_recovery.c` (186: recovery_forget/install/quarantine/write, pending view/placement, recovery_toast), `win_main_internal.h` (139: WinMainCmd/DLG enums, WinOptions, extern-состояние, 32 прототипа cross-TU). Порядок и поведение не менялись; сессия осталась в `WinSession`.

**Связи.** 32 функции externalized (вызываются из другого TU); 27 объектов состояния (30 переменных) стали `extern` с определениями в `win_main.c`. `fs_policy` поймал перенесённый Debug-скан ассетов (`FindFirstFileW` в `win_main_menu.c`) — исключение политики расширено на новый TU. `win_edit.h`/`win_edit_internal.h` не тронуты.

**Проверки.** Debug `/W4 /WX` чисто; полный ctest 31/31 (46.65 s), ASan 31/31 (65.96 s). SVN не трогался.
## 2026-10-31 — P2 §6.3: единый контракт ошибок

**Ядро.** `brd_doc_insert_cp/_overwrite_cp/_insert_bytes/_insert_external_bytes/_backspace/_delete_fwd/_enter` → bool: false ⟺ документ и история не изменены, `*ei` обнулён; undo/redo вынесены в `undo_apply`/`redo_apply`, out-параметры пишутся только при успехе. `brd_history_push*` → void, резерв обязателен (нарушение = `brd_oom_report("history.push.unreserved")` + abort), `brd_history_reserve` остаётся bool. `brd_gap_insert_bytes` → void; мёртвые NULL-проверки после фатальных пуловых вызовов удалены; `brd_sesc_sanitize_external` идёт через `brd_alloc`.

**Платформа.** Все edit call sites проверяют bool (ERROR один раз, выход до `wrap_note_edit`/`after_edit`/нотификаций); `undo_redo` останавливает группу на отказе. Логируются отказы register/create/doc_new/toast/menu/accelerators; проверяются `SetWindowTextW(marker)`, `SetTimer(TIMER_SCAN)`, `GetScrollInfo` (при отказе позиция не меняется). Recovery: `win_recovery_delete` → bool («dropped» только при успехе), нулевой placement не пишется/не применяется, `SetWindowPlacement` логируется; новый `win_file_stat_ex` — сбой stat в `win_session_save_committed` даёт WARN и прежний baseline. Ограничение: многошаговые paste/набор-поверх-выделения/delete_line при отказе шага не откатываются, уведомляют только применённое.

**Renderer.** `HR_CHECK`/`HR_CHECK_ASSERT` в `win_d2d_wrap.h`; проверены `SetWordWrapping`, `SetIncrementalTabStop`, `GetMetrics`, `CreateCustomRenderingParams` (фолбэк), brush-chain, WIC encoder chain (первый hr, Release frame/props, частичный файл удаляется); `brd_d2d_target_resize` → HRESULT (device loss освобождает ресурсы), `render_png` → bool; `layout_nat`/`fill_nat_metrics` + `Draw` в try/catch.

**Тесты.** `test_brd_doc`: OOM-свип расширен (merge-ветки, многострочный delete_range, multi-piece insert_block, outdent, insert_external_bytes, undo/redo всех типов; инвариант ei/scalars/history). `test_brd_history`: `ReserveRefusesGrowthAtCapacity`. `test_edit_win32`: `OomKeystrokeEmitsNoNotification` (WM_CHAR/Backspace/Delete/Enter при инъекции — ни одного `BRED4WM_DOC_CHANGED`). `test_render_win32`: `png_reports_success`.

**Проверки.** Debug `/W4 /WX` чисто; полный ctest 31/31 (46.66 s), ASan 31/31 (69.36 s). Доки: audit §6.3/§9, handoff §10, ARCHITECTURE §6. SVN не трогался.
