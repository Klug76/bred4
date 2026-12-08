# План фиксов подсистемы печати — 2026-12-08

Вход: два аудита того же дня — `audit_print_subsystem_2026-12-08.md` (H1–H8,
пробелы тестов) и `audit_print_2026-12-08.md` (F1–F25, память/потоки/гонки).
Объём — полный свод обоих. Код в этом плане не меняется.

## Решения (по итогам опроса)

1. **Политика «документ изменился» (F16/H3) — «снапшот по открытию».**
   GDI-окно и mac-панель печатают снапшот на момент открытия; правки во
   время открытого окна/листа не отменяют печать и не переснимают
   документ (relayout идёт от клона — уже так). Задокументировать в
   REQUIREMENTS Т16 / ARCHITECTURE §13; мёртвые проверки версии убрать
   (mac `PrintController.swift:80` — логировать политику, не сравнивать).
   WinRT остаётся по Т16 (правка до старта `MakeDocument` → тихая отмена
   + тост; после старта — заморозка). Поведение нигде не меняется —
   фикс документационный + удаление мёртвого кода.
2. **Архитектурный срез (F4+F2+F23) — финальным этапом (S6).**
3. **CLI E2E-печать (`bred4.exe --print … --out`) — только ручная приёмка,**
   в ctest не добавлять (запуск реального exe из тестов не нужен).

## Ограничения

- **Без регрессий**: тесты до фиксов (red-green), один фикс = один коммит,
  гейты на каждой стадии, визуальный вывод не менять (стражи —
  `replay_deterministic`, footer-тесты, `Page.cross_check_d2d`,
  `RowClusters*`).
- **flo-аллокатор остаётся однопоточным**: `flo_pool.c/h` не получают
  никакой синхронизации. Инвариант «в одном пуле работает максимум один
  поток за раз» обеспечивается внешней сериализацией: владение/handoff
  (создал на UI → меряет воркер, уничтожение после join) и локи уровня
  layout/клона. Ни один фикс не допускает одновременного входа двух
  потоков в операции одного пула (включая destroy).
- Архитектура важнее точечек (AGENTS.md), но порядок идёт от
  минимальных безопасных диффов к срезу.

## Целевая модель потоков (инварианты после плана)

- UI/main: снапшоты (читают `BrdDoc`), control-plane, teardown.
- Печатный воркер (WinRT pool / GDI thread / mac main): use-функции
  layout'а; одна нитка за раз на layout (`work_mutex` / общий лок
  после S6); мемоизация в клоне сериализована.
- Клон принадлежит layout'у (S6 — общему клону под локом); исходный
  `BrdDoc` после снапшота не читается (WinRT-tick на UI — документированное
  исключение).
- Порядок локов `work_mutex → m->lock` сохраняется; `Cancel` не берёт
  page-lock (как сейчас).
- Контракт `brd_print.h` переформулировать (F10): клон мемоизируется,
  use-функции требуют один поток за раз.

## Стадии

### S0. Тестовая база (red-green; пересмотрена аудитом плана 08.12)

Проверка исполнимости изменила набор: automated red-green там, где это
возможно; ликвидность гонок/lifecycle — ручной приёмкой. Причины:
`test_print_win32` не линкует `bred4_print_fe_objs` (win_print.cpp
недостижим из print-тестов), окно печати/превью не тестируется
(политика «тесты не показывают окон»), а параллельные use-функции на
одном layout запрещены контрактом `brd_print.h` — ядро не должно
становиться потокобезопасным (это сломало бы однопоточность flo).

1. **Wrap-latch (F3)** — реализуемый red-green: debug-шов
   `brd_print_debug_wrap_budget(uint64_t)` в `brd_print.c` (по образцу
   `brd_wrap_debug_set_byte_budget`; wrap внутри layout, снаружи
   недоступен) → тест в `test_brd_print`: крошечный бюджет →
   `brd_print_layout_create` обязан вернуть NULL (до фикса — создаёт,
   тест красный). Коммитится вместе с фиксом F3 (S2.1), локально красный
   до него.
