## 2026-11-30 — P1 mac UI-паритет: скобки, double/triple click, Go to Line, Delete Line, Focus Other Pane

**Скобки.** Core уже считал пары (`BrdView.brk_*`, lex-фильтр строк/комментариев, кэш по doc/version/lex_gen/caret); mac снял жёсткое `brd_edit_set_highlight_brackets(false)` в `EditState.init` и получил обёртки `setHighlightBrackets`/`refreshBrackets`. Настройка `highlightBrackets` (default on, ключ `highlight_brackets` в `[view]` settings.ini) применяется на старте, в `install` (обе панели) и `showSplit`; переключатель — View → Highlight Brackets с чекмарком. Рендер: `EditView.bracketRects` при `brk_kind != 0 && !has_selection` (win-паритет) мапит оба литерала в screen-rect'ы через новый `spanRects` (wrap-разбиение, h-scroll, gutter), `RowPainter.Theme.bracket` (light 0.80/0.88/0.98, dark 0.220/0.420/0.620 — цвета win) и параметр `brackets`; заливка идёт после crosshair и перед глифами. `refreshBrackets` вызывается при смене lex generation в `stepScans` и в `documentDidChange`, иначе неподвижная каретка держала бы пару от старого лекса.

**Double/triple click.** `mouseDown` теперь передаёт `NSEvent.clickCount`; в plain-ветке 2 → `wordClick`, ≥3 → `lineClick` (обёртки над `BRD_EDIT_CLICK_WORD`/`BRD_EDIT_CLICK_LINE`, общий `clickCore` вместо трёх копий hit/vp). Option/Shift сохраняют block/extend. Протяжка после двойного клика расширяет по словам и после тройного — строкой: это уже делает core (`ES_DRAG_WORD`/stream), платформе ничего не добавляли.

**Go to Line / Delete Line.** `EditState.goToLine` поверх `brd_edit_goto_line` (1-based, clamp, снимает stream/BLOCK, каретка в col 0, undo не появляется), `deleteLine` поверх `BRD_EDIT_CMD_DELETE_LINE`. Edit-меню: Go to Line… `⌘L` — app-modal `NSAlert` + accessory `NSTextField`, prefill текущей строки, пустое/нечисло → beep и повтор, значения клампятся, guard `brd_doc_has_text`; Delete Line `⇧⌘K` — responder chain, серая на пустом документе. `Ctrl+Y` на mac остаётся redo-алиасом, поэтому win-шорткат не переносили.

**Focus Other Pane.** View → Focus Other Pane `⌃W`: при выключенном split вызывает `showSplit()` (копирует вид активной панели и фокусирует вторую), при включённом — `makeFirstResponder(other)`. Brackets/blink/reveal на новом фокусе уже даёт `becomeFirstResponder` → `setFocused`.

**Тесты и гейт.** `test_edit_mac`: word/line click + word-drag, goToLine (clamp/селекция/no-undo), deleteLine (середина, строки выделения, последняя строка только очищается, undo), bracket cache (без языка пары нет, focus/настройка гасят и возвращают). `test_view_mac`: клики 2/3 и drag, goToLine/deleteLine через view, `debugBracketRects` (два литерала, выделение скрывает). `test_render_mac`: заливка `theme.bracket` поверх crosshair. `test_session_mac`: default/persist `highlight_brackets`. Debug `./build.sh Debug` + `ctest --test-dir build -LE perf` — **58/58**. Asan не гонялся: C-код не менялся, Swift-таргеты в Asan-дерево не входят.

**Документы и ограничения.** `keys_mac.md` обновлён (`⌘L`, `⇧⌘K`, `⌃W`, double/triple, View → Highlight Brackets); `facts-macos.md` — список ключей SettingsStore. Живая приёмка не выполнялась: запуск `bred4.app` только с разрешения автора. Известные отличия: Alt+double-click остаётся block, Shift+double-click — extend (win на DBLCLK модификаторы игнорирует); Go to Line — app-modal alert, не sheet; пара скрывается при выделении, как в win (tty рисует поверх).

## 2026-11-30 — живая приёмка P1 (mac): скобки, клики, Go to Line, Delete Line, Focus Other Pane

