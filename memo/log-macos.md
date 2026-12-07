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

## 2026-11-30 — аудит плана smart dirty (core + diskPending, win/mac/tty)

**Главное.** Ядро (state_id после записи + seal на save) корректно: id выводится из `hist.pos`, частичный/OOM-undo и discard_redo точны, coalescing обновляет id, saved id не переиспользуется. Но план не закрывает собственный repro P1: `has_saved` ставится только save, поэтому «открыть файл → Delete Line → ⌘Z» остаётся dirty (`saved_once || content_version > 0`), а в живой приёмке P1 файл на диске не менялся и Save не вызывался. Нужен baseline загрузки: для pathful-документов при install/load ставить `saved_state_id = brd_doc_state_id(doc)` (0) и `has_saved = true`; untitled и recovery остаются sticky. Это же чинит tty-сценарий open→edit→undo.

**Core-замечания.** Seal — несущий инвариант (без него coalescing после save даёт false clean), зафиксировать тестом type→save→type→undo=clean; mark_saved посреди открытой группы возможен только в mac-composition, и там save делает commit. Штамп после записи безопасен при синхронном write; если появится async — снимать id до сериализации (VS Code). `BrdUndoOp` +8 байт, обновить комментарий про 52-байтные снапшоты. Риск bypass-мутаций остаётся: сейчас все публичные правки идут через push, стоит добавить тест «каждый публичный mutator меняет state_id».

**diskPending.** mac-формула рабочая, но `saveChecked` не считает `.inaccessible` конфликтом (default → запись без диалога), а notice для inaccessible и неудачного auto-reload ставится молча — Save включается без объяснения; pending не гаснет, если диск вернулся к baseline (self-heal: current == disk → lastDiskNotice = nil). Win `notified_changed` — суррогат: bool не хранит снимок, после Keep новое изменение не замечается (`activate_action` выходит по флагу), а возврат к baseline оставляет pending навсегда; лучше `WinFileStat notified` + has_notified, как у mac. §6 плана неверно говорит, что win умеет removed: `doc_save` имеет один диалог «changed», и Reload from Disk для удалённого файла молча ничего не делает; нужна removed-ветвь. Команда `IDM_FILE_SAVE` гейтится dirty — без правки включённый Save будет no-op.

**UX.** Двухосевая модель (dirty = есть что терять, diskPending = о расхождении сообщили) верна; главная дыра — непоследовательность до первого save (open→edit→undo dirty, после save — clean). Save на чистом буфере — как в VS Code, но mac-точка и пункт меню расходятся; нужен пассивный индикатор (статус-бар «changed on disk») до save/reload. Auto-reload на активации теперь может молча перечитать clean-буфер с redo-хвостом (redo теряется) — принять/задокументировать или гейтить по can_redo. Перепечатка идентичного текста после undo остаётся dirty — как VS Code, ок.

**Что меняется по платформам.** Win: звёздочка может исчезать на undo, Save в меню/тулбаре/команде по dirty||pending, activation AUTO/ASK теперь видит clean после undo, recovery реже. Mac: `isDocumentEdited`/Save-меню, ⌘S на clean+pending → конфликт, autoReload/askClean вместо askDirty, missing/inaccessible включают Save, Save As снимает pending. TTY: кода нет, поведение — `M`, quit/open/reload-промпты и гранулярность undo после save; при baseline-load ещё и open→edit→undo=clean.

**Тесты.** Добавить: load→edit→undo=clean; seal; pending не делает dirty и не поднимает quit; win activate с новым снимком после Keep; removed на win; inaccessible на mac; clean+redo-tail и auto-reload. Гейты как в плане.

## 2026-11-30 — smart dirty: core + macOS + tty реализованы

**Core.** `BrdUndoOp.state_id` (id состояния после записи) + монотонный `BrdHistory.state_seq`; coalescing обновляет id, undo/redo двигают только `hist.pos`, текущий id — `brd_doc_state_id()`. `BrdDoc.saved_version` заменён на `uint64_t saved_state_id`; `brd_doc_mark_saved` штампует id и seal'ит историю, новый `brd_doc_mark_loaded` ставит baseline pathful-загрузки без seal. `brd_edit_dirty` после save/load сравнивает state id (undo к сохранённому/загруженному снова clean), untitled и recovery остаются sticky по `saved_once || content_version > 0`. Тесты: ids/coalescing/новая ветка, seal (type→save→type→undo=clean), load-baseline; `testDirty` переписан под новое правило.

**macOS.** `MacSession` зовёт `mark_loaded` на pathful-init; `diskPending` через `MacDiskPolicy.diskPending` (`baseline ok && lastNotice != baseline`), Save в `validateMenuItem` по `saveEnabled(dirty:pending:)`; self-heal `lastDiskNotice` при возврате диска к baseline; `.inaccessible` в `saveChecked` бросает `MacSaveConflict.unverified` (Cancel/Save Over); Save As/install снимают pending. Статус-бар — шестая часть «changed on disk»/«file deleted»/«disk unreadable» в systemOrange, refresh после notice/save/install. `test_session_mac`: pending/saveEnabled/save-clears и load→edit→undo=clean.

**TTY.** `mark_loaded` в `tty_session_open_file`; `test_tty_app`: load→edit→undo=clean и save→edit→undo→Ctrl+Q без промпта (кода сверх mark_loaded не менялось).

**Гейты.** mac Debug: 58/58, DebugAsan: 48/48. Windows-часть (снимок stat вместо `notified_changed`, removed-ветвь в `doc_save`, индикатор статус-бара, `mark_loaded` в `win_session_install_file`) не реализована: нужна Windows-машина и `gate.bat` — следующий шаг.

## 2026-11-30 — живая приёмка smart dirty (mac)

**P1.** `open` файла → ввод → `⌘Z` без Save: File → Save снова disabled (меню валидируется лениво, состояние читал после открытия меню), `⌘Q` вышел без промпта. Точка в заголовке через AX не экспонируется; косвенный признак — доступность Save и отсутствие промпта.

**Save / undo / redo.** edit → `⌘S`: Save disabled, файл на диске получил `X`; ввод сразу после Save → `⌘Z`: Save disabled; `⇧⌘Z`: enabled; undo ниже сохранения (`⌘Z` дважды): enabled; redo назад: disabled. Этот же прогон проверил seal: соседний ввод после Save не слился с сохранённой записью и undo вернул ровно сохранённое состояние.

**pending changed.** dirty-буфер («Zabc»), внешний `printf >> pending.txt`, активация (`open -a Telegram`, затем `open -b com.bred4.app`): alert «The file has changed on disk» → Keep Changes. Статус-бар: `changed on disk`; после `⌘Z` буфер чистый, но File → Save включён. `⌘S` → конфликт changed (Cancel / Reload from Disk / Save Over); Reload from Disk перечитал внешнюю версию (`abc`, пустая строка, `EXT`), pending снят, Save disabled.

**pending removed.** dirty-буфер, `rm deleted.txt`, активация: alert «The file was deleted on disk… Use Save»; OK → `⌘Z`: статус `file deleted`, Save включён на чистом буфере; `⌘S` → removed-конфликт; Save Over пересоздал файл с `abc`.

**Завершение.** Все экземпляры закрыты `⌘Q` без промпта; unified log `com.bred4.app`: `flo exit: 0 live blocks, 0 bytes` для каждой сессии (в reload-пути две строки — закрытие старого pool и финальный выход).

**Не проверено.** `.inaccessible` (нужно менять права каталога) и визуальная точка заголовка; остальные пункты §7 плана пройдены. CUA: координатные клики и модификаторные аккорды — со `strategy: "event"`; активация окна для disk-check — штатным `open -a`.

## 2026-11-30 — разбор docs/mac_end_session.md

**Что полезно.** Причина завершения доступна в `applicationShouldTerminate` из current Apple Event (`kAEQuitReason`), поэтому backlog уточнён: session end определяется по атрибуту, а не по `NSWorkspace`-уведомлениям; `NSWorkspaceWillPowerOffNotification`/`SessionDidResignActive` остаются страховочными триггерами снимка (power-off отменить нельзя, fast user switching процесс не завершает). Подтверждён и текущий баг: `applicationShouldTerminate` показывает модальный dirty-пrompt и на logout, то есть может отменить завершение сессии. Снимок recovery должен лежать заранее: `applicationWillTerminate` не гарантирован.

**Что не берём.** `NSTerminateLater` — запись синхронная; NSDocument/autosave/Versions — не наша модель (молчаливые записи в файл пользователя); «обычный Cmd+Q без диалога» — у нас notepad-модель с явным Save; Sudden/Automatic Termination — в `Info.plist` не объявлены, добавлять только вместе с dirty-счётчиком.

**Правки к документу.** По SDK `kAEQuitReason` принимает `kAEReallyLogOut`/`kAEShutDown`/`kAERestart`/`kAEQuitAll`; `kAEShowRestartDialog`/`kAEShowShutdownDialog` — события к loginwindow, не причины quit. `kAEQuitAll` стоит сверить на практике. Backlog в `docs/PLAN.md` переписан под это; реализация не начиналась.

## 2026-11-30 — план mac end session + recovery

