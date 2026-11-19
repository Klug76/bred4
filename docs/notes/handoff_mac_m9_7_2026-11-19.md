# Handoff: macOS M9.7 — тестовые швы, скрытый view, monkey, 19.11.2026

Снимок Mac-сессии после M9.7: headless-швы `mac_edit_debug_*`,
скрытый `EditView` в тестах, Swift-перенос monkey op-stream,
численные рендер-тесты, policy-проверка Swift-тестов и смоук в ctest.
Monkey нашёл и закрыл три реальных дефекта правки (overwrite-paste
stream/column и маппинг чужой правки). Windows-линия не затронута:
правки только в `src/platform/mac/`, `tests/*`, своей секции CMake,
`.github` не менялся, `memo/*macos*`/`docs/*mac*`.

План — `docs/notes/plan_macos_m9_7_2026-11-19.md`; журнал —
`memo/log-macos.md`, факты — `memo/facts-macos.md`.
Предыдущий снимок — `handoff_mac_m9_6_2026-11-19.md`.

## 1. Что готово в M9.7

- **Швы.** `src/platform/mac/edit/EditView+Debug.swift`:
  `debugFocus`, `debugAdvanceMs` (виртуальные scan/blink/seal),
  `debugResize`, `debugKey` (без `NSEvent`), `debugType` (через
  `NSTextInputClient`), `debugClickCell`/`debugDragCell`,
  `debugScroll`, `debugZoom`, `debugSetSelection`/`debugSetBlock`/
  `debugSetCaretCell`, `debugSetWrap`/`debugSetVspace`,
  `debugPaste`/`debugCopyText`/`debugCut`, `debugView`/`debugWrapInfo`/
  `debugViewport`/`debugLineCount`/`debugCaretVisible`. Текст шва не
  идёт через `interpretKeyEvents`; реальный `keyDown` сохранён.
- **Скрытый view.** `EditView`/`EditView+Debug`/`StatusBarView`
  компилируются в `bred4_add_test_mac`; `test_view_mac` создаёт view без
  `NSApplication` и без окна, проверяет клавиши, клики/драг, колесо/зум,
  resize, wrap/vspace, виртуальное время (seal undo, lex/diag-сканы).
- **Monkey.** `tests/test_monkey_mac.swift`: xorshift RNG, цепочки
  base/BLOCK/split, ввод ASCII/кириллицы/катаканы/CJK/emoji, Enter/Tab,
  Backspace/Delete/word-delete, движение, клики/колесо, stream/BLOCK,
  paste (fake-буфер с отступами), undo/redo, overwrite, vspace, wrap,
  zoom, resize; split — две панели с fan-out как в `AppController`.
  Инварианты: каретка/выделение в документе и на границах кластеров,
  BLOCK без wrap, wrap-раскладка, последняя строка без EOL,
  `brd_sesc_audit` каждой строки; финал — undo до конца и побайтовое
  совпадение с файлом. Env: `BRED4_MONKEY_OPS`, `BRED4_MONKEY_SEED`,
  `BRED4_MONKEY_CHAIN=base|block|split`, `BRED4_MONKEY_TRACE`.
- **Рендер.** Численная сетка: `A你🚀x` — ink каждого кластера в своей
  клетке, CJK/emoji по 2 клетки, h-scroll slice от левого края,
  escape-кластер рисуется `×` в одной клетке.
- **Policy/CI.** `check_test_hermetic` сканирует и `tests/*.swift`
  (запрет `NSApplication.shared`, `NSApp.`, показа окон, `NSScreen`,
  `CGEvent`, `NSPasteboard`, `NSWorkspace`, `UserDefaults`).
  `bred4_mac_smoke` больше не создаёт `NSApplication` и входит в ctest
  (`fast;core`). CI `macos-core` собирает Ninja+Swift и гоняет ctest;
  **с 19.11 push/PR-триггеры временно отключены** (решение автора:
  mac-разработка идёт на одной машине с локальным гейтом), остался
  `workflow_dispatch`, path-фильтры сохранены в комментариях workflow.
- **Правки, найденные monkey.** (1) `overwritePasteStream` продвигал
  конец замены по длине байтов клипа, разрезая CJK/эмодзи; теперь шагает
  по кластерам документа (`brd_doc_col_step`). (2) То же в
  `columnInsert` (column overwrite-paste). (3) `clampToDocument` после
  чужой правки не привязывал каретку/края stream-выделения к границам
  кластеров (соседняя панель могла остаться внутри UTF-8) и превращал
  BLOCK в stream — теперь точки snapped, BLOCK не трогается.
  Регрессионные тесты в `test_edit_mac`.
