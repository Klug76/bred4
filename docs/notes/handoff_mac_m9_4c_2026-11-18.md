# Handoff: macOS-линия M9.4c — clipboard, автоиндент, умный Tab, 18.11.2026

Снимок Mac-сессии после волны M9.4c. Закрыты паритетные пробелы правки:
потоковый clipboard (⌘C/⌘X/⌘V), автоиндент Enter (порт E5) и умный
Tab/Shift+Tab (порт `indent_lines`). Windows-линия не затронута: правки
только в `src/platform/mac/`, `tests/test_edit_mac.swift`, секциях
`memo/*macos*` и `docs/notes/*mac*`. План —
`plan_macos_m9_4c_2026-11-18.md`; журнал — `memo/log-macos.md`, факты —
`memo/facts-macos.md`. Предыдущий снимок — `handoff_mac_m9_4b_2026-11-18.md`.

## 0. Что готово и проверено

- **Clipboard.** `EditState.selectedText()` собирает stream-выделение по
  логическим строкам через `\n`: табы сохраняются, внутренние
  escape-байты декодируются в U+FFFD; конец на `(r1,0)` даёт хвостовой
  `\n`. `pasteText()` санитизирует внешний UTF-8 через
  `brd_sesc_sanitize_external`, режет CRLF/CR на строки и вставляет
  piece-blob через `brd_doc_insert_block` — одна запись истории и один
  перенос хвоста (не Enter на строку). Вставка поверх выделения — одна
  группа (delete + insert), пустой текст поверх выделения — undo-удаление,
  пустой без выделения — no-op. Forward-EI вручную получает
  `is_range`/`split_col` (core в forward-ветке `insert_block` их не
  ставит; undo-ветка ставит), иначе sibling/wrap мапят хвост как
  Enter-split.
- **UI clipboard.** `EditView` — `@objc copy/cut/paste` на
  `NSPasteboard.general`, Cmd- и Ctrl-алиасы `c/x/v` (через
  `isLetter`/ANSI-код, как undo), validation: copy/cut — по выделению,
  paste — по наличию строки в буфере. Edit-меню: Cut/Copy/Paste с
  ⌘X/⌘C/⌘V; пункты идут по responder chain.
- **Автоиндент Enter.** Ведущий пробельно-табовый прогон читается
  `brd_doc_leading_ws` (cap 4096) и копируется как есть, только если
  каретка не внутри прогона; whitespace-only строка копируется целиком;
  при выделении прогон считается после удаления. Enter + вставка отступа
  — одна undo-запись (`brd_doc_begin_group_pre` + pre-снимок); wrap и
  sibling получают два EI по порядку (split, затем same-line insert).
  Отказ вставки отступа после Enter не откатывает Enter.
- **Умный Tab.** Tab по stream-выделению — indent строк
  `[sel_row0 .. sel_row1-1, если sel_col1==0]` через
  `brd_doc_indent_range`; Shift+Tab — outdent; без выделения Shift+Tab
  снимает отступ текущей строки, Tab по-прежнему вставляет пробелы до
  таб-стопа. `brd_view_shift_rows` сдвигает каретку/концы выделения,
  anchor сдвигается вручную; концы на `(r0,0)` прижимаются к 0; no-op
  (outdent без отступа) не пишет историю. EI — `is_line_prefix`, wrap
  инвалидирует строки диапазона.
- **Верификация.** `ctest -LE perf` — **40/40**. `test_edit_mac` дополнен:
  copy (одна/много строк, конец на `(r1,0)`, табы/CJK), paste
  (single/multi, trailing `\n`, CRLF/CR, selection replace, empty, emoji,
  undo/redo, wrap-layout, sibling-маппинг через `is_range`), autoindent
  (spaces/tabs, середина, внутри отступа, whitespace-only, пустая строка,
  selection, undo, wrap на короткой и длинной строке, sibling) и smart Tab
  (indent/outdent выделения, outdent строки, no-op, undo, wrap).
- **GUI-приёмка (18.11, временный `.app`, CUA).** Copy `plain` → `pbpaste`;
  cut удалил слово и вернулся Undo; paste в конец строки и многострочный
  внешний буфер `X\nY\nZ` с правильным хвостом; автоиндент таб/пробелы;
  Tab/Shift+Tab по выделению и текущей строке; Edit-меню: Cut/Copy
  disabled без выделения и enabled с ним, Paste выполнил вставку; Save
  disabled после сохранения. Приёмка нашла дефект: Shift+Tab приходит как
  `NSBackTabCharacter` (0x19), `keyDown` ждал 0x09 — добавлен `case 0x19`,
  после пересборки проверено живьём. `NSPasteboard` в headless-тестах не
  трогается.

