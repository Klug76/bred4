# Аудит плана mac DnD файла в окно bred4 (2026-12-14)

**Вход:** `docs/notes/plan_macos_file_drop_2026-12-14.md` (ред. 1).
**Метод:** независимый read-only аудит: сверены
`src/platform/mac/app/AppController.swift`, `src/platform/mac/edit/EditView.swift`,
`src/platform/mac/edit/StatusBarView.swift`, `src/platform/mac/io/FileState.swift`,
`src/platform/mac/app/MacLog.swift`, `docs/PLAN.md`,
`src/platform/win32/win_main.c`, `src/platform/win32/win_edit_input.c`,
`tests/test_session_mac.swift`, `tests/test_view_mac.swift`,
`tests/check_fs_policy_mac.cmake`, `CMakeLists.txt`, `Info.plist.in`,
`AGENTS.md`; проверены Swift/AppKit-сигнатуры и bridging `readObjects` →
`[URL]` компиляцией в `/tmp`; `FileDropView(frame:)` проверен без
NSApplication. Рабочие файлы не менялись.

**Вердикт: approve-with-changes** — направление верное (`prepareOpen →
confirmDestructiveAction → install`, политика в `io/`, `FileDropView`
тестируем, `openRecent` не трогаем, ctest-счётчик не меняется), но скелет
`FileDropView` в плане не компилируется, async-путь drop не защищён от
модалок/чужой сессии, есть edge case same-file drop и stat на каждом
`draggingUpdated`.

## Blocker

1. **`FileDropView` skeleton компиляционно неполон.** `NSView` требует
   `required init?(coder:)` (прецедент `StatusBarView.swift:26-34`),
   drag-методы должны быть `override`, а `NSDraggingDestination` нельзя
   указывать в списке наследования (NSView уже conform; иначе redundant
   conformance). Проверено `swiftc`. **Правка:** явно прописать `override
   init(frame:)` + `registerForDraggedTypes`, `required init?(coder:)`,
   `override` на `draggingEntered`/`draggingUpdated`/
   `prepareForDragOperation`/`performDragOperation`, без протокола в
   наследовании.

## Major

1. **`openDroppedFile` защищает только `printController.isActive`, но не
   модалки и не живущую сессию.** Очередь drop'ов/модальный alert
   (`checkDiskOnActivate`, `NSOpenPanel`, `NSAlert` dirty/recovery) может
   вложить `install`, пока внешний `confirmDestructiveAction` держит старую
   сессию (он читает `self.session` в `save()` после `runModal`). После
   `closeSession()` `session == nil`, но `window` не обнуляется — отложенный
   drop мог бы переустановить сессию в закрытые панели. **Правка:** guard
   после async-хопа: `session != nil`, `window?.isVisible == true`,
   `!printController.isActive`, `NSApp.modalWindow == nil` (по образцу
   `checkDiskOnActivate`); живой кейс drop'а при модальном alert/печати.

2. **Drop текущего открытого файла при dirty поднимает его собственный
   recovery-контейнер и может установить pre-save снапшот.** `prepareOpen`
   ищет `recovery.newest(forPath:)` до dirty-промпта; при Save после
   `prepareOpen` старая сессия сохраняется на диск, а `install` получает
   ранее прочитанную дисковую копию — редактор показывает старое содержимое
   при новом файле на диске (pre-existing для Open/Recent, но drop-план
   обязан это учесть). **Правка:** при совпадении
   `MacFileStat.sameFile(url.path, session.path)` (case/симлинк/хардлинк)
   маршрутизировать в `reloadDocument(encoding: session.encoding,
   confirmDirty: true)` — Save пишет, затем читается свежий диск; добавить
   live-кейс drop текущего файла (clean и dirty/Save).

3. **`draggingEntered`/`draggingUpdated` со `stat` на каждый вызов могут
   подвесить UI на сетевом томе.** `MacFileStat.isDirectory` — синхронный
   stat; `draggingUpdated` зовётся постоянно при движении. **Правка:** на
   enter/update только дешёвая проверка file URL/`canAcceptDrop`/mask;
   `stat` каталога/симлинка — один раз в `prepareForDragOperation`/
   `acceptDropURLs`; `override func wantsPeriodicDraggingUpdates() -> Bool
   { false }` (статичного автоскролла нет).

4. **Точка применения политики неоднозначна, cast опущен.** В плане
   `performDragOperation` фильтрует через `FileDropPolicy`, но тест
   `acceptDropURLs([folder, file])` ожидает фильтрацию внутри
   `acceptDropURLs`; `readObjects(...)` возвращает `[Any]?`, а не `[URL]`
   (bridging `as? [URL] ?? []` проверен). **Правка:** `acceptDropURLs` —
   единственная точка применения `FileDropPolicy` (плюс `canAcceptDrop`,
   `onDropFile != nil`); `performDragOperation` только извлекает `[URL]` и
   зовёт `acceptDropURLs`; явно указать cast. Runtime-проверка подтвердила:
   `.urlReadingFileURLsOnly` **не** отсекает каталоги — policy-stat нужен.

