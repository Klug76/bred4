# План: macOS M9.4c — clipboard, автоиндент, умный Tab, 2026-11-18

Этап M9.4c линии M9 (продолжение `plan_macos_m9_4_2026-11-18.md`).
Волны M9.4a/b закрыли хром, wrap, split, find и view-persist. Остались
паритетные пробелы правки, без которых редактор неработоспособен:
**clipboard** (⌘C/⌘X/⌘V), **автоиндент на Enter** (порт E5) и **умный Tab**
по выделению (порт `indent_lines`). Core-примитивы для всего этого готовы:
`brd_doc_insert_block`, `brd_doc_leading_ws`, `brd_doc_indent_range`,
`brd_view_shift_rows`, `brd_sesc_sanitize_external`.

## 0. Границы

- **Входит:** потоковый clipboard (copy/cut/paste), автоиндент Enter на
  ведущем пробельном прогоне, Tab/Shift+Tab с выделением и без.
- **Не входит:** block selection, overwrite mode, virtual space — это
  отдельная волна M9.4d (меняет модель выделения/каретки и требует своей
  GUI-приёмки); Save As с выбором кодировки, mtime-конфликт и recovery —
  этап файлового контура/полировки (M9.8). Решение по M9.4d принимает
  автор после M9.4c.
- **Слои:** весь код — только `src/platform/mac/` и Swift-тесты; core
  и Windows-файлы не трогаем. Clipboard — AppKit-уровень (`NSPasteboard`),
  логика текста/истории — в `EditState` (headless, тестируемо).

## 1. Clipboard

**Copy.** Только при непустом stream-выделении (как Win32: без выделения
no-op). Текст собирается по логическим строкам и склеивается `\n`
(mac-нативный разделитель; внутренние EOL документа не копируются):

- одна строка — байты `[col0, col1)`;
- несколько — хвост `r0` от `col0`, полные строки между, префикс `r1` до
  `col1`; между строками ровно один `\n`; конец на `(r1,0)` даёт
  завершающий `\n`.

Байты каждой строки копируются из `brd_doc_line_bytes` сразу (указатель
живёт до следующего doc-вызова), затем `String(decoding:as:UTF8.self)`:
внутренние escape-байты (U+DCxx) становятся U+FFFD, табы остаются `\t`.
`EditState.selectedText() -> String?` — headless-шов.

**Cut.** Сначала пишем текст в `NSPasteboard`; только при успехе зовём
`deleteSelection()` (уже одна undo-группа). Если запись в буфер не удалась,
выделение не трогаем.

**Paste.** Источник — `NSPasteboard.general.string(forType: .string)`.
Путь — bulk, как Win32 fast path, а не по одному Enter на строку:

1. `brd_sesc_sanitize_external` для всего текста (surrogates/мусор →
   U+FFFD), как в `FindController.sanitize`.
2. Разбиение санитизированных байтов по `\r`/`\n` (CRLF — один
   разделитель). Последний сегмент сохраняется даже пустым: текст,
   кончающийся переводом строки, даёт пустую последнюю строку.
3. Piece-blob формата `brd_doc.h`: `u32 count` LE, далее на каждый сегмент
   `u32 len` + байты + `u8 EOL`; у всех, кроме последнего, EOL =
   `doc.paste_eol`, у последнего — `BRD_EOL_NONE`.
4. `brd_doc_insert_block` — одна запись истории, один перенос хвоста
   (O(1) копий хвоста вместо O(N) на многострочной вставке в мега-строку).
5. Возвращённый EI дополняется `is_range = true`, `split_col = end_col`:
   core для forward-ветки `insert_block` этого не делает, а sibling-панель
   и wrap-раскладка без этого мапят хвост неправильно (undo/redo-ветка
   `brd_doc_undo.c` эти поля уже выставляет).
6. Выделение: `openReplaceGroup()` → `deleteSelectionRaw` → вставка →
   `closeReplaceGroup` — одна undo-запись с восстановлением выделения.
   Пустой текст при выделении = одно undo-удаление; без выделения — no-op.
7. Каретка — по `new_row/new_col` от insert_block (конец вставки), goal
   и affinity сбрасываются, выделение снимается, `noteEdit(ei)` обновляет
   dirty/wrap/sibling.

**UI.** Edit-меню: Cut (⌘X), Copy (⌘C), Paste (⌘V) — стандартные
селекторы, target — responder chain (`EditView`). В `validateMenuItem`:
copy/cut включены только при выделении, paste — при наличии строки в
буфере. В `keyDown` — Cmd- и Ctrl-алиасы (`c/x/v`, как у undo), чтобы
Windows-привычка и отключённый пункт меню не проваливались в ввод буквы.

## 2. Автоиндент Enter (E5)

Порт `type_enter` E5 на текущий `insertNewline`:

- до Enter вычислить ведущий пробельно-табовый прогон через
  `brd_doc_leading_ws` (cap 4096 байт, как `ENTER_INDENT_COPY_MAX`);
- копировать прогон **как есть** (без нормализации spaces/tabs) только
  если `caret_col >= run_len`; каретка внутри прогона и пустая строка —
  без копирования; whitespace-only строка копируется целиком;
- при выделении: сначала удалить его (как сейчас), затем пересчитать
  прогон по текущей строке и Enter по новой позиции;
- после `brd_doc_enter` вставить прогон в `(new_row, 0)` через
  `brd_doc_insert_bytes`, каретка — на конце прогона;
