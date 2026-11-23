# План Q1: поиск «в выделении» (Т11/D7) — 23.11.2026

Следующий срез после T5.2 (см. `audit_backlog_2026-11-23.md` §1.1/§5).
Закрывает отложенный пункт D7: диапазонный поиск по STREAM-выделению.
Ядро получает необязательный диапазон в `BrdFindQuery` (общий для всех
платформ), win-виджет — опцию «In selection»; BLOCK-выделение явно
запрещено. Тесты — core + pane + widget; гейт Debug/Release, DebugAsan —
как долг отдельным прогоном.

## 0. Инвентарь (по коду)

- **Core.** `BrdFindQuery {flags, bytes, len}` (`brd_search.h:32-36`);
  `scan_doc` перебирает все строки и зовёт sink (`brd_search.c:268-282`);
  `line_next` ищет в строке от offset (`:215`); `word_ok` проверяет
  границы слова (`:180`); `brd_find_search` (`:362`) клампит старт,
  `stats.total` — по всему документу; `brd_find_collect`/`_capped`
  (`:400+`). `BrdFindMatch {row,col,len}` (`brd_doc.h:73-76`).
  `es_find_run` (`brd_edit_state.c:5606`) делает wrap-retry от края
  документа; `brd_edit_find_live` якорится на начало stream-выделения
  (`:5668-5693`).
- **Win.** `win_edit_find/_live/_state/_count`, `win_edit_replace_one/
  _all` (`win_edit_edit.c`) принимают `pattern+flags`; виджет хранит
  `F.flags` (только case/word, `win_find.c:251-259`), опции — 4
  чекбокса (↯/↻/ab/Aa) + раскладка `layout()` (`:546-588`).
- **Прочие платформы.** tty: `tty_prompt.c:431/435/438/530/604` — те же
  `brd_find_*` (диапазон не включают, останется off); mac GUI —
  `BRD_VIEW`-путь, добавит позже.

## 1. Контракт диапазона (core)

```c
typedef struct {
    bool     active;   /* false → поиск по всему документу */
    int32_t  row0;     /* начало: row0/col0 включительно        */
    uint32_t col0;
    int32_t  row1;     /* конец: row1/col1 ИСКЛЮЧИТЕЛЬНО        */
    uint32_t col1;
} BrdFindRange;
```

- `BrdFindQuery` получает поле `BrdFindRange range;` **последним**:
  существующие позиционные инициализаторы `{ flags, bytes, len }`
  обнуляют хвост → `active=false`, менять call sites не нужно.
- Внутри диапазона: `(row > row0 || (row == row0 && col >= col0)) &&
  (row < row1 || (row == row1 && col + len <= col1))` — матч обязан
  целиком лежать в диапазоне (матчи строчные, кросс-строчных нет).
- Пустой/невалидный диапазон (`row0 > row1`, пустой span) = активен, но
  даёт 0 матчей (не «весь документ»).
- `brd_find_search`: старт клампится в диапазон; backward-граница — не
  дальше `row1/col1`; `stats.total/rank` — только по диапазону.
- `brd_find_collect/_capped` — фильтр по диапазону, счётчик по
  диапазону.
- **Wrap внутри диапазона**: `es_find_run` при `wrap` повторяет поиск от
  начала (forward) / конца (backward) **диапазона**, а не документа.
- **Live**: при активном диапазоне якорь — начало диапазона (а не
  текущее выделение/каретка), поэтому расширение паттерна держит первый
  матч в диапазоне.

## 2. Этапы (два коммита)

**Q1a — core.**
1. `BrdFindRange` + поле в `BrdFindQuery` (`brd_search.h`).
2. `brd_search.c`: хелпер `range_has(range,row,col,len)`;
   `scan_doc` — пропуск строк вне `[row0,row1]`, обрезка старта строки
   `row0` до `col0` и конца строки `row1` по `col1`; `line_next` с
   `from`/`limit` (чтобы матч не выходил за `col1`); `word_ok` — границы
   слова остаются документными (вне диапазона слово продолжается).
