# План: mac DnD Фаза 1 — N=1 parity с Windows (2026-12-15, ред. 2 после аудита)

Вход: `docs/notes/plan_win_multi_drop_2026-12-15.md` (правила N=1/folder/MRU),
`docs/notes/drag-and-drop-ux-spec.md`, `handoff/handoff-2026-12-15-133017.md`,
`docs/notes/plan_macos_file_drop_2026-12-14.md` (наш N=1/first-file),
`src/platform/mac/app/AppController.swift` (`openDroppedFile`, `reloadDocument`,
`install`, `checkDiskOnActivate`, `setDiskNotice`), `src/platform/mac/io/FileDropPolicy.swift`,
`FileDropView.swift`, `MacDiskPolicy`/`MacSession.disk`, `MruStore`, `EditView`
(`noticeText`/`showEditFailure`), `tests/test_session_mac.swift`,
`tests/test_view_mac.swift`; независимый аудит
`docs/notes/audit_plan_macos_dnd_phase1_2026-12-15.md`. Ритм: план → аудит →
правки → коммит «план+аудит» → реализация → гейт → memo.

**Факт.** Windows-этап 2026-12-15 зафиксировал: N=1, другой файл — как раньше;
N=1, тот же файл — **алерт по состоянию диска**, а не принудительный reload:
unchanged → info, changed clean → Keep Current / Reload, changed dirty →
Keep Current / Reload and Discard; папки — skip + toast, не open-error;
same-file MRU не трогать. Наш mac сейчас: same-file clean всегда reload,
dirty — Save/Cancel/Don't Save; папка доходит до open-error alert; N≥2 на
mac остаётся first-file (фаза 2).

## Фаза 1. N=1 parity

