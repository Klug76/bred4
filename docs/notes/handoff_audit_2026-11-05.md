# Handoff: кандидаты архитектурного аудита (2026-11-05)

Источник — слепой read-only аудит (промт без упоминания MRU/settings), отчёт
субагента от 2026-11-05. Раунд «split settings/find/mru + единый view-блок +
реестр кодировок» уже закрыл F1, F2 и F6; здесь — что осталось, с текущими
ориентирами по коду. Формат-совместимость по-прежнему не требуется.

## Уже сделано (не возвращаться)

- **F1**: `settings.ini` / `find.ini` / `mru.ini`, один владелец и свой mutex на
  файл; `save_exact` заменён на `clear`/`forget`; межсекционная потеря данных
  закрыта. См. ARCHITECTURE D5.
- **F2**: `BrdViewPersist` — общий persisted-view для MRU, recovery v3 и
  reload-anchor; capture/restore в `win_edit_ctl.c`.
- **F6**: `brd_enc_is_valid/count`, единый реестр; меню Reload As строится из
  `brd_enc_list`, `win_enc_ui` вынесен из `win_dlg_open`.
- **F4, малая часть**: `caret_affinity` добавлен в `BrdOpSelSnap` и
  восстанавливается в `restore_sel_state`; undo на soft-break больше не теряет
  сторону переноса.

## Закрыто 2026-11-05 (этот этап)

- **F3**: `WinUiState` (`win_ui.c`) — frame-owned истина для `wrap`/`invisibles`/
  `line_numbers`; меню/тулбар читают её, панели — applied mirror; debug-дефолты
  перенесены из `WM_NCCREATE` в инициализацию кадра (crosshair — `win_edit_set_crosshair`).
- **F5**: `BrdDeriv` вынесен в `brd_deriv.h/.c` (doc-owned); один `brd_cluster_walk`
  и `brd_deriv_seed` обслуживают `brd_doc_snap_col`/`brd_grid_cell_of_col`/
  `brd_wrap_byte_cell`; midpoint cell→byte — `brd_cmap_byte_at`; алиас
  `brd_grid_recompute_max_cells` удалён; добавлены проверки row/continuation.
- **F7**: `win_doc_load.c` — общий загрузчик preview/main; preview владеет явным
  `PreviewDoc` и документирован как исключение из `WinSession`.
- **F8**: spawn/env вынесены в `win_recovery_spawn.c/h`; `win_recovery` — только
  storage/claim/load.
- **`g_dlg_depth`**: `win_modal_enter/leave` вокруг `dlg_buttons`, About, Settings,
  Open и Save As.

## Закрыто 2026-11-05 (второй этап)

- **F4**: `BrdOpSelSnap` — opaque 52-байтный payload; core только копирует/обнуляет,
  платформа кодирует `WinSelSnap` в `win_edit_view.c` (`win_sel_snap_has_sel`).
- **emit/source_offsets**: `brd_doc_source_offsets` и `brd_doc_serialize` делят один
  `emit_line` (`stop_off`/`with_term`); BOM считается через `bom_source_len`.
- **Статусбар**: единый `win_statusbar.c/h` (создание, 5 частей, DPI, все тексты);
  `win_main_layout` спрашивает высоту; тест реального контрола в `test_edit_win32`.
- **`brd_hist_push`** удалён; тесты переведены на локальные фикстуры и parse/merge.
- **`raw_buf` → `text_buf`**, `raw_lines` → `line_index`, `BrdRawLine` → `BrdFileLine`,
  `BrdLine.raw_off/raw_len` → `text_off/text_len`.

Осталось: frame-тесты `win_main.c` (осознанно отложены).

## Кандидаты по приоритету

### 1. F3 — оконные display-опции живут в панелях

**Суть.** `wrap`, `invisibles`, `show_line_numbers` по контракту оконные, но
истина — в `EditState` каждой панели; кадр размножает их вручную. Осталось два
представления `show_line_numbers`: `WinSettings` (`win_prefs.h:21`) и
`EditState.show_line_numbers` (`win_edit_internal.h:96`). `wrap`/`invisibles`
также per-pane.

**Свидетельства.**
- `win_main.c:446-453` — split-путь отдельно поправляет wrap скрытой панели.
- `win_main.c:788-807` — ручной fan-out wrap/invisibles/line numbers по панелям.
- `win_edit.h:155-158` — `win_edit_copy_view` намеренно сохраняет display-флаги
  приёмника; это исключение существует только из-за отсутствия оконного
  владельца.
