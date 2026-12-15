# Аудит плана P3-хвоста mac-аудита (2026-12-15)

**Что проверялось.** `docs/notes/plan_mac_audit_p3_2026-12-15.md` (ред. 1)
против HEAD `b448cf9` и исходного аудита
`docs/notes/audit_mac_2026-12-15.md` §P3. Аудит независимый, код не
менялся.

**Вердикт: approve-with-changes.** Пункты 1, 3, 5, 9 — корректны; пункт 2
в ред. 1 давал регрессию `clear`/`remove` и неверную ссылку на
Windows-паритет; пункт 6 в ред. 1 был недостижим через предложенный
сценарий; пункт 7 требовал явного контракта владения; пункт 4 —
спекулятивный фикс против записанного решения фазы 2; пункт 8 уже закрыт.

## Must-fix и решения

### MF1. MRU: не применять любую мутацию в памяти при недоступном локе

Ред. 1 распространяла «память обновлена, диск пропущен» на все операции.
Фактически Windows так делает только для touch: `win_main_mru.c:58-71`
мутирует `g_mru` до `win_mru_save`, а `clear`/`forget` берут лок **до**
мутации и при неудаче не трогают ни память, ни диск (`win_mru.c:100-104`,
`:122-126`). На mac `clear`/`remove` в памяти хуже: следующий успешный
commit зовёт `mergeDisk()` (`MruStore.swift:142-149`, `:128-140`) и
`brd_mru_merge` (`brd_mru.c:256-312`) возвращает записи с диска —
пользователь увидит пустой Recent, который затем сам наполнится.

**Решение.** Мутация в памяти при недоступном локе — только
`touch`/`touchBatch`; `remove`/`clear` сохраняют текущую семантику
(пропуск). В `commit` различать `nil` (open/acquire) и `false` (запись):
лишняя мутация только для `nil`, иначе запись при ошибке применила бы
мутацию дважды. Тест — «лок недоступен» (EISDIR на месте lock-файла), это
не 250-мс flock-timeout; название теста не должно обещать timeout.

### MF2. Sheet: дефект реален, но сценарий приёмки недостижим

`finish` действительно требует `sheetParent` (`DropListSheet.swift:173-179`),
но File → Close — это `NSWindow.performClose` (`AppController.swift:2307-2309`),
а он при attached sheet — no-op; close-кнопка при sheet disabled;
`window.close()` в коде нет; закрытие последнего окна завершает приложение
(`applicationShouldTerminateAfterLastWindowClosed`, `:276-278`). Cmd+W в
сценарии ред. 1 не доходит до `windowWillClose`.

**Решение.** Пункт оставить как **defensive-only** (будущий
программный `window.close()`), без live-сценария. `abandon()`: сначала
снять `completion`, затем `endSheet`, только если
`parent.attachedSheet === panel`; вызывать из `closeSession()` (единая
точка для window close/terminate), а не отдельно из `windowWillClose`.
Поздний callback и так отбрасывается проверкой `session === captured`
(`AppController.swift:715-728`).

### MF3. PrintJob: синхронное освобождение, без main-async

Trap реален: `precondition(Thread.isMainThread)` в
`PrintJob.destroy` (`PrintJob.swift:134-135`) и вызов из
`PrintController.deinit` (`PrintController.swift:23-25`). Но async-схема
ред. 1 имела неоговорённые ловушки: closure из `deinit` не должен
захватывать `self`; порядок «layouts → snapshot» обязателен; повторный
destroy требует флага/обнуления; сам `PrintController.deinit` освобождает
ещё и AppKit-объекты (`NSPrintOperation`, `PrintView`), что off-main
безопаснее не становится.

Ядро при этом не main-thread-affine: `brd_print_snapshot_release` —
atomic refcount (`brd_print.c:79-84`), vmem — mmap/madvise
(`mac_vmem.c:48-86`); освобождение после последней ссылки не имеет
конкурентов. **Решение.** `destroy()` вне main освобождает синхронно на
вызывающем потоке: снять поля под локальный захват, освободить spans,
layouts, затем snapshot; повторный вызов — no-op. `precondition` из
`destroy` убрать (у `update`/`pageSpans` main-контракт остаётся). Тест
hermetic: destroy из фоновой очереди + join, поля чисты, повторный
destroy не падает; без `RunLoop`.

