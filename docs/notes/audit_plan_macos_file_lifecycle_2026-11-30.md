# Аудит плана P0 (macOS, файловый цикл) — 30.11.2026

Проверен `plan_macos_file_lifecycle_2026-11-30.md` против кода на `HEAD`
(5dcce49), API ядра и фактических гейтов mac-линии. Метод: каждый пункт
плана сверен с источником (`MacSession.swift`, `DocLoader.swift`,
`AppController.swift`, `EditView.swift`, `EditState*.swift`, `brd_edit_state.c`,
`brd_file.c`, `win_doc_load.c`, `win_session.c`, `tty_session.c`,
`check_fs_policy_mac.cmake`, `CMakeLists.txt`), отдельно проверено поведение
Foundation atomic write на этой машине. Blocker'ов нет; 8 major-замечаний и
6 minor; план исправлен (список правок — §5).

## 1. Итог

Границы среза выбраны верно: это единственный оставшийся на mac класс
«молча потерять чужие изменения», и он закрывается без правок core. Но в
редакции до аудита были небезопасные места: snapshot байтов и stat брались
разными операциями; явная кодировка могла уйти в `_enc` вместо `_force`;
save-конфликт проверялся не на всех путях записи; reload переиспользовал
`install`, который восстанавливает только первую панель и сохраняет MRU до
восстановления вида; `finishCaret` после restore сдвигал бы неактивную панель.
Всё это исправлено в плане; открытые вопросы Q1–Q7 закрыты.

## 2. Закрытие открытых вопросов

- **Q1 — snapshot: `FileHandle` + `fstat`, не `Data(contentsOf:)` + stat пути.**
  `Data(contentsOf:)` и последующий `stat` — две операции; запись между ними
  даёт baseline, не соответствующий прочитанным байтам, и следующая проверка
  не увидит изменение. Win снимает `BY_HANDLE_FILE_INFORMATION` с того же
  дескриптора, которым читал (`win_file_io.c:35-60`). Решение: открыть
  `FileHandle`, снять `fstat`, проверить `BRD_MAX_FILE_SIZE`, прочитать,
  снять `fstat` после; если size/mtime разъехались — один retry; baseline —
  post-read `fstat`. `readToEnd()` после size-guard; повторная проверка
  размера после чтения (файл мог вырасти).
- **Q2 — явная кодировка: `brd_file_from_mem_force`, auto `_enc`.**
  `_enc` отдаёт BOM приоритет над переданной кодировкой, `_force` трактует
  чужой BOM как данные (`brd_file.c:226-243`). Win различает ровно так
  (`win_doc_load.c:17-25`); Reload As, Reload и Recent-кодировка обязаны идти
  через `_force`. `BRD_ENC_AUTO` = −1 не проходит `brd_enc_is_valid`, значит
  вызывающий код обязан маппить AUTO/`-1` в nil/auto.
- **Q3 — save-конфликт проверяется в `MacSession.saveChecked`.**
  Проверка только в `AppController.save()` обходится `saveAs`/`write`
  (`AppController.swift:474-500,560`), включая Save As на тот же путь, и
  любым будущим вызывающим. Решение: `saveChecked(..., overwrite: Bool = false)`
  проверяет `target == path` и известный baseline; бросает типизированный
  `MacSaveConflict` (`changed`/`removed`); `overwrite: true` пропускает
  проверку. Контроллер только презентует и повторяет запись. Save As на новый
  путь конфликт не проверяет — его подтверждает `NSSavePanel`.
- **Q4 — reload: `restore_reload` + wrap-viewport (floor), без `finishCaret`.**
  `brd_edit_restore_reload` → `es_restore_source` → `es_restore_view` уже
  делает reveal только для focused/wrap (`brd_edit_state.c:6070-6125`);
  дополнительный `finishCaret` (`brd_edit_state.c:694-699`) вызвал бы
  `ensure_caret_visible` для неактивной панели. Viewport — `wrapViewport`
  (cells = ширина пола), как win `win_edit_wrap_viewport` (`win_edit_edit.c:31-35`),
  не `coreViewport` (floor + 1). Перед restore нужен `setWrap`/`syncWrap` на
  новом документе; `attach` уже зовёт `setWrap`, но `syncWrap` с реальной
  шириной панели надо вызвать явно. После restore — settle без reveal.