2. **F20/F18/F1/F14/F9/G1** — automated red не писать (см. выше);
   покрытие = defensive-логирование/ассерты в самих фиксах + ручная
   приёмка по чек-листам S1/S4 (Apply→альбом, отмена→повторная печать,
   закрытие окна во время PrintDlgExW, смена темы во время job).
3. **F5 (S2.2)** — red-green через round-trip: тест «прямой клон
   байт-в-байт равен snapshot'у» до фикса падает (такого API нет),
   после — зелёный; soak/Asan — регресс-щит.
4. **Baseline** перед стартом: полный Debug-гейт зелёный (зафиксировано
   08.12: 67/67 + perf 4/4, Asan 67/67).

### S1. HIGH: UAF и гонки (win, минимальные диффы)

Порядок — по убыванию опасности, каждый пункт отдельным коммитом:

1. **F14** — `g_sess == s` до первого разыменования `s` после
   `PrintDlgExW`; на время `in_dialog` закрытие print-окна запрещено
   (или окно блокируется). UAF `PrintSession`.
2. **F1/H1** — `paint_preview` при `job_active` не рисует текст (лист +
   статус «Printing…»); гейт в `preview_proc`. Вариант «Б» (по отдельному
   решению): `CRITICAL_SECTION` вокруг `win_print_gdi_paint_page` для
   живого превью — новая синхронизация, поэтому по умолчанию гейт.
3. **F18** — `ctx->current` только атомарно:
   `std::atomic_store(&ctx->current, nullptr)` в teardown (рваный
   `shared_ptr` → UAF/double-free `LayoutEntry`).
4. **F20/H2** — `ensure_layout`: promise с `shared_ptr<LayoutEntry>` /
   ошибкой (`set_value` по результату `build_and_publish`), сверка
   `key`+`version` после ожидания, убрать лишний `atomic_store` из
   `Paginate`.

Гейт: fast + `test_print_win32`/`test_print_gdi_win32` + полный Debug.

### S2. Корректность данных (core; риск выше — гейты шире)

1. **F3** — отказ layout при wrap-latch: `brd_wrap_scan_blocked()` (или
   счётчик exact-строк) + `brd_print_layout_create` → NULL с логом и
   тостом. Молча печатать неполный документ нельзя. Намеренное изменение
   наблюдаемого поведения (отказ вместо порчи пагинации) — покрыть
   тестом S0.3.
2. **F5** — прямой клон печати без blob и `brd_sesc_audit` (recovery/
   session-формат blob не трогать): −264 МиБ транзиента на 256-МиБ
   документе, один O(T)-проход. Round-trip тесты + soak + Asan
   обязательны.
3. **F7** — `g_walk`-счётчики wrap/grid → atomics (снимает остаток B3b;
   до этого TSan-гейт по печати не запускать).
4. **F8** — `g_hook` в `brd_oom` → atomic + контракт «хук зовётся с
   любого потока, только логирование».
5. **F16 (политика «снапшот по открытию»)** — документация (REQUIREMENTS
   Т16, ARCHITECTURE §13, `design_print_threading`) + удаление мёртвой
   проверки версии на mac; GDI — только документация (relayout уже от
   клона). WinRT не трогать.

Гейты: полный Debug + DebugAsan + slow/stress; **после core-правок —
прогон на mac-машине** (общие TU: `brd_print_row`, core-заголовки из
C++ печати); после возврата — обязательный win-прогон.

### S3. WinRT hardening