**Что запланировано.** `docs/notes/plan_mac_end_session_2026-11-30.md`: mac-only контейнер вокруг `brd_doc_snapshot` (UTF-8 path, encoding/BOM/EOL, disk baseline, view persist), каталог `Application Support/Bred4/Recovery` с override `BRED4_RECOVERY_DIR`, per-process `rec-<pid>-<unix>.brd`, atomic write, debounce 3 с + resign-active/power-off, стартовый Restore/Discard. Session end — по `kAEQuitReason` (Swift API проверен `swiftc -typecheck`), без диалога, `NSTerminateNow`; обычный `⌘Q` — прежний prompt. Win32 и core не меняются.

**Ключевые ограничения.** Заголовок снимка не stat’ит путь (fs policy): конфликт с диском всплывает при первом Save. v1 — только старт, File→Open recovery — follow-up. Порог автоснимка 16 MiB / forced 64 MiB; сбой записи на session end не блокирует выход. В плане §12 — шесть решений на подтверждение; реализация не начиналась.

## 2026-11-30 — план работ mac end session

**Решения.** §12 принят по рекомендациям: restore — `openWithRecovery` с win-паритетом для CLI/Open/Recent (no-arg — Restore/Discard), автоснимок 16 MiB / forced 64 MiB, сбой записи на session end не блокирует выход, `kAEQuitAll` пока не session end, битый снимок — `.bad`, debounce 3 с.

**План работ.** В `docs/notes/plan_mac_end_session_2026-11-30.md` добавлен §13: M1 `RecoveryStore` + `QuitPolicy` (headless, контейнер/классификатор) → M2 `MacSession` recovered + dirty → M3 lifecycle (debounce, resign/power-off, удаление на save/reload/Don’t Save) → M4 `openWithRecovery` и стартовый restore → M5 `applicationShouldTerminate` по `kAEQuitReason` → M6 документы и гейты. У каждого milestone — файлы, тесты и критерий «готово»; win32 и core вне scope. Реализация не начиналась.

## 2026-11-30 — mac recovery и неблокирующий end session (реализация)

**M1/M2.** `RecoveryStore.swift` — mac-контейнер `MCR4` v1 вокруг `brd_doc_snapshot` (UTF-8 path только абсолютный, encoding/BOM/EOL, `MacFileStat`-baseline, `BrdViewPersist`), каталог `Application Support/Bred4/Recovery` + `BRED4_RECOVERY_DIR`, atomic mkstemp+fsync+rename, `.bad` для битых/чужих, newest по времени заголовка, сравнение пути строкой (case-insensitive + предкомпозиция), `.rec-tmp.*` старше суток подметаются, каталог нормализуется `realpath` (/var→/private/var). `QuitPolicy.swift` (`kAEQuitReason` через current Apple Event, `rlgo`/`shut`/`rest` = session end, `quia` пока нет, env-шов `BRED4_QUIT_REASON`), `RestorePolicy.swift` (чистая матрица решений). `MacSession(recovered:)` — sticky dirty через `brd_edit_dirty(doc, true)`, `has_saved=false`, `recoveryURL`/`recoveryView`, метаданные из заголовка, `brd_cells_max_prime`. `brd_snapshot.h` добавлен в bridging; CMake — оба списка + `test_recovery_mac` (fast;core).

**M3–M5.** AppController: debounce 3 с из `paneNoteEdited`, немедленный flush на resign-active/power-off/session-did-resign-active, пороги 16/64 MiB по `brd_doc_text_bytes`; save/reload/Don’t Save удаляют снимок, `install`/`closeSession` — нет (session end должен оставить); флаг `recoveryWriteInProgress`. Startup/Open/Recent — `openWithRecovery`: stat только запрошенного пути (класс 2), совпал baseline → Restore/Discard, разошёлся/нет файла → Restore Buffer/Open from Disk/Cancel; no-arg — Restore/Discard по метаданным; битый кандидат — `.bad` + откат на диск. `applicationShouldTerminate` по `kAEQuitReason`: session end → синхронный flush, `closeConfirmed=true`, `NSTerminateNow`; обычный `⌘Q` — прежний prompt. `saveChecked` теперь ловит baseline `missing` + вернувшийся файл как `changed`.

**Аудит-правки к плану.** `install` не удаляет снимок (иначе стирался бы только что восстановленный); загрузка/диалог recovery идут до dirty-промпта, кандидат удаляется после подтверждения (иначе «Don’t Save» + отмена оставляли `closeConfirmed` взведённым); неудачный reload снимает `closeConfirmed` и заново пишет снимок; стартовый Restore/Discard — осознанное отличие от win (тот восстанавливает молча с тостом).

**Гейты.** Debug 59/59 (+ strict perf), DebugAsan 48/48; `fs_policy_mac` и `test_hermetic` зелёные. Живая приёмка (обычный `⌘Q`, `kill -9` → Restore, `BRED4_QUIT_REASON=rlgo`, реальный logout) не проводилась — нужен запуск GUI с разрешения автора.

## 2026-11-30 — живая приёмка mac recovery/end session

**Пройдено.** Обычный `⌘Q` с dirty → прежний Save/Cancel/Don’t Save, Cancel оставляет окно. Правка → снимок через debounce 3 с (контейнер `MCR4`, путь `/tmp/...` в заголовке). Правка + уход в Finder → снимок перезаписан < 1 с (resign-active flush). `kill -9` → relaunch с путём → prompt «Unsaved changes were recovered.» → Restore → dirty → Save через меню → файл записан, снимок исчез. `BRED4_QUIT_REASON=rlgo` + Quit (меню) → без prompt, `quit reason: logout session-ending=true`, `flo exit: 0 live blocks`, снимок остался, файл на диске не тронут. No-arg + Discard → снимок удалён, Untitled. Файл изменён на диске → win-текст «The file has changed on disk since the unsaved changes were captured.» с Restore Buffer/Open from Disk/Cancel; Open from Disk → снимок удалён, чистая дисковая копия (Save disabled); Restore Buffer → dirty, первый Save → штатный changed-конфликт (Cancel/Reload from Disk/Save Over).

**Ограничения приёмки.** Кнопки NSAlert через System Events не нажимаются: у них пустые `name/title/description`, `click button N` и `perform action "AXPress"` не срабатывают — Don’t Save/Save Over остались непроверенными вживую (save-ветка `overwrite: true` покрыта `test_session_mac`, удаление снимка после успешного save проверено на matched-restore). `⌘Q`/`⌘S` через `keystroke` зависят от раскладки (в русской не доходят), меню через AX работает. Запуск `Contents/MacOS/bred4` напрямую из Bash-инструмента дал **лишний инстанс через LaunchServices** без env/args (реальный home); он перехватил keystroke и написал снимок в реальный Recovery — инстанс снят по PID, его `rec-28944-*.brd` удалён. Для GUI-приёмки использовать `open -n --env KEY=V build/bred4.app --args <file>` — один инстанс и env доходит. Реальный logout и `kAEQuitAll` — не проверялись (за автором).

## 2026-11-30 — чек-лист ручной приёмки end session

**Файл.** `docs/notes/checklist_mac_end_session_2026-11-30.md`: изолированный запуск через `open -n --env` (CFFIXED_USER_HOME + BRED4_RECOVERY_DIR), шов `BRED4_QUIT_REASON=rlgo`, реальные logout/shutdown/restart, Dock Quit/`⌘Q`/`⌘W`, fast user switching, `kAEQuitAll`, недоступные AX ветки (Save Over/Don’t Save), жизненный цикл снимка и уборка. В план добавлена ссылка.
## 2026-12-03 — аудит mac-плана печати по коду (второй проход)

**Что сделано.** `git pull` до `0049703` (win GUI-печать M8.5). Изучен
win-слайс: core `brd_print` (клон в приватном пуле, wrap, пагинация, трим
пустых хвостов), D2D painter `win_d2d_print` (command list на страницу,
footer, mono/color, спаны из core), WinRT frontend `win_print` (flyout-
preview, PrintTask, тумблеры B&W/page numbers, A4, ranges, snapshot,
threading/teardown), headless CLI `--print/--printer/--out/--pages/...`;
пост-аудиты 1–15b, гейты 03.12: Debug/Release/Asan 59/59 + perf. Осталось:
GUI-приёмка автора, чек-лист диапазонов, физический принтер. Проведён
повторный аудит `docs/notes/plan_print_mac_2026-12-03.md` (ред. 2) —
`docs/notes/audit_plan_print_mac_2026-12-03_2.md`. Метод: сверка с кодом
mac/core/win, заголовками SDK, `swiftc -typecheck` и три локальные пробы
(headless `NSPrintOperation` → PDF с NSApplication и без, page range,
scaling, PDFKit; C-проба на `libbred4_core.a` про версию клона и lex-state
дальней страницы). CLI/tty-печать — backlog, в аудит не входили.

