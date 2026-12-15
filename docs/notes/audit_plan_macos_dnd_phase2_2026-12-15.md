# Аудит плана mac DnD Фаза 2 (2026-12-15)

**Вход:** `docs/notes/plan_macos_dnd_phase2_2026-12-15.md` (ред. 1).
**Метод:** независимый read-only аудит; сверены `AppController.swift`
(`applicationDidFinishLaunching`, `startupSession`, `promptRecovery`,
`showError`, `install`, `closeSession`, `handleDrop`, `sameFileDrop`,
`saveViewState`), `FileDropView.swift`, `FileDropPolicy.swift`,
`MruStore.swift`, `RecoveryStore.swift`, `MacSession.swift`, `EditView.swift`,
`src/core/brd_mru.*` (`brd_mru_merge`, `BRD_MRU_CAP`), `win_mru.c`
(lock+merge), `win_main.c:530-563,1857` (child-side `activate_existing`),
`NSWorkspace.h` (`OpenConfiguration`), `CMakeLists.txt`,
`tests/check_fs_policy_mac.cmake`, `tests/check_test_hermetic.cmake`,
`tests/test_session_mac.swift`, `tests/test_view_mac.swift`. Рабочие файлы
не менялись.

**Вердикт: rework** — направление верное (multi-window parity, папки,
same-file, MRU, реестр), но три механики небезопасны в записанном виде, а
контракты sheet/refusal недоопределены.

## Blocker

1. **Ребёнок активирует себя сам — «родитель сверху» не удержится.**
   `activates=false` управляет только стартом (`NSWorkspace.h`), а каждый
   процесс в конце `applicationDidFinishLaunching` безусловно зовёт
   `NSApp.activate(ignoringOtherApps: true)` после
   `makeKeyAndOrderFront`; `promptRecovery`/`showError` активируют при
   отсутствии окна. Burst 32 = activation storm.
   **Правка (ред. 2):** child-режим пропускает стартовый `NSApp.activate`,
   окно не делает key (`orderFrontRegardless`); recovery/error-промпты
   активируют осознанно (исключение), родитель активируется до spawn.
2. **Реестр был parent-side only — дубли возможны.** Две быстрые дропы или
   два родителя видят «owner нет» и спавнят дважды; ребёнок регистрируется
   лишь в `install`/startup. Windows решает child-side
   `activate_existing` до создания окна.
   **Правка:** атомарный `claim(path)` под локом **до** создания окна на
   каждом старте с путём; живой owner → активировать и `exit(0)`; parent
   check — оптимизация; `owner == self` не спавнит.
3. **MRU становится multi-writer, а `MruStore.save` не блокирует и не
   мержит.** Дети пишут при Save/Open/Close и затирают записи родителя.
   `brd_mru_merge` есть; Windows делает lock → read → merge → commit.
   **Правка:** `save()` под flock (`mru.ini.lock`, 250 мс), merge диска в
   память, затем сериализация; на неудаче лока — лог и skip. Тест на два
   store/один файл.

## Major

1. **Контракт sheet/текущего файла противоречив**, completion не
   session-safe: меню New/Open/Open Recent/Reload/Save As во время sheet
   остаются доступны и могут сменить/переpath-ить сессию; `session != nil`
   не защищает, blank/current могут устареть. **Правка:** текущий файл
   остаётся в sheet, партиция — при исполнении; captured `session` и
   повторный guard (та же сессия, sheet, print, modal); меняющие сессию
   пункты меню отключены.
2. **Refusal >512 не доходит до контроллера:** `Selection` не имеет поля
   отказа, view возвращает false и не зовёт `onDrop`; notice невозможен,
   badge врёт. **Правка:** `Selection.refusal = .tooMany`, refusal
   доставляется в `onDrop`, badge 0, тест 513.
3. **Pre-sheet `targetsCurrent` статит всех кандидатов** (до 512, включая
   `/Volumes`), противоречит FS-таблице и Windows prefilter. **Правка:**
   до sheet — только lexical; `sameFile` — после sheet по отмеченным ≤32 и
   для N=1.
4. **Обновления реестра неполны:** `register` не убирает старый путь
   (New/Save As оставляют stale entry); pure-часть с `MacFileStat.sameFile`
   упадёт на fs policy. **Правка:** `setCurrent(path?)` заменяет/удаляет
   запись pid на install/startup/Save As/close; pure-модуль принимает
   comparator closure.
5. **Liveness по pid небезопасен** (PID reuse, EPERM, hidden owner).
   **Правка:** проверять bundle id через `NSRunningApplication`, `EPERM` =
   жив, `unhide()` + `activate()`, лог результата.
