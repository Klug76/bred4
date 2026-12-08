# План S6: общий immutable-клон, measure API, shutdown — 2026-12-08

Финальный архитектурный срез общего плана
`plan_print_fixes_2026-12-08.md` (F4 + F2 + F23). Вход: аудит
`audit_print_2026-12-08.md` §F4/F2/F23, `design_print_threading_2026-12-01.md`
§4–§6, `handoff_print_fixes_2026-12-08.md` §2. База: `c69673a`
(S1–S4, Release-гейт закрыт). Код в этом плане не меняется.

## 1. F4/F2 — общий клон + measure

**Сейчас.** `brd_print_layout_create(doc, geom, hooks, vmem)` клонирует
документ (F5: прямой клон), ставит `clone->tab_size = geom.tab`, строит
`BrdWrap` и меряет. Каждый relayout платформы делает новый полный клон
(`brd_print_layout_create(brd_print_layout_doc(prev), …)`): WinRT держит
снапшот + LRU 3 (до 4 клонов), mac base + 2 extras, GDI — клон-в-клон
на смену принтера.

**Цель.** Один immutable-клон на сессию; раскладка = клон (shared) +
свой `BrdWrap`; кэши платформ держат раскладки, клон живёт по refcount.
`measure` — отдельная операция с hooks отмены/прогресса, вызываемая на
любом потоке при сериализации доступа к клону.

### API (`brd_print.h`)

```c
typedef struct BrdPrintSnapshot BrdPrintSnapshot;

/* UI thread: one O(T) copy of the source document (direct clone, no
 * blob). Captures content_version and tab_size; attaches the source
 * lexer. The snapshot is immutable after this call. */
BrdPrintSnapshot *brd_print_layout_create_snapshot(BrdDoc *doc,
                                                   const VMemOps *vmem);

/* Any thread (see the clone-serialization contract): wraps the shared
 * clone at the geometry and measures it. NULL on invalid args, a tab
 * size different from the snapshot's, cancellation, OOM or a latched
 * wrap scan. The returned layout retains the snapshot. */
BrdPrintLayout *brd_print_layout_measure(BrdPrintSnapshot *snapshot,
                                         const BrdPrintGeom *g,
                                         const BrdPrintHooks *hooks);

BrdPrintSnapshot *brd_print_snapshot_retain(BrdPrintSnapshot *s);
void              brd_print_snapshot_release(BrdPrintSnapshot *s);
BrdDoc           *brd_print_snapshot_doc(BrdPrintSnapshot *s);
uint32_t          brd_print_snapshot_version(const BrdPrintSnapshot *s);

/* Retained reference for a platform that caches the snapshot itself. */
BrdPrintSnapshot *brd_print_layout_snapshot(const BrdPrintLayout *l);
```

`brd_print_layout_create(doc, g, hooks, vmem)` остаётся convenience:
`create_snapshot` → (при `g->tab_size != snapshot tab` — set на
приватном snapshot, refcount 1) → `measure` → release локальной
ссылки. Старые call-site (mac, GDI direct) компилируются без правок.
`brd_print_layout_doc` возвращает `snapshot_doc` (clone).

### Реализация (`brd_print.c`)

- `struct BrdPrintSnapshot { BrdDoc *clone; BrdFile *file; FloPool *pool;
  uint32_t version; uint32_t tab_size; _Atomic uint32_t refs; }`.
  Создание: pool (`brd_doc_line_array_bytes`), `brd_doc_clone_internal`,
  `brd_doc_set_tab_size(clone, doc->tab_size)`, `brd_lex_attach_ex`
  (лучшее из `brd_lex_lang(doc)`), `version = doc->content_version`.
- `struct BrdPrintLayout { BrdPrintSnapshot *snap; BrdWrap *wrap;
  BrdPrintGeom geom; uint64_t rows, pages; uint32_t rows_per_page; }`.
- `measure`: валидация; `g->tab_size == snapshot->tab_size` (иначе NULL
  — cells/lex-кэши клона привязаны к одной табуляции); wrap reset/width/
  tab; empty-content правило по клону; цикл `brd_wrap_scan_step` с
  hooks (cancel между шагами, progress, latch-отказ); расчёт pages;
  calloc layout; `snapshot_retain`.
- `destroy`: wrap_destroy, snapshot_release, free. Последний release
  уничтожает клон/file/pool (порядок F5: file до doc_close).
- Refcount — `_Atomic uint32_t` (relaxed), release может идти с любого
  потока, как и destroy layout (контракт уже允许).
- **Контракт сериализации:** use-функции любых layout'ов, делящих
  snapshot (measure, spans, paint, row clusters), мемоизируют в клон и
  обязаны вызываться по одному потоку за раз; платформа держит один
  lock на сессию (WinRT `work_mutex`, GDI UI/worker-инвариант, mac
  main). Записать в `brd_print.h` вместо «one thread per layout».

## 2. Платформы

**WinRT (`win_print.cpp`).**
- `PrintJobContext`: `BrdPrintSnapshot *frozen` вместо
  `shared_ptr<LayoutEntry> snapshot`; создаётся в `show`/`direct`
  (`create_snapshot`), освобождается в деструкторе контекста.
