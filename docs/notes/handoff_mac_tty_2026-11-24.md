# Handoff для mac-машины: после win-линии (T5.2 + Q1), продолжение — TTY — 24.11.2026

Снапшот для mac-копии. Windows-линия закрыла T5.2 (миграция win32 на
`BrdEditState`, W0–W8) и Q1 («поиск в выделении», D7). Общий код
(ядро, tty, mac-мост) изменился — этот файл о том, что забрать, что
проверить и что делать дальше на mac, в первую очередь по TTY-линии.
Источники: `handoff_t5_2_win32_w8_2026-11-23.md`, `handoff_q1_2026-11-24.md`,
`audit_backlog_2026-11-23.md`, `handoff_tty_t4_2026-11-21.md`,
`handoff_t5_2026-11-23.md`, `memo/facts-macos.md`.

## 0. Забрать и собрать (сразу)

```
git pull            # main на 97cd174, рабочее дерево должно быть чистым
```

**Обязательно перед первой сборкой:** C-заголовок `core/brd_search.h`
изменился (`BrdFindQuery` получил поле `range`). Swift-таргеты не
трекают C-заголовки (facts-macos: правило `Swift_COMPILER__*`), старые
`*.swift.o` дадут layout-mismatch / SIGTRAP «Not enough bits…». Лечение
разовое:

```
find build/CMakeFiles -name '*.swift.o' -delete
```

Сборка и тесты (команды mac-линии, `facts-macos.md`):

