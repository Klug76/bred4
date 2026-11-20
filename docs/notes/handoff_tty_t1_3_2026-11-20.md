# Handoff: TTY-линия после T1.3 — машина состояний в core — 20.11.2026

Снимок вечера 20.11: открыта TTY-линия (unix/linux), машина состояний
редактирования консолидирована в core — T1.1 (каретка/движение), T1.2
(правка/undo/seal/notify), T1.3 (block/axis/clipboard). Предыдущий
снимок mac-линии — `handoff_mac_m9_12_2026-11-20.md` (там же бэклог
mac-линии; T1.4+Windows-миграция — см. §6).

## 0. Принятые решения (все 20.11)

- **Маршрут**: машина состояний — один переносимый модуль в core
  (`brd_edit_state`), TTY-first; win/mac переезжают позже (T5, на своих
  линиях). База порта — Win32-реализация (оракул —
  `test_edit_matrix_win32` + `test_edit_win32`).
- **TTY I/O**: свой termios + ANSI/SGR, без ncurses; painter — свой
  cell back-buffer + diff.
- **Имя**: CMake-таргет `bred4_tty`, команда `br4` (`b4` отвергнут —
  kernel.org patchwork; проверка 20.11: npm/Homebrew свободны, PyPI —
  0.0.0-заглушка). GUI-бинарники не переименовываются.
- **План линии** живёт в notes (как mac-линия): мастер-план
  `plan_tty_2026-11-20.md`, дизайн `design_edit_state_core_2026-11-20.md`,
  детальные планы/аудиты срезов `plan_tty_t*_*.md`/`audit_plan_tty_*`.
  PLAN.md (Windows-линия) не трогается. Требования — О4/О7 обновлены.

## 1. Что готово

- **S0**: roadmap T1–T6, дизайн API, ARCHITECTURE §2/§11 (+platform/mac,
  +platform/tty как план), REQUIREMENTS О4/О7, facts. Кода не было.
- **T1.1** (`6bec678`): скелет `src/core/brd_edit_state.{c,h}` —
  структура (BrdView + goal/anchors + brk-кэш), `BrdEditEnv {on_caret}`,
  `BrdEditViewport {rows,cells}` (win-конвенция visible_cells = floor+1),
  16 команд `BrdEditMove` (12 движений + screen top/bottom + select
  all/clear), set_caret/set_caret_cell (vspace, mega-line fallback,
  join_col), goal + goal_sync_layout, clamp/reveal (маргины 3/4 —
  локальные константы), bracket_refresh с lex-адаптером, wrap-шаг
  `col_step_portable` (no-wrap `brd_doc_col_step`; wrap — порт d2d-ветки
  по deriv-карте, без RowCache).
- **T1.2** (`a0d53b8`): правка+undo (~950 строк): `EsTxn` (порт EditTxn),
  typing (E3-паддинг одним op, E4-сплит таба, overwrite), enter с E5,
  tab/outdent, deletes (bs/del кластер-атомарные, виртуальный bs,
  слова, Ctrl+Y), indent/convert/trim через `es_line_series_commit`,
  `es_undo_redo` (NoteChain, seal после группы, NET-wrap-запись в note),
  seal-механика (`brd_edit_tick`, armed в каждом caret-изменении,
  kill только в TOGGLE_OVERWRITE; doc-switch НЕ disarm — win parity),
  `on_doc_note` + `brd_edit_apply_foreign` (сиблинг), 52-байт снапшот
  undo-selection, `brd_edit_text` (внешний UTF-8 → enter/tab/typing),
  `brd_edit_dirty` (правило 24.10), `brd_edit_cmd`-диспетчер (15 команд),
  NEXT/PREV_UNDECODABLE.
- **T1.3** (`fb50b17`): block/axis + clipboard (~1250 строк):
  `win_edit_block.c` целиком (SpanSet-арена, `block_row_span`, ось Т14
  со collapse-фолбэками E6, `block_tab`: indent-zone/outdent-left/текст),
  copy прямоугольника (`clip_eol` политика, CRLF дефолт), paste-dispatch
  (`es_paste_ex`: BLOCK → N==M/N==1 построчно / N≠M full-дубль VS Code;
  column-маркер → `es_paste_column` (EOF-рост одним op, overwrite-ветка);
  stream → txn + `brd_doc_insert_block` + индент-конверсия вторым op),
  санация `brd_sesc_sanitize_external`, clipboard-ops шов в env
  (`clip_get`/`clip_set`), 4 BLOCK_* команды + `exec_block_move` +
  Home/End-коллапс оживили заглушки, публичный `brd_edit_tab(shift)`.
