# План шага 8: P3-гигиена печати (A16-A19)

Дата: 2026-12-02. Основание: аудит
`audit_print_win32_2026-12-02.md`, находки **A16-A19**. Шаги 1–7
закрыты. A14/A15 — без кода (приёмка/бэклог).

## 1. A16 — геометрия: no-op `0.5f` и UB при малом imageable

`build_and_publish` (`win_print.cpp:438-442`):

```c
g.columns = (uint32_t)(0.5f + floorf(img_w / cell_w));   /* = floor */
...
g.rows_per_page = (uint32_t)(0.5f + floorf(body_h / line_h));
```

`0.5f + floorf(x)` — просто `floorf(x)`; при `body_h < 0` приведение
отрицательного float к `uint32_t` — UB (кламп после уже поздно).

Фикс: считать в float и приводить только неотрицательное:

```c
const float cols = floorf(img_w / ctx->cell_w);
g.columns = cols >= 1.0f ? (uint32_t)cols : 1u;
const float rows = floorf((img_h - line_h - 8.0f) / line_h);
g.rows_per_page = rows >= 1.0f ? (uint32_t)rows : 1u;
```

## 2. A17 — tab_size клона

`brd_print_layout_create` не выставляет клону `geom.tab_size`;
`brd_doc_from_file` ставит 4. Wrap меряется с `geom.tab_size`, а
`brd_grid_line_cells` для одиночной строки считает `end_cell` по 4 —
`brd_print_row_at` врёт о клетках при tab != 4 (painter не страдает,
использует байты/start_cell).

Фикс: после создания клона, до wrap/lex:
`brd_doc_set_tab_size(clone, (int)g->tab_size);`
(`brd_doc_set_tab_size` только сбрасывает cells/deriv-кеши и не меняет
содержимое/версию; на свежем клоне дёшево).

Тест в `test_brd_print`: строка `"ab\t\n"`, geom `{20, 2, 8}` → одна
строка, `end_cell == 8` (2 + tab-стоп 8); до фикса было 4 (tab 4).

## 3. A18 — утечки `rt`/`dc` при C++ exception

`brd_print_machine_paint_page` (`386-485`) создаёт `rt` внутри `try`;
`brd_print_machine_replay_page` (`781-822`) — `dc`/`render`. При
`bad_alloc` из `vector::assign` catch возвращает ошибку, не освобождая
созданное.

Фикс: объявить указатели до `try`, обнулять после штатного Release/
закрытия, в catch — освободить оставшееся. OOM-путь, поведение нормы не
меняется.

## 4. A19 — мелочи

1. Удалить неиспользуемый сломанный макрос `HR_OK`
   (`test_print_win32.c:57-62`).
2. `win_print_spans.h:30-32`: пустая страница/страница без спанов —
   `true` с `{NULL,0}`, а не false; поправить комментарий (реализация и
   вызовы уже так работают).
3. `doc_name` режется только по `\`: общий `doc_basename()` с `\` и `/`
   для `win_print_show` и `win_print_direct`.
4. `win_print_available`: проверять любые `FAILED(RoInitialize)`, а не
   только `RPC_E_CHANGED_MODE` (S_FALSE — успех).
5. `take_value` не принимает значения, начинающиеся с `-`; CLI MRU-
   кодировка не читается; 5-минутный cap может оборвать открытый
   flyout; relayout после правки берёт новый контент при старом
   snapshot_version — **осознанно не меняем** (A19/приёмка), отметить в
   аудите.

## 5. A14/A15

- **A14** (preview + CustomPageRanges): без кода, сценарий приёмки
  «диапазон 2-2 → превью/счётчик/N/M»; поведение системного UI не
  подтверждено пробой.
- **A15** (нет автотестов на `win_print.cpp`): остаётся бэклогом
  (headless-ядро сеанса/direct — отдельная задача).

## 6. Проверки

Полная Debug-сборка, `test_brd_print` (новый кейс), `test_print_win32`
16/16, `test.bat fast` 58/58, затем `gate.bat` (Debug + full ctest +
perf) — конец серии. Release/Asan — по указанию автора.

## 7. Риски

- A17 меняет `end_cell` для tab != 4 — это и есть цель; painter/тесты
  с tab 4 не меняются.
- A18 — только OOM-путь; нормальный путь не затронут.
- A19 `doc_basename` — заголовок задания/файла с `/` теперь без пути;
  поведение для `\` прежнее.

## 8. Статус — СДЕЛАНО 2026-12-02

Все правки §1-§4 внесены. `test_brd_print` 16/16 (новый кейс
`CloneUsesGeomTabSize`), `test_print_win32` 16/16, `test.bat fast`
58/58, полный `gate.bat` — 59/59 + perf 3/3. A14/A15 остаются
приёмкой/бэклогом; принятые пункты A19 — без изменений.