```
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

TTY собирается на mac (`NOT WIN32`); `macos-core` CI Swift-таргеты не
собирает — локальная сборка обязательна.

## 1. Что пришло из Windows-линии

- **T5.2 win завершён (`4a37da1` … `532f133`)**: win32 переведён на
  `BrdEditState` (правка/undo, движение, view/scroll/wrap/focus,
  block+clipboard, мышь/drag, find/replace, persist/dirty/goto, уборка
  `internal.h`). Ядро при этом получало только те API, что уже были в
  T5.2a/T1; новых обязательств для mac/tty не возникло, кроме §2.
- **Q1 «Поиск в выделении» (`6084c61`)** — общий код:
  - `BrdFindRange {active,row0,col0,row1,col1}` — **последнее поле**
    `BrdFindQuery`; полуоткрытый `[row0/col0 .. row1/col1)`, матч обязан
    лежать целиком; `active=false` — весь документ; пустой диапазон =
    0 матчей; `stats.total/rank` и `collect/_capped` — по диапазону.
  - `scan_doc`/`line_next` режут строки и верхнюю границу; wrap в
    `es_find_run` замыкается внутри диапазона; `brd_edit_find_live`
    якорится на начало диапазона.
  - **`tty_prompt.c`** уже обнуляет запросы (`BrdFindQuery q = { 0 };`) —
    без этого новое поле читалось мусором.
  - **`src/platform/mac/edit/FindController.swift`** уже обновлён:
    `BrdFindQuery(..., range: BrdFindRange())` в четырёх местах — но
    **не компилировался на Windows**, проверьте сборку `bred4_mac`/
    `bred4_add_test_mac` (Swift импорт memberwise-init C-структуры).
- **Latent UAF, найденный ASan (win-only фикс)**: `win_edit_set_doc`
  считал viewport, пока `view.doc` указывал на уже закрытый документ
  (`gutter_w` читал `line_count` из освобождённой памяти; путь —
  open/reload/new). Урок для mac: где платформа считает геометрию по
  `doc` при смене документа — указать новый doc **до** расчёта.
  Проверить `EditState+Persist.swift` (`restoreView`/reload) и
  `MacSession` install-путь на ту же схему. tty не задет: его геометрия
  от `doc` не зависит.
- Доки: `ARCHITECTURE.md` D7 закрыт реализацией Q1; `REQUIREMENTS.md`
  Т11 — статус; `PLAN.md` §M7-поиск; `docs/keys.md` Ctrl+/ (основная
  клавиша `VK_OEM_2` + numpad, в RU та же клавиша — `.`).

## 2. Что проверить на mac

1. **Сборка всех целей** (C + Swift + tty) после удаления `*.swift.o`.
2. **ctest `-LE perf`** полностью; отдельно:
   - `test_brd_search` — теперь **26** кейсов (6 новых диапазонных:
     `RangeFiltersAndCounts`, `RangeClampsMultiRowEdges`,
     `RangeBackwardStopsAtEnd`, `RangeWholeWordAtBoundary`,
     `RangeEmptyOrInvertedMatchesNothing`, `RangeCaselessAndCappedCollect`);
   - `test_edit_state` — **160** (`FindWrapAndLiveStayInsideRange`);
   - `test_edit_mac`/`test_view_mac`/`test_render_mac`/`test_tty_app` —
     без изменений ожиданий.
3. **Swift layout**: если при старте тестов SIGTRAP «Not enough bits to
   represent the passed value» — это stale `*.swift.o` (§0).
4. `test_hermetic` (mac-вариант) и `fs_policy_mac` — без изменений.

## 3. TTY-линия: состояние и продолжение

Состояние (по `handoff_tty_t4_2026-11-21.md` + `handoff_t5_2026-11-23.md`):
**T4 закрыт по коду**, кроме **T4.12 — Linux F-клавиши** (отложено
автором в T6); **T5.5 (tty-хвосты)** закрыт, включая split-паритет и
сохранение настроек при open. tty-панели уже используют
`brd_edit_swap_doc` и сохраняют display-флаги; dirty — core-правило
(`brd_edit_dirty` + `brd_doc_mark_saved`).

Рекомендуемый порядок продолжения:

1. **T6 — Linux/CI.** Ubuntu-workflow для core/policy/TTY (синхронизовать
   с `macos-core`) + проверка доставки F-клавиш в Linux-терминале
   (WSL или реальный Linux). Это единственный незакрытый пункт T4 и
   блокер для остальных tty-платформ.
2. **Q1 в tty (опционально, если автор хочет паритет).** Find-prompt
   (`tty_prompt.c`) уже принимает `BrdFindRange`: добавить
   «в выделении» по аналогии с win-виджетом — снимок STREAM-выделения
   при включении, BLOCK запрещён, сброс на движении/правке/смене
   панели. Ядро готово, нужен только prompt-UI (минибуфер) и тесты
   `test_tty_app`. Win-референс: `win_find.c` (тогл, `sel_range_capture`,
   `win_find_on_doc_changed`).
3. **T5.4 registry closure (остатки, общее с mac GUI):**
   - copy-EOL политика: `brd_edit_set_clip_eol` есть
     (`brd_edit_state.c:912`), платформы его не зовут — решить для tty
     (EOL документа) и mac (LF) в детальном плане;
   - mac delete-line (на mac Ctrl+Y — redo; binding для «удалить
     строку» отсутствует);
   - `blockPage` (mac-only `EditState+Block.swift`) — портировать в
     ядро или оставить mac-only;
   - column markers — проверить/описать (ядро `out_column` + win-
     упаковка уже покрывают).
4. **mac GUI:** T5.3 — миграция `EditState*` на `BrdEditState`
   (большой срез; `brd_edit_state.h` нет в
   `src/platform/mac/bridging/bred4core.h`, dirty ещё по `hist.pos`,
   `BRD_VIEW_HAS_SOURCE` игнорируется persist'ом) — по плану после tty,
   если автор не поменяет приоритет. M9-backlog (IME-клаузулы,
   per-type diag tips, CI) — из `handoff_mac_m9_12_2026-11-20.md` §6.

## 4. Инварианты и ловушки (mac/tty)

- **`BrdFindQuery.range` — последним полем.** Любой новый конструктор
  обнуляйте (`= {0}` / `BrdFindRange()`), иначе `active` — мусор.
- **Диапазон — STREAM-only** (D7): BLOCK запрещён; снимок, а не живое
  выделение; сброс на смену панели/документа/замену; wrap внутри
  диапазона; границы слова — документные.
- **EOL файлов**: `src/platform/tty/tty_prompt.c` и
  `src/platform/mac/edit/FindController.swift` — **LF**;
  win-файлы и `CMakeLists.txt` — CRLF. Править Edit/Serena-инструментом,
  после правок сверять `git diff --numstat` (перевороты EOL дают
  гигантские диффы).
- **Swift и C-заголовки:** смена раскладки C-структур требует удаления
  `*.swift.o` (см. §0).
- **Смены документа:** платформа не должна читать `doc` через старый
  `view.doc` после закрытия файла (урок UAF win).

## 5. Где что лежит

- Ядро: `src/core/brd_search.{h,c}` (диапазон), `brd_edit_state.c`
  (`es_find_run`, `brd_edit_find_live`), `brd_edit_state.h`
  (`BrdFindRange`).
- TTY: `src/platform/tty/tty_prompt.c` (find-prompt, нулевые query),
  `tty_app.c`, `tty_session.c`, `tty_menu.c`, `tty_render.c`,
  `tty_settings.c`.
- Mac GUI: `src/platform/mac/edit/FindController.swift` (обновлён),
  `bridging/bred4core.h` (umbrella, T5.3 добавит `brd_edit_state.h`),
  `EditState+Persist.swift`, `MacSession.swift`.
- Win (референс для Q1): `win_find.{c,h}`, `win_edit_ctl.c`
  (`win_edit_set/get_find_range`, UAF-фикс), `win_edit_edit.c`.
- Тесты Q1: `tests/test_brd_search.c`, `tests/test_edit_state.c`,
  `tests/test_edit_win32.c`, `tests/test_find_win32.c`.

## 6. Команды проверки (mac)

```
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

Release и strict perf — как в `facts-macos.md`
(`ctest -L perf --repeat until-pass:3`). tty-приёмка — Terminal.app по
чек-листу `handoff_tty_t4_2026-11-21.md` §6.

## 7. Git

Ветка `main`, всё запушено, тегов нет. Windows-линия: T5.2 W0–W8
(`4a37da1` … `532f133`), приёмка GUI, Ctrl+/ (`5b26b45`), дефлейк
(`00dc25a`), аудит backlog (`26d650d`), Q1 (`6084c61`, запись
`97cd174`). Перед push — `git fetch`/`pull --rebase` (Windows-линия
активна). Следующий коммит на mac — по выбранному пункту §3.
