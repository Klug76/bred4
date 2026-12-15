# Аудит плана mac DnD Фаза 1 (2026-12-15)

**Вход:** `docs/notes/plan_macos_dnd_phase1_2026-12-15.md` (ред. 1).
**Метод:** независимый read-only аудит; сверены
`AppController.swift` (`openDroppedFile`, `reloadDocument`, `install`,
`checkDiskOnActivate`, `setDiskNotice`), `FileDropPolicy.swift`,
`FileDropView.swift`, `MacSession.swift`, `DiskPolicy.swift`, `MruStore.swift`,
`EditView.swift`, `tests/test_session_mac.swift`, `tests/test_view_mac.swift`,
`check_test_hermetic.cmake`, `check_fs_policy_mac.cmake`, `CMakeLists.txt`;
сверены Windows-эталон `plan_win_multi_drop_2026-12-15.md`,
`drag-and-drop-ux-spec.md`, `handoff-2026-12-15-133017.md`,
`win_main_drop.c` (`same_file_alert`, folder skip) и `win_main.c`.
Рабочие файлы не менялись.

**Вердикт: approve-with-changes** — направление верное (folder skip до
dirty-промпта, same-file alert по диску, MRU без бампа, `setDiskNotice` до
UI), но есть data-loss blocker по Escape и несколько majors по контрактам
drop-вызовов/тестам.

## Blocker

1. **Escape запускает Reload/Discard.** `NSAlert.addButton` даёт Return
   первой кнопке и Escape второй. План «Keep Current первым, действие
   вторым» при естественной реализации (Keep первый) делает Esc = Reload/
   Reload and Discard: dirty-вариант молча теряет правки. Существующий
   activation-алерт (`AppController.swift:331-343`) уже страдает этим.
   Windows Esc уходит в `IDCANCEL` (Keep Current).
   **Правка:** Keep Current первой (Return), действие второй, у второй
   `keyEquivalent = ""` (Esc инертен), live-тест Esc; тем же safe helper'ом
   исправить существующие askClean/askDirty activation-алерты.

## Major

1. **Контракт `acceptDropURLs` противоречив при `onDropFile == nil`:**
   файл с nil-handler вернул бы true, ничего не открыв. **Правка:** один
   `onDrop(Selection)` callback; `guard canAcceptDrop, let handler = onDrop`;
   `guard pick.file != nil || pick.folders > 0`; folder-only → true и
   callback (notice), file-handler вызывается только при наличии файла.
2. **`prepareForDragOperation` не должен требовать файл:** folder-only
   обязан дойти до `performDragOperation` и показать notice. Кроме того,
   `select` статит **каждый** локальный URL (счёт папок), а не «один раз»;
   `prepare` должен быть stat-free. **Правка:** `hasLocalFileURL` (без stat) в
   `prepare`; `select` — один stat на локальный URL в `accept`; проверять
   локальность **до** `isDirectory` (иначе `file://server/share/x` с путём
   локального каталога даст ложную папку); тест на это.
3. **Dirty changed alert потерял заголовок Windows:** нужно
   `messageText = "The file has changed on disk."`, а вопрос — в
   `informativeText`. **Правка** внесена в план.
4. **Счёт папок должен идти по всему списку:** иначе `[file, folder]`
   потеряет notice. **Правка:** `select` сканирует весь список, `file` —
   первый не-каталог; тесты `[file1,folder]`, `[file1,folder,file2]`,
   `[folder,file,folder2]`, view — `[file,folder]`.
5. **Same-file матрица code-only.** `AppController` вне тест-таргета;
   destructive-диалог и 2×2 dirty/changed должны быть покрыты pure-политикой
   (`MacDiskPolicy`/`MacRestorePolicy` — прецедент). **Правка:** добавить
   `MacDropSameFileAlert` в `DiskPolicy.swift` + 4 теста в
   `test_session_mac`; UI остаётся live/code-only.
