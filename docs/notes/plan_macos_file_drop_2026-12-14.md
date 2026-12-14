# План: DnD файла в окно bred4 на macOS (2026-12-14, ред. 2 после аудита)

Вход: вопрос автора о parity с Windows DnD; `docs/PLAN.md:185,1333`
(открытие DnD, первый файл; мульти-файловый DnD — backlog),
`src/platform/win32/win_main.c:1284-1293,1815-1817` и
`win_edit_input.c:1127-1129`; `src/platform/mac/app/AppController.swift`
(окно/контейнер `:105-154`, `openDocument` `:620-638`, `prepareOpen`
`:467-515`, `openRecent` `:666-691`, `confirmDestructiveAction`
`:1773-1796`, `install` `:1583-1652`, `saveViewState` `:1749-1753`),
`docs/notes/plan_p3_h5m_h6m_mac_2026-12-14.md:30,100` (`AppController`
вне тест-таргета), `tests/check_fs_policy_mac.cmake` (`:100-101`),
`CMakeLists.txt:433-475,503-543`, независимый аудит
`docs/notes/audit_plan_macos_file_drop_2026-12-14.md`. Ритм: план → аудит →
правки → коммит «план+аудит» → реализация → гейт → memo.

**Факт.** В mac-слое нет ни `registerForDraggedTypes`/`NSDraggingDestination`,
ни `application(_:openFiles:)`: файл открывается только через NSOpenPanel,
Open Recent, Reload и CLI-аргумент. В Windows `DragAcceptFiles` стоит на
главном окне и обеих панелях, `WM_DROPFILES` в `win_main.c` берёт
`DragQueryFileW(…, 0, …)` — первый файл (мульти-файловый DnD в backlog,
`docs/PLAN.md:1333`). Открытие в mac-контроллере — общий конвейер
`prepareOpen` (recovery-кандидат/ошибка) → `confirmDestructiveAction`
(dirty-промпт) → удаление `deleteCandidate` → `install` (MRU/заголовок/
панели/язык); drop идёт тем же путём, без дублирования политики.
`NSDraggingDestination` уже conform у `NSView` — в списке наследования
`FileDropView` его повторять нельзя; `NSView` требует `required
init?(coder:)`, drag-методы объявляются `override`. `AppKit` маршрутизирует
drag к ближайшему зарегистрированному предку под курсором; `EditView`,
`NSSplitView` и `StatusBarView` типы не регистрируют — живая приёмка обязана
проверить drop над редактором, разделителем и статус-баром.

## DnD файла в окно