1. **F19** — assert `ui_tid` в `on_print_task_requested`/
   `SourceRequested`/`OptionChanged` + маршалинг в `kPrintDispatch`
   (control-plane ComPtr'ы без лока).
2. **F21** — `preview_mutex` вокруг `SetJobPageCount`/`DrawPage`/
   `InvalidatePreview` (включая COM-вызовы).
3. **F22** — одна задача на сессию (`job_busy` под `cancel_mutex`);
   `Completed` сверяет `IPrintTask*` с `ctx->task`.
4. **F24** — `try/catch` на границах `IFACEMETHODIMP`/wndproc
   (`E_OUTOFMEMORY`), `unique_ptr` для сырого layout в
   `build_and_publish`.
5. **F6/H5** — `work_mutex` вокруг снапшота клона в `build_and_publish`
   (пока не заменено S6).
6. **F25** — по списку: `Paginate` при ошибке dims → `E_FAIL` с логом
   (не молчаливый A4); epoch/проверка `msg_wnd`; re-check `closed` под
   `layout_mutex` в `GetPreviewPageCollection`; teardown inline при
   отказе `PostMessage`; локальная копия `shared_ptr` в
   `dispatch_queue`; атомарный гейт `win_print_winrt_available`.

Гейты: полный Debug; ручная приёмка WinRT-flyout (Ctrl+P, превью,
тумблеры, диапазоны, отмена, повторная печать).

### S4. GDI: liveness и гигиена

0. **G1 (задача автора 08.12) — превью следует за Apply системного
   диалога.** `PrintDlgExW` возвращает выбранные настройки
   (ориентация/бумага) в `hDevMode`/`hDC`, а `print_command` обрабатывает
   только `PD_RESULT_PRINT` (`:343`) — на `PD_RESULT_APPLY` («Apply,
   затем закрыть без печати») результат выбрасывается, превью остаётся
   portrait. Фикс: блок adopt-геометрии (`setup_from_hdc` →
   `win_gdi_page_setup_changed` → relayout от клона → `s->setup`/`s->page`
   /`update_ui`) запускать и для APPLY (без старта job); round-trip
   `hDevMode`/`hDevNames` в `PrintSession` (seed следующего открытия
   диалога, `GlobalFree` в teardown); fallback `CreateDC` из
   `hDevNames+hDevMode` при NULL `hDC`; на CANCEL ничего не брать.
   Делается поверх/вместе с S1.1 (F14) — тот же участок
   `print_command`, liveness до разыменования. Своя страница настроек
   не нужна — системный диалог и есть page setup (legacy way). Оценка S.
1. **F9** — сброс `cancel` перед `CreateThread`; `update_ui` включает
   IDOK при `!busy`; после CANCELED сессия переиспользуема (окно не
   мертво).
2. **F15** — teardown без UI-join: bounded wait + отложенное
   освобождение (модель WinRT §5.1) либо `MsgWaitForMultipleObjects`-
   реaper; воркер после старта не трогает `s` (всё нужное копируется в
   `GdiJobArg`) — снимает и F17-style-гонку.
3. **F17/H4** — копия `style`/`colors` в `GdiJobArg`; проверки
   `ResumeThread`/`PostMessage`; StartDoc/EndDoc-отказ под cancel →
   CANCELED; прогресс `WM_APP_PRINT_PROGRESS` постить из воркера
   (иначе удалить обработчик); `_beginthreadex` вместо `CreateThread`;
   контракт failure-пути `PrintDlgExW` (hDevMode/hDevNames); честные
   комментарии владения DC/layout.

Гейты: fast + `test_print_gdi_win32`; ручная приёмка окна: навигация,
флажки, **отмена → повторная печать**, закрытие окна во время
`PrintDlgExW`, печать на offline-принтере (F15).

### S5. mac (исполняется на mac-машине; вход — этот план как ТЗ)

1. **F11** — `@MainActor`/`precondition(Thread.isMainThread)` на
   `PrintController`/`PrintJob`/`PrintView`, assert
   `canSpawnSeparateThread == false`.
2. **F12** — честный `abort()` (реальный teardown/флаг занятости),
   запасной владелец (deinit) на случай пропуска `didRun`; политика
   F16 — убрать мёртвую проверку версии (см. S2.5).
3. **F13 + H6–H8** — ключ кэша по `BrdPrintGeom`; `geometry = nil` в
   `destroy()`; обработка второго `update` (H7); `tabSize` в
   диагностике; `snapshotVersion` из `brd_print_content_version(layout)`
   (H6); освежение хитов LRU (H8); кэш spans по `(layout, page)` (perf).

Гейты: `test_print_mac` + полный mac-набор; для S2-правок — тот же
прогон.

### S6. Архитектурный срез (финальный, M)

1. **F4** — общий immutable-клон (refcount) + wrap per geometry; кэш
   держит wrap'ы, не клоны (3–4 клона → 1). Доступ к клону — под локом
   клона (мемоизация use-функций сериализована).
2. **F2** — `brd_print_layout_create_snapshot` (UI, O(T), копия) +
   `brd_print_layout_measure` (любой поток, hooks с cancel/progress);
   production-вызовы передают hooks с отменой (design §6.1, сейчас NULL).
3. **F23** — bounded wait за in-flight job на shutdown; при destroy
   машины с открытым `ctl` — лог + `Close`.

**flo-инвариант**: `flo_pool.c/h` не меняются; measure получает
эксклюзивный доступ к приватному пулу (handoff UI → воркер); общий клон
после F4 — только под локом. Опционально (по желанию): owner-thread
assert в Debug-сборке flo_pool для отлова нарушений инварианта.

Гейты: полный набор на обеих машинах, стресс (100+ стр., смена бумаги,
отмена подготовки, shutdown с печатью), ручная приёмка обеих платформ.

### S7. Гигиена и покрытие (хвост)

1. **F10** — формулировки контракта `brd_print.h` (мемоизация/потоки) и
   комментариев владения в `win_print_gdi_window.c`.
2. Импорт-гейт `win_print.cpp`: `check_winrt_imports.cmake` по образцу
   `print_gdi_policy` (`dumpbin /imports` → 0 статических
   `api-ms-win-core-winrt-*`).
3. Автоматизируемые пробелы тестов: точное «N / M» на D2D-пути
   (расширить `paint_page_footer_toggle`); персист `[print]`
   (`PrefsFixture`); «пустой документ — пункты серые» через шов
   `win_session_has_text`.
4. Ручная приёмка (не автоматизируется): CLI direct
   (`bred4.exe --print <файл> --printer … --out … --pages …`, exit-коды
   0/1, непустой PDF) — **только вручную по решению 08.12**; WinRT
   flyout; GDI-окно (тёмная тема); mac-панель.

## Регрессионная стратегия (сквозная)

- Red-green: тест из S0 до фикса, фикс — отдельным коммитом (EN).
- Итерации — `test.bat fast`; конец стадии — полный Debug + perf;
  core-стадии (S2, S6) — + `DebugAsan` (+ slow/stress); Release-гейт —
  по указанию (предлагается в конце S6).
- Визуальная инвариантность S1–S5: рендер/пагинация не меняются; стражи —
  `replay_deterministic`, `paint_page_*`, `Page.cross_check_d2d`,
  `RowClusters*`, `PrintGeomFit.*`.
- Кросс-машинный порядок (facts-windows): core-правки → mac-прогон →
  обратно win-прогон после pull; `brd_print_row`/core-заголовки общие —
  правки требуют прогонов на обеих машинах.
- Откат: каждый коммит независим (revert поштучно); S6 — только поверх
  стабильных S1–S5.

## Риски

- **F5 (прямой клон)** — риск для данных: обязателен round-trip +
  soak + Asan; recovery-формат blob не трогать.
- **F15 (bounded teardown)** — риск утечки ресурсов при таймауте:
  воркер не трогает сессию после старта (копии в `GdiJobArg`), join по
  нормальному пути сохраняется.
- **F3** меняет наблюдаемое поведение (отказ вместо неполной печати) —
  намеренно; тост + лог.
- **S6** — самый широкий срез; выполняется последним на стабильной базе.
- Гонки в S1–S4 закрываются сериализацией/владением; новые блокировки
  в `flo_pool` не появляются (ограничение заказчика).

## Критерии готовности

- S1–S5: новые тесты зелёные, гейты обеих машин чистые (Debug + Asan),
  ручная приёмка WinRT/GDI/CLI.
- S6: + стресс памяти (~256 МиБ), отмена подготовки, shutdown-квайесц;
  Release-гейт по указанию.
- Политика «снапшот по открытию» зафиксирована в REQUIREMENTS Т16 и
  ARCHITECTURE §13; контракт `brd_print.h` переформулирован (F10).
