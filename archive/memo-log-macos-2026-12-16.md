## 2026-12-15 — P3-хвост mac-аудита

**Ритм.** План `docs/notes/plan_mac_audit_p3_2026-12-15.md`, независимый аудит `docs/notes/audit_plan_mac_audit_p3_2026-12-15.md` (approve-with-changes: MF1 — `clear`/`remove` нельзя мутировать в памяти при занятом локе, Windows так делает только для touch, merge вернул бы записи; MF2 — сценарий sheet через Cmd+W недостижим (`performClose` no-op при sheet), правка defensive-only; MF3 — off-main destroy делать синхронным free, не main-async; MF4 — child key сначала проверить живьём, решение фазы 2 не менять вслепую; пункт 8 уже задокументирован).

**Код.** `FileDropPolicy.badgeCount` — бейдж только для `1...512`, `0`/`>limit` свойство не трогают. `MruStore.commit` различает `nil` (лок недоступен) и `false` (ошибка записи): память при недоступном локе обновляют только `touch`/`touchBatch`, `remove`/`clear` пропускают и память, и диск (иначе следующий merge воскрешает записи). `EditState.paste` — одно чтение clipboard, `brd_edit_paste_bytes` под guard `UInt32`, `column`/`plain` сохранены. `io/StartupPathPolicy.swift`: `--open-path` как есть, bare-аргумент — только существующий путь (`MacFileStat.capture != .missing`), так что `open --args <file>` работает, а дефисный/битый служебный аргумент — нет; owner `MacFileStat.capture` в fs-policy. `DropListSheet.abandon` + очистка `dropSheet` в `AppController.closeSession` (defensive, `attachedSheet === panel`). `PrintJob.destroy` без main-precondition: синхронное освобождение spans → layouts → snapshot на вызывающем потоке, повторный вызов no-op. Пункт 4 (child key) — код не менялся.

**Тесты.** `testMruLockUnavailable` (каталог на месте lock-файла: touch в памяти/без диска, затем запись обоих; remove/clear не трогают ни память, ни диск), `testStartupPathPolicy` (флаги/bare/каталог/дефолтный stat), `testPasteReadsClipboardOnce` (counting backend, column через EOF), `testDestroyOffMain` (фоновая очередь + join, повторный destroy), badge-инварианты в `testFileDropPolicy`. Гейт: `./build.sh Debug`, **76/76**, strict perf **2/2**, `fs_policy_mac` зелёный; новых ctest нет. Коммит `d4abcce` (после rebase — `5b0fce3`).

**Живая приёмка.** Стенд PID 38132, изолированные `BRED4_RECOVERY_DIR=/tmp/bred4-p3/rec` и `CFFIXED_USER_HOME`, фикстуры в `/tmp/bred4-p3/files`. Drop `a.txt`+`b.txt` в пустое окно: `a` занял текущее окно (пустой NoName забирает первый), `b` — drop-ребёнок; Cmd+Tab в ребёнка и набор без клика — текст появился (пункт 4 закрыт, `orderFront` достаточно). Drop `b–e` в окно `a.txt` — sheet `Open Files` появился впереди, Cancel закрыл (пункт 9, sheet-путь). Родитель закрыт Quit — `flo exit: 0`; ребёнок — штатный `NSTerminateNow`, крашей нет; процессов нет, Recovery-каталог пуст, стенд удалён. Первая проверка Cmd+Tab попала в исходное окно (`a`), а не в ребёнка — повторена на реальном drop-ребёнке.

**Дальше.** Mac: E7-4 (golden-полы, нужен Node/VS Code-оракул), рост replay-корпуса, Release-замер по указанию; непросмотренные зоны аудита (FindController, render, editing/movement, print painter). Windows: физическая Win7-приёмка у тестера, опционально DPI 200% и Win10-тема; ProcMon-кандидаты закрыты 15.12.

## 2026-12-15 — аудит mac: ввод и поиск

**Объём.** Read-only проход: `FindController`, `EditView` (клавиатура/мышь/IME/find), `EditState` + `Movement/Editing/History/Composition/Block/Persist`, find/recovery/окно в `AppController`. База на HEAD `8d97776`: `./build.sh Debug` + **76/76**. Отчёт — `docs/notes/audit_mac_input_find_2026-12-15.md`.

**Находки.** P1 нет. P2 (2×LIKELY): (1) `findNextAction`/`findPreviousAction`/`replaceAction`/`replaceAllAction` не зовут `commitComposition()` — панель Find это другое окно, composition переживает уход key и `replaceCurrent/replaceAll` правит документ при живой группе; marked-диапазон съезжает, последующий commit удаляет байты по старым координатам; (2) `flushRecovery` зовёт `commitComposition()` и для `.periodic` — таймер 3 с `.common` после каждого шага состава зовёт `state.unmarkText()` без `inputContext.discardMarkedText`, IME продолжает состав → возможна дубликация текста при паузе на выборе кандидата. P3 (6): composition переживает key-loss окна (нет `windowDidResignKey`); `setMarkedText` игнорирует `replacementRange/selectedRange` (известный backlog facts-macos:91); `substring` отдаёт `actualRange` в байтах исходника при нормализации CRLF/escape в строке; `findOptionsChanged` пересобирает список дважды (два didSet); `matchRects` non-wrap без guard `first < last` (SUSPECT); Replace All собирает все матчи без капа, OOM — только beep.

