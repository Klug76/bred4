# План: mac DnD Фаза 2 — multi-drop parity (2026-12-15, ред. 2 после аудита)

Вход: `docs/notes/plan_macos_dnd_phase1_2026-12-15.md` (N=1, папки,
same-file закрыты), `docs/notes/plan_win_multi_drop_2026-12-15.md` (эталон
правил N≥2/MRU/child-env/cap), `docs/notes/drag-and-drop-ux-spec.md`,
`docs/REQUIREMENTS.md` О6 (один файл = один процесс), `docs/ARCHITECTURE.md`
§9, `AppController.swift` (`applicationDidFinishLaunching`,
`startupSession`, `startupUntitled`, `install`, `closeSession`, `handleDrop`,
`sameFileDrop`, `saveViewState`), `FileDropPolicy.swift`, `FileDropView.swift`,
`MruStore.swift`, `RecoveryStore.swift`, `src/core/brd_mru.*`, `win_mru.c`,
`win_main.c:530-563,1857`, `CMakeLists.txt`,
`tests/check_fs_policy_mac.cmake`, `tests/check_test_hermetic.cmake`,
`tests/test_session_mac.swift`, `tests/test_view_mac.swift`, независимый
аудит `docs/notes/audit_plan_macos_dnd_phase2_2026-12-15.md`. Решения автора
2026-12-15 (mac UX): sheet для N≥4, родитель остаётся сверху (дети без
активации), реестр открытых файлов, cap 32; решения по открытым вопросам
аудита — ниже. Ритм: план → аудит → правки → коммит «план+аудит» →
реализация → гейт → memo.

**Факт.** mac: один процесс = одно окно (О6), кода spawn нет; startup с
путём делает recovery-промпт по этому пути (`startupSession`), затем пишет
MRU только если нет `recoveryView` (`applicationDidFinishLaunching`);
`applicationDidFinishLaunching` в конце безусловно вызывает
`NSApp.activate`; `promptRecovery`/`showError` активируют приложение, когда
окна ещё нет; recovery fan-out/cleanup на mac отсутствуют; `MruStore.touch`
сохраняет на каждый вызов, `MruStore.save` не блокирует и не мержит диск;
`brd_mru_merge` (union, новее по `used_ft`, cap 16) уже есть в ядре;
`FileDropPolicy.Selection` — первый файл + счётчик папок; same-file алерт и
folder-notice — фаза 1. Windows-эталон: N=1 — текущее окно; N≥2 — все в
новые окна, текущий документ не трогаем, пустое NoName забирает первый;
≥4 — диалог-список (все отмечены, 16+ warning, cap 32); same-file в batch —
алерт к текущему окну, не спавним; «уже открыт в другом окне» — child-side
`activate_existing` на старте процесса; MRU — lock + merge + штамп всех
открытых одним сохранением в обратном порядке, дети на старте молчат;
`BRED4_OPEN_DROP_CHILD=1` подавляет стартовый MRU.

## Решения (автор + аудит)

- **N≥4 UI** — sheet окна документа (window-modal), не app-modal.
- **Фокус** — паритет: родитель активен и сверху; child-режим не вызывает
  стартовый `NSApp.activate` и не делает окно key. Исключения (осознанно):
  recovery-промпт и ошибка открытия у ребёнка могут активировать — это
  data-safety и единственный способ показать диалог; активация чужого
  инстанса при «уже открыт» тоже намеренно выводит окно вперёд.
- **Дубль** — child-side claim под локом реестра **на каждом старте с
  путём** (спавнутые дети и Finder-double-click), до создания окна:
  живой owner → активировать и выйти. Parent-side проверка — только
  оптимизация. N=1 drop внутри того же процесса остаётся backlog
  (как на Windows).
- **Cap 32** — как на Windows; warning — по **отмеченным** ≥16, живой.
- **Sheet содержит текущий файл** — он видим и отмечен; партиция
  (same-file алерт, исключение из spawn) — при исполнении, не до sheet.
- **MRU** — cap 16 ядра принимается («все открытые» = до 16); lock + disk
  merge (Windows parity); дети на старте молчат.
- **Реестр best-effort** — flock с таймаутом 250 мс; на неудаче лог и
  продолжение (редкий дубль возможен, не потеря данных).
- **Приёмка** — родитель стартует `open -n --env …` (проверено в фазе 1);
  дети получают полный merge окружения, поэтому изоляция сохраняется.
