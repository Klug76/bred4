# Handoff: macOS — прогон S2/S6, S5, F4 — 2026-12-08

Вход для mac-машины. Windows-часть закрыта: F5/S2, S3 (кроме F21),
S4, S6 core + Win32/GDI, Release-гейт до S6. Текущий `main` —
`6ea9501`. Swift-код печати **не менялся** после F5/S6: старый
`brd_print_layout_create` сохранён, поэтому проект должен собираться,
но core-правки S2/S6 на Apple clang ещё не прогонялись, а F4
(общий snapshot) на mac не адаптирован. Этот файл — чек-лист
mac-стороны; GUI-приёмка mac остаётся в прежнем виде.

## 0. Как пользоваться

- Читать: этот файл, `plan_print_fixes_2026-12-08.md` (S5/S6),
  `plan_print_s6_shared_snapshot_2026-12-08.md`,
  `audit_print_2026-12-08.md` §F4/F11/F12/F13/H6–H8,
  `design_print_threading_2026-12-01.md`, `memo/facts-macos.md`.
- Один фикс — один коммит (EN), после каждого — быстрый mac-прогон;
  в конце — полный Debug + DebugAsan. Release — только по указанию
  автора.
- Windows-файлы (`win_*`, `src/platform/win32`) не трогать; core-API
  аддитивен. Если найден core-баг — минимальная правка + пометка, что
  нужен повторный win-прогон.
- В отчёте: коммиты, числа гейтов, найденные mac-особенности, всё
  незакрытое.

## 1. Синхронизация и baseline

```sh
cd <repo>
git pull --rebase
export PATH="$HOME/.local/bin:$PATH"   # cmake/ctest/ninja, если не в PATH
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
ctest --test-dir build -L perf --repeat until-pass:3 --output-on-failure
```

- **Полная пересборка после pull'а**, не инкрементальная: инкремент
  может гонять объекты до pull'а (facts-macos, случай `threads.h`).
  `build.sh` сам сбрасывает `*.swift.o` при изменении core-заголовков;
  прямой `cmake --build`/`ninja` этого не делает.
- Ожидание baseline: Debug `ctest -LE perf` **64/64** (как 07.12;
  новые UTEST-кейсы внутри `test_brd_print` число ctest-записей не
  меняют), strict perf — без регрессий. Если падает — сначала
  разобраться с платформенной несовместимостью S2/S6, не начинать S5.

## 2. Прогон core S2/S6

```sh
ctest --test-dir build -R "test_brd_print|test_brd_snapshot|test_brd_soak" --output-on-failure
ctest --test-dir build -R "test_print_mac" --output-on-failure
```

- `test_brd_print` — **37/37** (на Windows; +5 новых:
  `SnapshotSharedByLayouts`, `SnapshotOutlivesSourceDocumentPool`,
  `MeasureRejectsOtherTab`, `MeasureCancels`,
  `LayoutCreateStillOwnsSnapshot`).
- `test_brd_snapshot` — **9/9**; `test_brd_soak` — 1/1 (slow).
- `test_print_mac` — прежние кейсы зелёные; Swift пока на старом API
  (`layout_create`), это ожидаемо до F4.
- Проверить, что `brd_print_layout_create_snapshot`/`measure`/`retain`/
  `release` компилируются и линкуются в C-тестах (bridging их видит;
  Swift их пока не вызывает).
- Asan (после Debug):
  ```sh
  ./build.sh DebugAsan
  ctest --test-dir build/DebugAsan -LE perf --output-on-failure
  ```
  Ожидание **52/52**; Swift-таргетов в Asan-дереве нет,
  `test_print_mac` туда не входит.

## 3. S5 — mac-фиксы

Порядок: F11 → F16 → F4 → F13/H6–H8 → F12 (F4 и F13 меняют один
`PrintJob`, делать последовательно).

1. **F11** (`PrintController.swift`, `PrintJob.swift`, `PrintView.swift`):
   `@MainActor`/`precondition(Thread.isMainThread)` на классах или
   точках входа; assert/лог `operation.canSpawnSeparateThread == false`
   (сегодня безопасность держится только этим флагом).
2. **F16**: убрать мёртвую проверку версии в `PrintController`
   (`job.snapshotVersion != doc.pointee.content_version` — сравнение
   сразу после клона, всегда равно); политика «снапшот по открытию»
   уже в REQUIREMENTS Т16/ARCHITECTURE §13 — только лог политики, не
   сравнение.
3. **F4 — общий snapshot** (см. §4).
4. **F13 + H6–H8**:
   - H6: `snapshotVersion` брать из `brd_print_content_version(layout)`
     после первого layout, не из `doc->content_version` в `init`;
   - H7: второй `job.update(...)` в `printDocument` не игнорировать:
     проверять результат, при отказе — лог/ошибка, не печатать с
     первой геометрией;
   - H8: LRU-хит освежать (перемещать в конец), сейчас FIFO;
   - F13: ключ кэша — `BrdPrintGeom` (columns/rows_per_page/tab_size),
     не округлённые `imgW/imgH`; `destroy()` ставит `geometry = nil`;
     `tabSize` — в диагностику `print: relayout/start`.