- **Q5 — writer: symlink и mode обязательны; xattr best-effort; ACL/owner/hardlink
  — ограничения.** Проверено на этой машине: `Data.write(.atomic)` сохраняет
  mode 0644, но заменяет симлинк обычным файлом и теряет пользовательский
  xattr. TTY пишет в `realpath` цели и переносит mode (`tty_file_io.c:106-165`).
  Решение: POSIX writer, temp в каталоге цели, `fchmod` по mode цели (setuid/
  setgid снимаются), `fsync` файла и каталога, `rename`; xattr копировать
  best-effort (`listxattr`/`getxattr`/`setxattr`, ошибки не валят save), с
  тестом на `user.*`; ACL/владелец/жёсткие ссылки вне P0, записать в факты.
  Dangling symlink — явная ошибка, а не замена ссылки файлом.
- **Q6 — активация: `windowDidBecomeKey` + `applicationDidBecomeActive`,
  один guard.** Текущий `windowDidBecomeKey` обслуживает только find-панель
  (`AppController.swift:181-186`). Оба хука идут в один
  `checkDiskOnActivate()`, защищённый `diskCheckInProgress`, проверкой
  `NSApp.modalWindow`/key window и `lastDiskNotice` (снимок stat, не bool).
  `lastNotice` ставится до показа UI — иначе TaskDialog/NSAlert-реентерабельность
  повторит вопрос (win делает то же: `win_main_mru.c:192-204`). Удалённый файл
  на активации не предлагает Reload (его не существует) — только
  информационный alert; Save Over живёт в save-конфликте.
- **Q7 — кодировка из MRU: win-паритет, риск принят.** Win передаёт
  `e.encoding` в явную загрузку (`win_main_mru.c:138-158`); внешняя
  перекодировка даёт mojibake. Решение: так же, но логировать фактическую
  кодировку после open; для невалидной/AUTO/`-1` — авто. «Open with Auto-detect»
  в Recent — отдельный UX-вопрос, не P0.

## 3. Находки

### P0-A (major, план исправлен) — snapshot и baseline

План до аудита оставлял Q1 открытым и допускал `Data(contentsOf:)` + stat
пути. Это главный дефект среза: baseline может не соответствовать байтам, и
изменение между чтением и stat будет пропущено при следующей активации.
Исправлено на `FileHandle`/`fstat` с retry и post-read baseline. Проверить,
что `readToEnd()` не выходит за `BRD_MAX_FILE_SIZE` и что ошибки `fstat`/
`read` уходят в `NSError` с POSIX-кодом (существующий `FileErrors` их
маппит).

### P0-B (major, план исправлен) — явная кодировка и BOM

План в P0.1 уже писал `_force`, но Q2 оставался открытым; зафиксировано
окончательно. Отдельный нюанс: если явная кодировка совпадает с BOM,
`_force` BOM съедает; если не совпадает — BOM становится данными (win-
паритет). Это надо отразить в тесте, иначе легко «исправить» обратно на
`_enc`.

### P0-C (major, план исправлен) — место save-конфликта

`saveAs` вызывает `write` напрямую (`AppController.swift:481-500,560-608`), а
`write` — общий путь save/saveAs (`560-608`). Проверка только в `save()`
пропускает Save As на тот же путь и будущих вызывающих. Перенесено в
`MacSession.saveChecked` с `overwrite`; контроллер ловит `MacSaveConflict`
до общего `showFileError`. Тест обязан покрыть и normal Save, и Save As на
тот же путь, и Save As на новый.

### P0-D (major, план исправлен) — порядок restore

План до аудита допускал `restorePersist` + `finishCaret`. Для активной панели
это выглядит безобидно, для неактивной — сдвигает скролл к каретке (win этого
не делает: `restore_view_tail` reveal'ит только focused/wrap,
  `win_edit_ctl.c:320-329`). Исправлено: после `restore_reload` никакого
`finishCaret`; settle обновляет только row cache, `knownContentVersion`,
scroll-float'ы, status, blink/scan и `needsDisplay`.

### P0-E (major, план исправлен) — `install`, MRU и активная панель

`install` (`AppController.swift:975-1019`) сейчас: сохраняет MRU старого вида
(976), восстанавливает MRU только первой панели (1009-1014), делает активной
первую (1006) и сохраняет MRU до кастомного restore (1013). Для reload это
даст неверный MRU и сброшенный активный pane. Исправлено параметрами
`restoreViews`/`activeIndex`: при reload MRU-ветка первой панели не
используется, каждая панель получает свой reload-анкор, активная панель
восстанавливается после attach, финальный `saveViewState` — после restore.
Для обычного Open поведение остаётся прежним.

### P0-F (major, план исправлен) — writer и симлинк

Проверка на этой машине: `Data.write(.atomic)` в symlink заменяет ссылку
обычным файлом (target не трогается), mode сохраняет, пользовательский xattr
теряет. TTY уже решает symlink+mode (`tty_file_io.c:113-129`). План теперь
требует POSIX writer с resolved target; xattr — best-effort с тестом;
ACL/owner/hardlink — документированные ограничения. Dangling symlink — ошибка
`ELOOP`/`ENOENT`; в `FileErrors.posixKind` нет `ELOOP` — добавить маппинг
(кандидат `BRD_FILE_ERR_BAD_NAME`) и тест, иначе пользователь увидит
`system error 62`.