- `build_and_publish`: `brd_print_layout_measure(ctx->frozen, &g,
  &hooks)` под `work_mutex` (F6); hooks получают `cancelled` →
  `ctx->cancel || ctx->closed` (F2, design §6.1). Версия = snapshot
  version; fallback на `brd_print_layout_create(src_doc,…)` только если
  frozen NULL (не должно случаться).
- `ctx->snapshot` (LayoutEntry) удаляется; `snapshot_version` остаётся.
- LRU хранит раскладки; клон один на сессию (F4).

**GDI (`win_print_gdi_window.c`, `win_print_gdi.c`).**
- `PrintSession.frozen` (`create_snapshot(doc)` в `show`); начальная
  раскладка и relayout'ы — `win_print_gdi_layout_measure(frozen, grid)`
  (новый helper в `win_print_gdi.c` с теми же progress-hooks). Clone-
  в-клон уходит; `session_free` делает snapshot_release.
- Direct-путь остаётся на `brd_print_layout_create` (один layout).

**mac.** Старый API сохранён, Swift-код компилируется без правок; F4
для mac (base/extras → snapshot + wraps) — в mac-хендофф (S5-партия),
там же прогон. В этом плане mac не меняется.

## 3. F23 — shutdown и закрытие control

- `brd_print_machine_destroy` (`win_d2d_print.cpp`): при непустом
  `m->ctl` — `win_log(WARN, "print: machine destroyed with an open
  control")` + `Close()` до `Release()` (spool не обрезается).
- WinRT: `std::atomic<int> g_callbacks` + RAII-гард в
  `GetPreviewPageCollection`/`MakeDocument`/`Paginate`/`MakePage`.
  `win_print_winrt_shutdown()`: `win_print_winrt_session_abort()`,
  затем bounded wait до 5000 мс, пока `g_callbacks != 0` (Sleep(10)),
  лог при таймауте.
- GDI: `win_print_gdi_shutdown()` — `win_print_gdi_session_abort()`
  (дальше teardown окна и last-holder handshake уже bounded; отдельного
  join нет).
- Публичный `win_print_shutdown(void)` в `win_print.h`/`win_print.c`
  (диспетчер зовёт оба backend'а). `win_main.c::app_shutdown` вызывает
  его после `DestroyWindow(g_main)` и до `win_session_destroy`/
  `flo_pool_destroy`/`win_log_shutdown`.

## 4. Тесты

- `test_brd_print`:
  - `SnapshotSharedByLayouts`: snapshot → два layout'а с разными
    columns/rows (tab тот же); `brd_print_layout_doc(l1) ==
    brd_print_layout_doc(l2)`; destroy l1 → l2 считается; release
    snapshot → l2 жив; destroy l2 → pool чист.
  - `MeasureCancels`: immediate cancel → NULL, snapshot после этого
    меряется без hooks; latched wrap budget (F3 seam) — measure → NULL,
    snapshot жив.
  - `MeasureRejectsOtherTab`: `g->tab_size != snapshot tab` → NULL.
  - `LayoutCreateStillOwnsSnapshot`: старый API работает, версия/строки
    те же; `brd_print_layout_snapshot` возвращает retained ссылку.
- GDI/WinRT окно/фронтенд не линкуются — компиляция + ручная приёмка.
- Hermetic: новые core-тесты без окон/фокуса.

## 5. Гейты

- `build.bat Debug`; `test.bat fast`; `test.bat slow`; `gate.bat`.
- Core-стадия → `build.bat DebugAsan` + `test.bat full Asan`.
- Release — только по указанию автора (Release-гейт уже закрыт на
  `9a4faab`; после S6 попросить повторный compile-only).
- **mac-прогон обязателен** после core-правок (`brd_print.*` — общий
  TU); Swift не меняется, но сборка/тесты mac нужны. В хендофф.

## 6. Риски и порядок

- **Tab-контракт:** общий клон хранит одну табуляцию; measure с другой
  — отказ. Convenience-create сохраняет прежнее поведение (приватный
  snapshot). Платформы всегда печатают с doc tab.
- **Сериализация:** measure пишет кэши клона; платформы обязаны
  держать один lock (WinRT work_mutex, GDI — UI/worker не пересекаются,
  mac main). Контракт в шапке.
- **Refcount:** последний release может уничтожить клон на worker-
  потоке; flo-инвариант «один пользователь» соблюдён (все layout'ы уже
  отпущены).
- **F23 shutdown:** bounded 5 с; таймаут — лог, процесс завершается
  (ОС убивает потоки); не блокируем выход бесконечно.
- Порядок коммитов: core snapshot/measure + тесты → WinRT (frozen,
  hooks, удаление clone-в-клон) → GDI frozen → F23 (machine close,
  callback counter, `win_print_shutdown`, `app_shutdown`) → mac
  хендофф-пункт.

## 7. Вне объёма

S7 (F10-контракт, импорт-гейт, покрытие), mac-адаптация F4 (в
mac-хендоффе), F21 (отдельный дизайн), ручная приёмка.