**Проверено чисто.** Movement/hit-test (wrap affinity, vspace-хвост, stale-мега-строки), все block-режимы, история: seal во время открытой composition-группы не дробит undo (`group_start` только у первого опа, `es_undo_redo` дочитывает группу), composition CRLF/CR/LF и Tab, отмена через history_pos+undo+discard_redo, байтовые координаты с anchor-кэшем, find-кэши/cap/total/in-selection, paste одним чтением, C↔Swift lifetime, split-commit состава через `resignFirstResponder`.

**Дальше.** Фиксы по severity отдельным этапом: ТОП-3 — commit composition в find/replace-действиях (S), не коммитить composition из periodic recovery (S), `windowDidResignKey` + `replacementRange` в `setMarkedText` (S/M). Не просмотрены: `EditView.draw` вне find-прямоугольников, `EditState+Persist` restore-геометрия, FindPanel/меню целиком, core.

## 2026-12-15 — фиксы аудита mac «ввод и поиск»

**Ритм.** План `docs/notes/plan_mac_input_find_fixes_2026-12-15.md` (ред. 2), независимый аудит `docs/notes/audit_plan_mac_input_find_fixes_2026-12-15.md` (approve-with-changes: discardMarkedText при key-loss, полная спецификация replacementRange, частичные EOL/пустые строки в substring, вторая ветка `.editFailed`). Коммит кода — `bfd3697`.

**Код.** `runFind`/`replaceAction`/`replaceAllAction` коммитят IME-состав до работы; `flushRecovery` коммитит его только для `.background`/`.sessionEnd` (periodic снимает снапшот как есть). `EditView.discardComposition` = `inputContext.discardMarkedText` + unmark, `windowDidResignKey` зовёт его только при переходе key к нашей панели Find (`let panel = findPanel, NSApp.keyWindow === panel`). `EditState.setMarkedText(_:replacing:)` удаляет replacement-диапазон внутри composition-группы со снапом концов к границам кластеров, пустой диапазон стартует состав в своей позиции; `EditView.setMarkedText` передаёт `replacementRange`. `substring` отдаёт EOL (включая половины CRLF) и пустые строки байт-в-байт, `actual` = реально отданные байты. `FindController.setOptions`/`collectCount`, `replaceAll` возвращает `-3` и при провале замены; `matchRects` получил guard `first < last`; `reportReplaceFailure(.editFailed)` пишет `"Replace failed"`.

**Тесты/гейт.** `test_edit_mac`: `testMarkedReplacement` (replace/cancel/commit/пустой диапазон/снап к флагу/игнор range при живом составе), `testSubstringEOL` (CRLF/частичные EOL/CR/LF/пустая строка); `test_view_mac`: `testMarkedTextReplacementRoute`; `test_find_mac`: `testOptionsBatch` (1 collect против 2). `./build.sh Debug`, **76/76**, strict perf **2/2** (до и после live-правки хука).

**Живая приёмка (CUA, Kotoeri Hiragana через TIS, стенд PID 41199, изолированные `BRED4_RECOVERY_DIR`/`CFFIXED_USER_HOME`).** Состав `にほん` пережил паузу 5 с (recovery-контейнер записан) и продолжился до `にほんご` без дублей; Space → кандидаты → Return зафиксировал без лишнего перевода строки; Cmd+G во время состава зафиксировал его и открыл панель Find; панель забрала key при живом составе — состав зафиксирован через `discardMarkedText`, текст цел, следующая кана не затёрла прежний. Quit — `flo exit: 0 live blocks, 0 bytes`, процессов нет, стенд удалён, input sources восстановлены побайтово.

**Найдено живьём.** Безусловный `windowDidResignKey → discardComposition` ломал окно кандидатов IME (key уходит другому процессу): кандидаты закрывались, Return проваливался в редактор как newline. Хук сужен до «key у панели Find»; попутно `nil === nil` — без `let panel = findPanel` условие срабатывало при отсутствии панели. В логе quit — строка AppKit `error messaging the mach port for IMKCFRunLoopWakeUpReliable` (teardown input context, краша нет).

**Дальше.** Backlog: `selectedRange`/клаузулы IME не рендерятся, `replacementRange` внутри живого состава игнорируется (закреплено тестом), пакетная Replace All (кап/пик памяти). Mac-фронт: E7-4/replay, непросмотренные зоны аудита (render/print painter), Release-замер по указанию.
## 2026-12-15 — Поля печати на mac: паритет с tty/win

**Ритм.** План `docs/notes/plan_print_margins_mac_2026-12-15.md`, независимый статический аудит `docs/notes/audit_plan_print_margins_mac_2026-12-15.md` (approve-with-changes: P1 — нет детерминированного коммита незавершённого поля перед Print; P2 ×12 — zero-margin parity не безусловна из-за skip-футера, `apply` не обновляет pageCount/frame, глобальный `active` vs operation, строгий load как win/tty, Page Setup scaling, лог relayout, две точки сборки геометрии, тесты, default `PrintJob.margins`, вертикаль футера, высота Settings; P3 ×10). План переписан в ред. 2. Коммиты: `a5b2d12` (план), `0d44f37` (аудит + ред. 2), `efebdb8` (P1), `d62358c` (P2), `969c133` (P3), `09a77c3` (P4).