5. **Неверная ссылка на `plan_macos_t5_3_2026-11-25.md`** («app-слой вне
   тест-таргета» там не сказано). **Правка:** ссылаться на
   `plan_p3_h5m_h6m_mac_2026-12-14.md:30,100` или прямо сказать, что
   `AppController` вне тест-таргета и покрыт live-приёмкой.

## Minor

- **Неточные строки:** `docs/PLAN.md` — `:185` (DnD, первый файл) и `:1333`
  (мульти-файлы в backlog), а `:1287/1288` — другая запись; `win_main.c`
  `WM_DROPFILES` `:1284-1293`, `DragAcceptFiles` `:1815-1817`;
  `win_edit_input.c` `:1127-1129`; CMake app-список `:433-475`, тесты
  `:503-543`; `test_session_mac.main` `:11-42`, `test_view_mac.main`
  `:10-26`.
- **`openRequested` потерял `name:`:** сохранить параметр
  `name: String` (openDocument передаёт `url.lastPathComponent`, drop —
  тоже; openRecent не трогаем). Лог `open dropped` берёт `enc` из
  установленной сессии через `brd_enc_name(session.encoding)`.
- **Тест-векторы:** добавить несуществующий путь (принимается, ошибку даст
  `prepareOpen`), симлинк на каталог (отклоняется), симлинк на файл
  (принимается), каталог с trailing slash, percent-encoded пробел/Unicode,
  порядок `[file1, file2]`, `onDropFile == nil`, `canAcceptDrop == false`.
  FIFO/device политика не отличает — известное ограничение open-пути.
- **Каталоги:** Mac-план молча отклоняет папку (курсор без `.copy`), а
  Windows доводит drop папки до open/error — это осознанное отличие, не
  parity; записать явно.
- **Курсор при печати/модалке:** `canAcceptDrop: (() -> Bool)?` на
  `FileDropView` (контроллер проверяет `session`, видимость окна,
  `!printController.isActive`, `NSApp.modalWindow == nil`), чтобы
  `draggingEntered` не показывал `.copy`, а `acceptDropURLs` отклонял.
- **Drag-полировка:** `sender.numberOfValidItemsForDrop = 1`;
  `.copy` возвращать только если
  `sender.draggingSourceOperationMask.contains(.copy)`, иначе `[]`;
  `acceptDropURLs` возвращает `false`, если нет `onDropFile`/`canAcceptDrop`;
  `NSDraggingDestination` не имеет `draggingChanged`; `draggingExited`/
  `concludeDragOperation` не нужны.
- **URL-нюансы:** `url.path` декодирует percent-escapes; `file://host/...` с
  не-local host отбросить в политике (`host == nil || host == "localhost"`);
  NFD/NFC и MRU — pre-existing; `NSFilePromiseReceiver` (Photos/Mail) вне
  scope — только материализованные `public.file-url`.
- **Лог живой приёмки:** `MacLog.event` пишет stderr + unified log; при
  `open -n` stderr не виден — использовать `/usr/bin/log show --last 10m
  --predicate 'subsystem == "com.bred4.app"' --style compact`; `open dropped:`
  — `.notice`.
- **Правила:** комментарии в новых Swift-файлах только английские и
  минимальные; файлы LF; `policy_selftest` новых кейсов не требует (форма
  правила не меняется), но в гейт-списке политик его упомянуть;
  `RegisterForDraggedTypes` без окна работает (проверено) — риск-абзац в
  плане снять/понизить; Info.plist `CFBundleDocumentTypes` для drop в окно
  не нужен.

## Без находок / подтверждено

- Маршрутизация drag'а к `FileDropView` (contentView) через подъём по
  предкам: `EditView`/`StatusBarView` типы не регистрируют; live-приёмка
  должна проверить редактор, divider и статус-бар; при перехвате — форвард
  на потомке.
- `prepareOpen → confirmDestructiveAction → install` порядок и
  `deleteCandidate`/MRU/заголовок/панели/язык сохраняются; `DispatchQueue
  .main.async` с `[weak self]` корректен (drag завершается до модалки).
- `FileDropPolicy` в `io/` с расширением owners `wrap_MacFileStat.isDirectory`
  и `sameFile` — правильная форма; `test_session_mac`/`test_view_mac` без
  NSApplication/NSPasteboard допустимы, `test_hermetic` сканирует только
  тесты.
- CMake-списки и ctest-счётчик 78 = 76 blocking + 2 perf не меняются;
  Release не требуется.