- **О6** (Cmd+Q/Cmd+Tab «на приложение») — осознанное ограничение.

## Правила

| Ситуация | Поведение |
|---|---|
| 1 другой файл | как сейчас: `openRequested` (dirty-промпт), MRU touch |
| 1 тот же файл | `sameFileDrop` (фаза 1), MRU не трогаем |
| 2–3 файла | все в новые окна; текущее окно не трогаем; пустое NoName забирает первый; MRU — все открытые (до 16), первый наверху |
| ≥4 файла | sheet-список → execute; warning при отмеченных ≥16; cap 32; все папки — notice без sheet |
| тот же файл в batch | видим/отмечаем в sheet; если отмечен — алерт к текущему окну, не спавним; остальные — окна |
| уже открыт в другом окне | child claim активирует owner, окно не создаётся; MRU штампуется |
| папки | серые без чекбокса в sheet; не спавнятся/не штампуются; при N≤3 — notice |
| второй drop при открытом sheet | notice «Finish the current dialog first», drop отклонён |
| >512 локальных URL | refusal → notice «Too many items», sheet не открывается |
| ошибка spawn | один агрегированный notice «Could not open N file(s)», лог по путям |

## Механика

1. **Приём.** `FileDropPolicy.Selection` = `{ files: [URL]; folders: Int;
   refusal: Refusal? }`, `Refusal = .tooMany`, `file` — computed
   `files.first`. `select(from:)`: сначала посчитать **сырые** локальные
   URL; >512 → `refusal = .tooMany` (файлы/папки можно не классифицировать);
   иначе дедуп по точному standardized path (регистр сохраняется), затем
   `MacFileStat.isDirectory` на каждый локальный URL: каталоги в `folders`,
   остальные в `files` по порядку. `hasLocalFileURL`/`targetsCurrent` без
   изменений. `FileDropView.acceptDropURLs`: refusal тоже доставляется в
   `onDrop` (notice), возвращает `true`; badge `numberOfValidItemsForDrop`
   = число локальных URL в `draggingEntered`, 0 при refusal. Тесты — pure
   `select` + `localURLCount`.
2. **Политика** (`io/DropBatchPolicy.swift`, pure, shared test source):
   `mode(files:)` — `.none` (0), `.current` (1), `.windows` (2–3), `.dialog`
   (≥4); `checkedLimit = 32`, `warningAt = 16` (по отмеченным),
   `defaultChecked = min(32, files)`, `stampOrder` — обратный.
   `DropSelectionModel`: `checked: [Bool]` (cap 32, toggle 33-й veto),
   `toggle`, `selectAll`, `clearAll`, `selectFirst32`, `openCount`,
   `canOpen`, `warning` — вся decision surface sheet тестируется.
   Registry-record codec/merge/prune — тоже здесь, сравнение путей
   инъектируется closure (без `MacFileStat` в pure-модуле).
3. **Контроллер.** `handleDrop(pick)`: guard `session != nil`, окно видимо,
   `!printController.isActive`, `NSApp.modalWindow == nil`,
   `window.attachedSheet == nil`. `refusal` → notice + лог, выход. Папки →
   notice (фаза 1). Файлы:
   - N=1 — прежний `openRequested`/`sameFileDrop`, без изменений;
   - 2–3 — `executeDrop(files)`;
   - ≥4 — запомнить `session` (идентичность объекта), показать
     `DropListSheet`; completion на main: повторный guard (та же сессия
     `self.session === captured`, `attachedSheet == nil`,
     `!printController.isActive`, `NSApp.modalWindow == nil`), заново
     вычислить текущий путь и blank-предикат; при расхождении — drop
     отброшен с логом. Пока sheet открыт, `validateMenuItem` отключает
     New/Open/Open Recent/Reload/Save As (Save безвреден).
   - Текущий файл: до sheet — только lexical-сравнение standardized path
     (без stat); `sameFile` — после sheet по отмеченным (≤32) и для N=1.
   - Blank host: `brd_doc_has_text(doc) == false && session.path == nil &&
     !documentDirty` (функция ядра доступна Swift).
4. **Исполнение** (порядок Windows): same-file (если отмечен) → алерт,
   исключить из списка; blank host → первый файл через `openRequested`
   (исключается из MRU-штампа и spawn; штамп даст только успешный
   `install`); MRU `touchBatch` всех остальных (включая owner'ов в других
   окнах); spawn остальных. `NSApp.activate()` родителя — до spawn
   (macOS 14 API в новом коде).