**Критичные находки (воспроизведены).** 1) Геометрия: AppKit кладёт
`rectForPage` в imageable по верхнему левому углу и клипует; полоса
размером с бумагу плюс рисование от `img.minX` даёт двойное смещение и
обрезку. Проба: paper 595×842, imageable (18,41,559,783); view 595×842 →
CTM tx=18, ty=−18; view 559×783 → tx=18, ty=41. План должен считать
геометрию/view в imageable-локальных координатах, `originX=0`,
`frame=imgW×imgH·N`, `rectForPage=(0,(n−1)·imgH,imgW,imgH)`. 2)
`NSPrintPanel` ретенсит printInfo, а фабрика `NSPrintOperation(view:
printInfo:)` копирует (`op.printInfo === info` = false); view обязан
читать `operation.printInfo`/`NSPrintOperation.current?.printInfo`, первый
layout и relayout — из него, а не из копии shared. 3) Версия снапшота:
`brd_print_layout_create` берёт версию источника, клон из
`brd_doc_from_snapshot`/`brd_doc_from_file` — calloc с `content_version=0`;
C-проба: live=1, layout1=1, layout2=0. Win `build_and_publish` сравнивает
версию layout'а со `snapshot_version`, поэтому на документе, правленном до
печати, relayout из клона (смена бумаги) отвергается — латентный win-баг;
нужен core-фикс: выставлять `clone->content_version = doc->content_version`
до lex attach, плюс тест, и/или отдельный `snapshotVersion` в платформе.
4) В сигнатуре `CoreTextGrid.drawClusters` плана нет row-base: у
`win_edit_glyphs_build` `first_cell` абсолютный, печать с `cell_col =
row.start_cell` без вычитания `row.start_cell` уведёт продолженные
wrap-строки за лист; нужен параметр `cellBase` (screen — `row.cellBase`,
print — `row.start_cell`), а `compCellOffset` — только GB11; `byte_off`
кластеров относителен срезу, для спанов добавлять `row.start_byte`. 5)
Цвет многострочных конструкций на дальней странице: `lexb_ensure_state`
при прыжке > 2048 строк (`BRD_LEX_STATE_SCAN_MAX`) сбрасывает state;
`brd_print_page_spans` не прогревает клон. C-проба: 3000 строк C, `/*` в
строке 0, страница 250 первой → 0 comment-спанов; страница 1 → 10; 250
повторно → 0. Нужно решение: прогрев `brd_lex_scan_to` до страницы
(замерить), отдельный API состояния или принять plain на дальней странице
(тогда тест фиксирует ограничение); тест — дальняя страница первой.

**Серьёзное.** e2e-PDF headless без `NSApplication.shared` работает (PDF +
PDFKit извлёк `Hello мир 你好 🚀` из прямых `CTFontDrawGlyphs`), поэтому
`test_hermetic` не надо ломать: тест не должен звать NSApplication/NSApp и
обязан строить `NSPrintInfo` явно (с NSApp margins по умолчанию 72/90, без
него 0; imageable на машине 18/41). Swift-имена для M3: `NSPrintInfo.
AttributeKey.jobSavingURL`, `.firstPage/.lastPage`,
`NSPrintPanel.AccessorySummaryKey.itemName/.itemDescription`,
`localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]]`
(старые `NSPrintJobSavingURL`/`NSPrintFirstPage`/`NSPrintPanelAccessory*` в
Swift удалены). Page range: проба firstPage=lastPage=2 — draw только
страницы 2, PDF 1 лист, а `op.pageRange` остался `{1,2}` (полный диапазон);
выбор лежит в printInfo first/last, `pageRange` readonly — §3.4 плана
поправить. Спаны страницы не кэшируются — `brd_print_page_spans` на каждый
draw; кэш по `(layout,page)`. `scalingFactor=2` в пробе не изменил CTM
(для custom rectForPage, похоже, инертен) — проверить панелью, вероятно
убрать `.showsScaling`. Footer: win держит зазор 8 DIP **под** текстом,
план ставит текст вплотную к низу (зазор сверху) — для паритета
`baseline = minY + footerGap + descent`. `imageablePageBounds` может
выходить за бумагу — пересекать с paperSize. Первый layout из
`operation.printInfo`, высота frame обновляется при смене N; порядок
страниц в превью — M0. Противоречия плана: `NSPrintInfo.shared` «не
мутировать» vs запись дефолтов после успеха; A4-default vs системный
дефолт; binary в §3.7 (условие `brd_doc_has_text` его не исключает);
таблица файлов §4 устарела (M1 сделан). Жизненный цикл: у mac нет
win-хука `win_print_session_abort`; sheet обычно блокирует File/Open, но
⌘Q/Close/Reload/watcher надо закрыть в M4 (layout независим, `doc` не
читать).

**Проверено в порядке.** M1: `brd_print_spans` в core, win-исходников нет,
call sites/тесты/трим `TrailingEmpty*`; core API плана на месте; mac
инфраструктура (`bred4_glyphs`, bridging, `posix_vmem`, offscreen
`test_render_mac`, `BRED4_MAC_TEST_SOURCES`) соответствует §2; `EditView`
даёт painter'у y-up после flip; `GridMetrics.make(size:scale:)` меряет
`size·scale` с округлением asc/desc вверх. SDK: preview-опция `1<<17` и
комментарий «more messages … draw the preview»; `paperSize` учитывает
orientation; `imageablePageBounds` — imageable от нижнего левого угла
ориентированной страницы; `pageRange` readonly, `currentPage` 1-based.

**Итог.** План сильный, но GO только после правок §3.2–§3.4 (imageable-
локальная геометрия, printInfo операции, `cellBase`, footer gap, scaling,
page range), §3.5/§9 (версия снапшота, дальний lex-state, shared/A4/persist,
binary, таблица файлов) и расширенного M0. Core-дефекты версии и lex-state
касаются и win — закрыть до mac M3 и проверить `test_print_win32`/ручной
пробой «правка до печати → смена бумаги» и «прыжок на дальнюю страницу с
блочным комментарием».
## 2026-12-03 — план M0-пробы печати mac (пустое окно + foo4/wrap)

**Место пробы.** Решено не использовать `temp/` (чистится): проба живёт в
`~/bred4-probes/print-mac/` — вне репозитория, переживает `git clean` и
пересборку; `app/` (Swift + Info.plist + build.sh), `out/runs/<ts>/`
(JSONL/PDF/notes), `README.md`. Ассеты не копируются: `assets/render/
foo4.txt` и `assets/acceptance/print_wrap_pages.txt` читаются read-only по
абсолютным путям из репозитория. Ссылка в `plan_print_mac_2026-12-03.md`
§M0 обновлена.

**План.** `docs/notes/plan_print_probe_mac_2026-12-03.md`: пустое
`ProbeWindow` (без редактора) + `ProbePrintView` (paper vs imageable
посадка), operation.printInfo как источник геометрии, layout из
`brd_print` с LRU(3), accessory B&W/Page numbers через
`NSPrintPanelAccessorizing`, JSONL-лог событий/CTM/printInfo. Сценарии:
S1 headless paper/imageable (foo4), S2 wrap-страницы (print_wrap_pages,
маркеры A/B, footer), S3 preview, S4 смена бумаги/ориентации, S5 scale,
S6 диапазоны, S7 тумблеры, S8 cancel/PDF/повтор, S9 жизненный цикл и
Replace Source, S10 перф/LRU/дальняя страница/lex-state, S11 PDF-корпус
(grid painter), S12 края. Критерии GO/NO-GO: preview вызывает пагинацию;
смена paper/orientation перезапрашивает knowsPageRange/rectForPage;
printInfo операции; imageable-посадка; диапазоны/footer; accessory KVO;
lifecycle; перф. Fallback при провале 1–3 — панель отдельно → снять
printInfo → layout → операция без панели. PDF-only, без реального
принтера; GUI-сценарии — в сессии автора, headless не требует
NSApplication.
## 2026-12-03 — M0-проба печати mac: каркас и первый прогон

**Каркас.** `~/bred4-probes/print-mac/` (вне git): `app/` — Swift-проба
(`ProbeCore/Painter/PrintView/App`), `build.sh` (core → `libbred4_core.a`,
`posix_vmem.c`, `win_edit_glyphs.c`, Swift + `Probe.app`), `out/runs/` —
JSONL/PDF/PNG. Пустое `ProbeWindow` + `ProbePrintView` с режимами
`imageable`/`paper`, layout из `brd_print` с LRU(3), accessory
B&W/Page numbers, логи CTM/printInfo/событий.

**Первый прогон.** `foo4` imageable: 1 стр., columns 71/rows 49, CTM
`(18,41)`, текст в imageable; paper: CTM `(18,−18)`, контент сдвинут.
`print_wrap_pages`: 5 стр., маркеры A/B, footer `N / 5`; диапазон 2–2 —
draw только стр. 2, PDF 1 лист, footer `2 / 5`, `pageRange` остаётся
`{1,5}`. Landscape: paper 842×595, imageable `(18,18,783,559)`.
Wrap×20: 101 стр., layout 35.8 мс, полный PDF 2.57 с; LRU A4↔Letter:
build 63.5 мс, возврат A4 — 0.09 мс (hit). PDFKit извлекает
Cyrillic/CJK/emoji, wrap-маркеры, footer. Панель `--panel --auto-print`:
preview есть, `knowsPageRange` ×2, повторные `rectForPage`/`draw`, всё
main; `op.printInfo === info` false (фабрика копирует).

