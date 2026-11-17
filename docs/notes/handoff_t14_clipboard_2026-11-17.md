# Handoff: Т14 — колоночный clipboard, 17.11.2026

Т14 в части clipboard реализован: форматы MSDEV/vscode-editor-data, блочный
copy/paste, колоночная вставка, Paste as Plain Text и overwrite-paste.
Debug/Release/ASan-гейты пройдены. Не закрыты только ручная UI-приёмка и
real-clipboard interop; полный мультикурсор и классическая прямоугольная
модель остаются backlog. План и все решения — `plan_column_clipboard_2026-11-17.md`.

## 0. Что готово и проверено

- **Форматы.** BLOCK-copy/cut пишет `CF_UNICODETEXT`, `MSDEVColumnSelect` и
  `vscode-editor-data` (`version:1`, `isBlock:true`, `multicursorText`).
  Paste-detection: MSDEV присутствует ИЛИ JSON `version==1 && isBlock==true`
  (payload ≤ 64 КБ). Регистрация форматов ленивая; fake clipboard несёт флаг
  колонки. `win_edit_can_copy` разрешает непустой BLOCK.
- **Copy.** vspace off — только реальный текст без добивки; vspace on — хвосты
  до `c1`. Таб целиком в прямоугольнике сохраняется как `\t`, разрезанный
  границей — пробелы; частичный wide-глиф — пробелы.
- **BLOCK paste.** `N == M` или `N == 1` — построчная замена; `N > 1 && N != M`
  — full-дубль: весь фрагмент в каждую из M строк, рост `(N−1)·M`, одна undo,
  каретка в конце дубля на активной строке. Маркер на BLOCK-цель не влияет.
  Пустой клип очищает прямоугольник (одна undo возвращает блок), пустой клип
  за EOL — no-op. Хвостовой EOL отбрасывается только у клипа без маркера;
  у маркерного сохраняется (последняя пустая строка осознанна).
- **Каретка/stream.** Маркерный клип вставляется колонкой: клетка из
  `caret_cell`/`edit_cell_of_col` (работает под wrap), split таба, левый паддинг,
  правая добивка до max ширины, EOF-дополнение; stream-выделение сначала
  удаляется, колонка идёт от его начала. Маркер приоритетнее типа выделения.
  Под wrap вставка идёт по логическим строкам.
- **Paste as Plain Text.** `Ctrl+Shift+V` и Edit → Paste as Plain Text
  (`BRED4CMD_PASTE_PLAIN`, `IDM_EDIT_PASTE_PLAIN`): игнорирует маркер; на BLOCK
  форсирует full-дубль (в т.ч. при N == M), в каретке/stream — обычная
  потоковая вставка.
- **Overwrite-paste.** В overwrite-режиме без выделения затирается столько
  кластеров, сколько пришло из буфера; EOL не съедается; при активном
  выделении приоритет у выделения; колоночная вставка затирает построчно;
  tab-split сам является перезаписью таба.
- **Попутный инвариант.** `restore_sel_state` больше не восстанавливает BLOCK,
  если wrap уже включён (иначе undo после toggle wrap давал BLOCK под wrap;
  это ловил split-monkey).
- **Верификация 17.11.** `test_edit_win32` — 276/276; `gate.bat` — 52/52 +
  perf 3/3; `gate.bat release` — 52/52 + perf 3/3; `test.bat full Asan` —
  52/52, отчётов ASan нет; block-monkey 5 сидов + base/split 3 сида с
  `BRED4_MONKEY_VALIDATE=1` — зелёные. Приложение запускалось с тестовым
  файлом и закрыто штатно (`flo exit: 0`).
- **Не проверено.** UI-сценарии и обмен с реальным системным буфером:
  Computer Use в сессии недоступен (`requestAccess` → unavailable), exe
  запускался без UI-прогона. Real-clipboard interop — за автором.

## 1. Инварианты

- Ветка BLOCK в `win_edit_cmd_paste_ex` идёт **до** `drop_block`; pre-snapshot
  снимается с активным BLOCK, поэтому undo возвращает и блок.
- Одна undo-группа на всю вставку, включая full-дубль: внешняя
  `brd_doc_begin_group_pre`, вложенные группы `block_apply`/`edit_txn` её не
  печатают; EI идёт цепочкой `BrdEditInfo.next` в порядке применения.
- Правая добивка — только колоночная вставка в каретку. В BLOCK-замене её нет:
  payload заменяет `[c0,c1)` как есть, round-trip copy→paste не меняет документ.
- `N == 1` — это одна и та же строка на каждой строке прямоугольника; `N == M`
  — построчно; всё остальное с `N > 1` — full-дубль (VS Code semantics).
- Хвостовой EOL клипа: без маркера — один завершающий EOL (CRLF как один)
  отбрасывается до разбора; с маркером — сохраняется.
- Пустой клип: 0 байт на BLOCK — очистка прямоугольника; без выделения —
  no-op; клип из EOL — N пустых строк по общей матрице.
- Каретка после BLOCK paste: конец вставленного на активной строке; после
  full-дубля — последняя строка дубля активной строки
  (`active_row + (active_row − r0 + 1)·(N−1)`), колонка — конец последнего
  сегмента; после колоночной вставки — конец последней строки после правой
  добивки.
- Overwrite применяется только при отсутствии выделения; EOL никогда не
  затирается; таб на пути перезаписи режется по клеткам, wide/surrogate —
  кластером целиком.
- BLOCK недоступен под wrap; колоночная вставка под wrap — по логическим
  строкам. Undo не должен возвращать BLOCK под wrap.

