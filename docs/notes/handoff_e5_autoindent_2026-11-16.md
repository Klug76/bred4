# Handoff: E5 — автоотступ на Enter (16.11.2026)

E1–E4 закрыты, аудит E1–E4 проведён (`memo.md`, запись «Аудит E1–E4»).
E5 — следующая задача: **новая строка копирует ведущий пробельный прогон
текущей строки**, байты вставляются сразу; это не ленивая материализация
virtual space. E6 (vertical selection) — после E5 и аудит-очереди
(`docs/notes/plan_vspace_tabs_2026-11-16.md`, «После E5»).

## 0. Уже готово (не переделывать)

- `type_enter` (`win_edit_edit.c:510-591`): обычный Enter, выбор (delete +
  split в одной группе), E4-ветка Enter внутри таба (delete таба → spaces →
  `brd_doc_enter`, одна undo-группа).
- `brd_doc_enter` (`brd_doc.c:1959`): split по `(row,col)`, `paste_eol`,
  push Enter-op + `brd_history_seal`; каретка `(row+1,0)`.
- Транзакции: `edit_txn_begin` (`win_edit_edit.c:241`), `edit_txn_end` (:271),
  `edit_txn_note_delete` (:278), `edit_txn_finish` (:287) — одна undo-группа,
  `BrdEditInfo`-цепочка для sibling-панелей.
- Wrap-нотификации: `wrap_note_edit` (`win_edit_view.c:1247`),
  `wrap_note_edit_apply` (:1162), `brd_wrap_line_split` (`brd_wrap.c:991`).
- E1/E2: `doc->tab_size`, `doc->indent_mode`, `brd_doc_indent_spaces`
  (`brd_doc.c:415`), `BRD_INDENT_TAB_SIZE_MAX`.
- E3/E4: `caret_is_virtual`, `caret_cluster_strict` (`win_edit_edit.c:314`),
  `set_caret_cell`; Enter на виртуальной позиции паддинг не материализует;
  Enter внутри таба режет таб на пробелы.
- Тесты: matrix `k_enter` (`test_edit_matrix_win32.c:586`), `TypingAndEnter`
  (:872), edit `EnterOnMixedEolKeepsPasteEol` (`test_edit_win32.c:328`),
  matrix action `enter` (`test_edit_matrix_win32.c:1076`).

## 1. Семантика (решения по умолчанию — подтвердить при старте)

1. **Копируется ведущий прогон как есть** (пробелы/табы без нормализации);
   режим Spaces/Tabs влияет на Tab/indent по выделению, а не на копирование.
   Конвертация отступов — отдельная команда меню (backlog PLAN.md).
2. **Каретка внутри ведущего прогона** (`col < indent_end`, где `indent_end` —
   первый не-пробельный байт): дополнительный отступ **не** добавляется —
   split сам оставляет префикс в старой строке и остаток в новой. Копирование
   только при `col >= indent_end`. Для cell-first каретки (E4,
   `caret_cell >= 0`) сравнение идёт по клеткам: `caret_cell <
   leading_end_cell`, где `leading_end_cell =
   brd_grid_cell_of_col(doc, row, indent_end)`; иначе (каретка внутри
   whitespace-only таба) snapped `caret_col == len` мог бы ошибочно включить
   копирование.
3. **Whitespace-only строка** и каретка в EOL: копируется весь прогон.
4. **Виртуальная позиция (vspace)**: копируется ведущий прогон строки, pad не
   материализуется; каретка — на конце скопированного отступа.
5. **Enter внутри ведущего таба (E4 intra-tab)**: без двойного отступа (таб уже
   разрезан на пробелы, префикс остаётся в первой строке, остаток — во второй).
   Enter внутри таба **после** ведущего прогона: копируется ведущий прогон.
6. **Пустая строка**: прогон пуст, новая строка без отступа.
7. **Лимит копируемого прогона**: предложение — `E5_INDENT_COPY_MAX` 4096 байт
   (патологические мега-отступы не раздувают новую строку); подтвердить.
8. **Одна undo-запись на Enter**; после Enter каретка на конце скопированного
   отступа (`(row+1, indent_len)`), либо `(row+1,0)`, если отступ не копировался.

## 2. Представление и операции

- До правки вычислить `indent_end` и скопировать байты `[0, indent_end)` в
  локальный буфер. **Важно:** `brd_doc_line_bytes` (`brd_doc.c:784`) может
  отдавать указатель на doc-scratch (active-line с несжатым gap); Enter мутирует
  строку, поэтому указатель нельзя использовать после split — копировать заранее.
  Для cell-first каретки вычислить `leading_end_cell` до split; E4 intra-tab
  путь использует сравнение по клеткам.
- Обычный путь (без выделения):
  1. `edit_txn_begin(&tx, st, sel_snap_of(st), true, true)` (группа).
  2. `brd_doc_enter(doc,row,col,&ent,&nr,&nc)`.
  3. Если отступ копируется — `brd_doc_insert_bytes(doc,nr,0,prefix,len,&ind,...)`
     (новый `nc` = `indent_len`).
  4. `edit_txn_end`; цепочка `ent.next = &ind`; `edit_txn_finish(&tx,&ent,nr,nc,false)`.
- Путь с выделением: сначала `edit_txn_delete`, затем **пересчитать**
  `row/col` и ведущий прогон уже по текущей строке (после удаления); далее как
  выше, в той же группе. `pre` — снимок до удаления.
