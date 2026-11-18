# План: macOS M9.4b — wrap, split, find, view-persist, 2026-11-18

Выполнено 18.11.2026; снимок — `handoff_mac_m9_4b_2026-11-18.md`.

Вторая волна M9.4 (`plan_macos_m9_4_2026-11-18.md`, §1). Меняет модель кадра:
кадр переходит с логических строк на визуальные, поэтому волна идёт
подэтапами, каждый с зелёным `ctest -LE perf` и своим коммитом.

## 0. Аудит M9.4a (чинится в этой волне)

1. **Cmd-стрелки мертвы.** `EditView.keyDown` уходит в `handleCommandKey`
   при любом Cmd и возвращается, не доходя до switch со стрелками.
   Cmd+←/→/↑/↓ (line start/end, doc start/end) не работают. Вынести
   навигацию (стрелки/Home/End/Page) выше Cmd-ветки.
2. **Dirty-флоу Open.** `openDocument` спрашивает «не сохранить ли» до
   выбора файла: «Don’t Save» ставит `closeConfirmed`, отмена панели
   оставляет его взведённым — следующее закрытие окна теряет правки без
   вопроса. Сначала панель/открытие, затем подтверждение; неуспех/Cancel
   не трогает `closeConfirmed`. New — тоже сначала создать сессию.
3. **Overlay не клипается по текстовой области.** Выделение и каретка при
   горизонтальном скролле заезжают под гуттер (гуттер без фоновой заливки,
   поэтому цвет выделения виден в номерах). Клип всего текстового слоя
   (выделение → crosshair → глифы → каретка) по `x >= textOrigin`, гуттер
   рисуется после клипа.
4. **Crosshair-колонка рисуется при невидимой строке каретки.** Колонка
   не проверяет видимость `caretRow`; проверять попадание в видимый
   диапазон, как у строки.

## 1. M9.4b.1 — wrap (ядро раскладки, рендер, ввод, скролл)

**Модель.** `EditState` получает `BrdWrap`: `wrapEnabled`, ленивое
создание, `syncWrap(widthCells:visibleRows:)` — сброс по `doc_id`/версии/
`line_count`, `set_tab_size`, `set_width` (ширина = max(16, cells),
как `WRAP_MIN_WIDTH_CELLS`), измерение видимого окна; фон-скан
`brd_wrap_scan_step` на таймере (как `scan_timer_sync` Win32). При смене
ширины (зум, гуттер, resize) верхняя видимая (line,row) восстанавливается
через `brd_wrap_row_of_cell`/`line_first_row`.

**Геометрия.** `totalRows` = `brd_wrap_total_rows` при wrap, иначе
`line_count`; `maxScrollV` от totalRows; `h_scroll` при wrap ограничен
`max(0, wrapWidth - visibleCells)` (обычно 0). `finishCaret` синхронизирует
layout до клампа/показа каретки — контракт `wrap_note_edit` до
`finish_caret` сохраняется.

**Ввод.**
- Left/Right — `wrap_step_horiz`: разрыв строки — одна позиция с двух
  сторон, affinity переключается на разрыве, шаг не теряет кластер.
- Up/Down/Page — `wrap_move_to_visual`: goal — экранная колонка внутри
  визуальной строки, кламп к `start_cell/end_cell`, affinity по клампу.
- Home/End — начало/конец текущей визуальной строки (affinity учитывает
  строку, на которой каретка отображается).
- Клик/drag — visual row из `v_scroll + screenRow`, cell = `start_cell +
  локальная клетка`, col через `brd_wrap_cell_col` (fallback — сетка);
  клик за контентом строки даёт affinity END.
- `caretCell`/`cellOf`/`colOfCell` — через `brd_wrap_byte_cell`/
  `brd_wrap_cell_col` с fallback на grid (оценки и короткие строки).
- `wrap_note_edit` — порт `wrap_note_edit_apply_one`: series/line_prefix/
  range/split/merge/same-line → `brd_wrap_line_edited`/`invalidate`/
  `lines_inserted`/`lines_removed`/`line_split`/`line_merge`, затем
  сверка `line_count` и `brd_wrap_note_version`.

**Рендер.** Кадр по визуальным строкам: `brd_wrap_visual_to_row` →
`RowSource.fetch` окном `[start_cell, end_cell)`, кластеры за `end_cell`
не рисуются (клип строки). Гуттер: номер только на первой визуальной
строке логической строки (как Win32). Выделение: пересечение байтового
span'а визуальной строки с выделением, cell'ы через wrap-маппинг,
прямоугольник на screenRow. Каретка: visual row + локальная клетка.
Crosshair — по видимой visual row каретки.