### P0-G (major, план исправлен) — активация, реентерабельность, missing

Одного `windowDidBecomeKey` мало для переносимого поведения: при возврате
активности key-окно может уже не менять key-статус; добавлен
`applicationDidBecomeActive`. Оба хука должны делить один guard. Промпт
ставится до UI; `NSAlert.runModal` реентерабелен по отношению к активации.
Удалённый файл нельзя Reload'ить — нужен отдельный информационный путь.
`lastDiskNotice` как stat-снимок (а не bool win) позволяет снова спросить
после следующего изменения и не спрашивать после Keep/Not Now.

### P0-H (major, план исправлен) — MRU encoding API и риск

`MruStore` хранит `encoding` (`MruStore.swift:47-58`), но метода чтения нет;
`openRecent` (`AppController.swift:254-269`) его игнорирует. Добавить
`encoding(for:)` с тем же case-insensitive сравнением, что `view(for:)`;
`-1`/AUTO/невалидное — auto. Риск mojibake при внешней перекодировке принят
как win-паритет и должен быть записан в факты, а не «исправлен» скрытым
fallback'ом.

### P0-I (minor, учтено) — логирование и pool exit

В плане было «логировать фактическую кодировку», но у mac нет общего
логгера: `MacLog` умеет только OOM и pool exit (`MacLog.swift:11-52`).
Либо добавить минимальный `MacLog.event` (notice в unified log + stderr),
либо убрать обещание логирования. Рекомендация: добавить `MacLog.event` в
P0.1/P0.4 — он же пригодится для reload/save-conflict строк. `MacSession.close`
на каждом reload печатает `flo exit` (`MacSession.swift:242-255`); это
осознанно оставить (диагностика утечек), но в логе отразить, что строка
относится к закрытой сессии reload, а не к выходу приложения.

### P0-J (minor, учтено) — политика FS и CMake

Новые Swift-файлы обязаны попасть в оба списка CMake: app
(`CMakeLists.txt:315-344`) и тесты (`372-399`). FS-политика — token-based:
`stat(`, `write(`, `rename(`, `listxattr(` она не ловит, поэтому
`FileState.swift`/`FileWriter.swift` надо явно внести в owner-списки
чтения/записи (`check_fs_policy_mac.cmake:24-31`) и оставить комментарий,
что POSIX-вызовы разрешены только этим двум модулям. `DiskPolicy.swift` FS
не трогает и в owners не нужен.

### P0-K (minor, учтено) — тестовые фикстуры

`DocLoader.Loaded` — memberwise struct; добавление `disk` сломает
`test_session_mac.swift:129` (ручная сборка `Loaded`). Либо обновить
фикстуру, либо дать `disk` значение по умолчанию (`.inaccessible`) и
передавать реальный stat только из `DocLoader.load`. Предпочтительно второе:
меньше правок в тестах, а «неизвестный baseline» безопасно отключает
конфликт. Для явного теста stat — отдельный кейс.

### P0-L (minor, учтено) — Asan не покрывает Swift

Asan-дерево не создаёт Swift-таргеты (`BRED4_ASAN` guard в CMake), поэтому
новый Swift-код санитайзером не проверяется. Гейт: Debug + полный ctest,
`leaks --atExit` на `test_session_mac`; Asan-прогон остаётся регрессом C/tty.
Не записывать «Asan 48/48» как доказательство для writer/policy.

### P0-M (minor, учтено) — диалоги и dirty-сценарии

- Save-конфликт Reload из диалога сохраняет win-поведение: save возвращает
  false, закрытие окна прерывается; это надо явно описать в keys/facts.
- Reload из save-конфликта при dirty теряет правки; текст диалога должен это
  говорить («Reload from Disk (discards your changes)»), в отличие от
  win-текста.
