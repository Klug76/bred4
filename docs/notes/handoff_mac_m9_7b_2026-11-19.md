# Handoff: macOS M9.7 + политика CI — 19.11.2026

Закрывающий снимок сессии: M9.7 выполнен и проверен, автоматические
push/PR-запуски mac CI временно отключены решением автора. Детали
этапа — `handoff_mac_m9_7_2026-11-19.md` (этот снимок уточняет CI-часть
и фиксирует конечное состояние); предыдущий этап —
`handoff_mac_m9_6_2026-11-19.md`. Windows-линия не затронута: правки
только в `src/platform/mac/`, `tests/*`, своей секции CMake,
`.github/workflows/macos-core.yml`, `memo/*macos*`/`docs/*mac*`.

План M9.7 — `docs/notes/plan_macos_m9_7_2026-11-19.md`; журнал —
`memo/log-macos.md`, факты — `memo/facts-macos.md`.

## 1. Что готово

- **Швы `mac_edit_debug_*`** (`EditView+Debug.swift`): фокус без окна,
  виртуальное время (scan/blink/undo-seal без run loop), клавиши без
  `NSEvent` (`KeyStroke` + общий `handleKey`), клики/драг/колесо/зум в
  клетках, stream/BLOCK/каретка, wrap/vspace, fake-paste, чтение
  view/wrap/viewport.
- **Скрытый view**: `EditView`/`EditView+Debug`/`StatusBarView` в
  `bred4_add_test_mac`; `test_view_mac` работает без `NSApplication` и
  окна, покрывает клавиши, клики, колесо, resize, wrap/vspace,
  виртуальное время и завершение lex/diag-сканов.
- **Monkey** (`test_monkey_mac`): Swift-оп-стрим base/BLOCK/split,
  ASCII/кириллица/катакана/CJK/emoji, правка/движение/выделения/paste/
  undo/redo/overwrite/wrap/resize; инварианты кластерных границ,
  wrap-раскладки, валидности текста, финальный undo-to-file. Env:
  `BRED4_MONKEY_OPS`, `BRED4_MONKEY_SEED`, `BRED4_MONKEY_CHAIN`,
  `BRED4_MONKEY_TRACE`.
- **Исправлено по находкам monkey:** overwrite-paste stream и column
  шагали по байтам клипа, а не по кластерам документа (резали CJK/
  эмодзи); `clampToDocument` после чужой правки не привязывал точки к
  границам кластеров и мог превратить BLOCK в stream.
- **Рендер:** численная сетка `A你🚀x` (клетки, 2 клетки CJK/emoji,
  h-scroll slice, escape → `×`).
- **Policy:** hermetic-скан покрывает `tests/*.swift`;
  `bred4_mac_smoke` без `NSApplication` и в ctest.
- **`⌃`+колесо — зум** (parity с `keys_mac.md`).

## 2. CI: текущее решение

- **macOS core** (`.github/workflows/macos-core.yml`): автоматические
  `push`/`pull_request` **временно отключены**; остался только
  `workflow_dispatch` (Actions → macOS core → Run workflow). Блоки
  триггеров с path-фильтрами сохранены закомментированными — включаются
  раскомментированием. Job timeout 30 мин, шаги не менялись:
  Debug + Ninja, сборка всех таргетов, `ctest -LE perf`.
- **Причина отключения:** mac-разработка идёт только на этой машине,
  тесты гоняются локально; частые пуши (в т.ч. Windows-линии) забивали
  очередь macOS-раннеров приватного репо, и GitHub отменял джобы, не
  получившие раннер за ~15 минут (`runner_id: 0`, `steps: []`, run
  15m02s) — отсюда письма «All jobs were cancelled». Сборка была ни при
  чём: успешные прогоны зелёные (M9.7 — 43/43).
- **Windows:** `release.yml` запускается только по тегам `v*` и вручную;
  за всё время **0 запусков** (тегов нет). Собирает Release MSBuild,
  гоняет `ctest -L core -LE slow` + `-L policy`, публикует
  `bred4.exe`. Win32-тесты (`fast;win32`) в CI не входят; per-push CI
  для Windows нет — линия проверяется локальным `gate.bat`.