| # | Место | Сейчас | Правка |
|---|---|---|---|
| 1 | `src/platform/mac/io/FileDropPolicy.swift` | `firstFileURL`, `firstDropURL`, `targetsCurrent` | `struct Selection: Equatable { var file: URL?; var folders: Int }`; `static func select(from urls: [URL]) -> Selection`: **сканирует весь список**, принимает только локальные file URL (`host == nil || "localhost"` — проверять **до** stat), каталог (`MacFileStat.isDirectory`) увеличивает `folders`, первый не-каталог становится `file`; не-file/non-local игнорируются (их `path` не должен случайно указывать на локальный каталог). `static func hasLocalFileURL(in:) -> Bool` — stat-free предикат для drag enter/prepare. `firstFileURL`/`firstDropURL` **удалить** (folder fallback в open-error больше не нужен); `targetsCurrent` без изменений. fs policy owners не меняются (`FileDropPolicy` уже `isDirectory`/`sameFile` owner) |
| 2 | `src/platform/mac/app/FileDropView.swift` | `onDropFile`, `acceptDropURLs` использует `firstDropURL` | Один callback `var onDrop: ((FileDropPolicy.Selection) -> Void)?` (одна main-queue доставка, порядок folder-notice → file-open задаёт контроллер); `acceptDropURLs`: `guard canAcceptDrop?() ?? true, let handler = onDrop else { return false }`; `let pick = select(from: urls)`; `guard pick.file != nil || pick.folders > 0 else { return false }`; `handler(pick); return true` (folder-only — true, файл не зовётся). `prepareForDragOperation` — только `canAcceptDrop` + `hasLocalFileURL` (**без stat**); `draggingEntered/Updated` — без stat, `.copy` при source mask + `.fileURL`, `numberOfValidItemsForDrop = 1`; `wantsPeriodicDraggingUpdates=false` |
| 3 | `src/platform/mac/edit/EditView.swift` (`showEditFailure`) | notice только из OOM; статус `pending` | `func showNotice(_ text: String)` (`internal`) + один `private static let noticeSeconds = 7.0`; выставляет `noticeText`, `updateStatus`, снимает по таймеру с `noticeGeneration`; `showEditFailure` зовёт его. Notice переживает `install` (текст в статусе), это осознанно |
| 4 | `src/platform/mac/io/DiskPolicy.swift` | same-file решение только в контроллере | Чистый `enum MacDropSameFileAlert: Equatable { case unchangedClean, unchangedDirty, changedClean, changedDirty }` + `static func action(diskMatches: Bool, dirty: Bool) -> Self` — 4 клетки матрицы для теста; UI/алерты остаются в контроллере |
| 5 | `src/platform/mac/app/AppController.swift` | `openDroppedFile` same-file → `reloadDocument(confirmDirty:true)`; папка → open-error; MRU при reload бампается `install.saveViewState` | Контейнер: `container.onDrop = { [weak self] pick in DispatchQueue.main.async { self?.handleDrop(pick) } }`. `handleDrop(pick)`: guard `session != nil`, окно видно, `!printController.isActive`, `NSApp.modalWindow == nil`; если `pick.folders > 0` — `showDroppedFolders(pick.folders)`; если `pick.file` — `openDroppedFile(file)` (он уже активирует приложение). `showDroppedFolders(n)`: `MacLog.event("drop: \(n) folder(s) skipped")`, `NSApp.activate` при неактивности (иначе notice за Finder), `(activePane ?? view)?.showNotice(n == 1 ? "folder skipped" : "\(n) folders skipped")`; MRU не трогать. `openDroppedFile` same-file → `sameFileDrop(path:)`: `cur = MacFileStat.capture(path)`, `changed = !(cur == session.disk)` (literal stat parity; `diskMatches` строже для recovered baseline, here не использовать), `dirty = documentDirty`; `MacDropSameFileAlert.action(diskMatches: !changed, dirty: dirty)`: unchangedClean/unchangedDirty — info alert (тексты Windows: «This file is already open.» / «The disk copy is unchanged.»; dirty «This file is already open with unsaved changes.» / «The disk copy is unchanged; your edits are kept.»), OK, MRU не трогать; changedClean/changedDirty — `setDiskNotice(cur, for: session)` **до** alert; `messageText = "The file has changed on disk."`, `informativeText` clean «Reload it now?» / dirty «Reload and discard your unsaved changes?»; safe alert helper: **Keep Current первой (Return), действие второй; у второй кнопки очистить `keyEquivalent` (Esc не должен запускать Reload/Discard)**; Reload → `reloadDocument(encoding: session.encoding, confirmDirty: false, recordRecent: false)` + `MacLog.event("drop: same file reloaded/failed …")`, Keep → notice остаётся (второй disk-dialog не появится). Тем же helper'ом поправить существующие activation-алерты (`checkDiskOnActivate`, askClean/askDirty), где Esc сейчас запускает Reload/Discard. `reloadDocument`/`install` получают `recordRecent: Bool = true`; при `false` пропускаются оба `saveViewState()` в `install` (MRU порядок не бампается; view-entry обновится следующим Save/Open); существующие вызовы сохраняют default. N=1 другой файл без изменений |
| 6 | `tests/test_session_mac.swift` | `testFileDropPolicy` first* | Обновить на `select`: `[file1,file2]` → file1/0 folders; `[folder,file]` → file/1; `[file1,folder]` → file1/1; `[file1,folder,file2]` → file1/1; `[folder,file,folder2]` → file/2; `[folder,folder2]` → nil/2; non-local URL с путём, похожим на локальный каталог → nil/0; non-file/missing/percent/symlink; `hasLocalFileURL`. Тест `MacDropSameFileAlert.action` все 4 клетки. Оставить `targetsCurrent` (hardlink detection already via `MacFileStat.sameFile`) |
| 7 | `tests/test_view_mac.swift` | `testFileDropView` первый файл/folder callback | `FileDropView`: `[folder]` → true, `pick.folders==1`, `pick.file==nil`; `[folder,file]` → file/1; `[file,folder]` → file/1; `[file1,file2]` → first/0; `[]`/non-file → false; `onDrop=nil` → false; `canAcceptDrop={false}` → false, callback не зван; повторные drop'ы — два вызова/два selection. `testEditNotice` через `withView`-фикстуру (не голый view): `onStatusChanged` собирает `StatusInfo`, `showNotice("2 folders skipped")` → `pending` содержит текст; таймер 7 с не проверяется (wall-clock, прецедент OOM) |