**Код.** `PrintMargins` в `PrintGeometry.swift`: `.standard` 20/15, `.zero`, кламп 0..50, `parseMM` (пробелы, только цифры, кламп, пустое/мусор/минус → fallback, как `win_gdi_margin_mm_from_text`). `SettingsStore` — `printMarginXmm/Ymm`, ключи `[print] print_margin_x_mm/print_margin_y_mm`, дефолты из `PrintMargins.standard`, программный clamp; при загрузке значение вне 0..50 игнорируется (остаётся default — win/tty parity). `PrintPageGeometry` — `margins`, `insetX/insetY` (units), `textW/textH`; инсеты считает общий `brd_print_margins_fit` (mm → pt = 72/25.4, cell/line/footer gap в pt), `imgW/imgH` остаются полным imageable (frame/страйпы/фон), `brdGeom` — по текстовой области; единая точка `make(info:metrics:margins:)`; `description` пишет `margins X/Ymm img .. inset .. text .. paper .. columns/rows`. `PrintPainter` — тело от `textH + insetY`, `originX = insetX`, футер `imgW - insetX - width` / `insetY + footerGap + descent` (tty/mac-вертикаль), при `width > textW` футер не рисуется; `footerWidth` общий helper. `PrintJob.margins` (init default `.zero`) + `footerSkipLogged`; `PrintView.sync` логирует skip один раз на job. `PrintController` читает margins из settings (nil-store → 20/15), `apply(style:margins:redraw:operation:settings:)` персистит style+margins только при изменении и независимо от `active`, применяет к job лишь при `active?.operation === operation`, по commit зовёт `view.sync()` (pageCount/frame) и `needsDisplay`; ввод в accessory обновляет job/settings на каждое изменение без пересборки, поэтому прямой клик Print печатает с новым значением; Return перехвачен и не запускает печать; KVO-превью — на commit. `PrintAccessoryController` — поля L/R/T/B, `pendingX/Y` не KVO, KVO-свойства `marginXMM/YMM` только на commit, summary Margins. `SettingsWindow` — строка Print margins + подсказка, окно 520×360.

**Тесты.** `test_print_mac`: `testMarginsParse` (пустое/пробелы/0/20/50/51/huge/20x/-1), `testGeometryWithMargins` (20/15 мм: insets с допуском, text = img − 2*inset, columns/rows по текстовой области, img не меняется, сетка меньше), `testMarginsClamp` (100×100 pt → 1×1 и строка+полоса; 20×20 — x клампится до клетки, y = 0), `testJobLRUInsets` (разные insets при одинаковых columns/rows/tab делят layout), `testPageCountGrowsWithMargins`, `testPainterMargins` (все четыре поля белые, первая строка от x-inset, футер внутри текстовой области и левее правого поля), `testFooterSkip` (200 pt imageable + 50 мм → футер шире и не рисуется; контроль 0/0 рисует), `testViewContractMargins` (страйпы/frame по полному imageable), `testSettingsPrint` (defaults/round-trip/под [print]/кламп/51/-1/garbage → default). Zero-margin арифметика проверяется явно в `testGeometry`. Гейт: `./build.sh Debug`, **76/76**, strict perf **2/2**, `fs_policy_mac`/`test_hermetic` зелёные.

**Края.** Default 20/15 меняет текущую mac-печать (было 0/0); `0/0` сохраняет прежний вывод, пока футер влезает (skip-футер — новое правило и при нуле). Page Setup scale ≠ 100% масштабирует поля вместе с контентом — приёмка на 100% без N-up. Вырожденный imageable (меньше строки + полосы) по y даёт 0 и тело/футер могут пересечься, как раньше. Кросс-инстансная перезапись `settings.ini` на mac (без lock/merge) — существующее ограничение, новые ключи его наследуют.

**Осталось.** Живая GUI-приёмка (только с разрешения автора): PDF с 0/0, 20/15 и 40/30 на 100% scale; линейка/PDF «аппаратное + заданное»; Enter и kill focus перестраивают превью; «ввести и сразу Print»; смена полей с не-All диапазоном страниц не дублирует последнюю; Settings → Print и перезапуск. Физическая Win7-приёмка полей — за тестером (Q10).
## 2026-12-15 — Живая приёмка полей печати mac

**Метод.** С разрешения автора запущен `build/bred4.app` (Debug) напрямую из бандла с изолированными `CFFIXED_USER_HOME=/tmp/bred4-margins/home` и `BRED4_RECOVERY_DIR=/tmp/bred4-margins/rec`, фикстура — 200 строк по 45 символов; принтер `Dummy_PDF_Printer`, вывод — PDF через `Save as PDF`, координаты текста — `pdftotext -bbox`; управление — CUA (AX-индексы + клавиатура), stderr — `app*.log`. Наблюдение по инструментам: `setValue` меняет значение cell, но не будит delegate (для тестов редактирования не годится); `typeText` в поле панели не сработал, посимвольный `pressKey` работает; клик по AX-полю фокусирует его только когда поле реально видно (не обрезано scroll-областью).

**Settings/персист.** Settings показывает 20/15; ввод 40/30 с коммитом по уходу фокуса записал `print_margin_x_mm=40`/`print_margin_y_mm=30` в `settings.ini`. Перезапуск приложения — панель печати открылась с 40/30 (файл читается). Панель печати после правок сохранила 30/25; `[print]`-ключи на месте.