3. `brd_find_search` — кламп старта и backward-конца в диапазон;
   `collect/_capped` — через общий `scan_doc` (уже отфильтрует).
4. `es_find_run` (`brd_edit_state.c`) — wrap-ретрай от края диапазона;
   `brd_edit_find_live` — якорь = начало диапазона при `active`.
5. Тесты `test_brd_search.c` (диапазон: базовая фильтрация, границы
   start/end, матч, пересекающий конец, single-row, backward, count/
   collect/capped, whole-word на границе диапазона) и
   `test_edit_state.c` (`wrap` внутри диапазона; live-якорь).

**Q1b — win UI.**
1. Поле `BrdFindRange find_range` в `EditState` + публичный
   `win_edit_set_find_range(HWND, const BrdFindRange *range)` (NULL или
   `active=false` — снять); win-обёртки find/live/count/replace кладут
   `q.range = st->find_range` в query — сигнатуры 48 существующих
   вызовов не меняются. `win_edit_set_doc` сбрасывает диапазон.
2. Виджет: пятый чекбокс «In selection» в строке опций (раскладка
   `layout()` расширяется на одну кнопку; ширина popup 580 DIP — поднять
   до ~610 или отдать разницу комбо). Снимок диапазона — при включении
   из текущего STREAM-выделения панели; выключен/disabled при BLOCK,
   пустом или отсутствующем выделении; сброс при закрытии виджета, смене
   панели/документа и после любой замены (документные позиции больше не
   анкорированы).
3. Live/Next/Prev/Count/Replace All читают снимок; счётчик `N of M` —
   по диапазону; подтверждение Replace All показывает счёт в диапазоне.
4. Тесты `test_edit_win32.c`: `Edit.FindInSelectionBoundaries`,
   `Edit.FindInSelectionWrapStaysInside`,
   `Edit.ReplaceAllInSelectionOnly`; `test_find_win32.c`:
   `InSelectionRequiresStreamSelection`, `InSelectionClearedOnReplace`.
5. Доки: `ARCHITECTURE.md` D7 — «закрыт Q1»; `REQUIREMENTS.md` Т11 —
   статус; `PLAN.md` §Backlog — строка.

## 3. Поведенческие решения (осознанные)

- **BLOCK** — опция недоступна (checkbox disabled), диапазон не
  ставится: D7-решение «STREAM с явным запретом при BLOCK».
- **Снимок диапазона**, а не живое выделение: после первого Find
  выделение становится матчем; живой диапазон сломал бы навигацию.
- **Замена сбрасывает опцию**: после Replace/Replace All байтовые
  колонки диапазона смещены правкой; пользователь выделяет заново
  (одна строка документированного поведения вместо дрейфа).
- **Границы слова** считаются по документу (слово, разрезанное
  границей диапазона, не матчится как целое) — проще и предсказуемо.
- **Wrap** ограничен диапазоном; выключенный ↻ по-прежнему упирается в
  край диапазона.
- Счётчик/статистика — по диапазону (совпадает с «видимым» набором
  замен).

## 4. Риски

- **Позиционные инициализаторы** `BrdFindQuery` в тестах/платформах:
  новое поле последним + `active=false` сохраняет поведение; grep по
  `{ .*flags` и `BrdFindQuery` обязателен.
- **Мега-строки**: обрезка `line_next` по `col1` должна работать без
  полного прохода строки (offset-поиск и так bounded; проверить
  `sample_minified` кейсами).
- **Live + диапазон**: якорь фиксирован; смена диапазона в открытом
  виджете перезапускает live.
- **Undo/замена**: Replace All в диапазоне — одна группа (существующий
  `brd_doc_replace_matches`), post-sel — как сейчас.
- **Тесты виджета** headless: чекбокс создаётся программно; шов не
  требует реального popup (как существующие `FindFixture`).

