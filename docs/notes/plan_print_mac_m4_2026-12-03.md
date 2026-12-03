# План M4: mac print edges, ranges, lifecycle

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` M4,
`plan_print_mac_m3_2026-12-03.md`, `audit_plan_print_mac_m3_2026-12-03.md`,
код M2/M3 в дереве. Реализация — mac-машина; GUI-приёмка — M6.

## 1. Цель

Закрыть края печати без новой UX: диапазоны (клампы/пустой/обратный),
смена бумаги/ориентации в preview, снимок при правке, teardown/abort,
пустой/бинарный doc, большой документ, логи. Панель/Page Setup живьём
не запускать без разрешения автора.

## 2. Факты AppKit (headless-проба 03.12, 3 страницы)

| first–last | draw | PDF | run() |
|---|---|---|---|
| 1–3 | 1,2,3 | 3 листа | true |
| 2–2 | 2 | 1 лист | true |
| 2–99 | 2,3 | 2 листа | true |
| 4–2 (обратный) | 1,2,3 | 3 листа | true (диапазон игнорируется) |
| 99–99 | — | нет | **false** |
| 0–0 | 1,2,3 | 3 листа | true (all) |

Вывод: выбор диапазона — целиком AppKit; `pageRange` readonly;
`firstPage/lastPage` в `printInfo.dictionary()`; пустой/вне-документа
диапазон даёт `run() == false` без draw **и модальный alert AppKit**
(«No pages … selected»). Свой кламп не нужен; footer считается от
фактического `page`, `total` — полный `pageCount`.

## 3. Работы

### 3.1 Диапазоны

- e2e: `2–2` (есть с M3), `2–99` → PDF 2 листа, footer `2 / 3`, `3 / 3`;
  `99–99` в автоматический e2e **не включать** — AppKit показывает
  модальный alert и тест виснет; поведение (`run() == false`, PDF нет)
  зафиксировано headless-пробой и проверяется на приёмке. `4–2` —
  задокументировать как AppKit all (тест не нужен).
- `brd_print_resolve_range` остаётся core-API для CLI/будущего, mac его
  не вызывает.
- Пустой doc (pageCount 0) — контроллер не создаёт операцию (M3);
  e2e не запускается.

### 3.2 Смена бумаги/ориентации

- `PrintJob.update` уже пересобирает layout из base-клона; LRU(2).
  Тест: portrait/landscape геометрии (paper/imageable swap) → разные
  `pageCount`/`columns`/`rows`; возврат → base layout (тот же указатель).
- `PrintView.sync` берёт `NSPrintOperation.current?.printInfo` в каждом
  колбэке; frame/`rectForPage` пересчитываются. Headless-тест view:
  fallbackInfo с другой бумагой → `knowsPageRange`/frame меняются
  (imageable в тесте задаётся через `NSPrintInfo` конкретной машины;
  если AppKit не меняет imageable при смене paperSize, тест идёт через
  `PrintJob`-геометрию, а view-часть остаётся контрактной).

### 3.3 Снимок при правке

- `PrintJob.snapshotVersion` + base-клон; тест: правка doc после layout
  → rows/pageCount неизменны, версия layout'а равна `snapshotVersion`
  (M3-тест расширить сменой бумаги после правки: relayout из клона
  видит старый текст).
- `PrintController` логирует расхождение версии; layout не уничтожает.

### 3.4 Lifecycle/abort

- `PrintJob.destroy` идемпотентен (deinit + явный вызов) — тест.
- `PrintController.abort` — флаг/лог; teardown только didRun. Добавить
  в `applicationShouldTerminate` явный `printController.abort()` до
  `confirmDestructiveAction`, чтобы ⌘Q при открытой панели хотя бы
  помечал сессию (sheet всё равно блокирует; Q9/M6).
- Повторный `Print…` при active — validate уже блокирует.

### 3.5 Пустой/бинарный doc

- EOL-only → `pageCount == 0` (core-тест есть); mac-тест job.
- Binary: `brd_doc_has_text` true, layout строится, painter рисует
  escape-клетки (`×`/`^X`) — тест ink на странице (win parity:
  binary печатается как текст).

### 3.6 Большой документ

- `test_print_mac`: 2000 строк (~38 страниц A4) — layout ms, draw
  последней страницы, повторный draw; печать baseline в лог, без
  strict-бюджета (F4 — отдельная оптимизация run-групп).
- `PrintJob.onRelayout(key, ms)` — колбэк для `PrintController`
  (`print: relayout ... ms=...`); тест: новый ключ зовёт колбэк,
  cache-hit — нет.

### 3.7 Логи

- `print: start`, `print: relayout`, `print: done`, `print: abort`,
  версия снапшота, `run() == false` (Cancel/empty range) — не ERROR.

## 4. Файлы

| Файл | Действие |
|---|---|
| `src/platform/mac/print/PrintJob.swift` | `onRelayout(key, ms)` |
| `src/platform/mac/print/PrintController.swift` | лог relayout, abort в terminate-пути |
| `src/platform/mac/app/AppController.swift` | `abort()` в `applicationShouldTerminate` |
| `tests/test_print_mac.swift` | range 2–99, paper swap, snapshot+relayout, binary, big doc, destroy |

## 5. Гейт

`./build.sh Debug`, `ctest -LE perf` (61 + новые кейсы в
`test_print_mac`), strict perf. Живые ⌘Q/Close/Reload при панели и
реальный принтер — M6 (нужно разрешение на запуск app).
