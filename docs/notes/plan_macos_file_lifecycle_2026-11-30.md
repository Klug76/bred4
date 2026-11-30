# План P0 (macOS): файловый цикл — внешние изменения, save-конфликт, Reload/Reload As — 30.11.2026

Цель среза: mac перестаёт быть единственной целью, которая молча перезаписывает
более новый файл. Срез закрывает обнаружение внешних изменений, конфликт при
сохранении, Reload/Reload As с сохранением вида и восстановление «запрошенной»
кодировки из Recent. Ядро не меняется — вся работа в Swift-оболочке и
платформенном FS-слое.

**Ревизия 2 (после аудита).** Открытые вопросы Q1–Q7 закрыты в
`audit_plan_macos_file_lifecycle_2026-11-30.md`; решения §3, срезы P0.1–P0.4,
тест-матрица и риски обновлены. Блокеров нет.

## 0. Границы и инварианты

**В scope:**

- disk state (`stat`) у открытого документа и проверка при активации окна;
- save-over-newer guard с явным выбором Reload / Save Over / Cancel;
- File → Reload и File → Reload As (Auto-detect + список кодировок);
- per-pane восстановление каретки/скролла после reload (reload-анкоры ядра);
- Recent: открытие с кодировкой, сохранённой в MRU;
- atomic save, сохраняющий симлинк и mode цели (xattr — best-effort, см. Q5).

**Вне scope (отдельные срезы):**

- Finder-open/DnD, Save As EOL, per-file язык, настройка `reload_on_activate`,
  транзиентные сообщения/тосты, recovery, tab size/indent, context menu;
- любые правки core, win32 и tty. Если в ходе реализации окажется, что нужен
  core-API — срез останавливается и выносится в отдельный план с win-гейтом.

**Инварианты:**

- новая сессия создаётся до закрытия старой: ошибка open/reload не должна
  оставить приложение без документа;
- `brd_doc_mark_saved` вызывается только после успешной записи;
- при неудачной записи метаданные сессии (path/encoding/BOM/baseline) не
  меняются, документ остаётся dirty;
- все новые тесты — герметичные: temp-каталоги, никаких NSApplication/NSAlert/
  NSPasteboard; UI-диалоги остаются тонкой презентацией поверх чистых функций.

## 1. Аудит швов (по коду 30.11)

- **`MacSession` не хранит disk state.** Полей stat нет (`MacSession.swift:11-31`),
  `saveChecked` пишет `Data.write(.atomic)` без сверки с диском
  (`MacSession.swift:267-293`); `windowDidBecomeKey` обслуживает только
  find-панель (`AppController.swift:181-186`). Win для сравнения:
  `WinSession.meta.disk` + `win_session_activate_action` (`win_session.c:459-485`),
  проверка при активации — `win_main_mru.c:192-204`, конфликт при save —
  `win_main_save.c:237-262`. TTY: baseline `TtySession.disk` и проверка перед
  save (`tty_session.c:314-331`), Reload — `tty_session.c:375-397`.
- **Загрузка mac всегда авто-детектит.** `DocLoader.load` делает
  `Data(contentsOf:)` и `brd_file_from_mem_enc` с детектом
  (`DocLoader.swift:24-52`); выбора кодировки и stat-снимка нет.
  Win различает auto и explicit: `brd_file_from_mem_enc` для auto,
  `brd_file_from_mem_force` для явной кодировки (`win_doc_load.c:17-25`).
  BOM в `_enc` побеждает переданную кодировку, в `_force` — чужая кодировка
  трактует BOM как данные (`brd_file.c:226-243`).
- **Reload-анкоры в ядре готовы.** `brd_edit_capture_reload` /
  `brd_edit_restore_reload` (`brd_edit_state.h:444-450`,
  `brd_edit_state.c:6407-6468`) сохраняют raw-source offsets, переживают
  смену кодировки и падение в persist-fallback. Win-обёртки передают layout
  viewport (floor, `visible_cells - 1`): `win_edit_ctl.c:368-389`,
  `win_edit_edit.c:31-35`.
- **`brd_edit_swap_doc`** (`brd_edit_state.h:216`) сбрасывает каретку,
  выделение, anchors, wrap-анкор и clamp'ит скролл; display-флаги
  (invisibles/crosshair/wrap/vspace) сохраняет. Для reload он не обязателен:
  mac создаёт новую сессию на новый документ.