- **Тесты**: `tests/test_edit_state.c` — 101 кейс (13+ групп: движение/
  collapse/extend/слова/goal/vspace/mega/wrap/selectall/typing/undo/
  seal/notify/sibling/block/axis/paste/sweep), стиль матрицы
  (ES_EXPECT-счётчик, инварианты, pre/post bytes round-trips).
  Полный блокирующий набор — **45/45** ctest.

## 2. Находки, о которых надо знать

- **init обязан подключать `view.wrap_state`** к owned-layout — win
  делает это в `wrap_ensure_layout`; без wiring wrap-ветки молча
  работают как no-wrap (словили тестами).
- **`ensure_map` коротких строк отдаёт whole-line карту** — шаг по
  wrap-срезу требует нарезки окна (двоичный поиск по `first_cell`)
  перед `es_entry_step`; для мега-строк окно честное.
- **Модель переносов `brd_wrap`**: break после слово+пробел — пробел
  остаётся в КОНЦЕ заполняющейся строки ("hello world" w6 →
  [0,6)/[6,11)); короткий пробел на границе ширины ведёт на следующую
  строку с ведущим пробелом.
- **BLOCK держит caret cell-first всё время активности** (`block_set_active`)
  — без этого `cell_delta` в indent-zone рассыпается (тестовый
  `es_install_block` воспроизводит win-семантику).
- **Undo-каретка без снапшота**: enter-группа садится в точку слияния
  (= pre-каретка); delete-группа — в пивот range.row0/col0; вставки —
  в caret_after завершающего op.
- **Ctrl+Y последней строки** только очищает её (хвост пустой строкой);
  `brd_word_next` от начала слова возвращает его конец (Ctrl+Del снимает
  слово без пробела).
- **Единицы времени — микросекунды**, везде явным параметром `now_us`;
  seal 1.5 с = `ES_UNDO_SEAL_US`. Ошибка ×1000 ловится тестом SealCuts.
- **52-байт снапшот** — core определяет свой явный LE-кодек (byte0:
  bit0 has_sel, bit1 is_block; byte1 affinity; 11×LE int32 с офф. 4).
  Win (memcpy struct) и mac (свой LE) layouts независимы и различались
  и раньше — оба перекодируют на core-кодек в T5.
- **Copy отдаёт internal bytes как есть** (escapes не тронуты) —
  конвертация при внешней упаковке (win `clip_units_of` → CF_UNICODETEXT,
  OSC 52) остаётся платформенной; sanitize на paste_bytes даёт тот же
  net-эффект (escape → U+FFFD), что и оба GUI-пути.
- **Аудиты планов** ловили реальное: неполную таблицу порта (col_of_cell/
  edit_cell_of_col/wrap_caret_visual), brk-кэш вне структуры, переоценённый
  риск мега-строки (`brd_doc_snap_col` ходит от landmark-сида), конвенцию
  viewport, «байт-в-байт с win» (недостижимо).