**Находки реализации.** (1) `CTFontDrawGlyphs` после `CTLineDraw`
уезжает к правому краю — нужен `ctx.textMatrix = .identity`/
`textPosition = .zero` (или не смешивать line/glyph draw); (2) в `draw`
нельзя вычитать `(page−1)·pageH`: AppKit уже транслирует страницу, надо
прибавлять — иначе страницы 2+ пустые; (3) `jobDisposition`/`jobSavingURL`
ставить на `op.printInfo`, иначе `run()` false и PDF нет; (4) парсер
`--key=value`; (5) `--auto-close` при панели блокируется sheet (окно не
закрывается), `NSPrintOperation.cancel()` отсутствует; (6) программная
смена `op.printInfo.paperSize` не вызывает новый `knowsPageRange`/preview —
смену бумаги/ориентации проверять вручную через UI.

**Core.** `--core-checks` воспроизводит оба дефекта: live=1, layout1=1,
layout2=0; дальняя стр. 250 первой — 0 comment-спанов, стр. 1 — 10,
повторно — 0. После core-фиксов перезапустить.

**Документы.** `docs/notes/print_probe_mac_2026-12-03.md` (результаты),
`plan_print_probe_mac_2026-12-03.md` (план), `audit_plan_print_probe_mac_2026-12-03.md`
(аудит), ссылки в `plan_print_mac_2026-12-03.md`. Осталось ручное
S4–S9/S11: paper/orientation в панели, scale, диапазоны, accessory,
Cancel/PDF/повтор, закрытие/⌘Q; по S4 — решение fallback, если
перезапроса нет.
## 2026-12-03 — M0-проба печати mac: ручные сценарии через CUA

**Панель и preview.** `Probe.app` с `--panel --auto-print`: preview
показывает страницы, `knowsPageRange` вызывается до draw, всё main;
`op.printInfo === info` false. Accessory B&W/Page numbers переключаются,
состояние переживает переоткрытие панели, preview перерисовывается.

**Диапазон/PDF.** В панели выставлены Range 2–2 на `print_wrap_pages`:
`draw` только страницы 2, PDF из панели — 1 лист, footer `2 / 5` (Page
numbers on), `panel.done success=true`; `printInfo` first/last=2/2, а
`op.pageRange` остаётся `{1,5}`. PDF-кнопка открывает Save panel напрямую.
Cancel: `panel.done success=false`, окно живёт, повторный Print… работает.

**Ограничения машины.** `No Printer Selected` → кнопка Print disabled,
Paper Handling `Destination Paper Size` disabled, orientation/scale
controls отсутствуют; S4 (paper/orientation) и S5 (scale) на этой машине
не проверить — нужен настроенный принтер. Программная смена
`op.printInfo.paperSize` preview не обновляет.

**Selection.** `printPanel.options.remove(.showsPrintSelection)` в пробе
не скрыл радио Selection: оно кликабельно, на 1-страничном документе
выбор Selection напечатал полную страницу. Строка плана §3.4 требует
пересмотра; в план добавлено предупреждение.

**Lifecycle.** `performClose` при открытой панели игнорируется sheet;
⌘W/⌘Q через CUA не доставились (фокус), поэтому закрытие/quit остаётся
ручным сценарием. `NSPrintOperation.cancel()` отсутствует — отмена только
кнопкой панели.

**Документы.** Обновлены `docs/notes/print_probe_mac_2026-12-03.md`
(CUA-раздел, статус), `audit_plan_print_probe_mac_2026-12-03.md`
(CUA-находки), `plan_print_mac_2026-12-03.md` (§3.4: Selection/scale/
pageRange). Осталось: S4/S5 на машине с принтером, ручное закрытие/⌘Q,
решение по Selection и fallback по результатам S4.
## 2026-12-03 — Bonjour-принтер для пробы печати: без sudo не подхватывается

**Что пробовали.** Встроенный `/usr/bin/ippeveprinter -p 8631 -F
application/pdf ... "Bred4 PDF Test"` (без sudo): запускается, анонсирует
`ipp://mac-mini-gladiators.local.:8631/ipp/print`. Панель печати пробы
(`Probe.app --panel --auto-print`) по-прежнему показывает `No Printer
Selected`; popup содержит только `No Printer Selected`, `Add Printer…`,
`Printers & Scanners Settings…`. Неавторизованный Bonjour-принтер в
список печати не попадает.

**Вывод.** Аналог «MS Print to PDF» на этой машине требует либо очереди
`lpadmin` на `ipp://127.0.0.1:8631/ipp/print` (нужен sudo/админ), либо
добавления через System Settings → Printers & Scanners (тоже админ), либо
стороннего CUPS-PDF/PDFwriter. Выбранный автором вариант «только
Bonjour, без sudo» для S4/S5 (paper/orientation/scale) не работает;
S4/S5 остаются непроверенными.

**Состояние.** Процесс ippeveprinter и Probe.app остановлены по PID,
очередь не добавлялась, spool-каталог пуст. Результат внесён в
`print_probe_mac_2026-12-03.md` и `audit_plan_print_probe_mac_2026-12-03.md`.
## 2026-12-03 — Dummy PDF Printer: Page Setup, N-up и crash подписи

**Принтер.** `Dummy_PDF_Printer` установлен автором, `lpstat` видит его
default. В панели пробы он появился в Printer popup и выбран по
умолчанию, `Print` enabled; imageable сменился на
`(16.84,16.84,561.32,808.32)`, появились `Print in Color` и Printer
Options. N-up 2: preview переключился на `Sheet 1 of 3`, AppKit зовёт
`rectForPage/draw` страниц 1–5 без нового `knowsPageRange`; stripe-модель
выдерживает N-up.

**Page Setup — реальный контрол paper/orientation/scale.** В print panel
этих контролов нет (`Destination Paper Size` disabled, orientation/scale
отсутствуют). `NSPageLayout` на общем `NSPrintInfo` даёт Paper Size
(A4/Letter/Legal/…), Orientation и Scaling; margins 0/centering false/
pagination clip сохраняются. После Letter landscape 150 % print panel
дал 6 страниц (было 5), CTM `0.6667` (AppKit применил 1/1.5), PDF —
6 листов 792×612, footer `6 / 6`. План §1/§9.2 исправлен: Page Setup
добавляется, без него paper/orientation/scale недоступны; scaling
применяется к CTM, пагинация не меняется (контент может обрезаться —
осознанно).

**Crash.** Диалог «Probe quit unexpectedly» — `SIGKILL (Code Signature
Invalid)` (`Taskgated Invalid Signature`) после копирования пересобранного
бинарника в `.app` без повторной ad-hoc подписи; это не падение
print-кода.
В `build.sh` добавлен `codesign --force --deep --sign -`; после подписи
`--core-checks` и Page Setup/Print проходят. Три отчёта
`Probe-2026-12-03-1453/1454*.ips` — все про подпись.

**Документы.** Обновлены `print_probe_mac_2026-12-03.md`,
`audit_plan_print_probe_mac_2026-12-03.md`, `plan_print_mac_2026-12-03.md`
(Page Setup в §1/§3.7/§9.2, M0/чек-лист). Selection-опция
`options.remove(.showsPrintSelection)` по-прежнему не скрывает радио;
плановое решение остаётся за автором.
## 2026-12-03 — JSON, B&W vs Print in Color, Scale to Fit / Destination Paper

**JSON.** В пробу добавлено `attachLexer` по расширению файла
(`brd_lang_from_path` + `brd_lex_attach_ex`). `valid.json`: 14 спанов,
preview/PDF цветные — syntax-путь печати работает.

**B&W vs system Print in Color.** System `Print in Color = off` не меняет
preview и PDF (`json-systemoff.pdf` остался цветным). Наш
`Black and white` даёт серый preview и чёрный PDF (`json-bw.pdf`).
Это разные уровни: system — драйверная ColorMode, наша — контентная
(syntax off + pure black). **Не дубль**; можно переименовать нашу в
«Black & white text», чтобы не путать с system.

**Scale to Fit → Destination Paper Size.** Включение `Scale to fit`
разрешает Destination Paper Size; B5 даёт PDF **499×709** при том же
page count 1, CTM `0.7815`. Это масштабирование **вывода** под
destination, а не source paper: layout/пагинация не меняются. Source
paper/orientation/scale — по-прежнему Page Setup (Letter landscape 150 %
даёт 6 страниц, PDF 792×612). Оба контрола разные.

**Crash.** «Probe quit unexpectedly» — `SIGKILL (Code Signature Invalid)`
после пересборки .app без ad-hoc подписи; в `build.sh` уже добавлен
`codesign --force --deep --sign -`. После подписи прогоны идут.

**Документы.** Обновлены `print_probe_mac_2026-12-03.md`,
`audit_plan_print_probe_mac_2026-12-03.md`, `plan_print_mac_2026-12-03.md`
(B&W не дубль, Page Setup vs Destination Paper Size).
## 2026-12-03 — ответ на сторонний аудит пробы печати

