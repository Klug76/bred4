# План: неблокирующий end session + recovery (macOS) — 30.11.2026

Статус: план, реализация **не начата**. Win32 вне scope (делается на
Windows-машине); core не меняется — используется готовый
`brd_doc_snapshot`/`brd_doc_from_snapshot`. Документ-основание:
`docs/mac_end_session.md` (сверен с SDK, см. §2).

## 1. Проблема

`applicationShouldTerminate` сейчас всегда идёт через
`confirmDestructiveAction()` (AppController.swift:208): на logout/shutdown
это модальный Save/Cancel/Don’t Save. Cancel возвращает
`NSTerminateCancel` и **отменяет завершение сессии**; долгий ответ даёт
пользователю окно «приложение мешает завершению». Windows уже работает
неблокирующе (`WM_QUERYENDSESSION` → тихий recovery → TRUE); на mac recovery
нет вообще, поэтому убрать prompt без потери данных нельзя.

Дополнительно: `applicationWillTerminate` не гарантирован, система может не
ждать; снимок должен существовать на диске **до** финального обработчика.

## 2. Факты (проверено по коду и SDK)

- `kAEQuitReason` — атрибут `kAEQuitApplication`; значения по SDK:
  `kAEReallyLogOut`, `kAEShutDown`, `kAERestart`, `kAEQuitAll`.
  `kAEShowRestartDialog`/`kAEShowShutdownDialog` — события **к loginwindow**,
  не причины quit.
- Swift-имена проверены `swiftc -typecheck` (`import AppKit`,
  `import CoreServices`):
  `NSAppleEventManager.shared().currentAppleEvent?
   .attributeDescriptor(forKeyword: kAEQuitReason)?.enumCodeValue`.
  Для `⌘Q` атрибута нет; для Dock → Quit Apple Event есть, причина — уточнить
  логированием.
- `NSWorkspaceWillPowerOffNotification` существует (NSWorkspace.h).
  Power-off отменить нельзя; `SessionDidResignActive` — fast user switching,
  процесс продолжает жить.
- Snapshot уже платформенно-нейтрален: `brd_doc_snapshot` / версия 2 /
  `brd_doc_from_snapshot` (внутренние байты, per-line EOL, кодировка/BOM в
  `BrdFile`). Win оборачивает его своим контейнером (`win_recovery.c`).
- Mac state stores живут в `~/Library/Application Support/Bred4/` (MruStore,
  SettingsStore); fs-policy (`tests/check_fs_policy_mac.cmake`) разрешает FS
  только `DocLoader`, `MacSession`, `FileWriter`, `MruStore`,
  `SettingsStore`, `FileState`. Новый recovery-стор — новый владелец.
- mac FS policy прямо запрещает stat/open путей из метаданных (recovery
  headers) — план учитывает это в UX восстановления (§7).
- CMake перечисляет mac-исходники явно для app и test targets
  (`CMakeLists.txt:316`, `:376`).

## 3. Решения

- **Контейнер mac-only**, поля как у win (path, encoding/BOM/EOL, disk
  baseline, view persist, snapshot body), но path в UTF-8, без
  `WINDOWPLACEMENT` и `lang`; свой magic + version 1.
- **Каталог**: `Application Support/Bred4/Recovery`, override
  `BRED4_RECOVERY_DIR` (как у win, для тестов).
- **Файл**: `rec-<pid>-<unix>.brd` на процесс; на старте берётся самый новый
  валидный. Запись атомарная (temp в том же каталоге + fsync + rename),
  битый/чужой файл переименовывается в `.bad`, не удаляется.
- **Снимок существует только пока документ dirty.** Clean (save, undo к
  saved, reload, install, Don’t Save) → файл удаляется.
- **Триггеры**: debounce 3 с после правки; немедленный flush на
  resign-active, `NSWorkspaceWillPowerOffNotification` и session end.
- **Session end**: read reason → если logout/shutdown/restart и dirty →
  синхронный снимок → `NSTerminateNow` без диалога. Сбой записи логируется и
  **не блокирует** выход.
- **Обычный Quit/Close** — без изменений: Save / Cancel / Don’t Save.
- **Restore — win-паритет через `openWithRecovery(path)`**: CLI, Open и
  Recent идут одним путём. Запрошенный путь — явное действие пользователя,
  поэтому его `stat` разрешён; путь из заголовка только сравнивается строкой.
  stat совпал с сохранённым baseline → Restore/Discard; разошёлся или файла
  нет → Restore Buffer / Open from Disk / Cancel. Только no-arg запуск
  (untitled) не имеет запрошенного пути: там Restore/Discard по метаданным,
  без stat; после клика сохранённый path становится save target.
- **Восстановленный документ dirty**: `MacSession.recovered = true`,
  `dirty` считает `brd_edit_dirty(doc, true)`; `brd_doc_mark_loaded` не
  зовётся, `has_saved = false`. Первый Save штампует baseline и удаляет
  снимок.
- **Не берём**: `NSTerminateLater` (запись синхронная), NSDocument/autosave/
  Versions (чужая продуктовая модель), Sudden/Automatic Termination (в
  Info.plist не объявлены), «⌘Q без диалога».
