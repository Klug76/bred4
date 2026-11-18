# Журнал: macOS (bred4)

Только записи этой машины; новые — в конец файла.
Предыдущий журнал (до 19.11.2026) — `archive/memo-log-macos-2026-11-19.md`.

## 2026-11-19 — M9.6: NSTextInputClient, IME и клавиатура

**Композиция.** Новый `EditState+Composition.swift`: marked text — реальный текст документа в одной undo-группе; `setMarkedText` (первый вызов открывает `openGroup` с pre-snapshot, удаляет stream-выделение, материализует виртуальный паддинг), обновления заменяют диапазон в той же группе, `commitMarkedText`/`unmarkText`/`cancelMarkedText`; BLOCK схлопывается в каретку. Вложенные команды `EditState` (`insertNewline` и др.) закрывают внешнюю группу, поэтому состав вставляется низкоуровневым `composeInsert` (`brd_doc_insert_external_bytes`, `brd_doc_enter`, Tab → пробелы до стопа). Отмена состава оставляет нетто-нулевую запись истории — известное ограничение.

**Input client.** `EditView` реализует `NSTextInputClient` (insertText/setMarkedText/unmarkText/hasMarkedText/markedRange/selectedRange/attributedSubstring/validAttributesForMarkedText/firstRect/characterIndex/doCommand). Координатное пространство — байтовые смещения документа с якорным кэшем строк (`byteOffset`/`bytePosition`/`substring`, EOL LF/CR/CRLF, кап 4 КиБ); `firstRect` отдаёт кандидатное окно IME в экранных координатах. `keyDown`: F8 и Command/Control-аккорды приоритетнее IME (с предварительным `unmarkText`), при активном составе всё уходит в `interpretKeyEvents`, без состава прямые Windows-биндинги навигации/правки сохраняются; обычный ввод, раскладки, dead keys и Option-альтернативы идут через системный input context. `Esc` отменяет состав или снимает выделение, окно не закрывает; `⌥Delete`/`⌥Fn+Delete` удаляют слово (`deleteWordBackward/Forward`, `clearSelection`). Commit-точки: mouseDown, меню Edit, F8, `resignFirstResponder`, AppController (save/saveAs/confirm/find/settings/split).

**Рендер и wrap.** `PaintRow.cellBase` + `markedCell0/1`; `RowPainter` вычитает `cellBase` в глифах, EOL-марках и зигзагах и рисует подчёркивание marked-текста. Попутно исправлен дефект M9.4b: wrap-продолжения рисовались со сдвигом на `start_cell` (кластеры слайса line-absolute, painter не перебазировал) — глифы/EOL/зигзаги теперь начинаются от левого края текстовой области. Документ — `docs/keys_mac.md` (mac-биндинги и соответствие Windows).

**Проверка.** После stale-инкремента Swift (тест ссылался на старый memberwise-init `PaintRow`) — clean build без предупреждений; `ctest -LE perf` — 40/40. Новые тесты: композиция (вставка/замена/commit/cancel/равный текст/мультистрочный/виртуальная каретка/BLOCK/одна undo-запись/восстановление выделения), байтовые координаты (LF/CRLF/кириллица/round-trip/substring), word delete; пиксельно — wrap-продолжение от левой границы и marked-подчёркивание. GUI-приёмка не запускалась — нужно отдельное разрешение автора.

**Осталось.** GUI-приёмка M9.6, затем M9.7 (monkey-перенос, швы `mac_edit_debug_*`, численные рендер-тесты, CI build-job) и M9.8. Коммит `e858082`.
## 2026-11-19 — GUI-приёмка M9.6 и активация input context

**Стенд.** Временный `.app` `com.bred4.accept.m96` (копия `build/bred4_mac`), `sample.txt`; `settings.ini`/`mru.ini` сохранены в `/tmp/m96-accept/backup` и восстановлены после прогона (diff чистый). Активная раскладка — RussianWin, IME в системе нет (включены ABC, RussianWin, CharacterPaletteIM).

**Проверено.** Ввод ASCII и кириллицы через `interpretKeyEvents`/`insertText` («Xпривет hello world», статус `Ln/Col` корректен); `⌥E` в русской раскладке даёт `ў` (Option-альтернатива), `⌥8` в первой сборке — `•`; Esc после `⌘A` снимает выделение, документ не заменяется; `⌥Delete` удаляет слово (`ў тест` → `ў `); `⌘Z` отменяет ввод; `⌘A`/`⌘C` копируют документ (сверено `pbpaste`/`od`); `⌘Q` с вопросом о сохранении и «Don’t Save» закрывает приложение, `pgrep -fl bred4_mac` пуст, файл на диске не изменён.

**Найдено и исправлено.** `NSTextInputContext` не активировался при получении фокуса: `interpretKeyEvents` работал по key-binding пути, а Cocoa Text Input требует активированного контекста («communicates primarily with the client of the activated input context»). Добавлены `inputContext?.activate()` в `becomeFirstResponder`, `deactivate()` в `resignFirstResponder` и `invalidateCharacterCoordinates()` в `afterCommand`; коммит `e348e9e`. После фикса сборка и `ctest -LE perf` — 40/40.

**Ограничение приёмки.** Dead keys живьём не проверить: активна RussianWin без dead keys, CUA не переключает input source (Ctrl+Shift через Karabiner не срабатывает на синтетические события, input-меню в строке меню нет), японского/китайского IME в системе нет. Механика marked text покрыта headless-тестами; при случае проверить на раскладке ABC/IME.

**Итог.** M9.6 закрыт: clean build, 40/40, GUI-приёмка пройдена с указанным ограничением. Коммит фикса `e348e9e`.
