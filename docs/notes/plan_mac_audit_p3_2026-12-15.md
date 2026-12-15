# План: P3-хвост mac-аудита (2026-12-15, ред. 2 после аудита)

**Вход.** `docs/notes/audit_mac_2026-12-15.md`, §P3 — 11 пунктов. Два уже
закрыты в день аудита: Return при 0 отмеченных в sheet и fallback spawn при
исчезнувшем owner. Остальные девять — этот этап. Учтены must-fix
`docs/notes/audit_plan_mac_audit_p3_2026-12-15.md`.

**Границы.** Только P3 из аудита; P1/P2 закрыты 15.12. Не входит:
непросмотренные зоны аудита (`FindController`, render, editing/movement,
print painter), E7-4/replay-корпус, Windows-линия.

## Решения по пунктам

### 1. Badge 0 для невалидного drop — fix

`app/FileDropView.swift:22-24` ставит `numberOfValidItemsForDrop = 0` при
нуле локальных URL и при `count > itemLimit`. Первое AppKit показывает как
«0 items», второе врёт о числе. Ставить число только при
`1...itemLimit`, иначе свойство не трогать (источник числа не наш; при
`>limit` drop всё равно отказан, см. `FileDropPolicy.select`). Условие —
`FileDropPolicy.badgeCount(forLocalItems:) -> Int?` (nil — не трогать),
чистая функция в уже тестируемом файле; тест в `test_session_mac`.
Wiring `draggingEntered` — одна строка, автотестом не покрывается
(`NSDraggingInfo` headless не конструируется); live — drag 1/2 файлов и
папки.

### 2. MRU при недоступном локе — fix

`app/MruStore.swift:142-149`: если `withStateLock` вернул nil, `mutate` не
вызывается — touch теряется до следующего успешного save. Применять
мутацию в памяти **только для `touch`/`touchBatch`** (Windows-паритет:
`win_main_mru.c:58-71` мутирует до save); `remove`/`clear` при
недоступном локе не трогают ни память, ни диск (как `win_mru.c:100-104`,
`:122-126`) — иначе следующий `mergeDisk()` вернёт удалённое/очищенное
(`brd_mru_merge`). В `commit` различать `nil` (лок недоступен) и `false`
(ошибка записи): лишняя мутация только для `nil`, иначе мутация применится
дважды.

Тест `testMruLockUnavailable` в `test_session_mac`: каталог на месте
`mru.ini.lock` → `open` даёт EISDIR, лок недоступен. Touch виден в
`paths`, файла нет; `rmdir` → следующий touch пишет оба пути. `remove`/
`clear` под тем же локом память не меняют, диск не пишут. Это проверка
«лок недоступен», не 250-мс flock-timeout.

### 3. Двойное чтение clipboard при paste — fix

`edit/EditState+Clipboard.swift:156-161` читает `readClipboard()` для
проверки пустоты, затем core `brd_edit_paste` читает через `env.clip_get`
повторно. Одно чтение, затем `brd_edit_paste_bytes(core, bytes, len,
column, plain, now, &vp)` в `coreEdit` — тот же core-путь, что у
`brd_edit_paste` после `clip_get` (`brd_edit_clip.c:664-699`, та же
санитизация `brd_sesc_sanitize_external`). Guard `count <= UInt32.max` и
`coreEdit` сохранить. Проверка пустоты — по сырым байтам, как сейчас.
Mac-хук `env.clip_get` не удалять: это часть `BrdEditEnv`, пусть и без
mac-потребителя после правки.

Тест `testPasteReadsClipboardOnce` в `test_edit_mac`: counting-backend →
`paste()` даёт ровно одно чтение, текст вставлен, column-флаг дошёл.

### 4. Child-окно не key на старте — verify, решение после живой проверки

`app/AppController.swift:179-183`: drop-ребёнок создаётся с
`activates = false`, окно получает только `orderFront`. Это записанное
решение фазы 2 («окно не делать key»,
`plan_macos_dnd_phase2_2026-12-15.md:40-44`, `:143`, `:225`); в плане
фазы 2 при этом стоит `orderFrontRegardless`, в коде — `orderFront`
(расхождение было до этапа). `dropChild` отличается не только
`NSApp.activate` (строка 200): ещё пропускает `saveViewState()` (строка
195) и управляет env-флагом (97-99).