- **`⌃`+колесо** — зум (было обещано в `keys_mac.md`, но не
  реализовано).

## 2. Инварианты

- **Тесты ходят только через швы**: без `NSApplication`, без показа
  окон, без системного clipboard, без чтения фокуса/настроек.
- **Виртуальное время** — явные вызовы `debugAdvanceMs`; реальные
  `Timer` в тестах не крутятся, по завершении `stopTimers`.
- **Точки правки кластерные**: каретка/края stream-выделения всегда на
  границе кластера; после маппинга чужой правки — `brd_doc_snap_col`.
- **Overwrite-paste заменяет N кластеров документа, где N — число
  codepoint'ов клипа**, а не N байтов.
- **BLOCK не переживает чужую правку** (core его сбрасывает); clamp не
  должен превращать его в stream.
- **Undo-контракт monkey**: любой набор правок (включая paste, BLOCK,
  overwrite) откатывается до байтов загруженного файла.
- **Сборка:** Swift-таргеты только `APPLE && Ninja`; CMP0157 NEW;
  `-Werror` для своего кода; Windows-файлы не трогаются.

## 3. Точки в дереве

- `src/platform/mac/edit/EditView.swift` — `KeyStroke`, `handleKey`,
  `performMouseDown/Dragged`, `performScroll`, `isEditorFocused`,
  virtual-time аккумуляторы, `⌃`+колесо.
- `src/platform/mac/edit/EditView+Debug.swift` — швы.
- `src/platform/mac/edit/EditState+History.swift` — `clampToDocument`
  (cluster snap, BLOCK).
- `src/platform/mac/edit/EditState+Clipboard.swift` — overwrite-paste
  stream/column по кластерам.
- `tests/test_view_mac.swift`, `tests/test_monkey_mac.swift`,
  `tests/test_render_mac.swift`, `tests/test_edit_mac.swift`,
  `tests/check_test_hermetic.cmake`.
- `CMakeLists.txt`, `src/platform/mac/smoke/main.swift`.

## 4. Зафиксированные решения

- **Швы живут в app-таргете** (как `win_edit_debug_*`), не под `#if
  DEBUG`: тесты компилируют те же исходники, Release-поверхность
  небольшая и явная.
- **`debugType` идёт через `insertText(_:replacementRange:)`**, а
  `debugKey` — прямой `handleKey` без input context: IME headless не
  тестируется, но путь NSTextInputClient покрыт.
- **Monkey — Swift-порт категорий**, не построчный перенос C-таблицы;
  инварианты и undo-to-file сохранены.
- **CI без отдельного job**: `macos-core` собирает Ninja+Swift+ctest;
  с 19.11 автоматические push/PR-запуски отключены (остался ручной
  `workflow_dispatch`), пока mac-разработка локальная. Windows CI —
  только `release.yml` по тегам, win32-тесты в него не входят; проверка
  Windows-линии — локальный `gate.bat`.
- **Смоук — чистый core** без `NSApplication`.

## 5. Что осталось

1. **M9.8** — `.app` bundle (`MACOSX_BUNDLE`) + иконка, меню-шапка в
   native-стиле, Auto/Light/Dark, перф-гейты (аналог bench), ручная
   приёмка автором.
2. **Backlog:** отмена IME-состава оставляет нетто-нулевую undo-запись;
   `replacementRange`/autocorrect вне состава; подсветка клаузула IME;
   per-type diag tips; Settings-окно не закрывается `⌘W`; split имеет
   один range пиннинга tier-A; autoscroll при протяжке мышью; Save As
   без выбора кодировки; живьём не проверены dead keys/IME (см. M9.6).
3. **Опционально:** GUI-проверка `⌃`+колесо и overwrite-paste на
   CJK — по разрешению автора.

## 6. Верификация

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. Clean build без предупреждений;
`ctest -LE perf` — **43/43**. Дополнительно:
`BRED4_MONKEY_OPS=8000 BRED4_MONKEY_SEED=12345 build/test_monkey_mac`
и `BRED4_MONKEY_OPS=6000 BRED4_MONKEY_SEED=424242` — зелёные.
GUI не запускался; окна в тестах не показываются, clipboard не
читается.

## 7. Git

Ветка `main`. Коммиты этапа — см. журнал `memo/log-macos.md`.
Windows-линия продолжается без конфликтов, mac-правки аддитивны.