**PDF 40/30.** Первый текст `xMin=130.23` (imageable origin 16.84 + 40 мм 113.39), `yMin=102.07` (верх текстовой области), футер `1 / 11` — `xMax=464.78` при правом крае текстовой области 464.74. Лог: `relayout margins 40/30mm img 561.3x808.3pt inset 113.4/85.0pt text 334.5x638.2pt columns 42 rows 39`.

**0/0 и Return.** Реальный ввод в L/R: 0 + Return — панель не закрылась, превью 11→6 страниц, лог `relayout margins 0/30mm`; затем T/B 0 + Return — 6→4, `relayout margins 0/0mm img 561.3x808.3pt inset 0/0 columns 71 rows 50`. PDF: `xMin=16.84`, `yMin=17.03`, футер `4` `xMax=578.16` (правый край imageable). Значит Return перехватывается, commit идёт через `view.sync()`, а не через Print.

**Прямой Print/PDF без Return.** Ввод 30/25, клик `PDF → Save as PDF` без Enter: в логе `relayout margins 30/25mm ... inset 85.0/70.9pt text 391.2x666.6pt columns 49 rows 41` (коммит по потере фокуса при клике), PDF `xMin=101.88`, `yMin=87.89` — ровно imageable + 30/25 мм; `settings.ini` получил 30/25. Значение не теряется.

**Дефект и фикс.** Первый accessory 320×84 (и промежуточный 320×52 с двумя рядами) обрезался нижней границей области accessory: строка полей была не видна, клик по AX не фокусировал, Return уходил в кнопку Print (лог `done success=true` с прежними 40/30). Панель печати прокручивает options-область, но строка полей оставалась ниже фолда. Исправлено: один ряд 460×48 у верхнего края (чекбоксы `Syntax colors`/`Page numbers` + `Margins (mm):` L/R/T/B), панель 780×493, все контролы видны; после этого ввод, Return, kill focus и прямой PDF работают. Панель на macOS 27 пишет системный `UICollectionViewFlowLayout` warning — не наш код, крэша нет.

**Итог.** Печать 40/30, 0/0 и 30/25 совпала с «imageable + заданное», футер у правого края текстовой области; Quit — `flo exit: 0 live blocks, 0 bytes`; гейт после фикса — 76/76, strict perf 2/2. Остался физический Win7-принтер (Q10). Артефакты: `/tmp/bred4-margins/margins-40-30.pdf`, `margins-0-0.pdf`, `margins-direct.pdf`, `app*.log`.
## 2026-12-15 — mac: merge settings.ini между инстансами

**Проблема.** `SettingsStore` перезаписывал `settings.ini` целиком из снимка, загруженного при старте: два окна bred4 (drop-дети, `open -n`) затирали настройки друг друга, включая только что добавленные `print_margin_*`. Win мержит по битам `PREF_*`, tty — read-merge-write под `state.lock`; mac был единственным без этого.

**Код.** `MacSettings: Equatable`; file-private `SettingsPatch` (опциональные скаляры + `set`/`remove` для `vspace`/`syntax`/`diag` по расширениям). `update` снимает `before`, применяет мутацию, клампит и строит патч; пустой патч не пишет файл. `save` под `settings.ini.lock` (`open` + `flock(LOCK_EX|LOCK_NB)`, ожидание 250 мс, как MruStore) перечитывает диск в `MacSettings`, применяет только патч, клампит и пишет atomic replace; после успеха `values = disk` (принимает и чужие изменения), `pending` очищается. Lock/write failure оставляет объединённый патч в `pending` до следующего save; memory уже содержит правку. No-op update с непустым `pending` пытается его слить. `readSettings`/`write` вынесены в static-хелперы; writer пишет только известные mac-секции.

**Тесты.** `testSettingsMerge` в `test_session_mac`: два stale-инстанса меняют theme/font/margins — все поля живы; «последняя правка поля» побеждает (stale-инстанс); `vspace.txt` и `syntax.json` из разных инстансов не теряются; удаление override свежим инстансом остаётся удалением; no-op update не меняет байты файла; каталог на месте `settings.ini.lock` — правка остаётся в памяти, файла нет, после снятия лока следующий save сливает pending+новое. Гейт: `./build.sh Debug`, **76/76**, strict perf **2/2**, `fs_policy_mac`/`test_hermetic` зелёные.

**Границы.** Merge — по известным полям `MacSettings`; незнакомые секции/ключи по-прежнему не сохраняются (writer пишет только `[view]`/`[indent]`/`[syntax]`/`[print]`), это отдельный вопрос downgrade-safe формата. Живой синхронизации настроек между окнами нет: второе окно увидит чужие правки при следующем открытии Settings/перезапуске. План E0 в `docs/notes/plan_tty_parity_2026-12-15.md` отмечен сделанным; ограничение в плане полей печати обновлено.
## 2026-12-15 — tty E1: кодировка в MRU и open/reload

**Аудит.** `docs/notes/audit_plan_tty_e1_2026-12-15.md` (approve-with-changes): P1.1 — `pending_mru` был индексом, а грязный Open Recent идёт через Save As, который делает `brd_mru_touch` и сдвигает индексы; P1.2 — не был зафиксирован контракт stored/actual (win хранит AUTO после auto open, mac — фактическую кодировку). P2: один worker open/reload, запись encoding копией entry без сброса view/lang, commit MRU без lock, сильные тесты. Решение: **mac-like actual** — после open/save в MRU пишется фактическая BOM-resolved кодировка.