## 2. Точки в дереве

- **Clipboard:** `win_edit_clipboard.c` — `clip_vscode_json` (`:350`),
  `clip_put_column_formats` (`:382`), `win_edit_debug_clip_vscode_json`
  (`:555`), `clip_vscode_is_block` (`:570`), `paste_source_bytes` с
  `out_column` (`:607`), `split_tab_at` (`:820`), `paste_column` (`:884`),
  `win_edit_cmd_paste_ex` (`:1024`) и wrapper `win_edit_cmd_paste` (`:1021`);
  overwrite-удаление в потоковой ветке — рядом с tab-split.
- **BLOCK:** `win_edit_block.c` — `win_block_copy_text` (`:425`),
  `block_build_spans` (per-row payload), `win_block_paste_rows` (`:751`),
  helpers `paste_cells_from`/`paste_rows_blob`; `block_row_span` — правила
  таба/wide/паддинга, пустой payload за EOL — no-op.
- **View/undo:** `win_edit_view.c` — `restore_sel_state` (`:1126`, guard wrap
  на `:1132`).
- **UI:** `win_edit.h` (`BRED4CMD_PASTE_PLAIN`), `win_edit_edit.c`
  (`:1474` case, `:1510` Ctrl+Shift+V), `win_main.c` (`:923`),
  `win_main_internal.h` (`:80`), `win_main_menu.c` (`:92`, `:120`).
- **Tests:** `tests/test_edit_win32.c` — новые `BlockCopyMarksColumn`,
  `ClipboardColumnFormatsRegistered`, `ClipboardVscodeJsonPayload`,
  `BlockCopyFullTabKeepsTab`, `BlockPasteRowsByRows`,
  `BlockPasteSingleLineAllRows`, `BlockPasteNeqMDuplicates`,
  `BlockPasteMarkerKeepsTrailingEmpty`, `BlockPasteNoMarkerStripsTrailingEol`,
  `BlockPasteEmptyClipClearsRectangle`, `BlockPasteEmptyPastEolIsNoop`,
  `PasteEmptyClipAtCaretIsNoop`, `ColumnPasteAtCaretPadsRight`,
  `ColumnPasteGrowsEof`, `ColumnPasteOverStreamSelection`,
  `ColumnPasteUnderWrap`, `ColumnPasteSplitsTab`, `ColumnPasteVirtualCaret`,
  `PlainPasteForcesFull`, `PlainPasteHotkeyCtrlShiftV`,
  `OverwritePasteReplacesClusters`, `OverwritePasteLongerThanRest`,
  `OverwritePasteSelectionWins`, `OverwriteColumnPaste`,
  `BlockPasteNotAffectedByOverwrite`; fake helpers `fake_clip_column_utf8`,
  `win_edit_use_fake_clipboard_ex`.
- **Доки:** ARCHITECTURE §10, REQUIREMENTS Т12/Т14, PLAN.md (E6/Т14),
  keys.md (Ctrl+V/Ctrl+Shift+V/overwrite), `plan_column_clipboard_2026-11-17.md`.

## 3. Зафиксированные решения

Все — в `plan_column_clipboard_2026-11-17.md`: copy без добивки при vspace off;
таб целиком `\t`, разрезанный — пробелы; N≠M на BLOCK — VS Code-дубль;
пустой клип — замена выделения пустотой; маркер приоритетнее stream-выделения;
хвостовой EOL — только у клипа без маркера; правая добивка и колоночная
вставка под wrap; plain-команда full; классическая прямоугольная модель —
backlog-опция Classic.

## 4. Что осталось

1. **Ручная UI-приёмка.** Сценарии: BLOCK copy/paste внутри bred4; обмен
   bred4 ↔ Notepad++/Visual Studio (MSDEV); bred4 ↔ VS Code (vscode-editor-data);
   Paste as Plain Text; overwrite-paste. Computer Use надо перезапустить в
   сессии — в текущей он недоступен.
2. **Real-clipboard проверка форматов.** Автотесты работают через fake
   clipboard; запись `MSDEVColumnSelect`/`vscode-editor-data` в системный буфер
   проверяется только вручную (например, PowerShell `GetDataObject().GetFormats()`
   после Ctrl+C или вставкой в другой редактор).
3. **Backlog Т14:** настоящий мультикурсор (M кареток, ввод/Backspace/Delete на
   всех, End/Home), опция Classic для N≠M (прямоугольная модель VS/N++:
   весь прямоугольник удаляется, N строк сверху, хвост M−N теряет текст).
4. **Осознанно не делали:** Borland `0x02` (опционален в плане),
   `vscode-editor-data` для обычного stream-copy, `emptySelectionClipboard`/
   `pasteOnNewLine`, опция `multiCursorPaste=full` (заменена plain-командой).

## 5. Верификация

```
cd E:/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
MSYS_NO_PATHCONV=1 cmd /c gate.bat release
MSYS_NO_PATHCONV=1 cmd /c build.bat DebugAsan
MSYS_NO_PATHCONV=1 cmd /c test.bat full Asan
```

Monkey: `BRED4_MONKEY_VALIDATE=1 BRED4_MONKEY_SEED=<n>` для
`build/test_monkey_block_win32.exe`, `build/test_monkey_win32.exe`,
`build/test_monkey_split_win32.exe`.

## 6. Git

Проект переведён на Git отдельной задачей; рабочее дерево на момент handoff
чистое, HEAD — `08711b1 Require English commit messages`. Реализация Т14 вошла
в импортированные ревизии; этот handoff-файл — новый, не закоммичен.