- E4 intra-tab путь: определить, был ли caret внутри ведущего прогона **до**
  split; затем существующая цепочка `del → ins(spaces) → ent`; если отступ
  копируется — добавить `ind` после `ent` (`del.next=&ins; ins.next=&ent;
  ent.next=&ind`). Одна группа.
- **Wrap — главный архитектурный пункт.** `wrap_note_edit_apply` сейчас
  применяет только первый EI цепочки, а `edit_txn_finish` вызывает
  `wrap_note_edit(st, ins_note)`. E5 работает и под wrap: split + вставка
  отступа в новую строку — два шага, и `brd_wrap_line_split` посчитает новую
  строку **до** вставки отступа. Нужно: итерировать цепочку в
  `wrap_note_edit_apply` (apply_one для каждого EI по порядку, затем один
  финальный reconciliation line_count), либо применить split и insert к
  раскладке по порядку. Тест под wrap обязателен.
- Отказ вставки отступа после успешного Enter: Enter уже применён — не
  откатывать; сообщить/залогировать только применённое (конвенция
  multi-step), каретка в `(row+1,0)`.
- OOM буфера отступа — `brd_oom_report("malloc","win_edit.enter.indent",...)`,
  без правки.
- `brd_doc_enter` внутри группы сам делает `brd_history_seal`; группа всё равно
  содержит Enter + insert (прецеденты: `brd_doc_indent_range`, E4 Enter в табе) —
  проверить undo/redo байт-в-байт.

## 3. Точки в дереве

- `win_edit_edit.c:510` `type_enter`; E4-ветка :523-566; обычная :568-590;
  `caret_cluster_strict` :314; `caret_is_virtual` (view).
- `win_edit_edit.c:241/271/278/287` — edit_txn.
- `brd_doc.c:1959` `brd_doc_enter`; `brd_doc.c:784` `brd_doc_line_bytes`;
  `brd_doc.c:405` `leading_indent_kind` (static; для E5 нужен только пробельно-
  табовый прогон, не Auto-классификация).
- `win_edit_view.c:1162/1247` — wrap notes; `brd_wrap.c:991`
  `brd_wrap_line_split`, :767 `brd_wrap_line_invalidate`.
- Тесты: `test_edit_matrix_win32.c:586` `k_enter`, :872 `TypingAndEnter`,
  :1076 действие `enter` (sweep); `test_edit_win32.c:328` EOL-тест;
  `test_edit_win32.c` E4 intra-tab Enter-тест (`E4EnterInsideTabSplitsLine`).
- Доки: `docs/keys.md` (строка Enter), `ARCHITECTURE.md` §10 (каретка/Enter),
  `PLAN.md` (E5), `plan_vspace_tabs` (E5, «После E5»).

## 4. Инварианты

- Один undo на Enter; повторный undo возвращает строку/каретку до Enter.
- Старая строка меняется только split'ом; новая = скопированный префикс + хвост.
- `caret_col <= line_len`; каретка после ввода/undo/redo — валидная байтовая
  граница; vspace-паддинг не материализуется.
- Нет двойного отступа: внутри ведущего прогона копирование выключено.
- Выделение остаётся байтовым; sibling-панели маппятся цепочкой EI.
- Wrap-раскладка консистентна после split+insert (см. §2).

## 5. Тесты

- **edit-suite**: Enter на конце отступленной строки (spaces и tabs) — новая
  строка содержит только отступ, каретка на его конце; Enter в середине
  строки — новая строка `отступ + хвост`; Enter в col 0 и внутри ведущего
  прогона — без двойного отступа; whitespace-only строка; пустая строка;
  пустой документ; Enter с выделением (inline и 2 строки) — отступ считается
  после удаления; undo/redo байт-в-байт и одна undo-запись; Enter на
  виртуальной позиции (vspace) — без pad; E4 intra-tab (ведущий и не-ведущий
  таб); wrap: Enter на отступленной строке, проверить раскладку/каретку;
  sibling: Enter в одной панели, каретка второй маппится.
- **matrix**: новый `k_enter_indent` с точными `expect_doc`/`EXP`;
  существующий `k_enter` (без отступов) не меняется; sweep-действие `enter`
  теперь меняет документы с `\t`/пробелами — инварианты и undo/redo байт
  должны остаться зелёными (ожидаемая каретка в sweep не проверяется).
- **perf**: Enter на мега-строке — ведущий прогон читается только до первого
  не-пробельного байта (O(indent)); без полного `cells_walk`/flatten.

## 6. Верификация

`build.bat Debug` → `test.bat fast` → `gate.bat`; в конце этапа —
`test.bat full`; Release/ASan — по явному указанию. Доки: keys.md (Enter),
ARCHITECTURE §10, PLAN.md (E5 закрыт), plan_vspace_tabs. Ручная приёмка:
Enter на отступленной строке (пробелы/табы), Enter внутри отступа, пустая
строка, undo, wrap, vspace.

## 7. Риски

- **Wrap-цепочка** (split + insert) — без фикса `wrap_note_edit_apply` новая
  строка останется с оценкой до вставки отступа; это главный риск E5.
- Scratch-указатель `brd_doc_line_bytes` после split — копировать прогон до Enter.
- Двойной отступ при Enter внутри ведущего прогона / E4 intra-tab.
- Огромный ведущий прогон — лимит/ OOM.
- Взаимодействие с vspace: Enter на виртуальной позиции не должен материализовать pad.
- Undo-группа с `brd_history_seal` внутри `brd_doc_enter` — проверить
  группировку и redo-каретку.