**Код.** `tty_session_open_file_enc(a, path, enc)`: AUTO/невалидное — `brd_detect_no_bom` + `brd_file_from_mem_enc` (BOM побеждает), валидное — `brd_file_from_mem_force` (BOM matching consumed, foreign BOM — данные). `tty_session_open_file` — обёртка AUTO. `tty_session_reload` = `reload_as(s->encoding)`, `reload_as` — общий worker для E2. `mru_set_encoding`: после `brd_mru_touch(path, NULL)` копия entry в стек, `.encoding`, повторный touch — view/lang целы; пишется после open/save. `TTY_ACT_OPEN_RECENT` снимает `pending_open_path` + `pending_open_enc` (нормализованный AUTO/valid) до dirty-проверки; confirm-resume использует их, не индекс. `tty_session_commit_mru` при недоступном `state.lock` диск не пишет (win-поведение). Комментарий `tty_session.h` обновлён.

**Тесты.** `test_tty_app` +7: `MruEncodingOpenRecentForcesStored` (stored CP866 при auto-детекте UTF-8), `PlainOpenIgnoresMruEncoding` (plain open даёт UTF-8 и перезаписывает entry), `ReloadKeepsSessionEncoding` (CP866 → reload CP866; `reload_as(AUTO)` → UTF-8; следующий reload держит UTF-8), `SaveStoresSessionEncoding` (save пишет `s->encoding` CP1251, не load-time), `OpenRecentAfterSaveAsKeepsTarget` (MRU `[b,a]`, dirty untitled, `y`, Save As `c` — открывается `a`, не сдвинутый `b`; проверяет P1.1), `OpenRecentKeepsUtf16Bom` (UTF-16LE BOM через Open Recent), `MruCommitSkipsWithoutLock` (каталог на `state.lock` — `mru.ini` не пишется; после снятия — пишется). Гейт: `./build.sh Debug`, `ctest -L tty` 11/11, полный **76/76**, strict perf **2/2**, `fs_policy_tty`/`test_hermetic` зелёные.

**Границы.** До E2 у пользователя нет in-app Reload As: устаревшая stored-кодировка исправляется plain Open (auto) или правкой `mru.ini`; отметить в приёмке E2. MRU merge остаётся whole-entry newer-`used_ft` (не поле), `touch` штампует `top+1`, не wall-clock; concurrent-инстансы по-прежнему могут переставить порядок, но без lock диск больше не пишется. Следующий — E2 (File → Reload As).
## 2026-12-15 — tty E2: File → Reload As

**Код.** В `tty_keys.h` добавлен `TTY_ACT_RELOAD_AS`; `tty_menu.c` — динамическое подменю после Reload (`Auto-detect` + `brd_enc_list`, `TTY_ENC_MAX 16`, `g_enc`), `sub_items_of` отдаёт его как Open Recent/Syntax. `tty_app.h` — `pending_reload_enc`; обычный dirty Reload пишет туда текущую кодировку, Reload As — выбранную; `confirm_answer` на `y` зовёт `tty_session_reload_as`, а не `reload`. Чистый Reload As сразу идёт в `reload_as` (Auto → re-detect, явная → force). После reload кодировка/BOM/статус/MRU обновляются общим путём E1.

**Тесты.** `ReloadAsMenuForcesEncoding` — меню File → Reload As → CP866 (ASCII-файл, auto дал бы UTF-8), затем Reload As → Auto-detect → UTF-8. `ReloadAsConfirmUsesSelectedEncoding` — dirty-буфер, Reload As → CP1251, confirm `y`, `sess.encoding` CP1251, текст сброшен на диск. Попутно обновлены существующие тесты под новый пункт меню: `MenuLetterCyclesDuplicates` (Save/Save As теперь строки 6/7), `ReloadKeepsDisplayFlags`/`ReloadMenuAndDirtyConfirm` (`r` теперь общий с Reload As — кормим `r\r`), `MouseMenuClickAndBar` (Exit — строка 10). Гейт: `ctest -L tty` 11/11, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Заметка.** Reload As — menu-only (как Print в tty); отдельного хоткея нет, чтобы не плодить перехваты терминала. Следующий — E3 (Save As: encoding/BOM/EOL).
## 2026-12-15 — tty E3: Save As с encoding/BOM/EOL

**Код.** `TTY_MODE_SAVE_OPTS` + `TtySaveOptions` (path, encoding, bom, eol, resume, row) в `tty_app.h`; поток Save As: path-промпт → overwrite-confirm (если файл существует) → оверлей опций → запись. Поэтому `n` в overwrite-confirm возвращает path-промпт без потери введённого пути. `tty_save_opts_begin/key/click/render` в `tty_prompt.c`: строки Encoding / BOM / Line endings / `[ Save ]`; Up/Down, Left/Right/Enter/Space, Esc, мышь; Encoding — `brd_enc_list` без Auto (сохраняем конкретную), BOM только у UTF-8/UTF-16 (у остальных `n/a` и не переключается), EOL — As-is/LF/CRLF/CR. `save_as_commit` применяет опции к сессии перед записью, `tty_session_save` собирает `BrdSaveOpts` из `s->encoding`/`s->bom`/`s->eol_policy`; при ошибке старые path/encoding/BOM/EOL восстанавливаются, после успеха — MRU encoding, re-detect языка, resume dirty-цели (quit/open recent). Same-path Save As (`same_as_session`) остаётся обычным Save, оверлей не показывается.