- одна undo-запись: без выделения — `openGroup()` (begin_group_pre с
  pre-снимком `captureSnapshot`), с выделением — существующий
  `openReplaceGroup()`; Enter и вставка отдаются в `noteEdit` двумя
  шагами (split затем same-line insert — wrap и sibling применяют их
  по порядку, как chain в Win32);
- отказ вставки прогона после успешного Enter не откатывает Enter:
  каретка остаётся на `(new_row, 0)` (конвенция multi-step);
- intra-tab E4 не портируется: в mac-модели каретка байтовая и внутрь
  таба не встаёт — это часть M9.4d/vspace.

## 3. Умный Tab

- **Tab с выделением:** строки `r0..r1` (`sel_row0`; `sel_row1`, если
  `sel_col1 > 0`, иначе `sel_row1-1`) → `brd_doc_indent_range(outdent:false)`.
- **Shift+Tab с выделением:** то же с `outdent:true`.
- **Tab без выделения:** как сейчас — пробелы до следующего таб-стопа.
- **Shift+Tab без выделения:** outdent текущей строки; если снимать
  нечего (строка не начинается с таба/пробелов) — no-op без undo-записи.
- После операции: `brd_view_shift_rows` сдвигает каретку и концы
  выделения по `deltas`; `anchor_col` сдвигается вручную; концы, стоявшие
  на `(r0,0)`, прижимаются к 0 (новый отступ входит в выделение, как в
  Win32); `openGroup()` вокруг операции сохраняет pre-снимок для undo.
- EI — `is_line_prefix`: wrap-нотификация инвалидирует строки диапазона
  (уже реализовано в `applyWrapEdit`), line_count не меняется.

## 4. Точки в дереве

- `src/platform/mac/edit/EditState.swift` — `selectedText`,
  `pasteText`, `insertBlock`, `openGroup`, `insertNewline` (автоиндент),
  `insertTab(outdent:)`, `indentRows`.
- `src/platform/mac/edit/EditView.swift` — `@objc copy/cut/paste`, Cmd/Ctrl
  `c/x/v`, Shift+Tab в `keyDown`, validation.
- `src/platform/mac/app/AppController.swift` — пункты Edit-меню.
- `tests/test_edit_mac.swift` — новые headless-кейсы.
- `memo/log-macos.md`, этот план и handoff этапа.

## 5. Тесты

`test_edit_mac` (headless, без `NSPasteboard`):

- **Copy:** одна строка; несколько с `\n`; конец на `(r1,0)` даёт
  хвостовой `\n`; табы сохраняются; без выделения `nil`; кириллица/CJK.
- **Paste:** однострочная вставка в каретку и в середину; многострочная
  (строки/EOL/каретка); хвостовой `\n`; CRLF и одиночный CR; вставка поверх
  выделения — одна undo-запись; пустой текст поверх выделения — удаление;
  пустой без выделения — no-op; мусор/surrogate → U+FFFD; undo/redo
  байт-в-байт; dirty.
- **Paste + wrap:** раскладка после многострочной вставки (line_count,
  visual row каретки), undo возвращает раскладку.
- **Paste + sibling:** каретка/выделение второй панели мапятся через
  `is_range`-EI, вставка видна в обеих панелях.
- **Автоиндент:** Enter на конце отступленной строки (spaces/tabs);
  в середине строки; каретка внутри прогона — без двойного отступа;
  whitespace-only; пустая строка/документ; с выделением; undo/redo одной
  записью; под wrap; sibling.
- **Tab:** выделение нескольких строк — indent; Shift+Tab — outdent;
  Shift+Tab текущей строки; outdent без отступа — no-op; undo одной
  записью; сдвиг каретки/anchor/концов; под wrap.

## 6. Критерии приёмки

- ⌘C/⌘X/⌘V работают через меню и клавиатуру; copy/cut выключены без
  выделения; cut удаляет только после успешной записи буфера; paste
  многострочного текста — одна undo-запись; каретка в конце вставки.
- Paste сохраняет табы и Unicode (кириллица/CJK/emoji), CRLF источника не
  ломает документ; вставка поверх выделения заменяет его.
- Enter на отступленной строке копирует отступ, внутри отступа — не
  копирует; Shift+Tab снимает отступ у выделения/строки; Tab по выделению
  сдвигает все строки; всё отменяется одной командой.
- `ctest -LE perf` зелёный. Живая GUI-приёмка clipboard/меню — только по
  явному разрешению автора.

## 7. Риски

- **Undo-группа paste/Enter:** pre-снимок и `begin_group_*` обязательны,
  иначе undo вернёт каретку/выделение не туда; тесты на одну запись.
- **`insert_block` без is_range:** без ручной установки `is_range`/
  `split_col` sibling и wrap мапят хвост как Enter-split; закрыть тестами
  split-панели и wrap.
- **Wrap-N-строк:** forward `insert_block` с delta_rows > 1 в is_range-
  ветке `applyWrapEdit` делает `lines_inserted` + invalidate, а не один
  split — проверить на 3+ строках.
- **Внутренние escape-байты:** copy обязан отдавать U+FFFD, а не сырые
  сурогаты; paste — санитизировать до blob.
- **Производительность:** многострочная вставка в мега-строку не должна
  копировать хвост на каждую строку (insert_block).
- **Герметичность:** тесты не трогают `NSPasteboard`; clipboard-вызовы
  только в `EditView`/`AppController`, headless-шов — строки.

## 8. Верификация

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. GUI — только по разрешению автора.
