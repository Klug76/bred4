# Handoff: mac P0 — файловый цикл (disk state, save-конфликт, Reload/Reload As) — 30.11.2026

Состояние: `main` после P0, дерево чистое. План —
`docs/notes/plan_macos_file_lifecycle_2026-11-30.md`, аудит —
`docs/notes/audit_plan_macos_file_lifecycle_2026-11-30.md`. Реализованы
P0.1–P0.4, документы и живая приёмка; core/win32/tty не менялись, поэтому
Windows-гейт не требовался.

## 1. Что сделано

- **P0.1 — snapshot и кодировка.** `src/platform/mac/io/FileState.swift`:
  `MacFileStat` (state ok/missing/inaccessible, size, mtime sec/nsec),
  `capture(path)` и `capture(descriptor:)`. `DocLoader.load` открывает
  `FileHandle`, снимает `fstat` до/после чтения, проверяет
  `BRD_MAX_FILE_SIZE` до и после, делает один retry при разъехавшихся
  size/mtime; baseline — post-read stat. Каталог отсекается pre-check'ом
  (`MacFileStat.isDirectory(path)` → EISDIR: `FileHandle` на каталоге даёт
  Cocoa 512 с underlying ENOENT, а не EISDIR). `DocLoader.Loaded.disk` имеет
  default `.inaccessible` для ручных фикстур. `MacSession` хранит `disk`,
  `diskMatches`, `openChecked(path:encoding:)`; явная кодировка идёт через
  `brd_file_from_mem_force`, auto — детект + `brd_file_from_mem_enc`.
- **P0.2 — writer и конфликт.** `src/platform/mac/io/FileWriter.swift`:
  POSIX temp+rename в каталоге цели, `fchmod` по mode цели без setuid/setgid,
  write-loop, fsync файла и каталога, `realpath` сохраняет симлинк (dangling
  → ELOOP), xattr копируются best-effort; ACL/владелец/hardlink не
  переносятся. `MacSession.saveChecked(..., overwrite:)` сверяет stat только
  для `target == path` и известного baseline, бросает
  `MacSaveConflict.changed/.removed`; успех обновляет `disk`, сбрасывает
  `lastDiskNotice`, ставит saved-маркер. `AppController` ловит конфликт до
  общего `showFileError`: Reload from Disk / Save Over / Cancel (удалённый —
  Save Over / Cancel). `FileErrors`: `ELOOP → BAD_NAME`.
- **P0.3 — Reload/Reload As.** `EditState.captureReloadView`/
  `restoreReloadView` над `brd_edit_capture_reload`/`restore_reload`;
  viewport — `wrapViewport` (floor, win `win_edit_wrap_viewport`), fallback на
  `capturePersist` без `HAS_SOURCE`. `reloadDocument` создаёт новую сессию
  до закрытия старой, при dirty идёт через Save/Cancel/Don’t Save, снимает
  анкоры всех панелей и активный индекс, `install(fresh, restoreViews:
  activeIndex:)` после attach вызывает `syncWrap`, `restoreReloadView` и
  `EditView.settleAfterViewRestore` (row cache, `knownContentVersion`,
  scroll-float, status, blink/scan; без `finishCaret`). Меню File: `Reload`
  (текущая кодировка) и `Reload As ▸` (Auto-detect + `brd_enc_list`).
- **P0.4 — активация и Recent.** `src/platform/mac/io/DiskPolicy.swift`:
  `Mode.auto/.ask`, `Action.none/autoReload/askClean/askDirty/missing/
  inaccessible`; `lastNotice` — stat-снимок. `checkDiskOnActivate` на
  `windowDidBecomeKey` и `applicationDidBecomeActive`, guard
  `diskCheckInProgress` + `NSApp.modalWindow` + key window (find-панель
  пропускается). P0 default `.auto`: чистый → reload, dirty →
  Reload-and-Discard/Keep-Changes; missing → alert без Reload, inaccessible
  тихо. `MruStore.encoding(for:)` + `openRecent` через `_force`
  (невалидная/AUTO/−1 → auto). `MacLog.event` — notice в unified log + stderr.