- `win_edit_input.c:711-714` — debug-сборка включает invisibles/crosshair в
  `WM_NCCREATE`, то есть стартовое состояние зависит от конфигурации и не
  выражается в модели настроек.
- Меню читает состояние активной панели (`win_main_menu.c`, view-menu state) —
  единой истины для галочек нет.

**Минимальное направление.** Один frame-owned `WinUiState` (оконные флаги,
инициализируется из `WinPrefs`); панели получают одно применение, а не
поштучные setter'ы. `overwrite`/`crosshair` оставить per-pane. Debug-дефолты
перенести в инициализацию кадра, не в `WM_NCCREATE`.

**Риск.** Low-Medium: setter'ы панелей остаются forwarding-обёртками, тесты
редактора не меняются; нужен frame-level seam для проверки fan-out.

### 2. F5 — `brd_grid` владеет `BrdDeriv`, byte↔cell реализован несколько раз

**Суть.** `BrdDeriv` (документный кэш деривативов) объявлен/аллоцируется в
`brd_grid`, хотя это doc-side состояние; конвертеров byte→cell три,
cell→byte два, правило середины кластера продублировано.

**Свидетельства.**
- `brd_grid.h:44-49` — concrete `struct BrdDeriv`; `brd_doc.h:52,63` — opaque
  тип и поле `BrdDeriv *deriv`.
- `brd_doc.c:882-914` (`brd_doc_snap_col`) и `brd_grid.c:488-581`
  (`brd_grid_cell_of_col`) пишут один и тот же чекпойнт с разными правилами
  seeding.
- `brd_wrap.c:1212-1296` — третий byte→cell и свой cell→byte.
- `brd_grid.h:151` — `brd_grid_recompute_max_cells` дублирует
  `brd_cells_recompute_max` из `brd_doc.h`.

**Почему сейчас.** Следующие per-line кэши (подсветка, `lex_end`) по
ARCHITECTURE §4 должны лечь в `BrdDeriv`; если владелец не определён, они
расползутся между doc и grid.

**Минимальное направление.** Один walker с одной seeding-политикой; wrap
делегирует ему. Один midpoint-хелпер для cell→byte. `BrdDeriv` — doc-owned
(или отдельный `brd_deriv.h`), grid только заполняет. Убрать alias
`brd_grid_recompute_max_cells` или сделать его приватным.

### 3. F7 — preview-doc вне `WinSession` и дублированный open-pipeline

**Суть.** `win_dlg_open` — де-факто владелец второго `BrdDoc`/`BrdFile`
(preview), вне `WinSession`, recovery и dirty-учёта. Encoding-половина уже
вынесена в `win_enc_ui`; осталось владение документом и вторая копия
загрузки/пост-инвариантов.

**Свидетельства.**
- `win_dlg_open.c:48-49` — `g_prev_file`, `g_prev_doc`; `load_preview` и
  swap/empty-preview (`:113-212`).
- Preview повторяет read/slice → detect/force → `brd_file_from_mem*` →
  `brd_doc_from_file` → `brd_grid_recompute_max_cells`, тогда как основной путь
  — `doc_load_enc`/`doc_open_with_recovery` в `win_main.c`.
- `win_session.h` заявляет единственного владельца документа; preview это
  утверждение нарушает (для главного окна).

**Минимальное направление.** Значение `PreviewDoc { BrdFile*, BrdDoc* }` с
явным destroy; один общий `doc_open_slice()` для preview и основного loader.
Preview оставить осознанно вне `WinSession`, но это должно быть записано в
заголовке, а не следовать из статиков.

### 4. F8 — `win_recovery` владеет spawn/env-хендоффом

**Суть.** Заголовок говорит «policy lives in win_main: this module only stores,
finds and restores», а модуль делает `CreateProcessW`, выставляет/снимает
`BRED4_RECOVER_FILE`/`BRED4_RECOVER_PARENT`, ведёт retry.

**Свидетельства.**
- `win_recovery.h:9-19` — контракт «только storage»; `:77-87` — spawn API.
- `win_recovery.c:653-708` — `win_recovery_spawn`, env, `CreateProcessW`,
  `win_recovery_spawn_all`; вызов из `win_main.c` при установке recovery.

**Минимальное направление.** Перенести spawn/all и env-хелперы в
`win_main_recovery.c`; `win_recovery` оставить claim/peek/load/unclaim/cleanup.
Формат не меняется, тесты storage не трогаются.