**Q7 (блокер) — исправлено в core.** `brd_print_layout_create` теперь
выставляет `clone->content_version = doc->content_version` до lex/wrap;
регресс `test_brd_print/RelayoutKeepsSourceVersion`, `test_brd_print`
21/21. `--core-checks`: live=1, layout1=1, layout2=1 (было 1/1/0).
В win это снимает ложный mismatch при relayout грязного документа.
Попутно `sprintf_s` в `test_brd_print` заменён на `snprintf` (mac clang
не имеет MSVC-функции).

**Проба.** F2: `scalingFactor` убран из ключа layout (на геометрию не
влияет, лишний relayout/сброс span-кэша). F3: страница в `draw`
берётся из `NSPrintOperation.currentPage`, fallback midY dirtyRect.
F5: один источник стиля — `pageSpans(page:mono:)`, `session.style`
удалён. F7: `ProbeLog` проверяет `isValidJSONObject` перед записью.
Q1: accessory переименован в «Print syntax colors» (checked = цвет,
`monochrome` инвертирован). F1: `normalizePrintInfo` на printInfo
операции (margins 0, centering false, pagination clip) в panel и
headless. Q3: лог `panel.options.contains(.showsPrintSelection)`.

**Открыто.** Q4 (матрица scale×N-up×range), Q5 (PDF-текст под Scale to
Fit), Q6 (lex-state дальней страницы — нужен checkpoints/прогрев),
Q9 (lifecycle `.terminateLater`), Q10 (реальный принтер), F4
(группировка run/спанов), F6 (слои сборки: win_edit_glyphs/posix_vmem).
Q2/Q8/Q11 аудит подтвердил.

**Артефакты.** `AUDIT.md` обновлён статусом; zip пробы пересобран
(`~/bred4-probes/bred4-print-probe-audit-2026-12-03.zip`), без `._*`/
`__MACOSX`.
## 2026-12-03 — handoff mac-печати после M0-пробы

**Вердикт.** M0-проба признана достаточной: preview/пагинация,
imageable-геометрия, `NSPrintInfo` операции, диапазоны/footer, N-up,
Page Setup (source paper/orientation/scale), B&W vs system Color и JSON
проверены. Остальное — реализация/приёмка; GO на M2/M3 с правками из
`audit_plan_print_mac_2026-12-03_2.md`.

**Сделано.** Handoff `docs/notes/handoff_print_probe_mac_2026-12-03.md`:
статус, доказанные факты, обязательные правки M2/M3 (imageable-локальная
геометрия, `NSPrintInfo` операции + normalize, `CoreTextGrid` cellBase/
textMatrix, Page Setup, версия снапшота, far-page lex, selection,
scaling, footer), открытые Q4/Q5/Q6/Q9/Q10/F4/F6, порядок M2→M6 и
win-проверка после core-фикса.

**Контекст.** Проба — `~/bred4-probes/print-mac/` (вне git; zip больше не
обновляется по решению автора). Core-фикс Q7 — в `src/core/brd_print.c` +
`test_brd_print/RelayoutKeepsSourceVersion` (21/21). Отчёт/аудит/proba
лежат в `docs/notes/`; ссылки в плане §M0.

## 2026-12-03 — mac-печать M2: CoreTextGrid, PrintPainter, far-page lex

**План.** `plan_print_mac_2026-12-03.md` переведён в ред. 3 по итогам
M0-пробы: §3.2–§3.5 переписаны на imageable-локальную геометрию
(`origin 0,0`, frame/`rectForPage` = `imgW×imgH·N`, footer 6 pt),
`NSPrintInfo` операции — единственный источник геометрии, Page Setup,
`pageRange` readonly, `CoreTextGrid` с `cellBase`/`compCellOffset` и
сбросом `textMatrix`; Q6 решён в пользу прогрева lex-state.

**M2 (сделано).** Core `brd_print_page_spans` прогревает tier-A scan
клона до последней строки страницы (`brd_lex_scan_to` чанками 64 КиБ,
O(prefix) один раз на снапшот); тест `FarPageFirstSeesBlockComment`
(страница 250 первой) и `test_brd_print` 22/22. `CoreTextGrid` выделен
из `RowPainter` (экран делегирует, `test_render_mac` без изменений);
`PrintGeometry` (единицы s=4, пересечение imageable с бумагой, safe-
конверсия, degenerate fallback); `PrintPainter` (layout-строки через
`win_edit_glyphs_build`, спаны по абсолютному `row.start_byte+byteOff`,
footer `N / M`, mono pure black); production `mac_vmem.{h,c}` (app и
smoke), `posix_vmem` остался тестам; `test_print_mac` — геометрия,
пагинация, пиксели footer/ink, continuation-row, mono/color, far-page,
версия снапшота.

**Гейт.** `./build.sh Debug`; `ctest -LE perf` 61/61; strict perf
зелёный; `test_hermetic` чист (тест без `NSApplication`).

**Дальше.** M3: `PrintView`/`PrintController` (operation-first,
async sheet, RAII, `abort()`), Page Setup, accessory, SettingsStore,
e2e PDF без `NSApplication`; затем M4–M6 и win-прогон
`test_print_win32`/`gate.bat` после core-фикса.

## 2026-12-03 — mac-печать M3: frontend, Page Setup, e2e PDF

**План и аудит.** `plan_print_mac_m3_2026-12-03.md` +
`audit_plan_print_mac_m3_2026-12-03.md`: проверены AppKit/PDFKit-имена
typecheck-пробой (knowsPageRange/rectForPage, NSPrintInfo margins/
pagination/job keys, `NSPrintOperation.current?.printInfo`, printPanel,
`NSPageLayout.runModal -> Int`, accessory protocol). Критичные правки:
`PrintJob.sourceDoc` optional и nil после первого клона; view создаётся
до операции, `fallbackInfo` заменяется на `operation.printInfo`; abort
только флаг/лог, teardown в didRun; draw циклом по всем полосам
dirtyRect; кэш метрик; accessory closure weak.

**Реализовано.** `PrintJob` (base-клон + LRU(2), версия снапшота,
relayout из клона), `PrintView` (imageable-страйпы, frame `imgW×imgH·N`,
page 1 снизу), `PrintController` (operation-first, `operation.printInfo`,
async sheet, Page Setup на app-owned `NSPrintInfo`, normalize margins/
centering/.clip, abort-хук из install/closeSession), `PrintAccessoryController`
(B&W/Page numbers, KVO preview, persist сразу как win), меню
`Page Setup…` ⇧⌘P / `Print…` ⌘P с validate по `brd_doc_has_text` и
`!printActive`, `SettingsStore [print]` (`print_monochrome`,
`print_page_numbers`).

**Тесты.** `test_print_mac` расширен: LRU/версия Job, view-контракт
(диапазон/полосы/frame), settings roundtrip, e2e PDF без NSApplication
(Latin/Cyrillic/CJK + footer), диапазон 2–2 → один лист, footer `2 / 3`.
PDFKit вставляет пробел между CJK-кластерами (per-cluster draw) — тест
сравнивает без пробелов, ограничение записано (F4).

**Гейт.** `./build.sh Debug`, `ctest -LE perf` 61/61, strict perf
зелёный, `test_hermetic` чист. Живая приёмка панели/Page Setup — M6.

## 2026-12-03 — mac-печать M4: диапазоны, края, lifecycle

**План и аудит.** `plan_print_mac_m4_2026-12-03.md` +
`audit_plan_print_mac_m4_2026-12-03.md`. Headless-проба AppKit на
3 страницах: 1–3 → 3 листа; 2–2 → 1; 2–99 → 2,3; 4–2 (обратный) →
1,2,3 (диапазон игнорируется); 99–99 → `run() == false` + модальный
alert, draw/PDF нет; 0–0 → all. Свой кламп не нужен; 99–99 не
включается в автотест (alert виснет), 4–2 только на приёмке.

**Критичная правка.** `PrintController.abort()` больше не ставит
`aborting` (флаг залипал при отменённом ⌘Q и блокировал печать);
`applicationShouldTerminate` зовёт abort до dirty-диалога, teardown —
только didRun.

**Реализовано.** `PrintJob.onRelayout(key, ms)` + лог
`print: relayout`; тесты: 2–99 (2 листа, footer 2/3 и 3/3), landscape/
portrait (pageCount/columns меняются, base layout кэшируется),
relayout из снапшота после правки (старые байты + версия), binary/
control doc (escape-клетки рисуются), `destroy` дважды идемпотентен,
big doc 2000 строк: 38 страниц, layout 6.5 мс, last draw 8.3 мс
(baseline, без strict).

**Гейт.** `./build.sh Debug`; `ctest -LE perf` 61/61; strict perf
зелёный; `test_print_mac` все кейсы. Живые ⌘Q/Close/Reload/панель и
реальный принтер — M6 (нужно разрешение на запуск app).

## 2026-12-03 — mac-печать M5: гейты Debug/Asan

**Гейты.** Debug: `./build.sh Debug`, `ctest -LE perf` 61/61, strict perf
зелёный. Asan: `./build.sh DebugAsan`, `ctest --test-dir build/DebugAsan
-LE perf` 49/49 (Swift-таргетов в Asan нет, `test_print_mac` не входит).
Asan поймал `sprintf` под `-Werror` в `test_brd_print`
(`FarPageFirstSeesBlockComment`) — заменён `memcpy`; после фикса оба
гейта зелёные.