## 2. macOS: завершение сеанса и dirty-файл

- **Штатный Quit (`⌘Q` / app menu Quit).** `applicationShouldTerminate`
  (`AppController.swift:207`) вызывает `confirmDestructiveAction`
  (`:1357`). Чистый документ → `.terminateNow`; затем
  `applicationWillTerminate` (`:199`) → `closeSession` (`:1241`) → detach
  панелей, `MacSession.close` (`MacSession.swift:266`), отчёт
  `flo exit: N live blocks` в `MacLog`.
- **Dirty-документ.** `confirmDestructiveAction` показывает Save / Cancel /
  Don’t Save:
  - **Save** → `save()` (`:621`); нет пути → Save As; успешная запись →
    `closeConfirmed = true`, terminate продолжается. Ошибка записи, отмена
    Save As или save-конфликт с Cancel → quit отменяется, окно остаётся.
  - **Don’t Save** → `closeConfirmed = true`, изменения выбрасываются,
    terminate продолжается (recovery/снапшота на mac нет).
  - **Cancel** → quit отменяется.
- **Save-конфликт во время quit.** В диалоге: Save Over пишет и quit
  продолжается; Reload from Disk перечитывает файл, но `reloadDocument`
  возвращает false, `save()` → false, quit отменяется — окно остаётся
  открытым с диском-версией (правки потеряны осознанно); Cancel отменяет
  quit. Это win-паритет «Reload прерывает save».
- **Закрытие окна.** `windowShouldClose` (`:203`) делает тот же
  `confirmDestructiveAction`; `closeConfirmed` не даёт спросить второй раз,
  когда закрытие идёт в рамках terminate. `applicationShouldTerminateAfter
  LastWindowClosed` (`:211`) = true: закрытие последнего окна завершает
  приложение; `windowWillClose` уже вызвал `closeSession`, второй вызов в
  `applicationWillTerminate` — no-op (сессия nil, `MacSession.close`
  идемпотентен).
- **Нештатное завершение.** `SIGTERM`/`SIGKILL`, падение процесса и
  принудительное убийство **не проходят** через `applicationShouldTerminate`
  и `applicationWillTerminate`: dirty-буфер теряется без вопроса, `flo exit`
  не печатается. На mac нет recovery/autosave (в отличие от win); P0 это не
  менял. Штатный logout macOS обычно посылает приложению quit-событие и
  даёт отработать `applicationShouldTerminate`, но это не гарантия для
  `kill`/краша. Живой пример: экземпляр, снятый `kill -TERM` после
  приёмки, не оставил финального `flo exit`.
- **Что это значит для dirty-файла.** Dirty-документ защищён только
  штатным quit/close-путём: пользователь видит Save/Cancel/Don’t Save. При
  Don’t Save или нештатном завершении правки не сохраняются никуда. Save
  поверх внешне изменённого файла требует явного Save Over. Если нужен
  session-end snapshot/восстановление — это отдельный проект (posix_spawn/
  env handoff в win-модели, mac-план M9 backlog), не P0.

## 3. TTY: паритет P0

TTY-линия уже имела большую часть P0 до этого среза; mac догонял её.