Код не меняем до живой проверки: Cmd+Tab в drop-ребёнка, набор без клика.
Если клавиатура доходит — пункт закрыт, код оставляем. Если нет —
`makeKeyAndOrderFront` для ребёнка (приложение не активирует, только
назначает key-окно), решение фазы 2 обновить в memo/результате этапа.

### 5. Legacy argv — fix

`app/AppController.swift:822-831` принимает любой `arguments[1]` без
дефиса; служебный аргумент LaunchServices без дефиса открылся бы как
путь. Вынести разбор в `io/StartupPathPolicy.swift`:
`--open-path` — как есть, но без значения → сразу `nil`; bare-аргумент
принимается только если путь существует
(`MacFileStat.capture(...).state != .missing`; `.inaccessible` принимаем —
ошибку покажет открытие). Каталог существует → принимается (как раньше,
ошибка при открытии). Dangling symlink → `.missing` → nil. Опечатка в
bare-пути даёт пустое окно без алерта — осознанная цена legacy-ветки;
`--open-path` сохраняет алерт.

Тест `testStartupPathPolicy` в `test_session_mac`: `--open-path`
выигрывает; существующий bare-аргумент принят; несуществующий — nil;
дефисный служебный — nil; `--open-path` без значения — nil; каталог —
принят.

FS-политика: новый файл — owner `MacFileStat.capture` в
`tests/check_fs_policy_mac.cmake` (`wrap_MacFileStat.capture`); файл
добавить в app- и test-списки CMake.

### 6. Sheet без completion при закрытии окна — fix (defensive-only)

`app/DropListSheet.swift:173-179`: `finish` требует `sheetParent`; если
окно уничтожено с открытым sheet, completion не зовётся,
`AppController.dropSheet` остаётся non-nil. Через UI сценарий недостижим:
`performClose` при attached sheet — no-op, close-кнопка disabled,
`window.close()` в коде нет, закрытие последнего окна завершает
приложение. Правка защитная, на будущий программный close.

`DropListSheet.abandon()`: сначала снять `completion`, затем `endSheet`
только при `parent.attachedSheet === panel`. `AppController.closeSession()`
зовёт `abandon()` и обнуляет `dropSheet` (единая точка для window
close/terminate); отдельно из `windowWillClose` не зовём. `finish`
снимает completion всегда и зовёт callback только при живом parent.
Live-сценария нет; проверяем в общем прогоне, что quit/выход не
регрессировали.

### 7. PrintJob.destroy off-main — fix

`print/PrintController.swift:23-25` → `job.destroy()` с
`precondition(Thread.isMainThread)` в `PrintJob.destroy` (`:134-135`);
off-main деинициализация даёт trap. Ядро не main-thread-affine
(`brd_print_snapshot_release` — atomic refcount, `brd_print.c:79-84`; vmem —
mmap/madvise), конкурентов у последней ссылки нет. `destroy()` вне main
освобождает синхронно на вызывающем потоке: снять поля, освободить spans,
затем layouts, затем snapshot (порядок важен); повторный вызов — no-op.
`precondition` из `destroy` убрать; у `update`/`pageSpans` main-контракт
остаётся. AppKit-объекты в `PrintController.deinit` (`NSPrintOperation`,
`PrintView`) по-прежнему предполагают main; это отдельный контракт, не
P3.

Тест `testDestroyOffMain` в `test_print_mac` (hermetic, без `RunLoop`):
job с реальным layout уничтожается из фоновой очереди, join, поля чисты;
повторный destroy не падает.

### 8. Метаданные save — закрыт без изменений

Ограничение уже зафиксировано: `io/FileWriter.swift:8`,
`docs/ARCHITECTURE.md:173-174`, `memo/facts-macos.md:339`
(«ACL/владелец/hardlink не переносятся»). Новой записи не нужно.

### 9. Кооперативная активация — verify

`app/AppController.swift:699` — `NSApp.activate()` без
`ignoringOtherApps` (macOS 14+ кооперативна). Живая приёмка 15.12
(«N=2 — два окна, родитель сверху») подтвердила windows-путь; код не
меняем. В живом прогоне повторить N=2 и добавить N≥4 (sheet): активация
родителя нужна и для `beginSheet`.

## Тесты

- `test_session_mac`: `badgeCount`, `testMruLockUnavailable`,
  `testStartupPathPolicy`.
