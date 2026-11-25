# Аудит M3: block/axis на BrdEditState (macOS) — 25.11.2026

Аудит реализации M3 после `plan_macos_t5_3_m3_2026-11-25.md`. Метод:
ревью кода против ядра, проверка плана по фактическому дереву, целевые
regression-тесты, полный `ctest -LE perf`, strict perf. Найден один
**blocker** и два **major**; всё исправлено.

## 1. Итог

M3 соответствует плану: выбор/навигация блока, block/axis-правка и
undo идут через `BrdEditState`; Swift-машины BLOCK/axis больше нет.
Главный дефект — многобуквенный чанк в BLOCK-прямоугольник: core
печатает по codepoint'ам, первый заменяет прямоугольник и снимает блок,
остальные ложатся stream-текстом. Добавлена core-точка входа на весь
payload и тесты; заодно исправлена точка каретки после block-правки.

## 2. Находки

### M3-A (blocker, исправлено) — чанк в BLOCK вставлял только первый символ

**Было.** `insertText` (BLOCK) → `brd_edit_text` по codepoint'ам:
первый cp заменял прямоугольник и снимал блок (`es_block_replace` →
`es_block_commit` → `es_block_finish`), остальные вставлялись как
stream-текст в каретку. `insertText("XY")` по прямоугольнику давал
`aYXef` вместо `aXYef`. Достижимо через NSTextInputClient (диктовка,
composed key), не покрыто тестами.

**Исправление.** Core: публичный `brd_edit_block_insert` — весь UTF-8
payload одним редактированием (`es_block_replace` для прямоугольника,
`es_block_axis_insert` для оси). Mac `insertText` для BLOCK снова
чанкует: plain-прогоны → `brd_edit_block_insert`, `\n`/`\t` внутри
чанка — отдельные команды (после них блок уже снят, хвост печатается
stream-путём); весь чанк — одна undo-запись (pre-группа).
`EditState+Editing.swift:60-125`.

### M3-B (major, исправлено) — каретка после block-правки уходила на верхнюю строку

**Было.** `es_block_replace`/`es_block_delete` коммитили точку
`(r0, c0)`; после набора в многострочный прямоугольник каретка
оказывалась на верхней строке слева, и следующий символ печатался
перед вставленным текстом. Старый mac ставил каретку на активную
строку и `c0 + cells(payload)`.

**Исправление.** Core коммитит block-правку на активной строке:
insert — `c0 + es_paste_cells_from(payload)`, delete — `c0`. Это
заодно чинит продолжение набора в win (одна строка — один символ, но
каретка остаётся на активной строке). Тесты: caret после block typing,
block chunk typing, block delete.

### M3-C (major, исправлено) — список «не удалять» в плане был неполным

**Было.** План M3 предписывал удалить `EditState+Axis.swift` и
`blockDelete`, хотя `EditState+Clipboard.swift` использует
`blockDelete`, `axisRowInsertSpan`, `axisApply`, `BlockSpan`,
`blockPasteFull`, `blockBuildSpans`, `blockApplySpans`, `blockSpaces`,
`blockColOfCell`, `columnInsertPos`. Буквальное исполнение ломало бы
сборку.

**Исправление.** Код (M3b) уже оставил `blockDelete` и урезанный
`EditState+Axis.swift`; план исправлен: эти хелперы живут до M4, файл
остаётся в списках CMake.

### M3-D (major, исправлено в плане) — неверный рецепт vspace-клетки в `dropBlock`

**Было.** План §4 предлагал восстанавливать клетку из `caret_col`
после `brd_edit_drop_block`; `caret_col` — начало кластера
(`brd_grid_cell_to_byte`), поэтому виртуальная клетка за EOL
схлопывалась бы, а клетка в правой половине wide-глифа сдвигалась
назад.