- **`install`** (`AppController.swift:975-1019`) уже умеет заменить сессию:
  detach старых панелей, закрытие старой сессии, attach новых state'ов,
  перенос display-флагов. Но MRU-view восстанавливает только первой панели
  (`1009-1014`), активной делает первую, а `saveViewState()` вызывается до
  восстановления вида.
- **`EditView.attach`** (`EditView.swift:111-133`) сбрасывает scroll-float'ы,
  wrap, row cache, find highlights, focus и scan timer; `finishCaret`
  (`EditState.swift:479-483`) вызывает `brd_edit_finish_caret`, который
  делает reveal. Для неактивной панели после reload это неверно (win
  `restore_view_tail` делает reveal только focused/wrap).
- **MRU хранит кодировку, но `openRecent` её не использует.**
  `saveViewState` передаёт `session.encoding` (`AppController.swift:1113-1117`),
  `MruStore.touch` пишет её (`MruStore.swift:47-58`), `openRecent` открывает
  через авто-детект (`AppController.swift:254-269`). Win берёт `e.encoding`
  из MRU и открывает явно (`win_main_mru.c:138-158`).
- **FS-политика mac.** Владельцы: чтение — `DocLoader`, запись — `MacSession`,
  состояние — `MruStore`/`SettingsStore` (`check_fs_policy_mac.cmake:24-31`).
  Новые FS-модули обязаны быть добавлены в эти списки; CMake держит Swift-
  исходники в двух списках — app (`CMakeLists.txt:315-344`) и тесты
  (`372-399`).
- **Базовая линия гейтов (30.11):** Debug `ctest -LE perf` — 58/58, Asan-
  дерево — 48/48 (Swift-таргеты в Asan не создаются). Перед началом
  перепроверить на текущем `HEAD`.

## 2. Базовые проектные решения

1. **Reload = новая сессия, не `swap_doc`.** Старая сессия закрывается после
   успешной загрузки новой; панели переподключаются к новому state. Undo
   сбрасывается — это ожидаемая семантика reload.
2. **Disk baseline — `MacFileStat`** (exists/size/mtime) в `MacSession`;
   сравнение по всем полям. Baseline обновляется после успешного save.
3. **Save-конфликт — typed error** из `MacSession.saveChecked`; контроллер
   только показывает диалог и повторяет запись с `overwrite`.
4. **Проверка при активации — чистая `MacDiskPolicy`** + `lastDiskNotice`
   (снимок stat, а не bool), чтобы не спрашивать повторно о том же изменении.
5. **Recent encoding — явная кодировка из MRU**, при невалидной/AUTO — авто.
6. **Atomic writer** — POSIX temp+rename, mode цели, resolved symlink target;
   xattr — best-effort, ACL/владелец/hardlink — ограничения (Q5).
7. **Тесты** — в `test_session_mac.swift` (temp FS, без AppKit) плюс чистые
   policy-тесты; UI-путь проверяется ручной приёмкой автора.

## 3. Решения после аудита (Q1–Q7)

- **Q1 — snapshot из одного дескриптора.** `DocLoader` открывает
  `FileHandle`, снимает `fstat` до и после чтения, проверяет
  `BRD_MAX_FILE_SIZE` до и после, при разъехавшихся size/mtime делает один
  retry; baseline — post-read `fstat`. `Data(contentsOf:)` + stat пути
  запрещены: запись между чтением и stat даёт baseline не тем байтам.
- **Q2 — явная кодировка только через `_force`.** Auto/AUTO/nil идут через
  `brd_detect_no_bom` + `_enc`; Reload/Reload As/Recent — через `_force`.
  Следствие: чужой BOM при явной кодировке — данные, а не BOM (win-паритет).
- **Q3 — save-конфликт в `MacSession.saveChecked(..., overwrite:)`.**
  Проверка `target == path` и известного baseline; `MacSaveConflict
  {changed, removed}`; `overwrite: true` пропускает. `AppController.save`
  недостаточно: `saveAs`/`write` обходят его, включая Save As на тот же путь.
  Save As на новый путь конфликт не проверяет — его подтверждает панель.
- **Q4 — reload через `restore_reload`, floor-viewport, без `finishCaret`.**
  Viewport — `wrapViewport` (cells = ширина пола), как win
  `win_edit_wrap_viewport`. Перед restore — `setWrap`/`syncWrap` на новом
  документе; после — settle (row cache, `knownContentVersion`, scroll-float,
  status, blink/scan), без reveal. Если capture reload не удался — fallback
  на `capturePersist` без `HAS_SOURCE`.