- **Стоимость:** приватный репо, macOS-минуты ×10; фактическая джоба
  ~67 с (очередь не тарифицируется). При включении push-фильтров это
  ~11 минут квоты за прогон; `concurrency: cancel-in-progress`
  намеренно не включён, чтобы не плодить cancelled-письма.

## 3. Инварианты

- **Тесты ходят только через швы**: без `NSApplication.shared`, показа
  окон, системного clipboard, чтения фокуса/настроек.
- **Виртуальное время** — явные `debugAdvanceMs`; реальные таймеры в
  тестах не крутятся, по завершении `stopTimers`.
- **Точки правки кластерные**: каретка/края stream-выделения всегда на
  границе кластера; после маппинга чужой правки — `brd_doc_snap_col`.
- **Overwrite-paste заменяет N кластеров документа**, где N — число
  codepoint'ов клипа, а не N байтов.
- **BLOCK не переживает чужую правку** (core сбрасывает); clamp не
  превращает его в stream.
- **Undo-контракт monkey**: любой набор правок откатывается до байтов
  загруженного файла.
- **CI:** автоматических mac-прогонов нет; локальные гейты — первичны.
  Включать push-триггеры обратно — осознанное решение, не забывать про
  очередь раннеров.

## 4. Точки в дереве

- `src/platform/mac/edit/EditView.swift` — `KeyStroke`/`handleKey`,
  `performMouse*`/`performScroll`, `isEditorFocused`, virtual-time
  аккумуляторы, `⌃`+колесо.
- `src/platform/mac/edit/EditView+Debug.swift` — швы.
- `src/platform/mac/edit/EditState+History.swift` — `clampToDocument`.
- `src/platform/mac/edit/EditState+Clipboard.swift` — overwrite-paste
  по кластерам.
- `tests/test_view_mac.swift`, `tests/test_monkey_mac.swift`,
  `tests/test_render_mac.swift`, `tests/test_edit_mac.swift`,
  `tests/check_test_hermetic.cmake`.
- `.github/workflows/macos-core.yml` (триггеры), `release.yml`
  (Windows, теги), `CMakeLists.txt`, `src/platform/mac/smoke/main.swift`.

## 5. Что осталось

1. **M9.8** — `.app` bundle (`MACOSX_BUNDLE`) + иконка, меню-шапка в
   native-стиле, Auto/Light/Dark (Appearance уже есть), перф-гейты
   (аналог bench), ручная приёмка автором. Для упаковки понадобится
   отдельный tag-triggered workflow (path-фильтры и теги в одном
   `push`-триггере не сочетаются), скорее всего с артефактом `.app`.
2. **CI (опционально):** вернуть push-триггеры mac CI, когда понадобится
   удалённая проверка; при желании добавить per-push Windows CI
   (`windows-core.yml`, Debug MSBuild + `ctest -L fast`, включая
   win32-тесты) и/или добавить `ctest -L win32` в `release.yml`.
3. **Backlog:** отмена IME-состава оставляет нетто-нулевую undo-запись;
   `replacementRange`/autocorrect вне состава; подсветка клаузула IME;
   per-type diag tips; Settings-окно не закрывается `⌘W`; split имеет
   один range пиннинга tier-A; autoscroll при протяжке мышью; Save As
   без выбора кодировки; живьём не проверены dead keys/IME.
4. **Опциональная живая проверка:** `⌃`+колесо и overwrite-paste на
   CJK/эмодзи — по разрешению автора.

## 6. Верификация

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. Последняя локальная проверка:
clean build без предупреждений; `ctest -LE perf` — **43/43**; monkey
stress 8000/6000 опов на двух seed — зелёный; `test_hermetic` — OK.
Последние CI-прогоны M9.7 в GitHub — success (43/43); после отключения
push-триггеров новые прогоны не создаются. GUI-приёмка M9.6 пройдена;
M9.7 — headless, окна не показывались, clipboard не читался.

## 7. Git

Ветка `main`, дерево чистое, всё запушено. Коммиты сессии по порядку:
`6baa43a` (M9.7), `c21582b` (memo M9.7), `41de65e` (path-фильтры CI),
`fd30107` (диагноз CI), `3dcbb55` (facts), `c08e2ea` (отключение
push-триггеров), `c834ca3` (memo CI). Перед `6baa43a` выполнялся ребейз
на Windows-коммиты (`4107e67` и др.) — конфликтов нет, mac-правки
аддитивны.