**Окружение.** Разрешение автора получено; `open -n build/bred4.app --args /tmp/bred4-p1-live/accept.cpp` (PID 20909, файл — C++ из четырёх строк). CUA в этой сборке доставляет модификаторные аккорды (`cmd+l`, `shift+cmd+k`, `cmd+q`) и координатные клики только со `strategy: "event"`: обычный `auto`-клик не двигал каретку (попадал в (0,0) view), `event` — попадает точно. Скриншоты — CUA и `screencapture -x -R` с кропом (PNG показывает light-blue заливку там, где JPEG её скрадывает).

**Скобки.** Каретка на `(` строки 2 (статус `Ln 2, Col 13 U+0028`) — обе скобки пары подсвечены light-blue, в том числе поверх crosshair. View → Highlight Brackets снял заливку, `settings.ini` получил `highlight_brackets=0`; повторное включение вернуло заливку и `=1` (persist проверен). В созданной split-панели пара тоже подсвечивается; после `Ctrl+W` заливка остаётся только в сфокусированной панели.

**Double/triple click.** Двойной клик (strategy event) по `int` строки 2 выделил ровно слово: синий прямоугольник, статус `Ln 2, Col 8` (каретка в конце слова), ввод `Q` заменил всё слово, соседняя панель синхронизировалась. Тройной клик выделил всю логическую строку; `Cmd+Z` вернул исходный текст. Один синтетический `click_count=3` дал лишнюю пустую строку перед `return` — headless-тест `testLineClickReplace` (lineClick + insertText, число строк не меняется) зелёный, то есть это артефакт синтетической последовательности CUA, а не core/mac-логики.

**Go to Line.** Edit → Go to Line… открыл alert (prefill текущей строки), `setValue` + Return перевёл каретку на строку 4 (`Ln 4, Col 1 U+007D`); `Cmd+L` из редактора открыл тот же prompt с prefill `4`. Пункт серый на пустом документе (guard `brd_doc_has_text`).

**Delete Line.** Edit → Delete Line удалил строку 4 (`}`) в обеих панелях, каретка осталась на пустой строке 4, `Cmd+Z` вернул `}`; `Shift+Cmd+K` удалил ту же строку тем же путём и `Cmd+Z` восстановил. Undo после отмены оставляет dirty-флаг (известное поведение core), на диск ничего не писалось.

**Focus Other Pane.** View → Focus Other Pane создал split (вторая панель с видом активной) и сфокусировал её; повторный вызов и `Ctrl+W` вернули фокус (статус сменился на `Ln 5, Col 1` — каретка неактивной панели). Скобки в неактивной панели погашены.

**Завершение.** `Cmd+Q` дал штатный dirty-промпт Save / Don’t Save / Cancel; Don’t Save закрыл приложение, unified log: `flo exit: 0 live blocks, 0 bytes`. Файл на диске не менялся. Ошибка CUA `list_windows` после выхода — процесс уже завершён, не отзыв Accessibility.

## 2026-11-30 — план «умного» dirty: id состояния + diskPending

**Проблема.** `brd_edit_dirty` сравнивает монотонный `content_version` с `saved_version`; undo/redo поднимают версию, поэтому после первого сохранения undo к сохранённому тексту не снимает dirty (подтверждено живой приёмкой P1). Исследование VS Code/Vim/Emacs/Scintilla: dirty — это идентичность сохранённого состояния, которую undo восстанавливает, а не сравнение байтов.

**Решение в плане.** `BrdUndoOp.state_id` (id состояния после записи) + монотонный `BrdHistory.state_seq`; текущий id выводится из `hist.pos` (последняя запись или 0), поэтому `brd_doc_undo/redo` не меняются, частичный OOM-undo точен. `BrdDoc.saved_version` заменяется на `saved_state_id`; `brd_doc_mark_saved` штампует id и seal'ит историю; dirty после первого save = `state_id != saved_state_id`, до первого save — прежнее правило `saved_once || content_version > 0` (win/T5.3-паритет, recovery остаётся dirty). Никакой сериализации/хэшей/смены форматов.

**diskPending.** Внешнее изменение с уже показанным тостом — отдельная ось, не часть dirty: mac `lastDiskNotice != session.disk`, win `meta.notified_changed`. Она влияет только на доступность Save (mac validateMenuItem, win меню/тулбар/команда): после undo к saved чистый, но устаревший буфер можно перезаписать/пересоздать через обычный save-конфликт (changed/removed → Save Over); точка в заголовке, quit-промпт и auto-reload остаются по content-dirty, notice не сбрасывается. TTY не меняется (Save всегда доступен).

**Статус.** План сохранён в `docs/notes/plan_smart_dirty_2026-11-30.md`; реализация не начата — пауза по решению автора.