- `test_edit_mac`: `testPasteReadsClipboardOnce`.
- `test_print_mac`: `testDestroyOffMain`.
- CMake: `StartupPathPolicy.swift` в app- и test-списки; owner в
  `check_fs_policy_mac.cmake`.
- Гейт: `./build.sh Debug`; `ctest --test-dir build -LE perf` (**76/76**);
  strict perf `ctest --test-dir build -L perf` (**2/2**). Release/Asan —
  по указанию.

## Живая приёмка (автор, с разрешения)

1. Drop ≥2 файлов из Finder → Cmd+Tab в drop-ребёнка → набор без клика
   (решение по пункту 4).
2. Drop 2 файлов и N≥4 (sheet): родитель впереди, дети фокус не крадут.
3. Drag 1 файла (без числа), 2 файлов (число), папки (drag идёт, drop —
   notice).
4. `open -n build/bred4.app --args <existing file>` открывает файл;
   `--args <nonexistent>` даёт пустое окно без алерта.
5. Выход/Quit с открытым документом — `flo exit: 0`, Recovery пуст (лист
   sheet в этом этапе не имеет достижимого live-сценария).

## Оценка и риски

M: 7 файлов кода/тестов + 2 документа. Риски: решение по пункту 4 может
потребовать правки кода после живой проверки (тогда — отдельный маленький
fix); fs-policy owner нового файла (гейт `fs_policy_mac` поймает);
синхронный free в `destroy` — сверить порядок layouts→snapshot тестом.

## Результат реализации (2026-12-15)

- **Код:** `FileDropPolicy.badgeCount` (только `1...itemLimit`; `0` и
  `>limit` свойство не трогают); `MruStore.commit` различает недоступный
  лок (`nil`) и ошибку записи (`false`), память обновляют только
  `touch`/`touchBatch`, `remove`/`clear` при недоступном локе пропускают
  и память, и диск; `EditState.paste` читает clipboard один раз и зовёт
  `brd_edit_paste_bytes` (guard `UInt32`, `column`/`plain` сохранены);
  `StartupPathPolicy` (`--open-path` как есть, bare-аргумент — только
  существующий путь через `MacFileStat.capture`); `DropListSheet.abandon`
  + очистка `dropSheet` в `AppController.closeSession` (defensive,
  `attachedSheet === panel`); `PrintJob.destroy` без main-precondition:
  синхронное освобождение spans → layouts → snapshot на вызывающем
  потоке, повторный вызов no-op. Пункт 4 (child key) — без правки кода:
  живая проверка прошла. Пункт 8 закрыт как уже задокументированный.
- **Тесты:** `testMruLockUnavailable` (каталог на месте lock-файла:
  touch в памяти, без диска; затем запись обоих; remove/clear не трогают
  память и диск), `testStartupPathPolicy` (флаги/bare/каталог/дефолтный
  `MacFileStat`), `testPasteReadsClipboardOnce` (counting backend, column
  через EOF), `testDestroyOffMain` (фоновая очередь + join, повторный
  destroy), badge-инварианты в `testFileDropPolicy`. CMake-списки и
  owner `MacFileStat.capture` обновлены; `fs_policy_mac` зелёный.
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf`
  **76/76**; strict perf **2/2**. Счётчик ctest не менялся.
- **Живая приёмка (автор, стенд PID 38132, изолированные
  `BRED4_RECOVERY_DIR=/tmp/bred4-p3/rec` и `CFFIXED_USER_HOME`):**
  drop `a.txt`+`b.txt` в пустое окно — `a` занял текущее окно (пустой
  NoName забирает первый), `b` — новый drop-ребёнок; **Cmd+Tab в
  ребёнка `b.txt` и набор без клика — текст появился** (пункт 4 закрыт,
  `orderFront` достаточно). Drop четырёх файлов (`b–e`) в окно `a.txt` —
  sheet `Open Files` появился впереди, Cancel закрыл (пункт 9, путь
  sheet). Все процессы закрыты Quit: родитель — `flo exit: 0`, ребёнок —
  штатный `NSTerminateNow`, крашей нет, Recovery-каталог пуст, стенд
  удалён. Примечание: первая проверка Cmd+Tab попала в исходное окно
  (`a`), а не в ребёнка — проверка повторена на реальном drop-ребёнке.