| P0-пункт | mac после P0 | tty |
|---|---|---|
| Disk baseline | `MacFileStat` с `fstat` того же fd, retry, baseline после чтения | `TtySession.disk` из `fstat` того же fd в `tty_file_read_bytes` (`tty_file_io.c:24-56`), refresh после save (`tty_session.c:305`); retry нет |
| Внешнее изменение при активации | да, `windowDidBecomeKey` + `applicationDidBecomeActive`, auto clean/ask dirty | **нет** — только проверка перед save (`tty_session_save_flow`, `tty_session.c:323`); focus-in/activation в tty не реализованы |
| Save-конфликт | NSAlert Reload / Save Over / Cancel | inline confirm `y=Save Over, n=Reload, Esc=Cancel` (`tty_render.c:456`, `tty_keys.c:497-512`) |
| Reload | `Reload` + `Reload As ▸`; raw-source anchors, floor-viewport | `Reload` только (`tty_session.c:374`), auto-детект, `capturePersist`/`restorePersist` без source anchor; dirty-confirm `y=discard/n=cancel` (`TTY_CONFIRM_RELOAD`) |
| Recent encoding | `MruStore.encoding(for:)`, open через `_force` | **нет** — `tty_session_open_file` всегда `brd_file_from_mem` (auto); `brd_mru_touch(..., NULL)` кодировку не пишет; per-file lang в MRU есть |
| Writer | temp+rename, mode, symlink, fsync, xattr best-effort | `tty_file_write_atomic` (`tty_file_io.c:106-165`): mode, symlink, fsync; **xattr нет** |
| Удалённый файл | activation alert + save conflict removed | save-time changed: `y` пересоздаёт, `n` уходит в reload и падает `Cannot open file (file not found)`; activation alert нет |
| lastNotice/реентерабельность | `lastDiskNotice` + `diskCheckInProgress` | не нужен: проверка только в save, confirm — модальный режим tty |
| Завершение с dirty | graceful Save/Cancel/Don’t Save; SIGTERM без prompt | Ctrl+Q/Exit: dirty-confirm y=save/n=quit/Esc=cancel (`tty_keys.c:364-370`); SIGHUP/SIGTERM/SIGINT ставят `quit` и идут в leave-path без вопроса, печатают `flo exit` (`tty_app.c:147-152,366`) |

**Вывод по tty.** У tty уже есть disk baseline, save-конфликт, Reload с
сохранением вида, mode/symlink writer и dirty-confirm при выходе. Для
полного паритета с mac P0 не хватает: проверки диска при фокусе/активации
(нужен terminal focus reporting или иной триггер), Recent-кодировки,
`Reload As` с кодировками и raw-source reload-анкоров. Это отдельный
tty-срез; core-изменений не требует (MRU уже хранит `encoding`, reload-
анкоры в core есть), кроме решения о focus-событиях. Session-end при
сигнале у tty осознанно не спрашивает (терминал уже умирает), но и не
восстанавливает dirty-буфер.

## 4. Инварианты и ловушки

- **Explicit encoding → только `_force`.** `_enc` отдаёт BOM приоритет над
  запрошенной кодировкой; `_force` трактует чужой BOM как данные. AUTO/−1 не
  проходит `brd_enc_is_valid` — маппить в nil.
- **Baseline и байты — один дескриптор.** `Data(contentsOf:)` + path-stat
  запрещён; каталог проверять до `FileHandle` (иначе Cocoa 512/ENOENT).
- **Save-конфликт — в `MacSession.saveChecked`.** Проверка только в
  `AppController.save()` обходится `saveAs`/`write`; Save As на новый путь
  конфликт не проверяет, на тот же — проверяет.
- **Reload: floor-viewport и без `finishCaret`.** `restore_reload` уже
  reveal'ит focused/wrap; лишний `finishCaret` сдвинет неактивную панель.
  `install` при `restoreViews` не трогает MRU-восстановление первой панели и
  сохраняет MRU после восстановления.
- **`lastDiskNotice` ставится до UI** (Keep/Not Now/missing/inaccessible), и
  сбрасывается успешным save; иначе повторный вопрос или пропуск нового
  изменения. `diskCheckInProgress` + `modalWindow` гасят реентерабельность.
- **`MacSession.close` на reload** печатает `flo exit` закрытой сессии — это
  диагностика, не выход приложения.
- **Пустой файл:** `DocLoader` создаёт doc без `BrdFile`, поэтому явная
  кодировка на нулевом файле не усыновляется (остаётся UTF-8). Не входило в
  P0; учитывать при жалобах на Reload As пустого файла.
- **Path identity:** конфликт сравнивает `target == path` строками; алиасы/
  симлинки, выбранные через Save As как другой путь, не сверяются. Win ведёт
  себя похоже.

## 5. Тесты и гейты

- Debug: `./build.sh Debug`, полный `ctest --test-dir build -LE perf` —
  **58/58**.