**EOL-маркеры невидимых.** LF → `↓`, CR → `←`, CRLF → оба, тусклым
цветом сразу за последним кластером последней визуальной строки; в
выделение входят, если строка ниже конца выделения (как Win32).

**max_cells.** Фон-скан `brd_doc_max_cells_scan_begin/step` на таймере
(после загрузки и при росте/сжатии), по завершении — кламп h_scroll и
перерисовка; после prime горизонтальный скролл перестаёт уезжать в
пустоту.

**Меню/настройки.** View → Word Wrap (без горячей клавиши, чтобы не
конфликтовать с ⌘W), `wrap` в `settings.ini` (default 0, как Win32).

## 2. M9.4b.2 — split

`NSSplitView` (вертикальный делитель) с двумя панелями; вторая панель —
свой `EditState` на тот же `BrdDoc` и свой `EditView`. Владение:
`MacSession` — документ, `EditView` — состояние панели (`session.state`
остаётся первичным для тестов, вторая панель создаёт `EditState(doc:)`).

**Синхронизация.** `EditState` получает `onEdit` (синхронный колбэк на
каждый `BrdEditInfo`, включая шаги undo/redo) и `applyForeignEdit`:
`brd_view_apply_edit` + `brd_view_apply_edit_point` (anchor) + тот же
`wrap_note_edit`. Редактирующая панель уведомляет соседнюю после каждой
операции; соседняя перерисовывается и обновляет статус, если активна.
При замене выделения уведомляются оба шага (delete + insert).

**UI.** View → Split (toggle). Общий статус-бар: обновляет активная
панель (`onFocus` при клике/первом респондере). Закрытие/смена сессии
отсоединяет обе панели; split-состояние в `settings.ini` не входит
(сессионное).

## 3. M9.4b.3 — find/replace

`FindController` — headless-логика без AppKit: запрос
`brd_sesc_sanitize_external`, `brd_find_search` (next/prev, total/rank),
`brd_doc_replace_spans` (одно совпадение, один history-entry),
`brd_doc_replace_matches` (replace all, series). Замена — только
same-line (v1 core). Панель `NSPanel` (Find ⏎ / Previous ⇧⏎ / Replace /
Replace All, Case, Whole Word), `Esc`/⌘F закрывают/открывают. Подсветка
всех совпадений в видимых строках (собрать `brd_find_collect`, кап,
пересчёт после правки документа), текущее — акцентным цветом.
Headless-шов: контроллер тестируется без NSApplication.

## 4. M9.4b.4 — view persistence

`EditState.capturePersist()` → `BrdViewPersist` (caret row/col/cell,
affinity, h/v scroll; при wrap v_scroll — визуальная строка) и
`restorePersist(_:)` с клампом; `MruStore.touch(path:view:)` /
`view(for:)` через `brd_mru_*` (формат v2 уже хранит view). Снимок — при
open/save/close/terminate, восстановление — при open, после установки
layout'а и до `finishCaret`.

## 5. Тесты

- `test_edit_mac`: wrap-движение (Left/Right через разрыв без потери
  позиции, Up/Down с goal по экранной колонке, Home/End визуальной
  строки), hit-test визуальной строки, `wrap_note_edit` (вставка/удаление/
  split/merge/замена), EOL-маркеры/выделение, `capturePersist`/
  `restorePersist`.
- `test_render_mac`: кадр по визуальным строкам (число строк, клип
  кластеров за `end_cell`), номер только на первой визуальной строке,
  EOL-маркеры пиксельно.
- `test_session_mac`: MRU view round-trip.
- `test_find_mac` (headless): search next/prev/rank, case/whole-word,
  replace one/all, undo одной записью.

## 6. Критерии приёмки

- Wrap включается/выключается без скачка каретки; при выключении
  возвращается прежняя логическая геометрия; скролл в визуальных строках;
  каретка/выделение/клик совпадают с текстом на разрывах.
- EOL-маркеры видны только при невидимых; CRLF — два маркера.
- h_scroll не уезжает в пустоту после фона-скана.
- Split: правка в одной панели видна и корректна во второй (каретка
  соседа сдвигается), undo/redo синхронизируются, статус — активной
  панели.
- Find: next/prev идут по рангу, replace/replace all — одной записью
  undo, подсветка исчезает после закрытия панели.
- Позиция каретки/скролла переживает перезапуск для открытого файла.
- `ctest -LE perf` зелёный; GUI-приёмка — за автором.