## 5. Оракул

- `test_brd_search`: существующие серии + новые диапазонные.
- `test_edit_state`: find/wrap/replace серии + диапазонные.
- `test_edit_win32`: `Find*`/`Replace*` серии + три новых кейса.
- `test_find_win32`: виджет (live/counter/occlusion) + два новых кейса.
- matrix 225, monkey/split/block; strict `Edit.Mega*`; gate Debug+Release;
  отдельным прогоном — DebugAsan (долг §1.2 аудита).

## 6. Проверка

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat full
MSYS_NO_PATHCONV=1 cmd /c gate.bat release
MSYS_NO_PATHCONV=1 cmd /c build.bat DebugAsan
MSYS_NO_PATHCONV=1 cmd /c test.bat full Asan
```

## 7. Статус реализации — СДЕЛАНО 24.11 (win, `6084c61`, одним коммитом)

- **Core.** `BrdFindRange {active,row0,col0,row1,col1}` последним полем
  `BrdFindQuery` (позиционные инициализаторы не ломаются); `scan_doc`
  режет строки `[row0..row1]` и старт `row0` до `col0`, конец `row1` —
  до `col1`; `line_next` получил верхнюю границу (матч не пересекает
  `col1`, контекст слова — по всей строке); `brd_find_search` клампит
  старт в диапазон; `es_find_run` замыкает wrap внутри диапазона;
  `brd_edit_find_live` при активном диапазоне якорится на его начало.
  tty-запросы обнулены (`= {0}`), mac Swift — `range: BrdFindRange()`.
- **Win.** `EditState.find_range` + `win_edit_set_find_range/get`;
  четыре query-сайта (`find`, `live`, `count`, `replace_all`) кладут
  `q.range`; `win_edit_set_doc` сбрасывает. Виджет: пятый тогл «In
  selection» (▭, тултип), снимок STREAM-выделения при включении,
  disabled без выделения и при BLOCK, сброс на смене панели, закрытии,
  любом EDIT (новый `win_find_on_doc_changed`, вызван из win_main и
  тест-родителя; собственные replace-вызовы защищены `F.replacing`,
  чтобы advance шёл внутри диапазона) и после замены; ширина popup 580
  → 610 DIP. Debug-швы `win_find_debug_in_selection`/
  `_selection_range`.
- **Найден и устранён latent UAF (ASan).** `win_edit_set_doc` считал
  `win_edit_wrap_viewport` до swap'а: `view.doc` ещё указывал на
  **уже закрытый** сессией документ → `gutter_w` читал
  `doc->line_count` из освобождённой памяти (в приложении — при каждом
  open/reload/new). Фикс: `view.doc = doc` до расчёта геометрии; swap
  сохраняет прежнюю семантику (включая drop-wrap при OOM).
- **Тесты.** `test_brd_search` 20 → 26 (6 диапазонных кейсов),
  `test_edit_state` 159 → 160 (`FindWrapAndLiveStayInsideRange`),
  `test_edit_win32` 336 → 338 (`FindInSelectionBoundaries`,
  `ReplaceAllInSelectionOnly`), `test_find_win32` 37 → 40
  (`InSelectionRequiresStreamSelection`, `InSelectionCountsAndClearsOnReplace`,
  `InSelectionClearsOnEdit`); matrix 225 (10 групп) без изменений.
- **Проверка.** Debug `gate.bat` 53/53 + perf 3/3; Release
  `gate.bat release` 53/53 + perf 3/3; **DebugAsan полного набора
  53/53** — чисто после UAF-фикса (до него три win32-теста падали на
  `heap-use-after-free` в `win_edit_renderer_d2d.c:201`).
- **Доки.** D7 в ARCHITECTURE — реализация Q1; Т11 в REQUIREMENTS —
  статус; PLAN §M7-поиск — «сделано Q1»; `docs/keys.md` — Ctrl+/ уже
  поправлен отдельно (24.11).