5. **Sheet** (`app/DropListSheet.swift`, app target): `NSPanel` `beginSheet`;
   `NSTableView` view-based, колонки Name/Folder, чекбокс-ячейка `NSButton`;
   папки — без чекбокса, серый текст; кнопки `Open (N)` (default,
   disabled при 0), `Cancel` (`keyEquivalent = "\u{1b}"`), массовая
   `Select All`/`Clear All` (`Select First 32` при >32); warning-строка при
   `warning`; фокус в таблице. Клавиатура: subclass table — Space toggle,
   Cmd+A selectAll, Return → default Open, Esc → Cancel. AX: таблица
   `label = "Files to open"`, у чекбокс-ячейки label = имя + полный путь,
   `Open (N)` заголовок живой. Контроллер держит sheet-контроллер до
   completion; `isReleasedWhenClosed = false`; повторный drop отклоняется
   с notice.
6. **Spawn**: `NSWorkspace.OpenConfiguration`;
   `createsNewApplicationInstance = true`, `activates = false`,
   `arguments = ["--open-path", path]`,
   `environment = ProcessInfo.environment + BRED4_OPEN_DROP_CHILD=1`,
   `addsToRecentItems = false`, `promptsUserIfNeeded = false`;
   `openApplication(at: bundleURL, configuration:)`. Completion приходит на
   concurrent queue → `DispatchQueue.main.async`; failures считаются на
   batch, лог по каждому пути, один notice в конце; цикл не прерывается.
7. **Child-режим.** В `applicationDidFinishLaunching` (до сессии) прочитать
   и снять `BRED4_OPEN_DROP_CHILD`; при `1`: пропустить стартовый
   `saveViewState` (и при `recoveryView`, и при path), пропустить финальный
   `NSApp.activate`, окно не делать key (`orderFrontRegardless`) — родитель
   остаётся активным. Recovery-промпт и `showError` ребёнка активируют —
   осознанное исключение. argv: `--open-path <path>` и legacy bare path
   (`open -n … --args file` и Finder double-click); layout проверяется
   живой приёмкой.
8. **Child claim.** До создания окна (после argv/env, до `startupSession`):
   `registry.claim(path)` под локом — prune, живой owner с тем же
   bundle id → активировать (`unhide()` + `activate()`, лог результата),
   залогировать `drop: activate existing`, `exit(0)` без окна; иначе
   записать себя. Parent-side `owner(of:)` перед spawn — оптимизация
   (активировать и не спавнить), MRU при этом штампуется.
9. **Реестр** (`app/OpenFileRegistry.swift`, state owner; JSON-запись —
   pure часть в `DropBatchPolicy`): `Application Support/Bred4/open.json`
   + `open.json.lock`; запись `{pid, bundle, path}`; `setCurrent(path:)`
   заменяет/удаляет запись своего pid (install/startup/Save As/close),
   `claim(path)` — атомарный check-and-set; prune: `kill(pid, 0)`
   (`EPERM` = жив), bundle id через `NSRunningApplication`; сравнение
   путей — standardized без регистра, fallback `MacFileStat.sameFile`
   (нужен: `/tmp/...` из argv и `/private/tmp/...` из drop). Lock —
   `flock` с 250 мс; на неудаче/битом JSON — лог и продолжение; запись
   атомарная. Ошибки никогда не блокируют drop.
10. **MRU** (`MruStore`): `save()` — flock `mru.ini.lock` (250 мс; не
    взяли — лог и skip, как Windows), прочитать диск, `brd_mru_merge`
    (новее по `used_ft`), сериализовать, atomic replace, unlock.
    `touchBatch(paths:)` — `brd_mru_touch` в обратном порядке, один
    `save()`; `view = nil` сохраняет view/encoding записей; неудачный save
    логируется. Blank-first штампуется только `install`-ом; same-file
    reload по-прежнему `recordRecent: false`; cap 16 — в приёмке.
11. **FS/HDD** — см. таблицу; новых сырых токенов вне owner-модулей нет.
12. **Печать** — guard фазы 1 (`printController.isActive`) без изменений;
    drop во время печати отклоняется как сейчас.

## FS/HDD (§2.1)