## 3. Проверка

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error  # 45/45
```

Полные пути: `/Users/gladiator/.local/bin/cmake`, `ninja`. Новый core-модуль
подхватывается `BRED4_CORE_SOURCES` + `bred4_add_test(test_edit_state)`
(вне WIN32-гейта → mac). Policy: `core_pure` смотрит модуль сам;
fs_policy не задет (в core нет FS). Ритм срезов: план → аудит (grep-вёрка
адресов/сигнатур) → код+тесты; debug-печати удалять после зелёного.

## 4. Инварианты

- **`BrdEditMove`/`BrdEditCmd` только дополняются в конец** (команды
  копятся для будущих платформ; переупорядочение запрещено).
- **Сеймы `BrdEditEnv`**: `on_caret`, `on_doc_note` (note валиден только
  в вызове), `clip_get`/`clip_set` (NULL = нет буфера; get false = пусто,
  true+len==0 = пустой клип). Время — `now_us` параметром; core не
  вызывает QueryPerformanceCounter/ProcessInfo.
- **52-байт кодек** — единственный после T5; не менять layout без миграции.
- **`clip_eol`** default `BRD_EOL_CRLF` (ставится в init явно); mac
  переключит на LF в T5.
- **core_pure**: модуль без windows.h/платформенных заголовков; аллокации
  состояния — malloc, документ — flo_pool; OOM-контракт: либо правка +
  undo-запись + notify, либо ничего (тест OomKeystroke).
- **Отчётность**: каждый перенос трассируется таблицей «win → core» в
  плане среза; «улучшения по пути» запрещены до T5.

## 5. Точки в дереве

- `src/core/brd_edit_state.{c,h}` — машина состояний (~2400 строк:
  движение + правка + block + clipboard-движок).
- `tests/test_edit_state.c` — 101 headless-кейс (фикстура EsEnv: pool/
  file/doc + fake-clipboard + виртуальные часы + notify-шпион + sib).
- `CMakeLists.txt` — модуль в `BRED4_CORE_SOURCES`, тест в
  `bred4_add_test`.
- `docs/notes/plan_tty_2026-11-20.md` (roadmap), `plan_tty_t1_[123]_*.md`
  + `audit_plan_tty_t1_*` (планы/аудиты), `design_edit_state_core_*.md`
  (дизайн API §2/§3/§6 — реестр расхождений win/mac).
- `memo/facts-common.md` — «TTY-линия» (решения, имя br4, T1.1–T1.3).
- `docs/ARCHITECTURE.md` §2/§11, `docs/REQUIREMENTS.md` О4/О7.

## 6. Остаток backlog

Следующий шаг — **T1.4** (рекомендация: закрывает машину состояний
целиком): wrap-менеджмент (set_wrap-семантика, sync/scan-step,
anchor-reseat, wrap_note_edit в notify), SCROLL_* команды, persist
(`capture_persist`/`restore_persist` BrdViewPersist), NEXT/PREV_ERROR
(диагностика), blockPage (mac-only — при T5).

1. **T2 — TTY-примитивы** `src/platform/tty/`: `tty_vmem.c` (прод-POSIX
   VMemOps), декодер входа (байты → события, fixtures xterm/CSI u,
   bracketed paste), painter (cell back-buffer + diff → SGR,
   снапшот-тесты), termios/SIGWINCH через ops-сейм, clipboard OSC 52
   (+pbcopy/xclip fallback), `tty_file_io.c` + `check_fs_policy_tty.cmake`.
2. **T3 — `bred4_tty` MVP (команда `br4`)**: главный цикл (poll + idle-
   тики фоновых сканов + пин видимой полосы), открытие/сохранение
   (`brd_file`/`brd_save`), рендер пайплайном ядра, statusline, CUA-таблица
   клавиш (снимок keys.md), width-policy крючок (ambiwidth), явный CUP.
   Приёмка: byte-identical round trip в Terminal.app; запуск exe — по
   разрешению автора.
3. **T4 — паритет**: темы→SGR, гуттер, find-prompt (`brd_find_search`),
   NEXT/PREV_ERROR (diag), мышь (SGR 1006), settings.ini (`brd_ini`),
   persist вида.
4. **T5 — миграции на своих машинах**: Windows переезжает `win_edit_*`
   на core (матрица — оракул); mac — `EditState.swift` → фасад; перекодировка
   52-байт снапшота на core-кодек; закрытие реестра расхождений
   (design §6: mac получает delete-line, copy-EOL → LF, column-маркеры).
5. **T6 — CI/Linux**: ubuntu-workflow core+policy+TTY.
6. **Параллельные линии** (не здесь): mac-бэклог в handoff_mac_m9_12 §6
   (IME, per-type diag tips, CI-триггеры, engine-findings); Windows —
   deriv-eviction hookup и превью-пул завершены (см. их логи).

## 7. Git

Ветка `main`; push после каждого коммита; параллельная Windows-линия
активна — перед push всегда `git fetch`/`pull --rebase` (дважды пришлось).
Коммиты сессии: S0 `e6a0b50`; имя: `d9a4442` (b4) → `e467331` (br4);
T1.1: `3c23ea5` (план) / `0499340` (аудит) / `6bec678` (код); T1.2:
`1f9e195` (план+аудит) / `a0d53b8` (код); T1.3: `3a9bc45` (план+аудит) /
`fb50b17` (код); факты `b0de93c`; этот handoff — следующий коммит.
Тегов нет; Serena EOL: CRLF-файлы править Edit-инструментом, memo/notes —
LF; после чужих push проверять `git diff --numstat` на перевороты.