**Тесты.** `test_tty_app` +2: `SaveAsOptionsEncodingBomEol` (UTF-8 → UTF-16LE, BOM on, LF, побайтовая проверка `FF FE` + LE-текст + `0A 00`), `SaveAsOptionsCancelAndBomPolicy` (CP1251, BOM `n/a`, Esc не создаёт файл и не меняет сессию). `SaveAsExistingTargetConfirms` теперь после overwrite-`y` выбирает в оверлее CP1251 и проверяет байты. Десять существующих Save As-тестов переведены на хелпер `save_opts_accept` (3 Down + Enter). Гейт: `./build.sh Debug`, `ctest -L tty` 11/11, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Заметка.** BOM у UTF-8 включается в оверлее независимо от `[encoding]`-настроек; запись в MRU — фактическая кодировка, как в E1. Следующий — E4 (поля печати в tty Settings).
## 2026-12-15 — tty E4: поля печати в Settings

**Код.** В Settings добавлены строки `Margin X`/`Margin Y` после Orientation (`SETTINGS_ITEMS` 12): значения `N mm`, Right/Space/Enter/клик — +1, Left — −1, кламп 0..`TTY_PRINT_MARGIN_MAX_MM` (без цикла, в отличие от Print Size). Load/commit `print_margin_x_mm/y_mm` уже существовали в `tty_session.c`, print берёт значения из `settings_print_margin_*` при вызове — правок печати не понадобилось. Close-row и его мышь-координата сдвинуты на 12/16.

**Тесты.** Новый `PrintMarginsSettingsAdjust`: ini 49/1, right×2 → 50 (кламп), left×2 → 0, Space → 1, Esc-commit пишет 50/1 и сохраняет `theme`/`print_font_pt`. `SettingsCloseRowAndOutside` обновлён (close-строка 15, `settings_sel` 12, клик по строке 16). Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Заметка.** Печать в tty уже читала margins из настроек, поэтому E4 — только UI. Следующий — E5 (страницы Settings: global/current type, diagnostics, per-type syntax).
## 2026-12-15 — tty E5: страницы Settings, diagnostics и per-type syntax/diag

**Код.** Settings разбит на страницы `Global`/`Current type`/`Print` (`settings_page`; Tab/Shift+Tab, `settings_sel` — строка страницы, рамка 40×10, close-row по текущей странице). Global: прежние wrap/invisibles/gutter/color/ambiwidth плюс мастера `Syntax`/`Diagnostics`; Current type: `File type` (extension активного файла или `untitled`), `Syntax` (Auto → Off → языки → Auto), `Diagnostics` (Default/On/Off); Print: прежние строки с margins. Модель — `settings_syntax`/`settings_diag` (default on) и `TtyTypePref type_prefs[32]` (ext, syntax −1/0/lang, diag 0/1/2); ключ — нижний регистр расширения, `=`/control → `_`, без расширения — `untitled`.

**Политика.** `tty_session_apply_policy` заменил прямой `brd_lex_attach`/`diag_attach`: syntax — per-file MRU (`lang_manual`) > per-type > master/auto; diagnostics — per-type diag > master, а язык — per-file manual > per-type > auto (при syntax Off diagnostics остаются на auto, mac parity). `auto_lang` хранится отдельно от эффективного `sess.lang`; View → Syntax checkmarks читают `tty_session_syntax_choice` (per-file, затем per-type). Apply вызывает `tty_scan_prime`, поэтому lex/diag пересканируются сразу.

**INI.** tty пишет mac-совместимый `[syntax]`: `syntax=0|1`, `diagnostics=0|1`, `syntax.<ext>`, `diag.<ext>`. Commit вставляет блок после заголовка `[syntax]` (один раз) и удаляет только свои строки: `diag_tips`, комментарии и win-ключи `[diagnostics] type.*` сохраняются, устаревший `[diagnostics] diagnostics=` вычищается, пустой/невалидный суффикс ext отбрасывается. Обнаружено и исправлено попутно: `[print]`-булевы tty писал как on/off, а win/mac читают только `0|1` (и tty не читал их `0|1`) — теперь формат общий, on/off остаётся для старых tty-файлов.

**Тесты.** `SettingsTypePageOverrides` (страницы, циклы Syntax/Diagnostics, live attach/detach, round-trip `syntax.txt=1`/`diag.txt=2` через новый инстанс), `LanguageAndDiagPolicyPrecedence` (master vs type vs per-file для syntax и diag, Off/On/Default), `SettingsPreserveForeignSyntaxKeys` (`diag_tips=0`, win `type.txt=off`, numeric `[print]`, нет дублей `[syntax]`/`diagnostics=`). Обновлены `PrintSettingsPersist` (страница Print, `=1`), `PrintMarginsSettingsAdjust` (Tab×2, строка 8), `SettingsCloseRowAndOutside` (close-row 7, мышь 11). Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Границы.** Win хранит per-type в `[highlight]`/`[diagnostics]` (`type.*`) — tty с ним не делит per-type ключи, только master-ключи mac; `[indent]` per-type ещё нет (E6). Следующий — E6 (tab size/indent/vspace).
## 2026-12-15 — tty E6: tab size, indent и virtual space по типу