**Не запускалось.** Release/Release-тесты — только по явному указанию
автора; `leaks --atExit` — по желанию. Факты `memo/facts-macos.md`
обновлены (61/61, 49/49). Живая приёмка/реальный принтер — M6, нужно
разрешение на запуск app.

## 2026-12-03 — mac-печать M6: GUI-приёмка

**Запуск.** По разрешению автора `open -n build/bred4.app --args
assets/acceptance/print_wrap_pages.txt` (один инстанс, CUA).

**Панель.** File → Print… открывает системную панель: preview 10
страниц, footer `1 / 10`, Dummy_PDF_Printer, accessory `Black & white
text`/`Page numbers`, system `Print in Color`, Pages All/Range/
Selection. Page Setup… (`NSPageLayout`) показывает Format For/Paper
Size A4/Orientation/Scaling; выбран Landscape → preview и PDF
842×595. Page numbers off → PDF без footer (118 319 байт), page count
10 не меняется. Диапазон 2–2 из панели → PDF 1 лист, footer `2 / 10`.
PDF из панели проверены `pdfinfo`/`pdftotext`; временные PDF удалены из
`docs/`. Выход через Quit: `flo exit: 0 live blocks, 0 bytes`; лог
`print: start/done success=true`, relayout'ы 3–10 мс.

**Ловушка для тестов.** AppKit при диапазоне 99–99 показывает модальный
alert «No pages … selected» и `run() == false`; в автотест не включать
(виснет), поведение зафиксировано headless-пробой M4.

**Не покрыто.** Реальный принтер (ColorSwitch/media/hardware margins,
Q10), тёмная тема, Split, ⌘Q/Close/Reload при открытой панели,
Scaling 150 %. `docs/PLAN.md` M8.5 и `ARCHITECTURE §13` обновлены —
mac-слайс M2–M6 сделан.

## 2026-12-03 — M7: glyph-policy builder перенесён в core (F6)

**План/аудит.** `plan_glyphs_core_2026-12-03.md` +
`audit_plan_glyphs_core_2026-12-03.md`: файл — чистый C поверх
`brd_cluster`/`brd_sesc`/`brd_invis`, платформенных заголовков нет;
20 call sites, CMake-цели `bred4_glyphs`/`bred4_glyphs_test` не
переименовываются.

**Реализовано.** `git mv src/platform/win32/render/win_edit_glyphs.{h,c}
→ src/core/brd_glyphs.{h,c}`; `win_edit_glyphs_build` →
`brd_glyphs_build`; `BrdDisplayCluster` не менялся. Обновлены win-render/
win-painter/win_print tests, mac bridging/RowSource/PrintPainter,
`test_render_glyphs`/`test_render_mac`, CMake source path;
`ARCHITECTURE §13/§6` и долг F6 в mac-плане обновлены. Исторические
строки `test_edit_replay_data.c` и archive не тронуты.

**Гейт.** `./build.sh Debug` + `ctest -LE perf` 61/61 + strict perf;
`./build.sh DebugAsan` + `ctest -LE perf` 49/49; `test_render_glyphs`
5/5, `test_render_mac`, `test_print_mac` зелёные. Windows-гейт
(`test_render_glyphs`/`test_print_win32`/`test.bat fast`/`gate.bat`) —
на win-машине после мержа.

## 2026-12-03 — M8: Q4/Q5 matrix (N-up × scale × range, PDF text)

**План/аудит.** `plan_print_mac_m8_q4_q5_2026-12-03.md` +
`audit_plan_print_mac_m8_q4_q5_2026-12-03.md`: headless `run()`
игнорирует `pagesAcross/pagesDown/scalingFactor`, поэтому матрица
снята через GUI-панель на Dummy_PDF_Printer (10 страниц), по
разрешению автора.

