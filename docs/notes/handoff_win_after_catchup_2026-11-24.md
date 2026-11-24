# Handoff: win-линия после catch-up с мак-ядром — 24.11.2026

Снапшот Windows-линии: T5.2 закрыт (W0–W8 + приёмка + Release), Q1
(«поиск в выделении») закрыт, win-сборка догнала мак-линию после ~70
коммитов (tty T6/Linux CI, mc-интеграция, GCC-фиксы). Заменяет
`handoff_q1_2026-11-24.md` как текущее состояние win-линии; для mac/tty
— `handoff_mac_tty_2026-11-24.md`. Все проверки зелёные, рабочее дерево
чистое, `main` на `6b4e73b`.

## 1. Что сделано на win-линии

- **T5.2 W0–W8** (`4a37da1` … `532f133`): win32 переведён на
  `BrdEditState` — правка/undo, движение, scroll/reveal, wrap-машина,
  caret/goal/brackets, block+clipboard, мышь/drag, find/replace,
  persist/dirty/goto, уборка `internal.h`. Финальный handoff —
  `handoff_t5_2_win32_w8_2026-11-23.md`.
- **GUI-приёмка T5.2** (Computer Use, 23.11): печать/undo, drag/double,
  clipboard, find-виджет, wrap, split, Save As + dirty-цикл, подсветка
  JS, Settings/vspace; штатный выход, `flo exit: 0`.
- **Ctrl+/ (Split View)** (`5b26b45`): `VK_OEM_2` (US `/`, RU `.`) рядом
  с numpad `VK_DIVIDE`; matrix `ctrl-oem2`; `docs/keys.md` поправлен.
- **Дефлейк** `Edit.WrapWidePaneDisablesHScroll` (`00dc25a`): ширина
  wrap-раскладки перечитывается после `LINE_END`.
- **Q1 «Поиск в выделении»** (`6084c61`): `BrdFindRange` последним
  полем `BrdFindQuery` (полуоткрытый STREAM-span; матч целиком; wrap
  внутри; live-якорь на начале; счётчик/collect по диапазону), win —
  `EditState.find_range` + `win_edit_set/get_find_range`, виджет-тогл
  «In selection» (снимок при включении, BLOCK/пустое запрещены, сброс
  на смену панели/документа/после замены, `win_find_on_doc_changed`),
  popup 610 DIP; tty-query обнулены, mac Swift `range: BrdFindRange()`.
  Попутно **latent UAF**: `win_edit_set_doc` считал viewport по уже
  закрытому старому документу — теперь `view.doc = doc` до геометрии.
- **Catch-up с мак-линией** (`a40847b`): MSVC-фикс
  `brd_diag_json.c` (`uint32_t`→`uint16_t` C4244 под `/WX`);
  `win_session_has_text` переведён на core `brd_doc_has_text`.

## 2. Что пришло с мак-линии (знать, не потерять)

- **Новые core-API**: `brd_doc_has_text` (win уже использует),
  `brd_mru_rekey`/`brd_mru_dedupe` (пока только tty канонизирует MRU).
- **Фиксы**: `brd_snapshot` — детект size_t-wrap вместо `SIZE_MAX - 2`;
  `brd_diag_css/csv` — касты `(uint16_t)`; `brd_diag_json` — тот же класс
  (наш catch-up).
- **Тесты**: designated-init в `BrdFindQuery` (`-Wextra`), новые кейсы
  `test_brd_doc`/`test_brd_mru`; CMake — libm/install под `NOT WIN32`,
  policy-pin в fs_policy-скриптах (на win безвреден).
- **tty**: T6/Linux CI (Ubuntu workflow, F1–F5 decode), mc-интеграция,
  Q1-совместимые нулевые query; T4 закрыт кроме T4.12 (Linux F-клавиши
  в T6). Детали — `handoff_mac_tty_2026-11-24.md`.
- **mac GUI**: T5.3 (миграция на `BrdEditState`) не начата; Swift
  `FindController` обновлён под `range`, но компилировался только на
  mac.

## 3. Инварианты и ловушки

- **После pull'а мак/Linux-коммитов — win-прогон обязателен**:
  GCC-фиксы (`-Wextra`/narrowing) могут ломать MSVC `/WX` (урок
  `brd_diag_json`). Порядок: `git pull --rebase` → `build.bat Debug` →
  `gate.bat release`; при core-правках — ещё `DebugAsan`.
- **`BrdFindQuery.range` — последним полем**; новые конструкторы
  обнулять (`= {0}`), иначе `active` — мусор.
