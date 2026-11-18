# Handoff: macOS M9.6 — ввод, IME и клавиатура, 19.11.2026

Снимок Mac-сессии после M9.6: полноценный `NSTextInputClient`, marked
text в документе, байтовые координаты для IME, dead keys и
Option-альтернативы через системный input context, карта mac-биндингов.
Попутно исправлен дефект рендера wrap-продолжений из M9.4b. Windows-линия
не затронута: правки только в `src/platform/mac/`, `tests/*mac*`, своей
секции CMake и `memo/*macos*`/`docs/*mac*`; ядро не менялось.

План — `docs/notes/plan_macos_m9_6_2026-11-19.md`; журнал —
`memo/log-macos.md`, факты — `memo/facts-macos.md`.
Предыдущий снимок — `handoff_mac_m9_5_2026-11-19.md`.

## 1. Что готово в M9.6

- **Композиция.** `src/platform/mac/edit/EditState+Composition.swift`:
  `markedText` (байтовый диапазон в документе), `setMarkedText`,
  `commitMarkedText`, `unmarkText`, `cancelMarkedText`. Первый вызов
  открывает undo-группу (`openGroup` + pre-snapshot), удаляет
  stream-выделение, материализует виртуальный паддинг и вставляет
  состав; обновления заменяют диапазон в той же группе; commit —
  одна undo-запись. BLOCK схлопывается в каретку. Состав вставляется
  низкоуровневыми `brd_doc_*` (`composeInsert`): `insertNewline`/`insertTab`
  и др. закрывают внешнюю группу и для состава не годятся.
- **Input client.** `EditView: NSTextInputClient` — `insertText`,
  `setMarkedText`, `unmarkText`, `hasMarkedText`, `markedRange`,
  `selectedRange`, `attributedSubstring`, `validAttributesForMarkedText`,
  `firstRect`, `characterIndex`, `doCommand(by:)`. `NSTextInputContext`
  активируется в `becomeFirstResponder` и деактивируется в
  `resignFirstResponder` (без этого Cocoa Text Input не ведёт клиента:
  dead keys/IME не композируются); `invalidateCharacterCoordinates`
  вызывается после каждой команды. Координатное
  пространство — байтовые смещения документа (как у Scintilla); якорный
  кэш `byteOffset`/`bytePosition`, `substring` с капом 4 КиБ.
  `firstRect` — кандидатное окно IME в экранных координатах.
- **keyDown.** Порядок: F8 → Command/Control-аккорды (при активном
  составе сначала `unmarkText`) → при активном составе всё уходит в
  `interpretKeyEvents` → навигация/правка прямыми Windows-биндингами →
  остальной ввод через `interpretKeyEvents` (раскладки, dead keys,
  Option-альтернативы). `Esc` — отмена состава, иначе снятие
  выделения/BLOCK (окно не закрывает).
- **Commit-точки.** `mouseDown`, меню Edit (undo/redo/select all/
  cut/copy/paste/overwrite), F8, `resignFirstResponder`, AppController
  (save/saveAs, confirm-destructive, find/replace-панель, Settings,
  split) — состав фиксируется, открытая undo-группа не переживает
  постороннюю команду.
- **Документ `docs/keys_mac.md`** — mac-биндинги, IME-правила, таблица
  соответствия Windows → macOS.
- **Клавиатура.** `⌥Delete` / `⌥Fn+Delete` — удаление слова
  (`deleteWordBackward/Forward`), `clearSelection` для Esc.
- **Рендер.** `PaintRow.cellBase`, `markedCell0/markedCell1`;
  `RowPainter` рисует underline marked-текста и вычитает `cellBase`
  во всех клеточных операциях (глифы, EOL-марки, зигзаги). Исправлен
  дефект M9.4b: wrap-продолжения рисовались со сдвигом на
  `start_cell`.

## 2. Инварианты

- **Marked text — реальный текст документа** в одной undo-группе:
  layout, wrap, сканы и split-сосед видят его как обычный ввод; paint
  ничего не знает о IME, кроме диапазона для подчёркивания.
- **Состав вставляется только низкоуровневыми примитивами**
  (`brd_doc_insert_external_bytes`, `brd_doc_enter`, пробелы для Tab):
  команды `EditState` управляют своими группами и закрывают внешнюю.
- **Одна композиция — одна undo-запись.** Undo возвращает
  pre-composition каретку/выделение из `begin_group_pre`.
- **Координаты input client — байты документа.** Anchor-кэш
  переставляется на стартовый ряд состава после каждой правки; при
  смене `content_version` — сброс на row 0.
- **keyDown:** Command/Control-аккорды и F8 приоритетнее IME; при
  `hasMarkedText` все остальные клавиши — в `interpretKeyEvents`.
- **Рендер клеток:** кластеры в `RowDisplayData` — line-absolute;
  `cellBase` (wrap break) и `hScroll` вычитаются только в painter;
  кэш, стили и диагностика остаются line-absolute.