**Q4.** N-up 2 All → `Sheet 1..5`, PDF 5 листов 842×595, footer
1/10…10/10 (PDFKit видит оба footer'а на листе). N-up 2 + range 2–3 →
1 лист, footer 2/10,3/10. Page Setup 150 % + range 2–2 → 1 лист A4,
footer 2/10; **PDF не изменился**: 100 % и 150 % дали одинаковые
`pdftotext -bbox` координаты слов, отличается только CreationDate;
N-up + 150 % совпал с N-up 100 %. Вывод: `scalingFactor` на этом
SDK/Dummy-пути в PDF не попадает (preview CTM меняется, M0);
записано как ограничение/кандидат на собственный scale.

**Q5 закрыт.** Scale to Fit → B5: PDF 10 листов 499×709, `pdftotext`
и PDFKit извлекают тело и footer; потеря тела из M0 не воспроизвелась,
F4-группировка для текста не нужна.

**Артефакты.** Отчёт `q4_q5_mac_2026-12-03.md`; PDF'ы после проверки
удалены; выход из app чистый (`flo exit: 0`). Кодовых изменений нет.

## 2026-12-03 — M9: F4 baseline полного PDF

**План/аудит.** `plan_print_mac_m9_f4_2026-12-03.md` +
`audit_plan_print_mac_m9_f4_2026-12-03.md`: non-blocking
`testFullPDFBaseline` в `test_print_mac` (2000 строк, `.save` PDF,
PDFKit pageCount/первая/последняя строка), порог решения 100 мс/стр.

**Результат (Debug).** 37 страниц PDF за **643 мс** (17.4 мс/страница),
layout 6.2 мс; PDFKit видит `row 0` и `row 1999`; тест зелёный.
F4-группировка run не требуется — painter оставлен, strict-бюджет не
вводился. План §13 обновлён.

**Гейт.** `./build.sh Debug`; `ctest -LE perf` 61/61; strict perf
зелёный. Asan не затронут (Swift-тест).

## 2026-12-03 — M10: Q9 lifecycle панели печати

**План/аудит.** `plan_print_mac_m10_q9_2026-12-03.md` +
`audit_plan_print_mac_m10_q9_2026-12-03.md`: abort не освобождает job
до didRun, painter читает клон; проверка — GUI.

**Находка/фикс.** При открытой print sheet File New/Open/Reload/Save
As оставались enabled (validate не учитывал active); добавлен guard в
`AppController.validateMenuItem` — при `printController.isActive`
блокируются New/Open/Open Recent/Reload/Reload As/Save/Save As.
Page Setup/Print уже были закрыты. Проверено после пересборки:
Open Recent/Reload As дети disabled.

**Поведение sheet.** app-menu Quit enabled, но клик игнорируется sheet
(app жив, `print: abort`/`done` в логе нет, крэша нет); red close
button (координатный клик) тоже игнорируется. Cancel → `print: done
success=false`, повторный Print работает; Quit после Cancel —
`flo exit: 0 live blocks, 0 bytes`.

**Вывод.** Q9 закрыт в доступном объёме; аварийный выход с активной
sheet не освобождает job до процесса (принято). Остаток — реальный
принтер (Q10) и win-гейт после F6/Q6. Отчёт — `q9_mac_2026-12-03.md`.

## 2026-12-03 — handoff win-проверки после mac-слайса

**Сделано.** `docs/notes/handoff_print_win_check_2026-12-03.md`:
изменения общего слоя (content_version клона, far-page lex warm-up,
`brd_glyphs` F6), win-гейт (`build.bat Debug`, `test.bat fast`,
`gate.bat`, `test_render_glyphs`/`test_print_win32`/`test_brd_print`),
два ручных сценария (правка до печати → смена бумаги; дальняя страница
с блочным комментарием), Q10/приёмка.

**Почему.** Windows-машины здесь нет; win-гейт после core-изменений
M1–M7 не прогонялся. Mac-гейты закрыты: Debug 61/61, Asan 49/49,
strict perf.

## 2026-12-07 — pull Win-линии: Win7 GDI-печать и EDA-языки, mac-гейт

**Что приехало.** `git pull` fast-forward 8f03c9c..aad4b93, 63 коммита Win-машины: релизы 0.2.0/0.2.1 (единый source версии, ReleaseStatic, beta-страницы и скриншоты), языки SystemVerilog/Tcl/Surfer с диагностикой SV/Tcl (A-тир блобы + `brd_diag_sv`/`brd_diag_tcl`), правки каретки (reveal только видимой, wrap-тогл), release-runbook skill, PRIVACY, пробы печати и Win7 GDI-бэкенд печати S0–S5: core `brd_print_row`/`brd_print_geom_fit`, `win_gdi_canvas`/`win_gdi_page`, диспетчер `win_print.c` (`BRED4_PRINT_BACKEND`), цикл задания, direct CLI, окно `IDD_PRINT`, документация §9.

**Mac-линия в этом диапазоне.** `PrintGeometry.swift` переведён на core `brd_print_geom_fit` (Swift-хелпер `cells()` удалён — это был ожидавший mac-прогона S0), `EditState.caretInViewport` + флаги `revealCaretOnFocus`/wrap-тогл (каретка за экраном не выдёргивается при возврате фокуса), `MacSession` мапит SV/Tcl на новые diag-движки, правка комментария в PrintPainter.

**Проверка на mac.** `./build.sh Debug` чист (`build.sh` сбросил 421 Swift-объект после правок core-заголовков), `ctest --test-dir build -LE perf` 62/62, strict perf 1/1; `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf` 50/50 (самый долгий — `test_brd_doc_stress` 23.1 с). Ожидавший mac-прогона S0 закрыт; Release не собирался (только по указанию). Незакоммиченный `docs/mac_end_session.md` оставлен как есть.

## 2026-12-07 — mac PrintPainter на core-хелперах + живая приёмка печати

**Сделано.** `PrintPainter.swift` переведён на `brd_print_row_clusters`: ряд по-прежнему `brd_print_row_at` (нужны `start_cell`/`end_cell`), кластеры и стили — из core, `styles` берётся из `BrdDisplayCluster.style`; удалены собственный `applyStyles`, прямой `brd_glyphs_build` и `brd_print_layout_line_bytes`. Бридж `bred4core.h` получил `core/brd_print_row.h`. План и аудит — `docs/notes/plan_print_mac_row_helpers_2026-12-07.md`, `docs/notes/audit_plan_print_mac_row_helpers_2026-12-07.md` (четыре уточнения: include в бридж, early continue на пустом срезе, новый тест, const-указатель в Swift).

**Тест.** Новый `testWrappedRowSpans` в `test_print_mac`: узкая сетка 20 колонок, блок-комментарий CS через continuation-row; в цвете зелёная заливка, в монохроме нейтральная. Первая версия падала на `row.start_cell` — проверяла визуальный ряд 1 вместо 2 (`/*` занимает свою строку); исправлено.

**Гейты.** `./build.sh Debug` (421 Swift-объект пересобран после правки заголовка) чист; `ctest -LE perf` 62/62; strict perf 1/1; `./build.sh DebugAsan` — C-часть не менялась, `ctest -LE perf` 50/50.

**Живая приёмка (с разрешения автора, CUA).** `open -n build/bred4.app --args …`: `print_wrap_pages.txt` → File → Print…, «Page 1 of 10», PDF через «Save as PDF» — 10 стр. A4, `pdftotext` корректен; `brd_print_row.c` → 3 стр. A4, превью цветное, цветной PDF — 48 850 хроматических пикселей из 60 850 чернильных (pdftoppm+PPM), ч-б PDF — 0 хроматических. Экземпляры закрыты штатно, временные PDF удалены.

## 2026-12-07 — mac: остаток приёмки печати (тёмная тема, Split, lifecycle)

**Условия.** С разрешения автора, CUA; тема временно `theme=2` в `~/Library/Application Support/Bred4/settings.ini` (бэкап `/tmp/bred4_settings_backup.ini`, после прогона восстановлен `theme=0`).

**Тёмная тема.** Панель печати тёмная, превью — белая бумага с чёрным текстом, «Page 1 of 10».

**Split.** View → Split (две панели на один документ) → Print… из split: те же 10 страниц; превью остаётся белым на тёмной теме.

**Lifecycle.** С открытой sheet Quit из app-меню кликается, но игнорируется — приложение и sheet живы. File New/Open/Reload/Reload As/Save/Save As/Page Setup/Print/Close disabled (Close All остаётся enabled — в чек-лист не входит), Copy Full Path живой. Cancel закрывает sheet, пункты возвращаются, повторный Print работает. Unified log: `print: start pages=10` дважды, `done success=false` после обоих Cancel, финал `flo exit: 0 live blocks, 0 bytes`.

**Наблюдение.** AX-дерево закрытого меню может отдавать устаревшие enabled-состояния: при открытой sheet File-пункты в дереве выглядели enabled, пока меню не раскрыли; проверять состояния только по раскрытому меню.

## 2026-12-07 — mac end session: автоматизируемая часть приёмки закрыта

**Условия.** CUA, изолированный прогон (`CFFIXED_USER_HOME=/tmp/bred4-end-2026-12-07/home`, `BRED4_RECOVERY_DIR=.../rec`), реальный `Application Support/Bred4/Recovery` пуст и не тронут, temp удалён. Чек-лист — `docs/notes/checklist_mac_end_session_2026-11-30.md`, результаты дописаны туда же.

**§7 Quit.** С dirty обычный Quit даёт Save/Don't Save/Cancel. Don't Save → выход, контейнер удалён, файл не изменён. Save → файл записан, контейнер удалён, `flo exit: 0`.

**§9 disk-changed.** Prompt Restore Buffer/Open from Disk/Cancel: Open from Disk → контейнер удалён, дисковая копия; Restore Buffer → dirty, затем Save → changed-conflict Reload from Disk/Save Over/Cancel; Save Over → файл получил буфер, контейнер удалён; Reload from Disk → файл не изменён, контейнер удалён, документ чист.

**§10 lifecycle.** Debounce 3 с создаёт контейнер (magic `MCR4 0100`); undo к saved, Save и Reload (dirty → Don't Save) его удаляют; clean + уход в Finder — контейнера нет; dirty + уход в Finder — снимок сразу.

**§8 quia.** `BRED4_QUIT_REASON=quia` + Quit → обычный dirty-prompt (не session end), лог `quit reason: quit-all session-ending=false`; Cancel оставляет приложение и контейнер.

**Находки.** Кнопки NSAlert доступны через CUA/AX (30.11 System Events их не видел) — ветки Don't Save/Save Over/Reload from Disk теперь проверяемы. Привязка CUA `getApp` к завершившемуся приложению перезапускает его через LaunchServices — после Quit не биндиться. AX-дерево закрытого меню отдаёт устаревшие enabled-состояния (проверять по раскрытому меню).

**Осталось за автором.** Реальные logout/shutdown/restart, fast user switching и реальное поведение `kAEQuitAll` при logout.

## 2026-12-07 — mac Release-гейт

**Сборка.** `./build.sh Release` — полная пересборка (374 цели, включая Swift), чисто, `build.sh: ok`.

**Тесты.** `ctest --test-dir build/Release -LE perf` 62/62 (самый долгий `test_brd_doc_stress` 3.74 с), strict perf 1/1 (0.60 с). Итог по конфигурациям после GDI-слайса, EDA-языков и порта painter'а: Debug 62/62, Asan 50/50, Release 62/62 — все зелёные.

**Артефакт.** `build/Release/bred4.app` собирается. mac-zip в GitHub release не публикуется: `macos-release.yml` кладёт его только в workflow-artifact (90 дней, нужен логин); у v0.2.1 в release один Windows-ассет. Бандл не подписан/не нотаризован — публикация потребует пометки про Gatekeeper (right-click Open). Решение по ассету — за автором.

## 2026-12-07 — решение: mac-ассет не публикуем

**Решение автора.** mac-zip остаётся workflow-artifact (`macos-release.yml`); в GitHub release не добавляется, v0.2.1 не трогаем. Причина — бандл не подписан/не нотаризован; если публикация понадобится, это отдельный этап (подпись/нотаризация + upload-шаг), а не текущая правка.
## 2026-12-07 — аудит core: god-объекты, хрупкость, архитектура

**Что сделано.** Read-only аудит `src/core`: карта модулей/include-графа, центральные типы (`BrdDoc`, `BrdEditState`, `BrdView`, `BrdEditInfo`), инварианты мутаций/undo, пути OOM, платформенные вызовы core, churn и тестовые гейты. Отчёт — `docs/notes/audit_core_2026-12-07.md`; код не менялся, сборки/тесты не перезапускались.

**P1.** Путь Replace All арифметически не защищён: `apply_series_common` суммирует `removed/added` и `out_len` в `uint32_t` (`brd_doc_series.c:157-167`), а `brd_doc_replace_matches` проверяет только payload, не результат. На строке ~1,1 МБ с ~1,1 млн совпадений и 4-КБ заменой сумма превышает 2^32, `out_len` обрезается, и цикл копирования пишет ~4,5 ГБ в маленький буфер — heap overflow до обращения к пулу. Второй P1 — фатальное исчерпание 512-МБ пула при правках (`flo_pool.h:73`) и неограниченная история undo (`pool_budget.md` §3.4): несколько больших удалений/replace-all на 100-МБ файле ведут к `abort` и потере несохранённых правок.

**P2.** `BrdEditState` — god object: 6486 строк, ≈239 функций, 34 секции, 43 поля, рост с ~3100 строк за две с половиной недели; просится механический разрез по доменам + private header. `BrdDoc` — хаб из 39 полей с шестью фоновыми state machine'ами, публично мутабельный (`paste_eol` пишут напрямую все платформы). `BrdEditInfo` — 96-байтный протокол без тега, интерпретируется шестью модулями; bool-флаги могут противоречить. Публичные структуры обходятся платформами: TTY пишет selection/anchor напрямую и дублирует word/line-жесты мимо `brd_edit_click`, win дублирует codec `BrdOpSelSnap` мимо `brd_edit_sel_snap`. Конвенция viewport `cells` vs `cells+1` разведена в win/mac двумя конструкторами, но TTY передаёт один `vp` и в wrap, и в reveal — вероятный off-by-one правого края без теста. `BrdLineBytes` (82 вызова) держится комментарием «вид умирает от любого doc-вызова»; const-аудит `brd_doc_validate` на деле мутирует scratch/gap. Глобальные `g_doc_id`/грамматический кэш лексера не атомарны при разрешённом печатном создании вне UI-потока; сейчас win создаёт layout на UI, поэтому гонка латентна.

**P3.** Нет `_Static_assert` на размеры `BrdLine`/`BrdOpSelSnap`/`BrdEditInfo`; find-hit/total не проверяют `doc_id` (в отличие от count-кэша); `brd_edit_text` даёт разную undo-гранулярность платформам; процессные глобалы `brd_width_set_ambiwidth`/`brd_lex_set_doc_max`; расхождения документации; нет UBSan/fuzz/soak, CI-триггеры выключены, Release-приложение без debug-инвариантов.

**Что хорошо.** Ядро остаётся чистым C17, заголовочный граф ацикличен, codec/пул/модель строк/wrap/undo зрелые, тестовая база сильная (63 ctest, 173 кейса `test_edit_state`, replay-корпус 54 тыс. строк), OOM-атомарность doc и range/series-путей, подробные контракты в заголовках.
## 2026-12-07 — план фиксов core по аудиту

**Что сделано.** Составлен план `docs/notes/plan_core_fixes_2026-12-07.md` по отчёту `docs/notes/audit_core_2026-12-07.md`. Фазы: A — P1 (guard результата Replace All, бюджет роста документа, trim undo по пулу), B — дешёвые P2 (TTY viewport, pool-guard/const для `BrdLineBytes`, атомики `g_doc_id`/grammar-кэша, find `doc_id`, static asserts, `layout_cells`), C — структурные (разрез `brd_edit_state.c`, тег `BrdEditInfo`, TTY/win на core-жесты, подструктуры `BrdDoc`), D — гейты/гигиена (policy-тест слоёв, UBSan, soak, документация). Оценки: A ~1,5 недели, B 2–3 дня, C 7–10 дней.

**Открытые решения.** D1 — предел `BRD_MAX_DOC_BYTES` (256 МиБ внутренних байт с проверкой, что загрузки не блокируются; иначе 384 МиБ). D2 — trim режет только целые группы и не переходит saved-baseline; без save режет свободно, при `saved_pos == 0` не режет; после trim, где saved стал базой, новые группы не режутся до следующего save. Без фиксации D1/D2 фазы A2/A3 не начинать.

**Порядок.** A0 (замеры D1/D2) → A1 overflow → A2 бюджет → A3 trim → A4 гейт; B можно параллельно; C — после A (меньше конфликтов); D — в конце. Win32-часть проверяется на Windows-машине, Release — только по указанию автора.
## 2026-12-07 — core: A1–A3 (overflow guard, бюджет роста, trim undo)

**A1.** `apply_series_common` переведён на `uint64_t` для `removed/added/out_len`, добавлен отказ при `out_len > UINT32_MAX`; `brd_doc_replace_matches`/`replace_spans` считают результат (`text_before - Σold + new`) и проверяют `payload_len <= UINT32_MAX`; `row_delta` — `int64_t` с проверкой `col_after`; `series_validate` больше не переполняет `new_total` и проверяет `old_off`. Тест `ReplaceAllRejectsOversizedResult`: 50 тыс. совпадений × 100 КБ замены — `false`, документ/история не тронуты.

**A2.** В `BrdDoc` добавлены `max_bytes` (default `BRD_MAX_DOC_BYTES` = 256 МиБ внутренних байт) и `pool_floor` (free/64, 64 КиБ…16 МиБ). `doc_budget_exact` — точный cap для bulk-путей (`insert_block`, `replace_matches/spans/block`, `indent_range`), `doc_budget_pool` — дешёвый pool-guard для одиночных правок; при нехватке места вызывается trim. Тестовый шов `brd_doc_debug_set_budget`; тесты на span-replace, block-insert и pool-floor.

**A3.** В `BrdHistory` добавлены `base_state_id`, `payload_bytes`, `trimmed_groups`; `brd_history_trim_to` режет целые группы и двигает базу, `brd_doc_trim_history` соблюдает saved-baseline и открытую группу, `brd_doc_state_id` возвращает `base_state_id` на позиции 0. `doc_budget_pool` триммит историю при давлении на пул. Тесты: trim без save, saved-baseline, save на позиции 0, открытая группа, сохранение redo-tail, частичный trim (free+4 байта → две группы по 3).

**Тесты.** Debug `ctest -LE perf` 62/62 (включая `test_brd_doc_stress` 13.7 с); DebugAsan 50/50 (`test_brd_doc_stress` 23.4 с). `test_edit_replay` и `test_brd_search` зелёные. Windows/Release не запускались, `bred4` не запускался.

**Ограничения.** Cap для одиночных правок soft: точная проверка — на bulk-путях и при давлении на пул. После trim, где saved стал базой, новые группы не режутся до следующего save. `pool_floor` по умолчанию вычисляется от свободного места при создании документа. B–D плана не начаты.
## 2026-12-07 — TTY B1: viewport floor+1 для reveal

**Находка.** TTY передавал один `BrdEditViewport` (floor) и в wrap-layout, и в caret/reveal. Probe-тест `TtyApp.RightEdgeCaretStaysVisible` (80-колоночный терминал, каретка в колонке 79) **падал** без `+1`: core считал каретку за правым краем и скроллил на клетку. После `vp_reveal.cells += 1` тест зелёный; это подтверждает off-by-one, а не гипотезу.

**Фикс.** В `BrdTtyApp` добавлен `vp_reveal[2]`; `app_layout` заполняет его из `vp` с `cells+1`. На `vp_reveal` переведены caret/text/paste/cut/tab/move/cmd/finish/restore_persist/apply_foreign/goto_line; `brd_edit_wrap_sync` и `brd_edit_set_wrap` остаются на layout-vp (`vp`), рендер/hit-test — тоже. `brd_edit_swap_doc` пока на layout-vp (отдельный край, не трогал).

**Тесты.** `test_tty_app` 1/1 после фикса; полный Debug `ctest -LE perf` 62/62; DebugAsan 50/50. Probe-прогон без `+1` дал ожидаемый `FAILED`.
## 2026-12-07 — core B2/B4: pool-guard, const-аудиторы, find doc_id, paste_eol

**B2.** В debug (`FLO_DEBUG_MODE > 0`) `brd_doc_insert_bytes`, `brd_doc_insert_block` и `brd_history_push` проверяют источник через `flo_is_ptr_in_area`; нарушение контракта даёт `brd_oom_report("api", ...)` + `abort`. `brd_doc_recount_escapes`, `brd_doc_validate`, `brd_doc_verify` принимают `BrdDoc*` — убран const-обман (они и так паркуют gap/меняют scratch). Generation-токен `BrdLineBytes` отложен.

**B4.** `find_hit`/`find_total` теперь валидны только при совпадении `doc_id` и `content_version` (как `BrdFindCountCache`); добавлены `find_hit_doc_id`/`find_total_doc_id`. Static asserts: `sizeof(BrdLine) == 16 + 2*sizeof(void*)` и `sizeof(BrdOpSelSnap) == 52`. `brd_doc_set_paste_eol` с валидацией; прямые записи `doc->paste_eol` в win/tty/mac заменены, тест `PasteEolSetterValidates`.

**Тесты.** Debug `ctest -LE perf` 62/62; DebugAsan 50/50. Swift-сборка (MacSession) прошла. Windows/Release не запускались, `bred4` не запускался.
## 2026-12-07 — core C2a: debug-валидатор BrdEditInfo

**Что сделано.** Добавлен `brd_edit_info_valid` (`src/core/brd_view.{h,c}`): одна семья флагов (`is_range`/`is_line_prefix`/`is_series`/`is_block`), `series_count`/`block_run_count` и обязательные указатели, next-цепочка не длиннее 64 шагов (ловит цикл). В debug (`FLO_DEBUG_MODE > 0`) валидатор вызывается в `brd_view_apply_edit` и `brd_view_apply_edit_point` перед разбором; нарушение — `abort()`. Структура/API EI пока не менялись.

**Тесты.** `test_brd_view` (`EditInfoValidator`): валидные single/range/series/block/prefix, двойная семья, series/block без указателя, цикл, NULL. Полный Debug `ctest -LE perf` 62/62; DebugAsan 50/50 (exit 0). Windows/Release не запускались.
## 2026-12-07 — handoff core-аудита и фиксов

**Снапшот.** Написан `docs/notes/handoff_core_fixes_2026-12-07.md`: что сделано в A1–A3, B1/B2/B4, C2a, какие инварианты нельзя потерять (cap 256 МиБ, trim/saved-baseline, `vp_reveal`, EI-валидатор), известные ограничения (нет UI-тоста лимита, soft cap одиночных правок, trim после saved-базы, `brd_edit_swap_doc` на layout-vp, B2 generation-токен, `g_doc_id` не атомарен, Windows не собран) и порядок C1 → C2b → C3 → C4 → D.

**Проверки в снапшоте.** Debug `ctest -LE perf` 62/62; DebugAsan 50/50; B1 probe подтверждён; `bred4` не запускался; Windows/Release не собирались.