## 1. Инварианты (переносимые без изменений)

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`;
  Windows-файлы не трогать; ядро не знает об AppKit/CoreText.
- **Clipboard-текст:** copy — только stream-выделение; строки
  соединяются `\n`; escape → U+FFFD; без выделения no-op; cut удаляет
  только после успешной записи буфера.
- **Paste:** line breaks никогда не попадают внутрь строки; CRLF/CR —
  один разделитель; последний пустой сегмент сохраняется; EOL новых
  строк — `doc.paste_eol`, последний piece — `BRD_EOL_NONE`;
  forward-EI — `is_range=true`, `split_col=end_col`.
- **Undo:** paste (включая замену выделения), cut, автоиндент Enter и
  Tab — ровно одна запись истории; no-op не пишет историю.
- **Автоиндент:** прогон копируется только при `caret_col >= run_len`;
  внутри прогона и на пустой строке — без копирования; cap 4096.
- **Smart Tab:** строки выделения — как в Win32 (`sel_col1==0` исключает
  последнюю); концы на `(r0,0)` остаются на 0; EI — `is_line_prefix`.
- **Sibling-синхронизация:** `onEdit` синхронный, EI-цепочка живёт только
  на время вызова; same-line insert сдвигает точку только при `sc > col`.
- **Герметичность тестов:** без NSApplication и без системного
  clipboard; GUI-приёмка — только по разрешению автора.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW;
  Debug — incremental, Release — wholemodule.
- **Memo:** свой лог — `memo/log-macos.md`, факты — `memo/facts-macos.md`;
  коммит → сразу push, сообщения на английском.

## 2. Точки в дереве

- `src/platform/mac/edit/EditState.swift` — `selectedText`,
  `lineSlice`, `pasteText`, `insertPasteBlock`, `autoindentPrefix`,
  `openGroup`, `insertNewline`, `insertTab(outdent:)`, `indentRows`.
- `src/platform/mac/edit/EditView.swift` — `performCopy/Cut/Paste`,
  `writePasteboard`, `@objc copy/cut/paste`, Cmd/Ctrl-алиасы,
  Shift+Tab в `keyDown`, validation.
- `src/platform/mac/app/AppController.swift` — пункты Edit-меню.
- `tests/test_edit_mac.swift` — `testCopySelection`, `testPasteText`,
  `testAutoindent`, `testSmartTab`, helper `wrapPlace`.
- `docs/notes/plan_macos_m9_4c_2026-11-18.md` — план этапа.

## 3. Зафиксированные решения

- **Clipboard v1 — stream only.** Block-выделения на mac пока нет;
  column/MSDEV/vscode-форматы не пишутся. Это часть M9.4d.
- **Paste — bulk `insert_block`,** а не по одному Enter: одна история и
  один перенос хвоста; цена — ручная пометка `is_range`/`split_col` для
  forward-EI.
- **Copy без выделения — no-op** (как Win32), а не копирование строки.
- **Автоиндент без E4 intra-tab:** в mac-модели каретка байтовая и внутрь
  таба не встаёт; intra-tab — вместе с vspace в M9.4d.
- **Smart Tab по любому stream-выделению,** включая однострочное (как
  Win32 `indent_lines`).
- **Sibling при вставке в его точку каретки** остаётся на начале вставки
  (`sc > col` в core), активная панель ставит каретку явно.

## 4. Что осталось

**Ближайшее:**

- **Решение по M9.4d:** block selection, overwrite mode, virtual space,
  intra-tab Enter, колоночный clipboard (MSDEV/vscode) — меняют модель
  выделения/каретки, нужна отдельная волна и GUI-приёмка.

**Дальние этапы линии:**

- **M9.5** — подсветка/диагностика (core A/B-тиры, RowCache, сканы),
  стиль→кластеры, зигзаги/гуттер/статус-бар, страница настроек.
- **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
  keys, Option-альтернативы, `docs/keys_mac.md`.
- **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные
  рендер-тесты, CI build-job Swift-таргетов; `bred4_mac_smoke` в ctest.
- **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная приёмка.

**Известные мелочи:** `charColumn()` строит карту всей строки для статуса
(как Win32); вторая панель split не восстанавливает позицию (MRU — одна
view-запись); Save As не даёт выбрать кодировку, mtime-конфликт не
проверяется, recovery отсутствует.

## 5. Верификация

Из корня на Mac:

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. GUI — только по явному разрешению
автора: `build/bred4_mac <file>` (временный `.app` для CUA, как в M9.4b).
После запуска приложение закрывать штатно, `settings.ini` возвращать к
дефолтам, если он менялся.

## 6. Git

Ветка `main`, дерево чистое, синхрон с origin. Коммиты M9.4c — `c4833a2`
(реализация) и следующий коммит этапа (фикс Shift+Tab, журнал GUI,
handoff); rebase сделан на Windows-коммиты `cf7381e`, `b9f1a4b`. Mac-работа
аддитивна: правки только в своих каталогах, своей секции CMake и
`memo/*macos*`; Windows-линия продолжается без конфликтов.