- **Герметичность тестов:** без NSApplication/системного clipboard;
  GUI-приёмка — только по явному разрешению автора.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW;
  Debug — incremental, Release — wholemodule. `-Werror` для своего кода.

## 3. Точки в дереве

- `src/platform/mac/edit/EditState+Composition.swift` — состав,
  байтовые координаты, `substring`.
- `src/platform/mac/edit/EditState.swift` — `markedText`, anchor-поля.
- `src/platform/mac/edit/EditState+Editing.swift` — `deleteWord*`,
  `clearSelection`.
- `src/platform/mac/edit/EditView.swift` — `NSTextInputClient`, keyDown,
  commit-точки, `commitComposition`, marked-подсветка.
- `src/platform/mac/app/AppController.swift` — commit перед
  save/find/settings/split/confirm.
- `src/platform/mac/render/RowSource.swift` — `PaintRow.cellBase`,
  `markedCell*`.
- `src/platform/mac/render/RowPainter.swift` — cellBase во всех
  клеточных операциях, underline.
- `tests/test_edit_mac.swift`, `tests/test_render_mac.swift`.
- `docs/keys_mac.md`.

## 4. Зафиксированные решения

- **Marked text в документе, а не overlay:** точная раскладка/wrap и
  один undo-контракт ценнее отсутствия нетто-нулевой записи при
  отмене состава.
- **Байтовые координаты протокола:** IME использует диапазоны
  непрозрачно; байты совпадают с внутренней моделью, anchor-кэш
  сохраняет O(1) на типичных запросах.
- **`replacementRange` вне состава игнорируется** (v1); выделение
  внутри marked-строки не раскрашивается, `selectedRange` — каретка в
  конце состава.
- **Composition bypasses overwrite:** в `OVR` состав дописывает, а не
  затирает.
- **Esc не закрывает окно** (в отличие от Windows): закрытие — `⌘W`.
- **Split получает состав через модель**, но underline рисует только
  компилирующая панель.

## 5. Что осталось

1. **GUI-приёмка M9.6 — пройдена 19.11** (временный `.app`
   `com.bred4.accept.m96`): ввод ASCII и кириллицы, Option-альтернативы
   русской раскладки (`⌥E` → `ў`), Esc (снятие выделения), `⌥Delete`
   (удаление слова), `⌘Z`, `⌘A`/`⌘C` и сохранение/закрытие с диалогом.
   Попутно найдено и исправлено: `NSTextInputContext` не активировался
   на фокус. **Не проверены живьём dead keys и IME:** активна раскладка
   RussianWin без dead keys, CUA не переключает input source,
   японского/китайского IME в системе нет. Проверить при случае на
   машине с ABC/IME.
2. **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, скрытый view в
   тестах, численные рендер-тесты, CI build-job Swift-таргетов,
   `bred4_mac_smoke` в ctest.
3. **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная
   приёмка.
4. **Backlog:** отмена состава оставляет нетто-нулевую undo-запись
   (dirty до следующего undo); `replacementRange`/autocorrect вне
   состава; подсветка выбранного клаузула IME; per-type diag tips;
   Settings-окно не закрывается `⌘W`; split имеет один range пиннинга
   tier-A; autoscroll при протяжке мышью; Save As без выбора кодировки.

## 6. Верификация

Из корня на Mac:

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. Чистая сборка без предупреждений;
`ctest -LE perf` — **40/40**. Новые тесты: композиция (вставка/замена/
commit/cancel/равный текст/мультистрочный/виртуальная каретка/BLOCK/
одна undo-запись/восстановление выделения), байтовые координаты
(LF/CRLF/кириллица/round-trip/substring), word delete; пиксельно —
wrap-продолжение от левой границы и marked-подчёркивание.

GUI-приёмка 19.11 (временный `.app` `com.bred4.accept.m96`,
`sample.txt`, `settings.ini`/`mru.ini` сохранены и восстановлены,
diff чистый): ввод ASCII и кириллицы через input context, `⌥E` в
русской раскладке даёт `ў` (Option-альтернатива), Esc снимает
выделение (документ не заменяется), `⌥Delete` удаляет слово, `⌘Z`
отменяет ввод, `⌘A`/`⌘C` копируют документ (проверено `pbpaste`),
`⌘Q` с вопросом о сохранении и «Don’t Save» закрывает приложение,
`pgrep -fl bred4_mac` пуст, файл на диске не изменён. Dead keys и IME
живьём не проверены: активна раскладка RussianWin без dead keys, CUA
не переключает input source, японского/китайского IME нет.

В ходе приёмки добавлена активация `NSTextInputContext` на фокус
(коммит `e348e9e`): без неё Cocoa Text Input не ведёт клиента и
dead keys/IME не композируются.

## 7. Git

Ветка `main`. Коммиты этапа: план/`docs` и реализация — см. журнал
`memo/log-macos.md`. Windows-линия продолжается без конфликтов,
mac-правки аддитивны.
