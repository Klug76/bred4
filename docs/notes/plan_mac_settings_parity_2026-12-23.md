# План: mac — хвост Settings-паритета (indent, reload, display)

Дата: 2026-12-23. Статус: ред. 2 — после аудита
(`docs/notes/audit_plan_mac_settings_parity_2026-12-23.md`), реализовано 23.12.

## Цель

Закрыть оставшиеся разрывы mac GUI относительно Win32/TTY в настройках:

1. **Per-type Indentation**: `Tab size` (1..16), `Indent` (Auto/Spaces/Tabs),
   `Virtual space` для выбранного расширения (сейчас у mac только vspace
   override из View-меню; UI/полей нет).
2. **Reload-on-activation**: выбор поведения при изменении файла на диске
   (`Auto` / `Ask` / `Notify`) вместо жёсткого `.auto`.
3. **Display-чекбоксы** `Crosshair` и `Highlight Brackets` в окне Settings.

Не входит: elevated-save mac GUI (отклонено автором), TTY/Windows,
per-syntax `@<syntax>`-ключи (mac хранит per-extension), сохранение чужих
секций `settings.ini` (mac writer по-прежнему пишет только известные
mac-секции).

## Решения

### Ключи и формат

- `[indent]` (совместимо с TTY/mac-записью, `vspace` дополнительно читает
  `on|off` для Win-файлов):
  - `tab.<ext>=1..16`; при чтении вне диапазона — игнор (не clamp);
  - `indent.<ext>=spaces|tabs`; при чтении `auto` — `removeValue(forKey:)`
    (снимает ранее прочитанный override), `spaces`→1, `tabs`→2; иные строки
    игнорируются; писатель `auto` не пишет;
  - `vspace.<ext>=1|0` (читается также `on|off`); писатель пишет `1|0`.
  - Ключи расширения: lower-case и существующие `safeExtension`/
    `storedExtension`; добавить запрет/замену `/`, `\` (как `=`/control),
    санитайзеры применяются и к новым сеттерам.
- `[settings] reload_on_activate=0|1|2` (Win32-совместимо:
  **0 = Notify, 1 = Ask, 2 = Auto**, дефолт **2**); читать только 0..2,
  невалидное игнорировать.
- `[indent]` пишется, если непуст любой из `tabSizeOverrides`/
  `indentOverrides`/`vspaceOverrides` (ключи сортированы по ext, строки
  `indent.` — через `brd_ini_w_key_escaped`); `[settings]` — отдельной
  секцией после `[print]`.
- `SettingsStore.readSettings`: сначала разбор ключа, затем значения:
  для `indent.` — точные строки `auto|spaces|tabs`; для остальных —
  `brd_ini_parse_i32`/строки `vspace`; секции не проверяются (как сейчас,
  тесты используют sectionless-фикстуры).

### SettingsStore

- `MacSettings`: `tabSizeOverrides: [String: Int32] = [:]`,
  `indentOverrides: [String: Int32] = [:]` (1 spaces, 2 tabs; отсутствие =
  Auto), `reloadMode: Int32 = 2`.
- `SettingsPatch`: set/remove словари для tabSize/indent, скаляр reloadMode
  во всех местах (`init(from:to:)`, `isEmpty`, `merge`, `apply`).
- `clamp`: `reloadMode` 0...2; `tabSizeOverrides` фильтр значений 1...16;
  `indentOverrides` фильтр 1...2; ключи — через `storedExtension`.
- Резолв:
  - `static func indentLanguage(forPath path: String?) -> BrdLang` —
    `brd_lang_from_path(path)`; `forExtension ext`: `"untitled"` → NONE, иначе
    `brd_lang_from_path("x." + ext)` (после санитайза ext);
  - `static func defaultIndent(forLanguage lang: BrdLang) -> BrdIndentPrefs`
    (`brd_indent_defaults`), `static func defaultIndent(forPath path: String?)`;
  - `indent(forPath:language:)` и `indent(forExtension:language:)`:
    язык = `language ?? <вывод из path/extension>`, дефолт
    `brd_indent_defaults(lang)`, затем override-словари по ключу ext.
    AppController передаёт эффективный язык сессии
    (`session.language != BRD_LANG_NONE ? session.language
    : session.autoLanguage`, как TTY `tty_session_indent`); SettingsWindow
    получает текущий язык для текущего ext (`show(forPath:language:)`),
    для другого введённого ext — extension-вывод. Без settings fallback
    вызывает `defaultIndent(forPath:)`.
- Сеттеры с default-prune (как Win `win_prefs_apply_indent_choice`):
  - `setTabSize(_:forExtension:/forPath:)` — clamp 1..16; если равно дефолту
    (из `indentDefaults` для ext/path) — удалить ключ, иначе записать;
  - `setIndentMode(_:forExtension:/forPath:)` — сравнить с дефолтным mode
    (`indentDefaults`), при равенстве удалить, иначе записать 1/2;
  - `setVspace(_:forExtension:/forPath:)` — сравнить с дефолтным vspace,
    при равенстве удалить, иначе записать; существующие вызовы View-меню
    сохраняют смысл, возврат к дефолту снимает ключ;
  - `setIndent(tabSize:mode:vspace:forExtension:)` — один `update` на три
    поля (для Apply);
  - `clearTypeOverrides(forExtension:)` — один `update` удаляет
    syntax/diag/tab/indent/vspace.
- `MacReloadMode`: в `DiskPolicy.swift` добавить `.notify`,
  `init(setting: Int32)` (0→notify, 1→ask, 2→auto; валидный диапазон,
  fallback `.auto` для остальных) и `settingValue`.

### Применение к сессии/панелям

- `MacSession.applyIndent(_ prefs: BrdIndentPrefs) -> Bool`: установить
  `brd_doc_set_tab_size`/`brd_doc_set_indent_mode` при изменении; вернуть
  `true`, если изменился `tab_size`.
- `EditState.repairAfterTabChange()` (зеркало `win_edit_set_tab_size`):
  - BLOCK + `caret_cell >= 0`: пересчитать `caret_col` из `caret_cell`
    (`colOfCellWrapped`/аналог), иначе
  - `caret_cell >= 0`: при известном `lineCellsBounded(caret_row)` и
    `caret_cell > cells` выставить `caret_voff = caret_cell - cells`, иначе
    `brd_edit_set_caret(core, row, col, false)`;
  - `brd_edit_goal_sync(core)`, если `caret_cell >= 0` или число клеток
    строки известно.
- `EditView`:
  - `func caretInViewport() -> Bool` (использует текущий `state` и `viewport()`)
    для захвата `reveal` до изменения tab size;
  - `applyIndent(vspace: Bool, tabChanged: Bool, caretWasVisible: Bool)`:
    `setVirtualSpace(vspace)`; при `tabChanged`: `rowCache.clear()`,
    `state.repairAfterTabChange()`, `state.syncWrap(widthCells:visibleRows:)`,
    `state.finishCaret` при `caretWasVisible` и фокусе, иначе
    `state.clampScroll`; `pullScrollFromState()`, `startScanTimer()`,
    `updateStatus()`, `needsDisplay = true`;
  - `applyDisplay(lineNumbers:wrap:invisibles:crosshair:brackets:)` —
    независимые toggle без общего early return; каждый изменившийся флаг
    вызывает refresh/status/needsDisplay (для `setCrosshair`/`setHighlightBrackets`
    явно `refreshBrackets` при необходимости + redraw).
- `AppController.applySessionPolicies(to:)` (переименование/расширение
  `applyLanguagePolicies`):
  - `session.applyPolicies(...)`;
  - `lang = session.language != .none ? session.language : session.autoLanguage`;
  - `indent = settings?.indent(forPath: session.path, language: lang)
    ?? SettingsStore.defaultIndent(forPath: session.path)`;
  - захватить `caretInViewport` всех панелей до смены tab;
  - `tabChanged = session.applyIndent(indent)`;
  - по панелям: `diagTipsEnabled`, `applyIndent(vspace: indent.vspace,
    tabChanged: tabChanged, caretWasVisible: ...)`, `applyDisplay(...)` с
    5 полями, `documentDidChange()`.
  - Вызовы: init (панелей ещё нет — doc настроен, view создаётся после),
    `selectSyntax`, `settingsChanged`, `write`, `install`.
  - В `install`: после `session = fresh` и применения политики явно
    применить resolved `indent.vspace` и display-флаги к `fresh.state` и
    второму состоянию до attach; `fresh.path`/язык уже актуальны.
  - `showSplit`: второй state получает vspace из общего резолвера
    (`settings?.indent(forPath: session.path, language: lang).vspace ??
    SettingsStore.defaultIndent(forPath: session.path).vspace`), как и
    display-флаги.
  - `toggleCrosshair`/`toggleHighlightBrackets`/`toggleVirtualSpace` зовут
    `settingsWindow?.syncViewToggles()`/`syncIndent(forPath:language:)`.

### Reload mode

- `MacDiskPolicy.activation`: после проверок baseline/unchanged/lastNotice,
  если `mode == .notify` — вернуть `.notify` для любого расхождения (ok,
  missing, inaccessible); иначе прежний разбор (auto/ask + missing/
  inaccessible). `MacDiskAction` получает `.notify`.
- `checkDiskOnActivate`: `mode = settings.map { MacReloadMode(setting: $0.values.reloadMode) } ?? .auto`;
  `.notify` в первом же switch: `setDiskNotice(current, for: session)` +
  `MacLog.event`, return (без alert/reload для любого состояния).
  `MacDiskPolicy.diskPending`/статус-бар (`changed on disk`/`file deleted`/
  `disk unreadable`) и Save-доступность сохраняются; Save на чистом
  pending-буфере идёт через обычный конфликт-промпт.
- Смена режима: AppController хранит последний применённый `MacReloadMode`;
  при его изменении сбрасывает `session.lastDiskNotice` (чтобы Auto/Ask
  переоценили divergence) и обновляет статус; для `settingsChanged`/UI
  popup достаточно, затем `checkDiskOnActivate()` при видимом key-window.

### SettingsWindow

- Контролы:
  - `reloadPopup`: `Reload automatically` (tag 2), `Ask before reloading`
    (tag 1), `Notify only` (tag 0); строка `Changed on disk:` после master
    чекбоксов; действие `reloadChanged()` пишет `reloadMode` и зовёт
    `onChange`.
  - `tabField` (ширина 40), `indentPopup` (`Auto` 0/`Spaces` 1/`Tabs` 2),
    `vspaceBox` (`Virtual space`) — строка `Indentation:` под строкой
    File type/Syntax/Diagnostics.
  - `crosshairBox` (`Crosshair`), `bracketsBox` (`Highlight Brackets`) — в
    блок display-чекбоксов; `displayChanged()` пишет все 5 полей;
    `syncViewToggles` синхронизирует все 5.
- `show(forPath:language:)`: сохраняет path/language, заполняет
  reloadPopup, `loadOverrides`, `syncViewToggles`.
- `loadOverrides(for ext)`: syntax/diag + `settings.indent(forExtension: ext,
  language: languageForShownPathIfSameExt)` → tabField, indentPopup,
  vspaceBox.
- `controlTextDidEndEditing`/`controlTextDidChange`: при изменении `extField`
  (end editing) нормализовать/проверить ext (запрет `/`, `\`, control, `=`,
  пустой → не менять) и `loadOverrides` для нового ext; `applyOverride`
  использует текущий `ext` (если в поле другое имя — сначала загрузить его
  значения, затем применить текущие контролы; порядок зафиксировать).
- `applyOverride()`: один `settings.update` на syntax/diag/tab/indent/vspace:
  - tab парсится pure-функцией (`parseTabSize`: не число → nil → поле
    возвращается к эффективному, запись не делается; число клампится 1..16);
  - default-prune: tab==дефолт → remove; mode auto → remove; vspace==дефолт
    для ext/языка → remove; syntax/diag как раньше;
  - `loadOverrides`, `onChange?()`.
- `removeOverride()`: `settings.clearTypeOverrides(forExtension:)`,
  `loadOverrides`, `onChange`.
- `syncIndent(forPath:language:)` для View→Virtual Space и `refreshSession`
  при Save As/смене пути, если окно видимо (обновить ext/language/контролы).
- Высота окна: вместо магической константы использовать
  `stack.fittingSize`/`window.setContentSize` (ориентир ~600 pt) с нижним
  ограничением; проверить отсутствие обрезки (живая GUI-приёмка по
  разрешению автора; headless UI-теста окна нет). Pure-парсер tab вынести
  статической функцией в SettingsWindow/SettingsStore, чтобы тестировать
  без UI.

### Тесты

- `tests/test_session_mac.swift`:
  - `testSettingsStore`: дефолт reloadMode=2; tab/indent/vspace override
    round-trip; строки `indent.<ext>=spaces|tabs|auto` (включая `auto` после
    `spaces` снимает); `on/off` для vspace; невалидные/вне диапазона
    значения игнорируются при чтении; clamp/фильтр в памяти; `indent(forPath/
    forExtension:language:)` дефолты (txt/c/untitled/Makefile/.foo с
    override-языком), default-prune `setTabSize`/`setIndentMode`/`setVspace`,
    `setIndent` одним update, `clearTypeOverrides` все пять; странные ext
    с `/`, `\`, control; `parseTabSize`.
  - `testSettingsMerge`: merge/remove/pending новых карт и reloadMode между
    двумя инстансами; no-op update.
  - `testDiskPolicy`: `.notify` для clean/dirty/missing/inaccessible и
    lastNotice-дедупа; маппинг `MacReloadMode(setting:)` (0/1/2 + fallback);
    default=auto.
  - `MacSession.applyIndent`: doc tab_size/indent_mode, `tabChanged` только при
    смене tab; повторное применение false.
- `tests/test_view_mac.swift`:
  - `testIndentSettingsApply`: tab size меняет `state.cellOf`/`cells` для
    строки с табом; `applyIndent` с `tabChanged` перерисовывает/обновляет
    wrap (строка с табом под wrap меняет totalRows/строки), `vspace` toggle;
    `repairAfterTabChange` для vspace/BLOCK каретки (по Win-логике);
    `caretInViewport`/reveal; split-панели получают одинаковый vspace/tab
    эффект.
  - `testSettingsDisplaySync`: расширить на 5 полей (lineNumbers/wrap/
    invisibles/crosshair/brackets), проверить независимое применение, в т.ч.
    когда invis не меняется.
- `tests/test_edit_mac.swift`? Для `EditState.repairAfterTabChange` можно
  тест в `test_view_mac`/`test_session_mac`; CMake не меняется.

### Документация

- `docs/ARCHITECTURE.md`: mac activation/reload mode/notify, mac Settings
  (indent/reload/display), int/§Settings; `docs/keys.md`: маппинг
  `reload_on_activate=0|1|2` (0 notify,1 ask,2 auto) и ключи `[indent]`;
  `memo/facts-macos.md`, запись в `memo/log-macos.md`.

## Проверка

1. `./build.sh Debug` — чисто, без Swift-предупреждений.
2. `ctest --test-dir build -R "^(test_session_mac|test_view_mac|test_edit_mac)$" --output-on-failure`.
3. Полный `ctest --test-dir build -LE perf` — 79/79.
4. Опционально (с разрешения автора): GUI-приёмка Settings-окна (все
   контролы видны, Apply/Remove, reload-mode, сохранение; `Cmd+Q` →
   `flo exit: 0`).

## Риски

- Default-prune `setVspace` меняет поведение View→Virtual Space (возврат в
  дефолт удаляет ключ); проверить существующие тесты store/merge.
- Эффективный язык для дефолтов vspace (`session.language`/`autoLanguage`)
  может отличаться от path-only, как было раньше у mac vspace; это
  соответствует TTY/Win и фиксируется тестами Makefile/syntax override.
- C-типы `BrdIndentMode`/`BrdIndentPrefs` в Swift: проверить rawValue/
  именование полей и конверсии при сборке.
- Смена tab size меняет клетки/deriv/каретку; `repairAfterTabChange` должен
  повторять Win-поведение для BLOCK/vspace; не дёргать неактивные панели
  лишним reveal (использовать захваченный `caretWasVisible`).
- Layout Settings-окна с новыми строками может обрезаться — `fittingSize`
  и живая проверка.
- Notify на mac — статусный индикатор + лог, не тост (тост-подсистемы нет);
  missing/inaccessible в notify не показывают alert.