6. **Folder-only notice может быть не виден:** после drag из Finder
   приложение неактивно; статус-бар за Finder. **Правка:** `showDroppedFolders`
   активирует приложение (`NSApp.activate` при неактивности), live-кейс с
   окном за Finder; `openDroppedFile` уже активирует для файлов.
7. **`firstDropURL` как wrapper — ловушка:** он возвращает папки и может
   вернуть open-error путь, который этап удаляет. **Правка:** удалить
   `firstFileURL`/`firstDropURL`, оставить `select`/`hasLocalFileURL`.

## Minor

- **Точные строки:** `openDroppedFile` — `AppController.swift:657-675`,
  `reloadDocument` `:751-790`, `install` `:1620-1689`; `:105-154` — wiring
  окна. Перед реализацией перепроверить.
- **Hardlink:** `MacFileStat.sameFile` уже сравнивает `st_dev`/`st_ino`,
  hardlinks разворачиваются; это не Windows-canonical backlog — формулировку
  плана исправить.
- **`diskMatches` ≠ Windows `disk_matches`:** `MacSession.diskMatches`
  требует `baseline.state == .ok`; для recovered missing baseline расходится
  с Windows. Для N=1 same-file взять literal `cur == session.disk`, записать
  это явно.
- **Текст notice/plural:** Windows `%d folder(s) skipped.`; UI — короткое
  «folder skipped»/«N folders skipped», лог — `N folder(s) skipped`.
- **`testEditNotice` требует `withView`-фикстуру** (иначе `updateStatus`
  отдаёт пустой `StatusInfo`); 7-секундный таймер wall-clock не тестируется
  (прецедент OOM), это записать.
- **View-тесты:** `onDrop=nil` + folder-only, `canAcceptDrop=false` +
  folder-only (false, callbacks не званы), повторные drop'ы, `Selection`
  `Equatable`.
- **Live-кейсы:** Esc на обоих changed-алертах; N≥2 всё ещё first-file;
  folder+file, где файл — текущий; folder-only на dirty без Save-промпта;
  non-local file URL молча игнорируется.
- **Таймер notice:** вынести одну константу 7 с из `showEditFailure`.
- **Два callback'а vs один (опционально):** один `onDrop(Selection)` проще,
  один main-queue hop, порядок notice→file явный; принято в ред. 2.
- **`recordRecent`:** пропуск обоих `saveViewState` в `install` также
  пропускает old-view capture; для того же пути это ок, но записать
  комментарием; view-entry обновится следующим Save/Open.
- **Plan hygiene:** убрать «Добавить MruStore-независимости? нет» и
  «новых файлов нет, кроме правок FileDropPolicy»; fs policy изменений не
  требует (`FileDropPolicy` уже owner, `AppController` уже capture-caller).
- **showNotice/notice state:** notice переживает detach/attach до 7 с —
  осознанно; target `activePane ?? view`; в `sameFileDrop` не дублировать
  активацию (openDroppedFile уже активирует).

## Верно без правок

- Folder skip до dirty-промпта: `select` без файла → view true → notice, не
  `openRequested`.
- Тексты unchanged clean/dirty и clean-changed совпадают с Windows; Keep
  Current default/close = Windows `IDCANCEL`.
- `setDiskNotice` до UI + равенство snapshot в `MacDiskPolicy.activation` +
  `NSApp.modalWindow` guard не дают второго disk-dialog; notice снимается
  при возврате диска к baseline.
- MRU: в reload-пути только два `saveViewState()` в `install`; `write()`
  не задействован; `recordRecent:false` покрывает оба.
- Reload-плумбинг сохраняет view/active pane/encoding, сбрасывает recovery и
  восстанавливает его при ошибке; install обновляет title/status.
- CMake/ctest: 78 = 76 blocking + 2 perf, новых файлов нет; `test_hermetic`
  и fs policy owners уже покрывают новые вызовы; LF; Release не нужен.