- **Undo/state id в снимок не попадают** (следует из smart dirty): после
  restore история пустая, документ dirty.

## 4. Контейнер (little-endian, поля по одному)

```
u32 magic; u16 version; u16 reserved; u32 header_size;
u32 snapshot_len; u64 time_unix;
u32 path_len;                 // UTF-8 bytes, 0 = NoName
u32 encoding; u32 bom; u32 eol_policy;
u32 disk_state;               // 0 ok, 1 missing, 2 inaccessible
u64 disk_size; i64 mtime_sec; i64 mtime_nsec;
u32 view_flags;
i32 caret_row, caret_col, caret_cell;
u64 src_off, src_line_off;
u32 src_at_eol, caret_affinity;
i32 h_scroll, v_scroll;
path bytes
snapshot blob                 // brd_doc_snapshot
```

`header_size` — граница до blob; `snapshot_len` — размер blob. Лимит:
`3 * BRD_MAX_FILE_SIZE + 4096` (как win). Magic отдельный от win, чтобы
контейнеры не путались. `view_*` — ровно поля `BrdViewPersist`
(`brd_view_persist.h`); `disk_state` — `MacFileStat.State`.

## 5. Компоненты и файлы

Новые:
- `src/platform/mac/io/RecoveryStore.swift` — каталог/scan/write/read/
  delete/quarantine; единственный новый FS-владелец (Application Support).
  API: `write(doc:info:view:) -> URL?`, `newest() -> Candidate?`,
  `load(_:pool:) -> LoadedRecovery?`, `delete(_:)`, `quarantine(_:)`.
- `src/platform/mac/io/QuitPolicy.swift` — `MacQuitPolicy.reason(from:)`,
  `isSessionEnding(_:)`; тестовый шов `BRED4_QUIT_REASON` (четырёхбуквенный
  код) для живой проверки session-end без logout.

Изменения:
- `MacSession.swift`: `init?(recovered: RecoveryStore.Loaded)`;
  `private(set) var recovered`; `dirty` → `brd_edit_dirty(doc, recovered)`;
  `recoveryInfo(view:)` (path/encoding/bom/eolPolicy/disk);
  `discardRecovery()`. При restore кодировка/BOM/EOL/disk берутся из
  заголовка; `EditState` создаётся как обычно.
- `AppController.swift`: стартовый restore-prompt; `recoveryTimer` (3 с) из
  `paneNoteEdited`; наблюдатели resign-active и power-off;
  `applicationShouldTerminate` по `MacQuitPolicy`; удаление снимка в
  `write` (после успешного save), `install`/reload и в ветке «Don’t Save».
  `closeSession` снимок не трогает (на session end он должен остаться).
- `tests/check_fs_policy_mac.cmake`: `RecoveryStore.swift` в `state_owners`.
- `CMakeLists.txt`: новые файлы в `bred4_mac` и `BRED4_MAC_TEST_SOURCES`;
  новый target `test_recovery_mac` через `bred4_add_test_mac`.
- `docs/ARCHITECTURE.md`, `memo/facts-macos.md`, статус backlog в
  `PLAN.md`, запись в `memo/log-macos.md`.
- `Info.plist` — без изменений.

## 6. Жизненный цикл снимка

- `paneNoteEdited` → `scheduleRecovery()`: таймер 3 с сбрасывается на каждой
  правке.
- Таймер: если `documentDirty` → `write`; иначе → `delete` (инвариант
  «снимок ⇔ dirty»).
- `applicationDidResignActive` и power-off → немедленный `flushRecovery()`
  (без ожидания таймера).
- Успешный `write` (save) → `discardRecovery()`; `install`/reload →
  `discardRecovery()`; «Don’t Save» → `discardRecovery()`.
- Session end → `flushRecovery()` даже если таймер ещё не сработал; файл
  остаётся.
- Флаг `recoveryWriteInProgress` — не писать снимок во время save; ошибка
  записи логируется, последний удачный снимок не удаляется.
- Порог автоснимка: `brd_doc_text_bytes <= 16 MiB`; forced (resign/session
  end) до 64 MiB; выше — лог и пропуск (значение tunable, см. §11).

## 7. Restore при старте

1. Запрошенный путь (`argPath`, Open, Recent) → `openWithRecovery(path)`:
   найти recovery с тем же путём (строковое сравнение, без FS); нет —
   обычный open.
2. Есть recovery → `stat` **запрошенного** пути (класс 2, явное действие) и
   сравнить с `info.disk`:
   - совпал → Restore / Discard;
   - разошёлся или файла нет → Restore Buffer / Open from Disk / Cancel.
3. Restore Buffer → сессия из снимка с `path = requested` (не строка из
   заголовка), encoding/BOM/EOL/disk — из заголовка, view
   восстанавливается. Open from Disk → обычная загрузка requested; удачный
   open удаляет recovery. Cancel — снимок остаётся.
4. No-arg запуск (untitled): `newest()`; Restore/Discard; путь из заголовка
   не stat’ится, после клика Restore он становится save target; нет пути —
   untitled.