**Код.** Current type получил строки `Tab size` (1..16), `Indent` (Auto → Spaces → Tabs → Auto-default) и `Virtual space`; `TtyTypePref` расширен `tab_size` (0 = default), `indent` (−1 = default), `vspace` (−1 = default, 0/1), все поля с sentinel-значениями, запись с любым непустым полем. `tty_session_indent` собирает effective prefs: `brd_indent_defaults` по эффективному языку (при syntax Off — auto_lang), затем per-type overrides. `tty_session_apply_policy` применяет `brd_doc_set_tab_size`, `brd_doc_set_indent_mode` и `brd_edit_set_vspace` к обеим панелям; при смене tab/indent вызывает новый `tty_app_relayout` (обёртка над `app_layout`), где `brd_edit_wrap_sync` видит новый `doc->tab_size`, сбрасывает breaks и удерживает верхнюю строку/каретку.

**INI.** `[indent]` пишется read-merge-write как `tab.<ext>=N`, `indent.<ext>=spaces|tabs` (auto не пишется), `vspace.<ext>=1|0` (mac формат; on/off читается). Свои строки заменяются, win-варианты с `@syntax` и прочие ключи сохраняются, пустой блок не дублируется. Mac GUI при своём save по-прежнему может потерять `tab.*`/`indent.*` — он пишет только известные поля; `vspace.*` в 1/0 переживает.

**Тесты.** `IndentOverridesApplyAndPersist`: дефолты 4/Auto/off, UI-циклы и clamp, обе панели после split, round-trip `tab.txt=5`/`vspace.txt=1`, отсутствие `indent.txt`, новый инстанс видит 5/Auto/on. `TabSizeRewrapsAndKeepsCaret`: wrap-лейаут получает новый tab size (`brd_wrap_tab_size` 4→8), каретка остаётся на строке/колонке. Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Заметка.** Wrap-правило vspace остаётся в core (`brd_edit_set_vspace`), tty только передаёт значение; отдельных tty-тестов на него нет — есть core-тесты. Следующий — E7 (Find/Replace parity).
## 2026-12-15 — tty E7: Find/Replace parity