- **Диапазон — STREAM-only** (D7): BLOCK запрещён; снимок, а не живое
  выделение; сброс на смену панели/документа/замену; wrap внутри;
  границы слова документные.
- **Смена документа**: платформа не читает `doc` через старый
  `view.doc` после закрытия (UAF-урок `win_edit_set_doc`).
- **MRU win** ключуется `meta.path`, не `meta.canon`; `rekey/dedupe`
  win не использует — возможны дубли при разных написаниях пути
  (регистр, `\\?\`, 8.3). Кандидат на паритет, не блокер.
- **EOL**: win-файлы и `CMakeLists.txt` — CRLF; `tty_prompt.c` и
  `FindController.swift` — LF; править Edit/Serena-инструментом,
  сверять `git diff --numstat` на перевороты.
- **Swift и C-заголовки**: смена раскладки C-структур требует удаления
  `build/CMakeFiles/**/*.swift.o` (иначе SIGTRAP layout-mismatch).

## 4. Состояние проверки

- Debug: `test.bat full` **53/53**; `gate.bat` **53/53 + perf 3/3**.
- Release: `gate.bat release` **53/53 + perf 3/3** (`/WX` чисто, только
  vendored C4028).
- **DebugAsan полного набора: 53/53**, отчётов санитайзера нет (после
  catch-up).
- Счётчики: `test_edit_win32` **338**, `test_brd_search` **26**,
  `test_edit_state` **160**, `test_find_win32` **40**; matrix 225
  (10 групп), monkey/split/block — зелёные. Strict perf `Edit.Mega*`
  9/9 — последний явный прогон в Q1; в gate strict-режим зелёный в
  обеих конфигурациях.
- Живая приёмка Q1-тогла не делалась (headless покрывает границы,
  wrap/live/replace-all, enable/BLOCK, сброс на edit/replace).

## 5. Что дальше (win / общее)

1. **Кеш total/rank `(pattern, version)`** — каждый поиск делает полный
   проход O(doc) (`PLAN.md:1054`); прямое продолжение Q1. **S/M**.
2. **Multi-line replace bulk swap** (`PLAN.md:296/321`). **M/L**.
3. **MRU-паритет win**: канонизация ключей через `brd_mru_rekey`/
   `brd_mru_dedupe` (нужно решение: менять ли ключ MRU на `meta.canon`).
   **S**.
4. Post-v1 (`audit_backlog_2026-11-23.md` §1): IME-позиционирование
   (**S**, вне v1 по REQUIREMENTS Я1), причина файловой ошибки в
   тостах (**S**), длинные пути (**L**), recovery/MRU/UAC-хвосты
   (**M**), подсветка всех совпадений (**M**), M8/VM-стенд (**L**).
5. mac/tty — по `handoff_mac_tty_2026-11-24.md` (T6 CI/F-клавиши, Q1 в
   tty, T5.4, затем T5.3).

## 6. Где что лежит

- Core: `src/core/brd_search.{c,h}` (520/80), `brd_edit_state.{c,h}`
  (6205/…), `brd_mru.*`, `brd_doc.*`.
- Win: `win_find.c` (1613), `win_edit_ctl.c` (715), `win_edit_edit.c`
  (869), `win_edit_input.c` (1513), `win_edit_view.c` (532),
  `win_edit_internal.h` (191), `win_session.*`.
- Доки: планы/аудиты `plan/audit_*_t5_2*_2026-11-23.md`,
  `plan_q1_search_selection_2026-11-23.md` + аудит, `audit_backlog_2026-11-23.md`,
  handoff'ы `handoff_t5_2_win32_w8_*`, `handoff_q1_2026-11-24.md`,
  `handoff_mac_tty_2026-11-24.md`.

## 7. Команды проверки (win, из корня)

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat full
MSYS_NO_PATHCONV=1 cmd /c gate.bat release
MSYS_NO_PATHCONV=1 cmd /c build.bat DebugAsan
MSYS_NO_PATHCONV=1 cmd /c test.bat full Asan
```

## 8. Git

Ветка `main`, всё запушено, тегов нет. Ключевые точки: T5.2 W0–W8
(`4a37da1` … `532f133`), приёмка (`b95dbd6`), Ctrl+/
(`5b26b45`/`00dc25a`), аудит backlog (`26d650d`), Q1 (`6084c61`,
запись `97cd174`), catch-up (`a40847b`, запись `6b4e73b`). Перед
push — `git fetch`/`pull --rebase` (мак-линия активна). Следующий
коммит — по выбранному пункту §5.
