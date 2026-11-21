# Дизайн: `brd_edit_state` — машина состояний редактирования в core

Проект API переносимого модуля `src/core/brd_edit_state.{c,h}` —
единственной машины состояний редактирования для Win32/mac/TTY. Вход в
детальный план T1.1 (roadmap — `plan_tty_2026-11-20.md`); подписи —
черновик, уточняются в планах срезов.

**Статус: черновик 20.11, кода нет.**

## 1. Принцип деления

В core уезжает всё, что решает «что сделать с документом и BrdView»
(движения, правки, undo, block/axis, буферный движок, wrap/reveal-математика,
persist-проекция). Остаются платформенными: таблицы клавиш и аккорды,
IME/composition, таймеры-проводка (blink/скан-тики/autoscroll-тики),
OS-clipboard, файловый I/O, рендер, диалоги.

Опора: `BrdView` уже в core (`src/core/brd_view.h`) вместе с mapping'ом
правок (`brd_view_apply_edit`/`_point`); win `EditState`
(`win_edit_internal.h:102`) и mac `EditState` — структурные близнецы над
ним, оба уже получают viewport параметрами.

## 2. Структура состояния

```c
typedef struct BrdEditState {
    BrdView view;              /* уже переносимый (brd_view.h) */
    BrdWrap *wrap_layout;      /* владелец; view.wrap_state одалживает */
    int32_t  goal_cell;        /* sticky-колонка в клетках */
    uint32_t goal_width;       /* ширина, на которой goal выведен */
    int32_t  anchor_row, anchor_col;    /* stream-якорь, байты */
    int32_t  banchor_row, banchor_cell; /* block-якорь, клетки */
    int32_t  drag_row, drag_cell;       /* mouse-drag */
    /* bracket-кэш (T7): ключ doc/version/lex-gen/каретка; гейт
     * подсветки (highlight/focus) остаётся платформенным */
    uint32_t brk_doc_id, brk_version, brk_lex_gen;
    int32_t  brk_row, brk_col;
    BrdEditEnv env;            /* сеймы: notify/clipboard/log (§3) */
} BrdEditState;
```

Поля совпадают с win `EditState`/mac `EditState` (дубль осознан до T5);
drag/autoscroll-накопители добавляются по потребности срезов — autoscroll
принимает время параметром. Аллокации состояния — обычный malloc
(per-pane, мелкие); документ остаётся на flo_pool.

## 3. Сеймы (`BrdEditEnv`)

- **notify** — замена `BRED4WM_DOC_CHANGED/DOC_APPLY`/`BRED4WM_CARET`:
  `on_doc_note(void*, const BrdEditNote*)` (fan-out правок сиблингам;
  сиблинги мапятся переносимым `brd_view_apply_edit`) и
  `on_caret(void*)` (статус-бар). NULL = тихий режим (тесты).
- **clipboard ops** — `{ get_bytes, set_bytes, is_column }`: движок
  буфера не знает OS; в тестах — fake (аналог
  `win_edit_use_fake_clipboard`). Column-маркеры (`MSDEVColumnSelect`/
  `vscode-editor-data`) — платформенная упаковка данных, которые отдаёт
  движок.
- **время** — все таймерные решения (undo-seal 1.5 c, autoscroll,
  dblclick-окно) принимают `now_us` параметром; core не вызывает
  QueryPerformanceCounter/ProcessInfo. Виртуальные часы тестов — стиль
  `win_edit_debug_advance_ms`.
- **log hook** — fn-pointer, по умолчанию NULL (замена `win_log`).
- **viewport** — размеры (rows/cells/width) передаются параметрами
  вызовов (стиль mac: «state machine owns no pixels»); pixel-метрики
  (`pixel_to_col`/`col_to_x`) в core не переезжают.

## 4. Группы API (черновик)