- **Q5 — writer: symlink и mode обязательны, xattr best-effort.**
  POSIX temp+rename, resolved symlink target, `fchmod` по mode цели (setuid/
  setgid сняты), `fsync` файла и каталога, ошибки в `NSPOSIXErrorDomain`.
  xattr копировать best-effort (`listxattr`/`getxattr`/`setxattr`), ошибки
  атрибутов не валят save; тест на `user.*`. ACL/владелец/hardlink — вне P0
  (записать в факты). Dangling symlink — явная ошибка `ELOOP`/`ENOENT`;
  добавить `ELOOP` в `FileErrors.posixKind` и тест.
- **Q6 — два хука активации, один guard.** `windowDidBecomeKey` и
  `applicationDidBecomeActive` вызывают `checkDiskOnActivate()`; guard —
  `diskCheckInProgress`, `NSApp.modalWindow`, key window (не find-панель),
  `session.path`. `lastDiskNotice` — снимок stat; ставится до UI. Missing —
  информационный alert без Reload; inaccessible — тихо. Clean в режиме
  `.auto` — reload; dirty — ask.
- **Q7 — Recent encoding: win-паритет, риск принят.** Явная кодировка из MRU
  через `_force`; `-1`/AUTO/невалидная — auto. Mojibake при внешней
  перекодировке — осознанное ограничение, логируется фактическая кодировка
  после open; скрытый fallback не делаем.
- **Логирование.** Добавить минимальный `MacLog.event` (notice + stderr):
  reload/reload-as, save-conflict, auto-reload, actual encoding. Без него
  обещание «логировать» нечем выполнить.
- **Фикстуры.** `DocLoader.Loaded` получает `disk` со значением по умолчанию
  (`.inaccessible`), чтобы ручная сборка в
  `tests/test_session_mac.swift:129` не ломалась; реальный baseline задаёт
  только `DocLoader.load`.

## 4. Срезы

### P0.1 — FileState + snapshot-загрузка + encoding-aware open

- Новый `src/platform/mac/io/FileState.swift`: `MacFileStat` (state
  ok/missing/inaccessible, size, mtime sec/nsec), `capture(path)`,
  `==`. Симлинки: `stat` идёт по ссылке (baseline цели).
- `DocLoader.Loaded` получает `disk` (`MacFileStat`, default `.inaccessible`
  для ручных фикстур). `DocLoader.load(path:encoding:)` открывает
  `FileHandle`, снимает `fstat` до и после чтения, проверяет
  `BRD_MAX_FILE_SIZE` до и после, при разъехавшихся size/mtime делает один
  retry; baseline — post-read stat. Auto/nil/AUTO → `brd_detect_no_bom` +
  `brd_file_from_mem_enc`; explicit → `brd_file_from_mem_force`.
- `MacSession` хранит `disk` и получает `openChecked(path:encoding:)`;
  `saveChecked` после успешной записи переснимает baseline.
- Тесты `test_session_mac`: stat ok/missing/изменение; explicit cp1251;
  explicit при чужом BOM (force-семантика); baseline после open.
- CMake + FS-policy: новый модуль в app/test-списках и в owner-списке чтения.

### P0.2 — FileWriter и save-конфликт

- Новый `src/platform/mac/io/FileWriter.swift`: POSIX atomic write
  (temp в каталоге цели, `fchmod` по mode цели без setuid/setgid,
  write-loop, `fsync` файла, `rename`, `fsync` каталога), resolved symlink
  target, ошибки в `NSPOSIXErrorDomain` для `FileErrors`. Dangling symlink —
  явная ошибка. xattr — best-effort `listxattr`/`getxattr`/`setxattr`
  (ошибки атрибутов не валят save); ACL/владелец/hardlink — вне P0.
- `MacSession.saveChecked(..., overwrite:)`: конфликт проверяется только для
  `target == path` и известного baseline; классификация `changed`/`removed`;
  `overwrite` пропускает проверку. Успех обновляет `disk`, сбрасывает
  `lastDiskNotice`, ставит saved-маркер.
- `AppController.write` ловит `MacSaveConflict` до общего `showFileError`:
  changed → Reload from Disk (discards changes) / Save Over / Cancel;
  removed → Save Over / Cancel. Reload в этом диалоге прерывает save
  (win-поведение). Save As на новый путь конфликт не проверяет.