5. Снимок не читается/не помещается в пул → `.bad`, лог, обычный путь.
6. Reload recovery не проверяет: это явный выбор диска.
7. Мульти-инстанс: каждый процесс пишет свой `rec-<pid>-...`; на старте
   восстанавливается самый новый валидный, остальные остаются лежать.
8. Для no-arg restore конфликт с диском всплывёт при первом Save штатным
   changed/removed-диалогом: до клика Restore FS по пути из заголовка нет.
   Для requested-path restore конфликт уже разрешён на шаге 2.

Мульти-инстанс: каждый процесс пишет свой `rec-<pid>-...`; на старте
восстанавливается самый новый валидный, остальные остаются лежать.

## 8. Quit / session end

```swift
func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
    if MacQuitPolicy.isSessionEnding(MacQuitPolicy.currentReason()) {
        if documentDirty { flushRecovery() }   // синхронно, ошибка → лог
        return .terminateNow                    // диалог не показываем
    }
    return confirmDestructiveAction() ? .terminateNow : .terminateCancel
}
```

- `MacQuitPolicy`: session end = `kAEReallyLogOut`, `kAEShutDown`,
  `kAERestart`. `kAEQuitAll` сначала считается **не** session end (может быть
  пользовательский Quit All) — подтвердить логом на практике.
- `⌘Q`/Dock Quit без причины → обычный prompt.
- `windowShouldClose` не меняется (закрытие окна — не конец сессии).
- `applicationWillTerminate` по-прежнему только `closeSession()`.
- `NSWorkspaceWillPowerOffNotification` → `flushRecovery()` + флаг (основной
  сигнал всё равно Apple Event); `SessionDidResignActive` → `flushRecovery()`
  без завершения.

## 9. Тесты

- `test_recovery_mac` (новый):
  - контейнер round-trip (path/encoding/BOM/EOL/disk/view/body), NoName;
  - atomic replace: второй write заменяет, `.tmp` не остаётся;
  - битый/truncated/чужой magic/version → reject + `.bad`;
  - `newest()` выбирает самый новый валидный;
  - `BRED4_RECOVERY_DIR` override; удаление после restore/discard.
- `MacQuitPolicy`: nil / ReallyLogOut / ShutDown / Restart / QuitAll /
  неизвестный; шов `BRED4_QUIT_REASON`.
- `MacSession` recovered: dirty=true, `has_saved=false`; save → clean и
  снимок удалён; повторный edit → снова dirty.
- Startup policy: кандидат совпал/не совпал с arg, no arg, битый кандидат —
  чистая функция `MacRestorePolicy` для headless.
- fs-policy: сборка проходит; тесты пишут только в temp `BRED4_RECOVERY_DIR`
  (`test_hermetic`).
- Живая приёмка: обычный `⌘Q` с dirty → прежний prompt; dirty → resign
  active → файл в Recovery; `kill -9` → relaunch → Restore → dirty → Save →
  файл записан, снимок исчез; `BRED4_QUIT_REASON=rlgo` + `⌘Q` → без prompt,
  снимок остался; реальный logout — вручную (с разрешения).

## 10. Гейты

```sh
./build.sh Debug
ctest --test-dir build -LE perf
./build.sh DebugAsan
ctest --test-dir build/DebugAsan -LE perf
```

Win-гейт не нужен (win не меняется); core не меняется — core-тесты
прогоняются как обычно. Release — по отдельному указанию.

## 11. Оценка и риски

S–M: контейнер + стор, два хука в controller, стартовый prompt, тесты,
документы. Риски:

- **Стоимость снимка**: `brd_doc_snapshot` — O(документа) + запись; порог
  16/64 MiB и debounce 3 с — защита, значения подобрать по замеру.
- **Первый Save после restore** stat’ит путь (guard); до Restore путь не
  трогается — fs policy соблюдена.
- **Multi-instance**: «самый новый валидный» может быть не тот экземпляр;
  остальные снимки остаются.
- **Путь из заголовка** не stat’ится. Stat идёт только по запрошенному
  пользователем пути (CLI/Open/Recent) — это класс 2. Для no-arg restore
  такого пути нет, поэтому там Restore/Discard, а конфликт решается при
  Save. Это не API-различие mac/win, а наша fs-policy.
- **Swift-layout**: новые файлы в двух списках CMake; `build.sh` пересобирает
  Swift; Asan Swift не покрывает.
- **`kAEQuitAll`** и Dock Quit — проверить логом, не строить на догадке.

## 12. Решения, которые прошу подтвердить

1. Restore — win-паритет `openWithRecovery` для CLI/Open/Recent
   (рекомендую; stat идёт по запрошенному пути, policy соблюдена). Строго
   launch-only — только если нужна минимальная оценка S.
2. Порог автоснимка 16 MiB / forced 64 MiB (рекомендую; иначе мерить).
3. Сбой снимка на session end — выходить всё равно (рекомендую) или
   отменять завершение.
4. `kAEQuitAll` — не считать session end до проверки (рекомендую).
5. Битый снимок — `.bad` (рекомендую) или удалять.
6. Debounce 3 с (рекомендую; win-модель пишет только на конце сессии).