### 5. F4 — undo-payload: core всё ещё хранит блочную геометрию

**Суть.** После фикса `caret_affinity` остаётся структурная часть: `BrdOpSelSnap`
в core хранит `is_block`, `blk_r0..c1` в клетках, `caret_cell`; каждая операция
несёт два снимка (`pre_sel`/`post_sel`), история не ограничена.

**Свидетельства.**
- `brd_history.h:74-81` — `BrdOpSelSnap`; `:140-143` — `pre_sel`/`post_sel` на
  каждой `BrdUndoOp`.
- `brd_history.c:198-199` — обнуление на push; `:223` — копирование pending.
- `win_edit_view.c` — `sel_snap_of` и `restore_sel_state` (единственный
  fill/restore).

**Минимальное направление.** Непрозрачный fixed-size payload (байты) или
значение с size+free-callback; core не знает block/cell. До этого — не
добавлять новые view-поля в `BrdOpSelSnap` точечно.

### 6. `g_dlg_depth` не выставлен вокруг common-диалогов

**Суть.** `activate_disk_check` подавляется при `g_dlg_depth > 0`, но
`open_flow` и `save_as_flow` открывают модальные `GetOpenFileName`/
`GetSaveFileName` без bracket'а. Проверка изменения файла может сработать поверх
модального common dialog.

**Свидетельства.**
- `win_main_mru.c:195` — guard `g_dlg_depth > 0`.
- `win_main.c:466-478` — `open_flow` без bracket.
- `win_main_save.c:241-259` — `save_as_flow` без bracket.
- `win_main.c:486-493` — `about_flow` bracket есть; `settings_flow` — тоже.

**Минимальное направление.** Один RAII-хелпер `dlg_depth_enter/leave` (или
`win_main_dialog_begin/end`) вокруг всех модальных путей, включая common
dialogs; тест — активация во время открытого диалога через seam.

### 7. Мелкие, но конкретные

- **Статусбар без единого владельца.** Parts 0-1 заполняет `win_main.c:397-431`,
  parts 2-4 — `win_main_menu.c:263-275`, геометрию — `win_main_layout.c:19-34`.
  Добавление part'а требует правок трёх модулей. Кандидат: один
  `win_statusbar` с `set_*` API.
- **`brd_doc_source_offsets` зеркалит `emit_line`.** `brd_save.h:38` это
  признаёт; `brd_save.c:40` и `:172` — две реализации одной арифметики
  encoding/EOL. Теперь от неё зависят persisted view anchors: расхождение тихо
  портит позицию. Кандидат: один emit-проход, второй режим — «только offsets».
- **`brd_hist_push` test-only.** `brd_find_prefs.c` реализует helper, но
  production `win_find.c` имеет свой `hist_push` с другим cap (1024 WCHAR vs 256
  UTF-8). Либо использовать core-helper, либо убрать публичный API.
- **`BrdFile.raw_buf` — naming trap.** `raw_buf` — уже декодированный
  внутренний текст; «raw» в имени относится к исходным байтам файла, которые
  называются `source` (`brd_file.h`). Комментарий есть, но имя путает.
- **`win_main.c` вне тестов.** Startup/settings/mru/menu/recovery-проводка
  покрыта только ручной приёмкой; при F3/F8 это главный слепой участок.

## Порядок

1. **F3** — до добавления любых новых display-опций.
2. **F5** — до подсветки/lex-кэшей, иначе они лягут не туда.
3. **F7** — preview-владелец; можно вместе с общим `doc_open_slice`.
4. **F8** — изолированный перенос, формат не меняется.
5. **F4 payload** — последним: core ABI, минимум немедленной выгоды; affinity
   уже исправлен.
6. Мелкие — по мере касания соответствующего кода; `g_dlg_depth` можно закрыть
   отдельным маленьким коммитом.

## Проверка

- После каждого шага: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`, затем
  `test.bat fast` (или `core`/`win32` по слою).
- В конце этапа: `MSYS_NO_PATHCONV=1 cmd /c gate.bat` (Debug + Release,
  `-LE perf`, `/WX`).
- Формат-совместимость не нужна; при изменении persisted-форматов обновлять
  ARCHITECTURE D5 и §11 (число тестов).
- Ручная GUI-приёмка `bred4.exe` — только с разрешения автора; закрывать по PID
  штатно, после прогона проверять `flo exit: 0` в `bred4_dbg.log` рядом с exe.