- Asan: `./build.sh DebugAsan`, `ctest --test-dir build/DebugAsan -LE perf` —
  **48/48**. Swift-таргеты в Asan-дерево не входят, поэтому writer/policy им
  не покрыты; для Swift — Debug-тесты + `leaks --atExit` при необходимости.
- `fs_policy_mac` обновлён: `FileState`/`FileWriter` — stat-владельцы,
  `FileWriter` — write-владелец, tokens `stat(`, `mkstemp(`, `fchmod(`,
  `rename(`, `unlink(`, `fsync(`, `listxattr(`, `getxattr(`, `setxattr(`.
- Новые проверки в `tests/test_session_mac.swift`: stat ok/missing/change,
  explicit cp1251 + foreign BOM, baseline, save-конфликт changed/removed,
  overwrite/baseline, Save As на тот же/новый путь, symlink/mode/user xattr,
  dangling symlink, reload-анкор, policy-матрица, MRU encoding.
  `tests/test_file_errors_mac.swift`: `ELOOP → BAD_NAME`.

## 6. Живая приёмка (30.11)

Разрешение автора получено; приложение запускалось на
`/tmp/bred4-p0-live/accept.txt`, закрыто по PID. Проверено: открытие
фикстуры; внешняя правка + реактивация → auto reload (лог
`reload on activate`, содержимое обновилось, старый пул `flo exit: 0`); dirty
+ внешняя правка + File → Save → диалог Reload/Save Over/Cancel; Save Over
записал буфер и снял dirty; Cancel оставил диск; Reload from Disk перечитал
файл и сохранил каретку по source anchor; удаление файла + реактивация →
alert «The file was deleted on disk.». Не проверялись живьём: Reload As по
кодировкам, Recent-кодировка, dirty-промпт активации, symlink/mode (тесты).
CUA на машине не доставляет модификаторные аккорды; меню/листы — через
AX-индексы, накопленные модальные окна пришлось снимать по PID.

## 7. Остаточные ограничения

- TOCTOU между stat-проверкой и rename (как у win).
- xattr best-effort; ACL/владелец/hardlink не переносятся (у tty xattr тоже
  нет, symlink/mode есть).
- Auto reload без тоста; транзиентные сообщения — P2.
- MRU-кодировка может дать mojibake при внешней перекодировке — осознанный
  win-паритет.
- Пустой файл не усыновляет явную кодировку (см. §4).
- Нет mac recovery/autosave; SIGTERM/краш теряет dirty-буфер без prompt.

## 8. Дальше

1. **P1 (следующий срез):** bracket highlight (core уже считает пары, mac
   гасит их в `EditState.swift:151`), Go to Line, double/triple click,
   focus other pane, delete line. Всё — оболочка над готовым core.
2. **TTY-паритет P0 (опционально):** activation/focus check, Recent encoding,
   Reload As, reload source anchors. Core не обязателен.
3. **P2:** find history/wrap toggle/Replace All confirm, context menu,
   transient status messages, tab size/indent, Save As EOL, per-type tips,
   Finder-open/DnD.
4. **P3:** recovery/crash snapshot — отдельный проект.

## 9. Файлы и команды

Новые: `src/platform/mac/io/FileState.swift`, `FileWriter.swift`,
`DiskPolicy.swift`. Изменены: `DocLoader.swift`, `MacSession.swift`,
`AppController.swift`, `EditState+Persist.swift`, `EditView.swift`,
`MacLog.swift`, `MruStore.swift`, `FileErrors.swift`, `CMakeLists.txt`,
`tests/check_fs_policy_mac.cmake`, `tests/test_session_mac.swift`,
`tests/test_file_errors_mac.swift`, `docs/keys_mac.md`,
`docs/ARCHITECTURE.md`, `memo/facts-macos.md`, `memo/log-macos.md`.

```sh
./build.sh Debug
ctest --test-dir build -LE perf
./build.sh DebugAsan
ctest --test-dir build/DebugAsan -LE perf
```

Запуск `bred4.app` — только с явного разрешения автора; закрывать
экземпляр по PID.