| Доступ | Когда | Класс |
|---|---|---|
| pasteboard / локальность / lexical path | приём, дедуп, prefilter текущего | нет I/O |
| `MacFileStat.isDirectory` | классификация всех перетащенных локальных URL (счёт папок; сетевые mount-пути статятся — drag явный) | 2 |
| `sameFile` текущего | N=1; после sheet по отмеченным ≤32 | 2 |
| `sameFile` реестра | после подтверждения, по кандидатам spawn | 2 |
| registry read/merge/write, claim | register/owner/prune | 3 |
| MRU merge/save | после подтверждения | 3 |
| recovery scan/claim | старт ребёнка | 3 |
| чтение содержимого | N=1/blank-first в родителе; дети после спавна | 2 |

`check_fs_policy_mac.cmake`: `app/OpenFileRegistry.swift` → `state_owners`;
`wrap_MacFileStat.sameFile` дополнить им же; pure-модуль сравнение путей
получает closure. Комментарии не должны содержать `open(`/`stat(`-имена.

## Тесты

- `test_session_mac`: `Selection` — files/порядок/дедуп/папки/refusal 513/
  `localURLCount`; `DropBatchPolicy` — mode 0/1/3/4, defaultChecked 32,
  warning 15/16, stampOrder; `DropSelectionModel` — toggle на cap 32
  (33-й veto), selectAll/clearAll/selectFirst32, openCount/canOpen;
  registry pure — serialize/parse/merge/prune, инъектированное сравнение
  путей, `/tmp` vs `/private/tmp`; `MruStore` — `touchBatch` обратный
  порядок + первый наверху, два store на одном файле (merge, порядок,
  view сохраняется). Механически переписать ~20 `Selection(file:…)`.
- `test_view_mac`: `FileDropView` — `[file1,file2,file3]` → три файла по
  порядку, `[folder,file]`, refusal → callback, отказы/повторы (фаза 1).
  Badge (нет NSDraggingInfo) — pure `localURLCount`; sheet не тестируется.
- `test_hermetic`: sheet/registry/spawn — app target, в тестах окон/
  процессов нет; `DropBatchPolicy` без окон/файлов.
- CMake: `app/DropListSheet.swift`, `app/OpenFileRegistry.swift` — в
  `bred4_mac`; `io/DropBatchPolicy.swift` — в `bred4_mac` и
  `BRED4_MAC_TEST_SOURCES`; новых тест-таргетов нет (ctest 78).
- Живая приёмка (автор, изолированные `CFFIXED_USER_HOME`/
  `BRED4_RECOVERY_DIR`, родитель `open -n --env …`): 1/3/4/16/33;
  папки в наборе/только папки; дубли; blank NoName забирает первый;
  same-file в batch; уже открыт в другом окне (активация, без дубля,
  MRU штамп); повторный drop при sheet; MRU (все до 16, первый наверху,
  дети молчат, same-file не бампает); recovery-промпт ребёнка; spawn
  failure (один агрегированный notice); родитель сверху/дети позади
  (кроме documented-исключений); Esc/Cmd+A/Space/Return; `flo exit: 0` у
  всех процессов; реальный Recovery пуст; `/tmp` vs `/private/tmp`;
  argv `--open-path` и legacy.

## Риски

- **Child-активация:** без child-режима каждый ребёнок активируется
  (`applicationDidFinishLaunching`), а recovery/error-промпты активируют
  всегда — поэтому стартовый `NSApp.activate` и key-окно подавляются;
  исключения документированы, приёмка проверяет burst 32.
- **Claim-гонка:** parent pre-check не авторитетен; дубль закрывает
  child-side claim под локом. Best-effort: таймаут лока/битый JSON →
  лог и продолжение, редкий дубль возможен (не потеря данных).
- **MRU multi-writer:** без lock+merge ребёнок затирает записи родителя;
  merge под локом, skip сохранения на неудаче лока (как Windows), cap 16.
- **Sheet async:** сессия может смениться (меню, activation disk-check);
  captured identity + повторный guard; меню-команды, меняющие сессию,
  отключены; blank/current пересчитываются после sheet.
- **Spawn:** `environment` заменяет окружение — полный merge; completion на
  concurrent queue — main-hop и агрегация; `activates=false` не мешает
  ребёнку активировать себя, это закрывает child-режим.
- **argv:** NSWorkspace вставляет путь приложения первым аргументом;
  `--open-path` парсится явно, legacy bare path сохранён.
- **Case-sensitive APFS:** дедуп по точному пути не склеивает регистр;
  symlink/hardlink-дубли в одном наборе — задокументированное ограничение
  (registry claim ловит по inode, но гонка возможна).