## Критерии и приёмка

- **Headless:** `test_session_mac`/`test_view_mac` зелёные; `test_hermetic`,
  `fs_policy_mac`, `policy_selftest`, `core_layers` зелёные; ctest 78
  (76 blocking + 2 perf) не меняется; CMake не меняется; новых файлов нет.
- **Живая приёмка** (изолированные env; лог `/usr/bin/log show --last 10m
  --predicate 'subsystem == "com.bred4.app"'`):
  N=1 другой файл — open/dirty как раньше; drop папки — status notice
  «folder skipped», alert/open нет; drop папки+файла — файл открывается,
  notice о папке; folder+file, где file — текущий — notice + same-file alert;
  folder-only на dirty — только notice, без Save-промпта; non-local file URL
  игнорируется. Same-file:
  clean/unchanged — info, без reload/undo reset и без бампа MRU (сверить
  `mru.ini` порядок до/после); dirty/unchanged — info, правки/undo целы;
  clean/changed — Keep Current оставляет буфер, Reload перечитывает;
  dirty/changed — Keep Current сохраняет правки и ставит «changed on disk»,
  Reload and Discard перечитывает; после закрытия алерта второй disk-dialog
  не появляется; **Esc на обоих changed-алертах ничего не меняет**; same-file
  MRU не меняет порядок. N≥2 по-прежнему открывает только первый файл
  (регресс не вводить). Все выходы `flo exit: 0 live blocks, 0 bytes`,
  реальный Recovery не тронут.
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3`
  **2/2**. Release — по указанию.

## Риски

- **Escape/Alert:** NSAlert даёт Return первой кнопке и Escape второй; safe
  helper ставит Keep Current первой, действие второй и очищает
  `keyEquivalent` действия. Это закрывает и pre-existing activation-алерты
  (askDirty сейчас позволяет Esc выбросить правки); live-тест Esc обязателен.
- **Same-file stat:** сравнение `cur == session.disk` — literal stat parity
  Windows; `diskMatches` не использовать (строже для recovered baseline).
  Missing/inaccessible считаются changed; Reload покажет штатную ошибку,
  Keep сохранит буфер. Hardlink detection есть в `MacFileStat.sameFile`
  (`st_dev`/`st_ino`), это не Windows-canonical backlog.
- **MRU без бампа:** `recordRecent=false` только для drop same-file Reload;
  File→Reload, activation reload, Save/Open сохраняют прежнее поведение.
  View-entry при drop не обновляется (порядок MRU важнее; следующий Save
  обновит) — записать в result.
- **Folder notice:** папка больше не показывает alert; notice показывается
  через статус-бар, при необходимости активируем приложение, чтобы он не
  остался за Finder. Текст «folder skipped»/«N folders skipped» короткий;
  лог — `N folder(s) skipped`.
- **N≥2:** в этой фазе по-прежнему открывается первый файл; папки в наборе
  дают notice, остальные файлы игнорируются. Полная parity (несколько окон,
  MRU родителя, child-env, диалог N≥4) — фаза 2.
- **Status notice API:** `showNotice` не ломает OOM notice; общий
  `noticeGeneration`, последний текст выигрывает, таймер 7 с как у OOM.
  Notice переживает `install` / смену документа до истечения таймера —
  осознанно.
- **Тесты:** same-file матрица покрыта pure `MacDropSameFileAlert`; UI/алерты
  и `recordRecent` остаются code-only (AppController вне тест-таргета) и
  проверяются живой приёмкой. N=1 folder+file current и Esc — в live.

## Не входит

- N≥2 spawn нескольких app-инстансов, MRU-штамп всех открытых, child-env
  против startup-MRU/recovery fan-out, «уже открыт в другом окне», N≥4
  диалог/чекбоксы/cap 32, 16+ warning.
- same-file hardlink identity (уже есть), network/removable media policy,
  CLI multi-path, drop при печати (guard прежний), Windows-изменения.

## Результат реализации (2026-12-15)

- **Код:** `FileDropPolicy.Selection` + `select` (сканирует весь список,
  local-check до stat, первый не-каталог — файл, каталоги считаются) +
  `hasLocalFileURL`; `firstFileURL`/`firstDropURL` удалены, `targetsCurrent`
  без изменений. `FileDropView` — один `onDrop(Selection)`, stat-free
  `prepare`, folder-only → true, guard `onDrop`. `EditView.showNotice` +
  `noticeSeconds`, OOM-нотис через него. `MacDropSameFileAlert` (2×2).
  `AppController`: `handleDrop`/`showDroppedFolders` (notice + активация),
  `sameFileDrop` (literal stat parity `current == session.disk`,
  `setDiskNotice` до UI), same-file разбор **до** `NSApp.activate`
  (в приёмке выяснилось: активация перед разбором запускает
  activation-перечитывание и drop теряет changed-состояние), safe
  `runDiskPrompt` (Keep первым, `keyEquivalent` действия очищен) и для
  drop-, и для activation-алертов; `recordRecent: false` в
  `reloadDocument`/`install` пропускает оба `saveViewState`.
- **Тесты:** `test_session_mac` — `select` (порядок/папки/non-local URL с
  локальным путём/missing/symlink/percent/trailing slash),
  `hasLocalFileURL`, 4 клетки `MacDropSameFileAlert`; `test_view_mac` —
  folder-only/mixed/multi/отказы/`onDrop=nil`/повторные drop'ы,
  `testEditNotice` через `withView` (7-секундный таймер не проверяется).
  ctest-счётчик не изменился.
- **Живая приёмка (автор, изолированные `CFFIXED_USER_HOME`/
  `BRED4_RECOVERY_DIR`, `open -n`, PID 30096):** N=1 другой файл — open;
  folder-only — notice `folder skipped`, alert/open нет; folder+file —
  файл открылся, notice; folder+текущий файл — notice + same-file alert;
  folder-only на dirty — только notice, без Save-промпта; N≥2
  (`a.txt`+`b.txt`, `a` текущий) — обработан только первый, второй
  проигнорирован. Same-file: clean/unchanged — info, без reload; dirty/
  unchanged — info, правки/undo целы; clean/changed — Keep Current оставил
  буфер, Reload перечитал (`drop: same file reloaded`, без
  `reload on activate`); dirty/changed — Esc инертен, Keep Current сохранил
  правки и `changed on disk`, второго disk-диалога нет, Reload and Discard
  перечитал. MRU: после drop-перечитывания штамп не рос (14:11 — 15;
  14:29 — без роста), рост 16/17 дал activation-перечитывание, 18 — quit.
  `flo exit: 0 live blocks, 0 bytes`, оба Recovery-каталога пусты, стенд
  `/tmp/bred4-dnd-accept` удалён.
- **Находка:** на mac clean-файл при активации приложения перечитывается
  молча (`reload on activate`, Windows AUTO parity); поэтому changed-clean
  drop проверяется только когда диск изменился при уже активном окне, а
  same-file разбор обязан идти до явной активации. Симптом «залипшего»
  drag в Finder после info-алерта не воспроизвёлся после перестановки
  same-file до activate и перезапуска Finder; однозначная причина не
  установлена, повторные drag'и стабильны.
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3` **2/2**.
  Release — по указанию.