### MF4. Child key: сначала живая проверка, решение фазы 2 не менять вслепую

Код действительно делает только `orderFront` (`AppController.swift:179-183`),
но проектное решение фазы 2 прямо требует «окно не делать key»
(`plan_macos_dnd_phase2_2026-12-15.md:40-44`, `:143`, `:225`). В плане
фазы 2 записан `orderFrontRegardless`, в коде — `orderFront`: расхождение
существовало до этого этапа. Утверждение ред. 1 «dropChild отличается
только в `NSApp.activate`» неверно: `dropChild` также пропускает
`saveViewState()` (`:195`) и управляет env-флагом (`:97-99`).

**Решение.** Код не менять до живой проверки Cmd+Tab в drop-ребёнка.
Если клавиатура не доходит до редактора — `makeKeyAndOrderFront` для
ребёнка (не активирует приложение), с записью изменения политики в memo
и в результате этапа; если доходит — пункт закрывается без правки кода.

## Should-fix и решения

1. **Badge >limit.** `select` отказывает `>itemLimit`
   (`FileDropPolicy.swift:34-38`), а `draggingEntered` возвращает `.copy`.
   **Решение:** helper в `FileDropPolicy` (чистая функция уже в
   тест-таргете): число только для `1...itemLimit`, иначе `nil` (свойство
   не трогать — источник числа не наш). Отдельный live-сценарий: drag
   2 файлов/папки.
2. **Paste.** Сохранить guard `count <= UInt32.max` и `coreEdit`; mac
   `env.clip_get` после правки не имеет mac-потребителя (единственный —
   `brd_edit_paste`), но остаётся в `BrdEditEnv` ради API и других
   платформ — не удалять.
3. **StartupPathPolicy.** `--open-path` без значения → сразу `nil` (не
   падать в legacy); bare-каталог принимается (ошибку покажет открытие);
   dangling symlink не существует (`MacFileStat.capture` идёт по ссылке) →
   `nil`; опечатка в bare-пути даёт пустое окно без алерта — осознанная
   цена. Owner — `wrap_MacFileStat.capture`, не `stat_owners`;
   `fs_policy_mac` — ctest, не build-time.
4. **CMake.** `StartupPathPolicy.swift` — в app-таргет и
   `BRED4_MAC_TEST_SOURCES`; счётчик ctest не меняется (тесты — функции
   существующих exe).
5. **Пункт 8 (метаданные save) закрыт как устаревший:** ограничение уже в
   `FileWriter.swift:8`, `ARCHITECTURE.md:173-174` и
   `memo/facts-macos.md:339`; новой записи не нужно.
6. **Пункт 9.** Живую проверку дополнить путём sheet (N≥4): активация
   родителя нужна и для `beginSheet`.
7. **Тесты.** `testMruLockUnavailable`, `testStartupPathPolicy`,
   `testPasteReadsClipboardOnce`, badge-helper — hermetic; destroy-тест —
   без `RunLoop`, только потоки и join.

## Сверка пунктов

| # | Дефект в HEAD | Фикс ред. 1 | Тест ред. 1 | Итог |
|---|---|---|---|---|
| 1 | да, `FileDropView.swift:22-24` | в целом ок, helper лучше в `FileDropPolicy` | слабый (только helper) | fix + helper-тест |
| 2 | да, `MruStore.swift:142-149` | регрессия `clear`/`remove` | частичный | fix только touch/batch |
| 3 | да, `EditState+Clipboard.swift:156-161` | ок | ок | fix |
| 4 | код да, дефект спекулятивный | меняет решение фазы 2 | нет | verify live, потом решать |
| 5 | да, `AppController.swift:822-831` | ок | ок | fix |
| 6 | код да, сценарий недостижим | нужен `attachedSheet`/`closeSession` | live невалиден | defensive-only |
| 7 | да, `PrintJob.swift:134-135` | async-схема недоопределена | флейк (`RunLoop`) | синхронный free |
| 8 | нет | уже задокументировано | — | закрыт |
| 9 | нет | без изменений | live | verify + sheet |