**Исправление.** Реализация (и план) снимает `(row, cell, byteCol)`
**до** вызова и восстанавливает после; `setCaretCell` берёт
midpoint-правило `blockColOfCell`. Заодно поправлен список вызовов
(`selectMatch` dropBlock не зовёт; зовёт `blockDelete`'s empty-span).

### M3-E (minor, принято) — P7 `forceCell` пока нужен `axisApply`

`axisApply` (clipboard-вставка в ось) — единственный оставшийся
пользователь `forceCell`; без него после вставки в ось остаётся
`BLOCK` с `caret_cell == -1` (нарушение monkey-инварианта).
`setCaretCell` остаётся mac-путём (core-версия угадывает клетку на
неизмеримой мега-строке). Параметр уходит в M4 вместе с `axisApply`.

### M3-F (minor, принято) — детали P1

Enum `BrdEditMove` расширен в конец (ABI безопасно, других switch нет);
`blockPage` проверяет `rows > 0` на платформе. Core при `vp->rows <= 0`
теперь не двигает строку (было «1»), прямой core-вызов с нулём — no-op.

### M3-G (minor, принято) — `blockStarted` удалён; drag_mode

Удаление безопасно: `brd_edit_extend_block` гейтит по
`drag_mode == BLOCK || sel_mode == BLOCK`, `mouseUp` всегда зовёт
`dragEnd`. Остаточный риск: core не сбрасывает `drag_mode` на
правках/движении — если платформа начнёт блок без `drag_end`,
следующий `extend` воскресит старый anchor. Контракт
«begin → drag_end» зафиксирован в хендоффе.

### M3-H (minor, исправлено) — CMakeLists был перезаписан LF

Коммит M3b заменил CRLF-файл на LF (перезапись Python-скриптом), дав
шумный diff на 1077 строк. Восстановлен из `e5cdb67` (CRLF), net-diff
отсутствует.

### M3-I (minor, исправлено) — Enter и no-op delete под BLOCK

- `insertNewline` теперь снимает прямоугольник платформенным
  `dropBlock` (vspace-клетка сохраняется, Enter внутри таба режется по
  клетке); ось по-прежнему обрабатывает core.
- `backspace`/`deleteForward` при BLOCK-прямоугольнике возвращают
  `false`, если `content_version` не изменилась (частичный wide-блок),
  как старый mac; `deleteSelection` — то же.
- `blockIsAxis` берётся из core (`brd_edit_block_is_axis`), дубль
  предиката удалён.

### M3-J (info) — `es_block_delete` при снятом блоке

Путь `blockDelete` с пустым span'ом (clipboard, M4) снимает блок и
ставит каретку на активную строку `c0` — после M3-B совпадает с
прежним mac-поведением. Отдельный вызов `brd_edit_drop_block` не
уведомляет и не reveal'ит — это было и до M3.

## 3. Проверено без замечаний

- P1-команды (clamp, banchor, finish), block move/page/Home/End.
- Axis typing/enter/backspace/delete/joins, vspace-pad, undo оси.
- Block drag end, sibling BLOCK (core снимает прямоугольник у соседа).
- Tab/Home core-семантика (литеральный `\t` в AUTO, первый непробел).
- `dropBlock` vspace-обёртка, block delete/typing undo (P0).

## 4. Гейт аудита

`./build.sh Debug` без предупреждений; `ctest -LE perf` 55/55;
`test_edit_state` 164/164; `test_edit_mac` all ok (+ block chunk typing,
caret после block insert/delete, partial-wide backspace/deleteForward);
`test_monkey_mac` all ok; `test_perf_mac_strict` passed.

## 5. Рекомендации

- **M4:** clipboard-движки; удалить `axisApply`/`axisRowInsertSpan`/
  `forceCell`/`EditState+Axis.swift` и clipboard-хелперы `Block.swift`;
  P3-декодер; fake-clip для герметичных тестов.
- **M8:** мёртвые `wrapLayout`/`wrapDocId`/`wrapScanDone`, OOM-hook,
  Release/ASan/приёмка.