- **lifecycle**: `brd_edit_state_init/close`, attach/detach doc.
- **caret/move**: `brd_edit_move(st, cmd, extend, viewport, now_us)` —
  12 движений подмножества win `WinEditCmd`, goal-колонка, cell-first
  шаги; `vt->col_step` заменяется переносимым `brd_doc_col_step`.
- **editing**: type_cp/insert_text/newline/tab(outdent)/backspace/
  delete_fwd/delete_word/delete_line, overwrite; транзакции
  `brd_edit_txn_*` (порт `EditTxn` над `brd_doc_begin_group_*`/
  `end_group`); indent_range/convert_indent/trim_trailing_ws.
- **undo**: `brd_edit_undo/redo`, `brd_edit_seal(now_us)`.
- **block/axis**: порт `win_edit_block.c` (per-row план `blockRowSpan`,
  `brd_doc_replace_spans` одной группой), axis Т14
  (insert/enter/backspace/delete, join-fallbacks).
- **clipboard engine**: `selected_text`/`block_text` (сборка с политикой
  EOL), `paste_text(bytes, column_flag)` с санацией
  `brd_sesc_sanitize_external`, column/block dispatch, overwrite-paste.
- **wrap/reveal**: `sync_wrap`/`scan_step`/`ensure_caret_visible`/
  `clamp_scroll`/`finish_caret`.
- **persist**: `capture_persist`/`restore_persist` (`BrdViewPersist`) +
  52-байтный снапшот undo-selection — core определяет свой явный
  little-endian кодек (byte0: bit0 has_sel, bit1 is_block; byte1:
  affinity; 11×LE int32 с офф. 4: sel r0/c0/r1/c1, blk r0/c0/r1/c1,
  caret row/col/cell); win/mac пере-кодируют на него в T5 — их текущие
  layouts независимы (win — memcpy struct, mac — свой LE).

## 5. Вне core

Таблицы клавиш/аккорды (win `k_hotkeys[]`, mac keyDown), IME
(`EditState+Composition` остаётся в mac над doc-API), таймеры
(blink/scan-тики), OS-clipboard и его маркеры, файловый I/O (FS-owners
платформ), рендер (D2D/CoreText/TTY-painter), диалоги/тулбар/статус-бар.

## 6. Реестр расхождений win/mac (решить в T1.x/T5)

- **delete-line**: win `Ctrl+Y` есть, в mac-таблице нет → команда в core
  есть; mac получит биндинг в T5.
- **copy EOL**: win пишет CRLF-юниты, mac — LF → политика в core
  (параметр env/конфиг); дефолт по win-оракулу, mac переключает в T5.
- **column-маркеры**: win `MSDEVColumnSelect`+`vscode-editor-data`,
  mac только vscode → движок отдаёт данные (bytes + is_column +
  column-payload), упаковка — платформенная.
- **scroll-аккорды** (Alt+стрелки, Ctrl+PgUp/PgDn и пр.) — win-only:
  команды в core есть, биндинги платформенные.
- **IME** — mac-only, в core не переносится.
- **F8/⇧F8 (проблемы)** — решено 21.11: аппаратные F-клавиши на macOS
  заняты системой (Music/Focus) и до приложения не доходят; команды
  `Edit → Next/Previous Problem` — menu-only, эквиваленты сняты с пунктов
  меню; обработчик `F8` в `keyDown` сохранён для клавиатур, где
  F-клавиши доставляются. В T5 миграции не требует.

## 7. Тест-стратегия

Headless core-тесты (`tests/test_edit_state*.c`, метка `fast`) драйвят
`BrdEditState` напрямую: фикстура через `brd_file_from_mem`/
`brd_doc_from_file` (как в `test_edit_mac`/`test_edit_matrix_win32`),
fake-clipboard, виртуальное время. Словарь кейсов переносится к общей
data-driven таблице с win-матрицей. `core_pure` подхватит модуль
автоматически; fs_policy не затрагивается (в core нет FS).