- **Приёмка изоляции:** `open --env` работает (фаза 1); дети наследуют
  merge.
- **О6:** Cmd+Q/Cmd+Tab на процесс — принятое ограничение.
- **32 инстанса:** burst без каскада; Dock/Mission Control — навигация.

## Гейт

`./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**; strict
perf `ctest --test-dir build -L perf --repeat until-pass:3` **2/2**; Release —
по указанию.

## Не входит

CLI/иконка multi-path, tabs, межоконное восстановление, каскад позиций,
retry spawn, hardlink-дедуп, >512 URL, Windows-изменения, Release.

## Результат реализации (2026-12-15)

- **Код:** `FileDropPolicy.Selection` — `files`/`folders`/`refusal`,
  intake 512, дедуп, `localURLCount`, refusal доставляется в `onDrop`;
  `DropBatchPolicy` (mode 0/1/2–3/≥4, checkedLimit 32, warning 16,
  stampOrder) + `DropSelectionModel` + `OpenRegistryPolicy`
  (JSON-codec, prune, replace-self, owner, exact lexical compare);
  `OpenFileRegistry` (open.json + flock 250 мс, atomic replace, bundle-id
  liveness, claim/setCurrent); `MruStore` — flock + merge диска + atomic,
  `touchBatch`; `DropListSheet` (sheet, чекбоксы, папки серые, Space/
  Cmd+A/Return/Esc, AX); `AppController` — `handleDrop`/`executeDrop`
  (same-file → blank-first → MRU → registry/spawn), `NSWorkspace`-spawn
  с `--open-path`, полным merge окружения и `activates=false`,
  child-claim на старте с `exit(0)`, подавление стартового MRU/активации,
  меню-гварды на время sheet, `syncRegistry`. Плюс фиксы аудита:
  `disableSuddenTermination`, `F_FULLFSYNC`, exact-path реестра,
  `diskVerified` + retry в `DocLoader`, Return при 0 отмеченных,
  fallback на spawn при неудачной активации owner'а.
- **Тесты:** `Selection` (порядок/дедуп/папки/refusal 512/non-local),
  `DropBatchPolicy` (mode/default/stamp), `DropSelectionModel` (cap 32,
  warning, select all), `OpenRegistryPolicy` (codec/prune/replace/owner,
  case-sensitive lexical), `MruStore` (batch reverse, merge двух
  store, создание каталога до лока), `testUnverifiedSave`; view —
  multi-file/refusal. `fs_policy_mac`/`test_hermetic` зелёные, ctest 78.
- **Живая приёмка (финальная сборка, изолированные env, PID 34671):**
  N=1 — замена в текущем окне; N=2 — два окна, родитель сверху; 3 файла +
  папка — notice + 3 окна (порог sheet считается по файлам); 4 файла +
  папка — sheet с ListView, папка серая, `Open (4)`; Space/Select All/Esc
  работают (Cmd+A недоступен на PC-клавиатуре — кнопка зачтена);
  16 файлов — warning, Cancel без окон; Select All (37 элементов) —
  32 отмечены, `Select First 32`, папки серые, Cancel; same-file
  `f02`+`f28` — info-алерт + окно `f28`; batch `f04` (открыт в другом
  окне)+`f29` — активирован owner, spawn только `f29` (8 процессов, без
  дубля); blank New + `f30`+`f31` — `f30` в окне, `f31` новым; повторный
  drop при открытом sheet — второго sheet нет, drop проигнорирован
  (notice не виден: drop уходит в sheet-окно). MRU до quit:
  `f30, f31, f03, f04, f29, f28, f05, f06, f07, f01` — batch в обратном
  порядке, первый сверху, same-file не бампает; после quit порядок
  отражает закрытие. Все 9 процессов — `flo exit: 0 live blocks,
  0 bytes`; оба Recovery-каталога пусты; стенд `/tmp/bred4-dnd2` удалён.
- **Наблюдения:** N=1 drop файла, открытого в другом окне, открывает дубль
  в текущем окне — задокументированный backlog (Windows parity);
  `Cmd+A` в sheet проверен только кодом; notice при drop на sheet
  не виден (window-modal sheet перехватывает drag); фокус при
  activate-existing неоднозначен (лог подтверждает ровно одну
  активацию и один spawn).
- **Гейт:** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**;
  strict perf `ctest --test-dir build -L perf --repeat until-pass:3` **2/2**;
  Release — по указанию.