5. **F12**: честный `abort()` — реальный teardown/флаг занятости, а не
   только лог; запасной владелец (deinit) на случай, если `didRun` не
   пришёл. Учесть контракт: AppKit может ещё звать `draw`, пока sheet
   жив; layout'ы job'а независимы от сессии.

## 4. F4 на mac (общий snapshot)

`PrintJob.swift` сейчас: `base` + до двух `extras`, каждый relayout —
`brd_print_layout_create(brd_print_layout_doc(base), ...)` (клон-в-клон).

Цель: один `BrdPrintSnapshot` на job; `base`/`extras` — layout'ы над
ним.

- Поле `private var snapshot: OpaquePointer?` (Swift-импорт
  `BrdPrintSnapshot *`; если импортируется иначе — проверить
  bridging/typedef). `sourceDoc` — только до создания snapshot.
- Первый `update`: `brd_print_layout_create_snapshot(doc, mac_vmem_ops())`,
  затем `brd_print_layout_measure(snapshot, &geom, nil)`; после успеха
  `sourceDoc = nil`.
- Последующие `update`: только `measure` от того же snapshot; кэш
  хранит layout'ы (base + extras), не клоны.
- `destroy()`: destroy всех layout'ов, затем
  `brd_print_snapshot_release(snapshot)`, `snapshot=nil`,
  `geometry=nil`; порядок важен — layout'ы держат ref.
- Tab-контракт: snapshot фиксирует tab из документа; `geom.tabSize`
  должен совпадать (иначе `measure` вернёт NULL). `PrintPageGeometry.
  brdGeom(tabSize:)` уже берёт `tabSize` из job — проверить.
- `brd_print_layout_snapshot` (retained) не нужен, если snapshot уже
  в job; использовать только при передаче наружу.
- Тесты: `testSnapshotRelayout`, `testJobLRU`, `testPaperSwap`,
  `testSnapshotVersion`, `testDestroyTwice` должны остаться
  зелёными; добавить Swift-кейс: два layout'а с разными geometry,
  `brd_print_layout_doc(l1) == brd_print_layout_doc(l2)`, destroy
  одного не ломает второй.
- Память: один clone на job; relayout'ы не копируют документ.

## 5. GUI-приёмка mac — без изменений

Как раньше (facts-macos, M8.5): ⌘P sheet, preview, Page Setup (⇧⌘P),
landscape, range 2–2 → 1 лист/«2 / 10», Cancel → повторный Print,
тёмная тема (панель тёмная, превью/PDF — белая бумага), Split,
PDFKit/`pdftotext` (CJK-пробел не считать), `flo exit: 0 live blocks,
0 bytes`. Физический принтер (Q10) остаётся непроверенным.

## 6. Гейты

- Debug: `./build.sh Debug`; `ctest --test-dir build -LE perf
  --output-on-failure` — **64/64**; strict perf — без регрессий.
- DebugAsan: `./build.sh DebugAsan`; `ctest --test-dir
  build/DebugAsan -LE perf --output-on-failure` — **52/52**.
- Release: `./build.sh Release`; `ctest --test-dir build/Release -LE
  perf --output-on-failure` — ожидание **62/62** (baseline 07.12;
  только по указанию автора).
- Точечно: `test_print_mac`, `test_brd_print` (37), `test_brd_snapshot`
  (9), `test_brd_soak` (1), `test_brd_doc_stress` (slow).
- Утечки Swift↔C: `leaks --atExit -- ./build/test_*_mac` (по
  необходимости).

## 7. Ловушки

- **Stale Swift objects:** после pull/правок core-заголовков — только
  `./build.sh` (он сбрасывает `*.swift.o`); прямой `cmake --build`
  может дать layout-mismatch/SIGTRAP.
- CMake 4.5.0 в `~/.local/opt/CMake.app`; в неинтерактивном shell —
  полный путь или `PATH="$HOME/.local/bin:$PATH"`.
- Asan-дерево без Swift; `test_print_mac` там не запускается.
- `test_print_mac` PDFKit вставляет пробел между CJK-кластерами —
  сравнивать без пробелов; реальный принтер Q10 не покрыт.
- `flo exit: 0 live blocks, 0 bytes` — обязательный признак чистого
  закрытия сессии; ненулевое = утечка пула.
- Не менять Windows-only файлы; core-правки — только аддитивные/
  минимальные, с пометкой для повторного win-прогона.

## 8. Отчёт и возврат на Windows

- В отчёте: коммиты, Debug/Asan/Release-числа, mac-особенности,
  незакрытые пункты (физический принтер, F21 и т.п.).
- После возврата на Windows: `git pull`, **полная** пересборка,
  `gate.bat`, повторный **Release-гейт** (S6 менял core после гейта
  `9a4faab`). S7/F21 — после этого.