6. **Decision surface sheet не тестируется** (cap 32, Select First 32,
   live Open (N), граница warning, mode 0); Space/Cmd+A не работают на
   голом NSTableView; AX на строку не задан. **Правка:** `DropSelectionModel`
   в pure-модуле + тесты; subclass table для Space/Cmd+A; per-row AX;
   lifetime контроллера sheet.
7. **Completion spawn на concurrent queue:** 32 ошибки перезапишут notice.
   **Правка:** main-hop, счётчик на batch, лог по путям, один агрегированный
   notice.
8. **MRU-детали:** cap 16; blank-first нельзя штамповать до успешного
   install; merge — до штампа. **Правка:** blank-first исключён из
   `touchBatch`, штамп даёт `install`; cap 16 в приёмке.
9. **Recovery-промпт ребёнка — гарантированный focus steal**, не «может
   остаться позади». **Правка:** зафиксировать как осознанное исключение
   (data safety), `showError` в child-режиме — тоже исключение.
10. **argv хрупок:** NSWorkspace вставляет путь приложения первым
    аргументом; `arguments = [path]` + `CommandLine.arguments[1]` может
    поехать. **Правка:** `--open-path <path>`, legacy bare path сохранён.
11. **Lock без stale/retry-контракта:** `O_EXCL` от упавшего писателя
    навсегда ломает регистрацию. **Правка:** flock с таймаутом 250 мс,
    лог и продолжение (best-effort).
12. **Same-file в batch только по точному пути:** symlink+target в одном
    наборе дадут два окна. **Правка:** задокументированное ограничение;
    `sameFile` по отмеченным ≤32; registry claim ловит inode при удаче.

## Minor

- Точность факта: стартовый `saveViewState` — только когда нет
  `recoveryView`.
- Blank-предикат: использовать `brd_doc_has_text` (уже есть в ядре), не
  выписывать `lineCount/lineLength`.
- Определить `mode(0) = .none`; warning — по отмеченным ≥16; intake
  считать по сырым локальным URL до дедупа.
- ~20 литералов `Selection(file:…)` в `test_session_mac` переписать
  механически; badge проверять pure-хелпером, не через NSDraggingInfo.
- Реестр: имя `open.json` (не `open.ini` при JSON); CMake-списки — решить
  file-vs-метод для spawner; sheet: `NSPanel` как sheet, lifetime явно.
- Completion-guard добавить print/modal; повторный drop — notice, не тишина.
- `touchBatch` логирует неудачный save; `addsToRecentItems=false`,
  `promptsUserIfNeeded=false`; `NSApp.activate()` в новом коде.
- Приёмка: «все открытые» = до 16; фокус-кейс «родитель сверху» — кроме
  documented-исключений; изоляция родителя — `open -n --env` (работает,
  проверено в фазе 1).
- Гейт-критерии фазы 1 перенести в план (76/76, perf 2/2, Release по
  указанию).

## Верно без правок

- mac: один процесс = одно окно, кода spawn нет; startup с путём делает
  recovery-промпт; recovery fan-out/cleanup отсутствуют; `MruStore.touch`
  сохраняет каждый вызов, `view=nil` сохраняет view/encoding; обратный
  порядок touch кладёт первый путь наверх; `brd_mru_merge` — union, новее
  по `used_ft`, cap 16.
- `Selection` — первый файл + папки; `hasLocalFileURL` stat-free;
  `targetsCurrent` — `sameFile`; phase-1 same-file/folder-notice и
  `recordRecent:false` на месте; `FileDropView` stat-free в prepare,
  единый `onDrop`, guard `canAcceptDrop`.
- CMake: `bred4_mac` и `BRED4_MAC_TEST_SOURCES` — явные списки, новых
  файлов нет; ctest 78; hermetic сканирует только `tests/*`; app-only
  sheet/registry/spawner его не трогают.
- FS policy: glob всех Swift, owners по путям; `OpenFileRegistry` —
  `state_owners`, `sameFile` — в `wrap_MacFileStat.sameFile`.
- `NSWorkspace.OpenConfiguration`: `arguments`/`environment` — только для
  нового инстанса; `environment` — полное окружение (нужен merge);
  `activates` — стартовый; completion — concurrent queue.
- Windows-эталон child-claim/MRU-lock/merge и `brd_doc_has_text` как
  blank-предикат.

## Открытые вопросы → решения ред. 2

1. Scope дедупликации: child claim — на каждом старте с путём (дети и
   Finder double-click); N=1 drop в том же процессе — backlog.
2. Sheet: текущий файл видим и отмечен; партиция — при исполнении.
3. Warning: по отмеченным ≥16, живой.
4. MRU cap: 16 (ядро), «все открытые» = до 16.
5. Recovery-промпт ребёнка: активация разрешена как исключение.
6. Реестр: best-effort, таймаут лока → лог и продолжение.
7. MRU: Windows lock+merge принят.
8. Приёмка: родитель — `open -n --env`, дети наследуют merge.