- `FileErrors.posixKind`: добавить `ELOOP` (кандидат
  `BRD_FILE_ERR_BAD_NAME`) и тест, иначе dangling symlink даст
  `system error 62`.
- Тесты: внешнее изменение → конфликт; overwrite пишет; baseline обновлён;
  Save As на тот же путь проверяется; Save As на новый — нет; symlink
  остался ссылкой; mode сохранён; xattr `user.*` сохранён или явно
  задокументирован как best-effort; неудачная запись оставляет dirty и
  метаданные.
- CMake + policy: writer в owner-список записи.

### P0.3 — Reload / Reload As

- `EditState+Persist`: обёртки `captureReloadView(diskOpts:)` и
  `restoreReloadView(_:)` над `brd_edit_capture_reload`/`restore_reload`.
  Viewport — `wrapViewport` (floor, как win `win_edit_wrap_viewport`), не
  `coreViewport`; при неудаче capture — fallback на `capturePersist` без
  `HAS_SOURCE`.
- `AppController.performReload(encoding:confirmDirty:)`: commit composition;
  при dirty `confirmDestructiveAction()` (Save/Cancel/Don't Save); снять
  reload-анкоры всех панелей и индекс активной; создать новую сессию
  (create-before-close); при ошибке показать причину и оставить старую;
  установить новую через `install` с восстановлением видов; финальный
  `saveViewState`/title/status.
- `install` получает параметры `restoreViews`/`activeIndex`: не трогает MRU-
  restore первой панели, после attach делает `syncWrap` на реальной ширине,
  восстанавливает каждую панель, затем сохраняет MRU; активная панель
  возвращается после attach.
- `EditView` получает settle-метод после восстановления: row cache,
  `knownContentVersion`, scroll-float'ы, status, blink/scan, `needsDisplay`;
  без `finishCaret`, чтобы не сдвинуть неактивную панель.
- Меню File: `Reload` (текущая кодировка, без шортката в P0) и
  `Reload As ▸` (Auto-detect + `brd_enc_list`); disabled без path.
- Тесты: anchor после вставки префикса в файл; Reload As cp1251; wrap on;
  две панели (два `EditState` над старым doc → restore в новые).
- Обновить `docs/keys_mac.md`.

### P0.4 — Активация и Recent encoding

- Новый `src/platform/mac/io/DiskPolicy.swift` (чистый, без FS/AppKit):
  `Mode { auto, ask }`, `Action { none, autoReload, askClean, askDirty,
  missing, inaccessible }`; `lastNotice` подавляет повтор по тому же stat.
  P0 default — `.auto` (чистый → reload, dirty → ask), win-паритет; настройка
  `reload_on_activate` — P2.
- `MacSession.lastDiskNotice`; сброс после save; новая сессия — nil.
- `AppController.checkDiskOnActivate()`: guard `diskCheckInProgress`,
  `modal`, key window (не find-панель), path; commit composition; действие
  политики; перед UI записать `lastNotice`; missing — информационный alert
  без Reload; inaccessible — тихо; неудачный autoReload — ошибка и
  `lastNotice = current`, чтобы не повторять цикл на каждой активации.
- Хуки: `windowDidBecomeKey` + `applicationDidBecomeActive` (решение Q6).
- `MacLog.event(_:)` (notice в unified log + stderr): reload/reload-as,
  save-conflict, auto-reload, фактическая кодировка после open. Без него
  обещанное логирование нечем выполнить.
- `MruStore.encoding(for:)` (case-insensitive, как `view(for:)`);
  `openRecent` передаёт сохранённую кодировку в `openChecked`; невалидная/
  AUTO/`-1` → auto (решение Q7).
- Тесты: матрица политики; подавление повтора; изменение после Keep снова
  спрашивает; MRU encoding cp1251; `-1`/AUTO → nil.
- ARCHITECTURE §2.1, facts-macos, log.

### P0.5 — Документы, приёмка, гейты

- `docs/keys_mac.md` — Reload/Reload As, поведение dirty-промпта.
- `docs/ARCHITECTURE.md` §2.1 — mac stat/writer/reload/конфликт, владельцы FS.
- `memo/facts-macos.md` — новые дежурные факты; `memo/log-macos.md` — записи
  по срезам.
- Живая приёмка (только с разрешения автора): внешнее изменение чистого/
  dirty файла, Keep/Reload, Save Over/Reload/Cancel, удаление файла,
  Reload As, Recent-кодировка, симлинк/mode.

## 5. Тест-матрица

| Кейс | Уровень | Где |
|---|---|---|
| stat ok/missing/изменение | Swift headless | `test_session_mac` |
| explicit cp1251 / чужой BOM | Swift headless | `test_session_mac` |
| baseline после open/save | Swift headless | `test_session_mac` |
| save-конфликт changed/removed | Swift headless | `test_session_mac` |
| overwrite пишет, baseline обновлён | Swift headless | `test_session_mac` |
| Save As: тот же путь / новый путь | Swift headless | `test_session_mac` |
| symlink/mode/xattr | Swift headless | `test_session_mac` |
| dangling symlink → ELOOP | Swift headless | `test_session_mac` |
| reload-анкор при сдвиге байтов | Swift headless | `test_edit_mac`/`test_session_mac` |
| Reload As кодировка/BOM | Swift headless | `test_session_mac` |
| две панели после reload | Swift headless | `test_session_mac` |
| policy-матрица/lastNotice | Swift headless | `test_session_mac` |
| MRU encoding lookup | Swift headless | `test_session_mac` |
| активация/диалоги | ручная | приёмка автора |

## 6. Гейты

- Перед началом: `./build.sh Debug`, `ctest --test-dir build -LE perf`
  (ожидается 58/58).
- После каждого среза: сборка + быстрый целевой прогон
  (`ctest -R 'test_session_mac|test_edit_mac|test_view_mac'`), в конце среза —
  полный `ctest -LE perf`.
- Asan: `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf`
  (Swift-таргеты в Asan-дерево не входят — это регресс C/tty, не нового
  Swift-кода); дополнительно `leaks --atExit` на `test_session_mac`, если
  доступен.
- Windows-гейт не нужен: core/win32/tty не меняются. Если реализация
  потребует core-правки — стоп и отдельный план с `gate.bat`.

## 7. Риски

- **TOCTOU:** stat и запись не атомарны; конфликт может появиться между
  проверкой и rename. Мера — проверка максимально близко к записи, baseline
  после save; остаточный риск как у win.
- **Сеть/съёмные тома:** `stat` может врать/тормозить; EACCES/ENOENT
  трактуются как missing/inaccessible, а не как «изменён».
- **Симлинки:** dangling-ссылка не имеет цели для atomic rename — явная
  ошибка `ELOOP`/`ENOENT` (Q5); hardlink после rename разрывается (как у
  tty/win).
- **xattr/ACL/владелец:** xattr переносится best-effort (тест `user.*`,
  ошибки не валят save); ACL, владелец и hardlink не переносятся — записать
  ограничение в факты. TTY переносит mode и симлинк, но не xattr.
- **MRU-кодировка:** mojibake при внешней перекодировке; win ведёт себя так
  же. Логировать фактическую кодировку после open.
- **Auto-reload без тоста:** win показывает toast, mac — только изменение
  содержимого; транзиентные сообщения — отдельный срез (P2).
- **Reload теряет undo/selection:** осознанно; каретка/скролл сохраняются.
- **Диалоги не покрыты тестами:** вся логика решений — в чистых функциях;
  AppController только презентация.
- **`install` меняется для New/Open:** регресс проверять полным набором
  mac-тестов; MRU первой панели не должен измениться для обычного Open.

## 8. Оценка

- P0.1 — S (0.5–1 день), P0.2 — M (1 день), P0.3 — M (1–1.5 дня),
  P0.4 — S (0.5 дня), P0.5 — S. Итого ~3–4 рабочих дня одним потоком, с
  гейтами после каждого среза.

## 9. Статус реализации (30.11.2026)

P0.1–P0.4 реализованы, P0.5 закрыт документами и гейтами. Debug
`ctest -LE perf` — 58/58, Asan-дерево — 48/48 (Swift-таргеты в Asan не
входят). Живая приёмка 30.11 (CUA, разрешение автора): открытие фикстуры,
auto reload чистого файла при активации (лог + содержимое), Save при
внешнем изменении — диалог Reload/Save Over/Cancel, Save Over и Cancel
проверены по файлу, Reload from Disk перечитал файл с сохранением каретки,
удаление файла дало alert «The file was deleted on disk.»; приложение
закрыто по PID. Не проверялись живьём: Reload As по кодировкам, Recent-
кодировка, dirty-промпт активации (покрыты тестами). Остаточные
ограничения — §7 (TOCTOU, xattr/ACL/owner/hardlink, auto reload без
тоста, MRU-кодировка, `flo exit` на reload).