- Ручной Reload при dirty идёт через `confirmDestructiveAction` (Save/
  Cancel/Don't Save), как win `prompt_save_changes`; активационный промпт —
  прямой «Reload and Discard / Keep Changes».
- `lastDiskNotice` ставится и при «Not Now/Keep», и при missing-alert, иначе
  вопрос повторится на следующей активации без нового изменения.

### P0-N (minor, учтено) — тест reload-анкора

В core уже есть тесты `brd_edit_capture_reload`/`restore_reload`
(`tests/test_edit_state.c:3499-3593`); mac не должен дублировать семантику
ядра. Достаточно одного интеграционного кейса: изменить префикс файла
(вставка строк), чтобы логическая строка уехала, и проверить, что Swift-
обёртка передаёт floor-viewport и восстанавливает каретку по source offset,
а не по старой логической строке.

## 4. Что проверено в коде

- `MacSession`: нет stat; `saveChecked` — `Data.write(.atomic)`
  (`MacSession.swift:267-293`); `close` логирует pool exit (242-255);
  `dirty` — core-правило (70).
- `DocLoader`: только авто-детект, `Data(contentsOf:)`, `_enc`
  (`DocLoader.swift:24-52`); `Loaded` — memberwise (pool/file/doc).
- `AppController`: `openRecent` игнорирует encoding (254-269); `save`/
  `saveAs`/`write` (474-608); `install` (975-1019); `windowDidBecomeKey`
  только find-панель (181-186); меню File без Reload (1262-1283).
- `EditState+Persist`: `capturePersist`/`restorePersist`, wrap-viewport floor
  (`108-127`); `EditState.finishCaret` (479-483); viewport-конвенции
  (254-267).
- `EditView`: `attach` сбрасывает состояние (111-133); `refreshAfterFind`
  делает `finishCaret` (581-593); `pullScrollFromState` (709-713).
- Core: `brd_edit_capture_reload`/`restore_reload` (6407-6468),
  `es_restore_view` reveal-правило (6070-6125), `brd_edit_swap_doc` (6367-6402),
  `_enc`/`_force` (`brd_file.c:226-243`).
- Win/tty-эталоны: `win_session_activate_action`/`disk_matches`
  (`win_session.c:459-485`), `win_main_mru.c:138-204`, `win_doc_load.c:17-25`,
  `tty_session.c:314-397`.
- Foundation atomic write: mode сохраняется, symlink заменяется, `user.*`
  xattr теряется (проба на этой машине, `/tmp`).
- Политики/CMake: владельцы FS (`check_fs_policy_mac.cmake:24-31`), два
  списка Swift-исходников (`CMakeLists.txt:315-344,372-399`), Asan guard.

## 5. Что исправлено в плане

1. Q1: `FileHandle` + `fstat` до/после, retry, baseline post-read; проверка
   лимита до и после.
2. Q2/Q4: окончательно зафиксированы `_force` для явной кодировки, floor-
   viewport и запрет `finishCaret` после restore.
3. Q3: конфликт перенесён в `MacSession.saveChecked(overwrite:)`, добавлены
   Save As на тот же путь и typed error.
4. Q4/E: `install` получает `restoreViews`/`activeIndex`; MRU сохраняется
   после восстановления; активная панель восстанавливается.
5. Q5/F: writer с realpath/fchmod/fsync; xattr best-effort; ACL/owner/hardlink
   — ограничения; dangling symlink — ошибка; `ELOOP` в `FileErrors`.
6. Q6/G: два хука активации, guard, `lastDiskNotice` до UI, missing — только
   информационный alert.
7. Q7/H: MRU encoding через `_force`, `-1`/AUTO → auto, риск mojibake принят.
8. Добавлены: `MacLog.event` (или отказ от логирования), `DocLoader.Loaded`
   default disk для фикстур, тест reload-анкора, FS-policy/CMake, Asan-
   ограничение, уточнённые dirty-тексты.

## 6. Гейты и Windows

- Базовая линия до правок: `./build.sh Debug`, `ctest --test-dir build
  -LE perf` — ожидается 58/58 (по журналу 30.11; перепроверить на `HEAD`).
- После каждого среза — сборка + целевые тесты; в конце — полный набор.
- `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf` —
  регресс C/tty (Swift в Asan-дерево не входит); `leaks --atExit` на
  `test_session_mac`.
- Windows-гейт не требуется: core/win32/tty не меняются. Если появится
  core-правка (например, общий disk-policy или lex-notice) — отдельный план
  и `gate.bat` на Windows-машине.

## 7. Остаточные риски

- **TOCTOU:** между stat-проверкой и rename файл может измениться снова;
  полностью закрывается только блокировкой/`O_EXCL`-политикой, которой нет
  у win/tty. Принято как остаточный риск.
- **Сеть/съёмные тома:** `stat` может врать; EACCES трактуется как
  inaccessible (без промпта), ENOENT — как removed.
- **MRU-кодировка:** mojibake при внешней перекодировке — осознанный
  win-паритет.
- **Auto-reload без тоста:** изменение видно по содержимому; транзиентные
  сообщения — P2.
- **xattr/ACL/owner/hardlink:** xattr best-effort, остальное — ограничения;
  tty ведёт себя так же по xattr, но сохраняет symlink/mode.
- **Undo после Reload:** сбрасывается (новая сессия); selection не
  сохраняется, каретка/скролл сохраняются reload-анкором.