| # | Место | Сейчас | Правка |
|---|---|---|---|
| 1 | `src/platform/mac/io/FileDropPolicy.swift` (новый, `Foundation`) | нет | `enum FileDropPolicy`: (а) `static func firstFileURL(from urls: [URL]) -> URL?` — идёт по URL по порядку, принимает только локальный `url.isFileURL` (`url.host == nil || url.host == "localhost"`), не каталог (`MacFileStat.isDirectory(url.path)` — `stat` следует симлинкам); первый подходящий, иначе `nil`. Каталоги/не-file/non-local file URL игнорируются; исчезнувший путь не фильтруется (stat→false) — его обработает `prepareOpen`/`showFileError`. (б) `static func targetsCurrent(path: String, currentPath: String?) -> Bool` — `false` при nil, иначе `MacFileStat.sameFile(path, currentPath)` (case/симлинк/хардлинк). `FileDropPolicy.swift` добавить в `CMakeLists.txt` (`add_executable(bred4_mac …)` `:433-475` и `BRED4_MAC_TEST_SOURCES` `:503-543`) и в `wrap_MacFileStat.isDirectory` + `wrap_MacFileStat.sameFile` (`tests/check_fs_policy_mac.cmake:100-103`) |
| 2 | `src/platform/mac/app/FileDropView.swift` (новый, `AppKit`) | контейнер окна — обычный `NSView`, drop не принимается | `final class FileDropView: NSView` (без `NSDraggingDestination` в наследовании): `var onDropFile: ((URL) -> Void)?`, `var canAcceptDrop: (() -> Bool)?`; `override init(frame:) { super.init(frame:); registerForDraggedTypes([.fileURL]) }`; `required init?(coder:) { fatalError("not supported") }`; `override func wantsPeriodicDraggingUpdates() -> Bool { false }` (статичного автоскролла нет, `draggingUpdated` не крутится по таймеру). `private func draggedURLs(_ sender: NSDraggingInfo) -> [URL]`: `sender.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []`. `draggingEntered`/`draggingUpdated` — **без stat**: если `canAcceptDrop?() ?? true`, в pasteboard есть `.fileURL` (`availableType(from:)`) и `sender.draggingSourceOperationMask.contains(.copy)`, ставят `sender.numberOfValidItemsForDrop = 1` и возвращают `.copy`, иначе `[]` (каталог отсеется в `prepare`/`accept`; курсор при печати/модалке не обманывает). `prepareForDragOperation` — `canAcceptDrop` + `FileDropPolicy.firstFileURL(from: draggedURLs(sender)) != nil`. `performDragOperation` — `acceptDropURLs(draggedURLs(sender))`. Внутренний `@discardableResult func acceptDropURLs(_ urls: [URL]) -> Bool` — **единственная точка применения политики**: `guard canAcceptDrop?() ?? true, let url = FileDropPolicy.firstFileURL(from: urls), let handler = onDropFile else { return false }`; `handler(url); return true`. `FileDropView.swift` добавить в `CMakeLists.txt` (app-список и `BRED4_MAC_TEST_SOURCES`) |
| 3 | `src/platform/mac/app/AppController.swift` (`:105-154`, `:620-638`, `:714-753`, `:1749-1753`) | `let container = NSView(frame: rect)`, drop не подключён; `openDocument` содержит inline-конвейер `prepareOpen` → `confirmDestructiveAction` → `install`; drop того же открытого файла через `prepareOpen` поднял бы его собственный recovery-контейнер | `container` сделать `FileDropView`; повесить `container.canAcceptDrop = { [weak self] in guard let self = self, self.session != nil, self.window?.isVisible == true, !self.printController.isActive, NSApp.modalWindow == nil else { return false }; return true }` и `container.onDropFile = { [weak self] url in DispatchQueue.main.async { self?.openDroppedFile(url) } }` (модальные recovery/dirty-диалоги не внутри drag-сессии; retention через `[weak self]`). Выделить `@discardableResult private func openRequested(path: String, encoding: BrdEncoding?, name: String) -> Bool` с точным текущим телом `openDocument` (prepareOpen → confirmDestructiveAction/opened.close → deleteCandidate → install); `openDocument` передаёт `name: url.lastPathComponent` и вызывает его; `openRecent` не трогать. `private func openDroppedFile(_ url: URL)`: после async-хопа guard `session != nil`, `window?.isVisible == true`, `!printController.isActive`, `NSApp.modalWindow == nil` (защита от очереди drop'ов и модалок; без него второй drop мог бы вложить `install`/`save()` не в ту сессию); если `FileDropPolicy.targetsCurrent(path: url.path, currentPath: session?.path)` → `_ = reloadDocument(encoding: session?.encoding, confirmDirty: true)` (drop текущего файла = Reload: Save пишет, затем читает свежий диск, без stale-буфера; clean → просто перечитывает); иначе `let ok = openRequested(path: url.path, encoding: nil, name: url.lastPathComponent)`; при `ok` и `session` — `MacLog.event("open dropped: \(PathBrief.brief(url.path, maxChars: 60)) enc \(String(cString: brd_enc_name(session.encoding)))")` (notice в unified log). MRU/заголовок/панели/язык/recovery идут через общий `install`/`prepareOpen`; drop не показывает NSOpenPanel. Ошибки чтения — существующий `showFileError` из `prepareOpen` |
| 4 | `tests/test_session_mac.swift` (`main()` `:11-42`) | нет | `testFileDropPolicy(dir)`: временные файлы/каталог/симлинки; кейсы: `firstFileURL`: пустой массив → nil; `https://…` → nil; не-local `file://server/share/x` → nil; только каталог → nil; каталог с trailing slash → nil; `[каталог, file1, file2]` → file1; `[file1, каталог]` → file1; `[каталог, file2]` → file2; несуществующий путь принимается (stat не каталог); симлинк на каталог отклоняется; симлинк на файл принимается; URL с percent-encoded пробелом/Unicode → `url.path` декодирован. `targetsCurrent`: currentPath nil → false; тот же путь → true; симлинк на тот же файл → true; другой файл → false. Вызвать в `main()` |
| 5 | `tests/test_view_mac.swift` (`main()` `:10-26`) | нет | `testFileDropView()`: `FileDropView(frame:)` зарегистрировал `.fileURL` (`registeredDraggedTypes.contains(.fileURL)`); с `onDropFile`/`canAcceptDrop`=default: `acceptDropURLs([folder, file])` → true и callback получает `file`; `acceptDropURLs([file1, file2])` → file1; `[folder]`/`[]`/non-file URL → false, callback не зовётся; `onDropFile = nil` → false; `canAcceptDrop = { false }` → false, callback не зовётся. Без NSApplication, NSPasteboard и desktop-фокуса (hermetic сохраняется; в тестовых файлах даже в комментариях не писать запрещённые токены `test_hermetic`) |
| 6 | `tests/check_fs_policy_mac.cmake` (`:100-103`) | owners `MacFileStat.isDirectory`: `io/FileState.swift;io/DocLoader.swift`; `MacFileStat.sameFile`: `app/MacSession.swift` | добавить `;io/FileDropPolicy.swift` к обоим wrapper-owner спискам (stat каталога и identity при drop) |

## Критерии и приёмка

- **Headless:** `test_session_mac`/`test_view_mac` зелёные, новые кейсы
  дискриминирующие (без политики/регистрации типов/фильтра каталогов
  падают); `test_hermetic`, `fs_policy_mac`, `core_pure`, `core_layers`,
  `policy_selftest` зелёные; ctest-счётчик 78 = 76 blocking + 2 perf не
  меняется (кейсы внутри существующих бинарников), CMake-списки обновлены;
  новых ctest-записей нет; `AppController`/`FileDropView`-wiring — код-онли
  (вне тест-таргета) и покрывается живой приёмкой.
- **Живая приёмка** (изолированные `BRED4_RECOVERY_DIR`/`CFFIXED_USER_HOME`,
  разрешение автора; stderr у `open` не виден → лог через `/usr/bin/log show
  --last 10m --predicate 'subsystem == "com.bred4.app"' --style compact`):
  запустить `build/bred4.app` с файлом A; перетащить из Finder файл B в окно
  bred4 — отдельно над областью редактора, над разделителем (split) и над
  статус-баром → заголовок/содержимое B, в логе `open dropped: … enc …`, MRU
  пополнился, focus/панели как после Open; dirty-буфер A → drop C → prompt
  Save/Cancel/Don't Save (Cancel оставляет A и закрывает загруженный C;
  Don't Save открывает C); drop **текущего** открытого файла на clean → reload
  с диска, на dirty → prompt, после Save/edit буфер показывает актуальный
  диск (не stale); drop каталога → не принимается (нет `.copy`/alert/open);
  мульти-drop → открывается первый файл; drop при открытом модальном
  alert/печати игнорируется (курсор без `.copy`/guard; проверить хотя бы
  печать-панель или disk-change/dirty alert, если CUA позволит); после Quit —
  `flo exit: 0 live blocks, 0 bytes`, процессов нет, реальный Recovery не
  тронут. Если CUA не удержит cross-app drag из Finder — зафиксировать и
  попросить автора перетащить вручную (как в прошлых приёмках); wiring
  проверяется по заголовку/логу.
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3`
  **2/2** (затрагивается только app/io-слой, перф-бюджеты не меняются).
- Release — только по указанию.

## Риски

- **Маршрутизация drag'а по дочерним view:** `EditView`/`NSSplitView`/
  `StatusBarView` — незарегистрированные потомки `FileDropView`; AppKit
  поднимает drag-события к зарегистрированному предку (contentView). Живой
  drop обязан быть проверен над редактором, разделителем и статус-баром; если
  на каком-то потомке событие не доходит — зарегистрировать тип/форвардить на
  нужный вид.
- **Модальные окна и очередь drop'ов:** `onDropFile` уходит в
  `DispatchQueue.main.async` (drag-сессия завершается до `NSAlert.runModal`);
  повторный/запоздалый drop проверяет `session != nil`, `window?.isVisible`,
  `!printController.isActive`, `NSApp.modalWindow == nil` и игнорируется, а не
  вкладывает `install`/`save()` в чужую модалку. `canAcceptDrop` не даёт
  показать `.copy` при печати/модалке/закрытой сессии.
- **Same-file drop:** `FileDropPolicy.targetsCurrent` (`sameFile`:
  case/симлинк/хардлинк) маршрутизирует drop текущего файла в
  `reloadDocument(..., confirmDirty: true)` — без recovery-промпта на
  собственный контейнер и без stale-установки после Save. `FileDropPolicy`
  вызывает `MacFileStat.isDirectory`/`sameFile`; owners в
  `check_fs_policy_mac.cmake` расширены только для нового io-файла.
- **Нет stat на `draggingUpdated`:** `wantsPeriodicDraggingUpdates=false`,
  на enter/update только дешёвая проверка `.fileURL`/`canAcceptDrop`/mask;
  `stat` каталога/симлинка — однократно в `prepareForDragOperation`/
  `acceptDropURLs`. Сетевые URL с не-local host отсекаются в политике;
  исчезнувший локальный файл проходит в `prepareOpen` и получает штатный
  `Could not open` alert. Не-regular файлы (FIFO/device) политика не
  отличает — известное ограничение существующего open-пути, не этап.
- **Каталоги/не-file URL:** каталог/симлинк на каталог/не-file URL не
  принимаются (drag-курсор без `.copy` при drop, open/alert не запускаются) —
  осознанное отличие от Windows (там drop каталога доходит до open/error);
  не-file URL в pasteboard вообще не принимаются (`.fileURL`).
- **Один файл:** мульти-drop открывает первый подходящий (win parity):
  `numberOfValidItemsForDrop = 1`, остальные игнорируются; разбор
  остальных — backlog `docs/PLAN.md:1333`. `NSFilePromiseReceiver`
  (фото/почта) не поддерживается — только материализованные
  `public.file-url`.
- **Печать/модалки:** при `printController.isActive` drop игнорируется и
  `canAcceptDrop` снимает `.copy`; sheet модален и так; `pageSetup` закрыт
  guard'ом `NSApp.modalWindow == nil`.
- **registerForDraggedTypes без окна:** проверено аудитом — `FileDropView
  (frame:)` без NSApplication/окна регистрирует `.fileURL`;
  `test_view_mac` это фиксирует. В новых Swift-файлах окончания LF,
  комментарии только английские и минимальные.

## Не входит

- Finder double-click / `application(_:openFiles:)` (ассоциации документов),
  открытие нескольких файлов из одного drop'а, drop текста в редактор,
  drag-out из bred4, `NSFilePromiseReceiver`, изменение Windows-реализации,
  TTY.

## Результат реализации

(заполняется после реализации)