**Код.** Поля find/replace теперь декодируются по панельной конвенции: `find_query_build` зовёт `brd_sesc_unescape_ui` (`\n` → LF, `\\` → `\`), используется в F3/Enter, replace-all и live-подсветке; замена тоже декодируется. `brd_doc_replace_matches` LF не принимает, поэтому при LF в замене выбран `brd_doc_replace_block`, как в win; после multi-line замены вызывается `tty_app_relayout` (line count изменился). Попутно исправлен multi-line find: каретка/selection ставятся по `hit.end_row/end_col`, а не `row + len` (раньше каретка оставалась в строке начала). Replace All отказывает многострочным совпадениям сообщением `multi-line matches: search only`; при `count >= 16` поднимает `TTY_CONFIRM_REPLACE_ALL` с числом, n/Esc возвращают в phase2 без правок, y пересобирает и применяет, при успехе range сбрасывается.

**Find in Selection.** `BrdFindRange find_range` + `find_range_ver` (content_version на момент capture). Alt+S в find/replace: активный range → off; иначе capture STREAM-выделения (BLOCK и пустое — сообщение и отказ); маркер ` Sel` в статусной строке. Валидность проверяется лениво по `content_version`; `tty_app_install` и смена панели (`tty_app_focus_pane`) чистят снимок, правка делает его невалидным. Запросы F3/replace-all/live получают `q.range`.

**Тесты.** `FindPatternNewlineAndReplacement` (`a\nb` находит через строки, каретка на end_row/end_col; замена `x\ny` даёт новые строки), `FindInSelectionScopesAndToggles` (в диапазоне 1 из 1, Alt+S off → 2 из 2), `FindRangeInvalidatedByEdit` (правка заменяет выделение и двигает документ; F3 после неё ищет по всему файлу), `ReplaceAllConfirmsLargeRuns` (16 a: confirm, n не меняет документ, y → replaced 16), `ReplaceAllSmallRunAndMultiLineRefusal` (15 без подтверждения; multi-line отказ, phase2 жива). Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные.

**Заметка.** `docs/keys.md` дополнен Alt+S, `\n`/`\\`, подтверждением ≥16 и search-only для multi-line. Остался E8 (recovery, решение автора) и E9 (доки/финальный гейт/живая приёмка).
## 2026-12-16 — tty E9: доки, финальный гейт, решение по recovery

**Доки.** REQUIREMENTS получил **T18** — паритетные хвосты редактора tty E1–E7 (encoding/MRU/Reload As/Save As, Settings pages и per-type, INI-формат, Find/Replace, margins) с явной границей: recovery не входит. ARCHITECTURE: новый раздел «tty-редактор» (encoding-семантика, `tty_session_apply_policy`, `[syntax]`/`[indent]`, merge, find), tty-state расширен секциями; PLAN.md и plan_tty_parity обновлены (E0–E7 сделаны, E9 закрыт, E8 вынесен). `docs/keys.md` ещё в E7 получил Alt+S, `\n`/`\\`, Replace All confirm и search-only.

**Recovery.** Гриль 16.12 с автором: recovery в tty делаем полным отдельным этапом после E9 и handoff, не accepted limitation. Зафиксированы storage (`XDG_STATE_HOME` + `BRED4_RECOVERY_DIR`), контейнер `TCR4` v1 + core snapshot, cadence 3 с/15 с и flush на сигналах, claim через `flock`, restore/list UX, конфликтные prompt’ы, лимиты 16/64 MiB, cleanup `.done`/`.bad`/`.tmp`/`.unsupported`, запрет дочерних процессов и мультибуферности. Полный текст решений — в handoff `handoff/handoff-2026-12-16-*.md`; формальный план/аудит — перед реализацией.

**Гейт.** Код после E7 не менялся; прогнаны `./build.sh Debug`, полный ctest **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные. Release не собирался (только по указанию). Живая приёмка Terminal.app/WSL остаётся за автором — чеклист в handoff.

## 2026-12-16 — tty recovery (T19)

**План и аудит.** По handoff 2026-12-16 написан формальный
`docs/notes/plan_recovery_tty_2026-12-16.md` (этапы R1–R6, формат TCR4 v1,
store/scheduling/restore/cleanup, границы) и независимый аудит
`audit_plan_recovery_tty_2026-12-16.md` (approve-with-changes). До кода
внесены P1: cleanup **до** claim (иначе cleanup снимает lock живого
процесса без контейнера), лимит чтения ≥ signal-снапшота (16/64 MiB —
только пороги записи), приватный writer/reader без резолва симлинков,
source-claim перед restore/delete (два инстанса), retry после ошибки
записи, `recovered`-хелпер, `eol_policy`/`apply_policy` на restore.

**Хранилище (R1).** Новый `src/platform/tty/tty_recovery.{c,h}`: 132-байтный
заголовок `TCR4` v1 (CRC32, timestamp, pid/session_start, path,
encoding/BOM/`eol_policy`, `lang`/`lang_manual`, `BrdViewPersist`, baseline,
snapshot_len) + `BDR4` v2 `brd_doc_snapshot`; каталог
`${XDG_STATE_HOME:-~/.local/state}/bred4/recovery` 0700/0600,
`BRED4_RECOVERY_DIR` override, claim на `flock(<container>.lock)`.
`tty_file_io` получил приватные обёртки (`state_dir`, `make_dirs`,
`write_atomic_private` с двумя диапазонами и `rename` без резолва,
`read_limited`/`read_prefix` с `O_NOFOLLOW` + `S_ISREG`, `remove`, `move`,
`lock_path`); `check_fs_policy_tty` расширен, `test_tty_recovery` 7 кейсов
(roundtrip/CRC/version/order/lock/cleanup/symlink).

**Планировщик и сигналы (R2–R3).** `note_edit` → debounce 3 с + hard
deadline 15 с; `tty_recovery_tick` в конце iterate; periodic ≤16 MiB
(один раз `recovery paused: document >16 MiB`, уменьшение снимает паузу),
suspend ≤64 MiB, сигналы/EOF без лимита. Ошибка записи оставляет dirty и
повторяет через 3 с, notice один раз; signal-ошибка печатается в stderr
после alt-screen, suspend — notice после resume. Save/reload/New/discard-
quit/undo-clean удаляют контейнер (`.done` при неудаче),
`tty_app_install` дропает старый; `tty_session_dirty` = `saved_once ||
recovered` (восстановленный буфер dirty до Save).

**Restore UX (R4–R5).** Загрузка/установка/принятие контейнера с
encoding/BOM/eol, языком контейнера (выше MRU), view и baseline; источник
удаляется только после успешной записи собственного снимка. Старт:
`startup_prepare` до alt-screen (ошибка CLI сохраняет stderr/exit 1),
`startup_begin` после; один контейнер — 3-кнопочный prompt, несколько —
список (новейший сверху), requested path — Restore/Discard/Cancel или
Restore Buffer/Open from Disk/Cancel (без файла кнопка скрыта). In-app
Open/Open Recent идут через `tty_recovery_open_request`; Cancel возвращает
к текущему документу. `File → Recovery...` (menu-only, после Open Recent,
`rec_avail` probe при открытии меню) при dirty спрашивает обычный
Save/Discard/Cancel; в списке Enter/d/Esc, `d` — с подтверждением.
Новые режимы `TTY_MODE_REC_PROMPT`/`TTY_MODE_REC_LIST` рисуются поверх
кадра, меню-бар в них притушен (общий модальный гейт).

**Тесты и гейт.** `test_tty_recovery` 7; `test_tty_app` вырос до 221
(+20 recovery-кейсов). Полный Debug **77/77**, strict perf **2/2**,
DebugAsan `-L tty` **12/12**, `fs_policy_tty`/`test_hermetic` зелёные.
Швы: `tty_recovery_debug_set_limits`, `tty_recovery_debug_set_timestamp`;
тесты ставят `BRED4_RECOVERY_DIR` в `mkdtemp` (реальный state-каталог не
трогают), cleanup получает `now_unix` параметром.

**Документы.** REQUIREMENTS **T19**, ARCHITECTURE «tty recovery», keys.md
(меню и клавиши), PLAN (статус 16.12), этот лог и `facts-macos`.
**Осталось:** живая приёмка Terminal.app/WSL — `kill -KILL` (контейнер
остаётся, следующий старт предлагает), Ctrl+Z + `fg`, закрытие
Terminal.app, два инстанса, restore → Save → файл, Not now; Release не
собирался (только по указанию).
