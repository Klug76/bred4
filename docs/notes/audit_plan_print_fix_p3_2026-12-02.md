# Аудит плана шага 8 (P3-гигиена) — 2026-12-02

Проверка `plan_print_fix_p3_2026-12-02.md` против кода до реализации.

## 1. Подтверждено

- **`brd_doc_set_tab_size`** (`brd_doc.c:389-404`) меняет только
  `tab_size`, ставит `CELLS_STALE|DERIV_STALE`, сбрасывает `cells` и
  забывает deriv-кэш; `content_version`, текст и lex не трогает. На
  свежем клоне (нет deriv/gap) дёшево; вызов до wrap/lex-аттача
  безопасен.
- **Одиночная строка в `brd_wrap_visual_to_row`** идёт в
  `brd_grid_line_cells` (`brd_wrap.c:1350-1358`), поэтому тест
  `"ab\t"`/tab 8 → `end_cell = 8` (2 + tab-стоп) детерминирован.
  Trailing EOL даёт вторую (пустую) строку — тест берёт row 0.
- **A16**: текущий код — `(uint32_t)(0.5f + floorf(...))`; `0.5f`
  ничего не округляет; при `body_h < 0` приведение отрицательного
  float — UB. Замена на float-сравнение перед cast корректна.
- **A18**: `paint_page` — `rt` внутри `try` (`386-485`), `replay` —
  `dc`/`render` внутри `try` (`781-822`); catch не освобождает.
  Вынести объявления до `try`, обнулять после штатного Release.
- **A19**: `HR_OK` не используется (grep — одно определение);
  `win_print_spans.h:30-32` обещает false на пустой странице, код
  возвращает true с `{NULL,0}`; `doc_name` режется `wcsrchr(...,'\\')`
  в двух местах; `RoInitialize` проверяет только `RPC_E_CHANGED_MODE`.
- **A14/A15** — без кода, как в плане.

## 2. Правки плана (внесены до реализации)

1. **A17**: вызов `brd_doc_set_tab_size` — сразу после
   `brd_doc_from_snapshot`, до `brd_wrap_create/reset` и до
   `brd_lex_attach_ex`; при `g->tab_size` вне диапазона функция сама
   клампит.
2. **A17-тест**: `make_layout(doc, &g, NULL)` с `{20, 2, 8}`; проверить
   `row.start_cell == 0`, `row.end_cell == 8`, `row.line == 0`; пул —
   fixture; leak-check в teardown.
3. **A18**: для `paint_page` `rt = NULL` после
   `brd_d2d_cmdlist_target_close` (владение ушло) и после
   `brd_d2d_target_release` в ветках ошибок; catch освобождает
   непустой `rt`.
4. **A18**: для `replay` `dc`/`render` объявить до `try`, обнулять
   после `Release`; catch освобождает непустые (порядок: render, dc).
5. **A19 `doc_basename`**: общий static-хелпер в анонимном namespace
   `win_print.cpp`; использовать в `win_print_show` и
   `win_print_direct`; `assign(last)` (остаток строки).
6. **A19 `RoInitialize`**: сначала отдельная ветка
   `RPC_E_CHANGED_MODE`, затем `if (FAILED(hr_init))` с общим логом и
   `return false` (S_FALSE — успех).
7. **A19 несделанное** (take_value/`-`, MRU-кодировка CLI, 5-мин cap,
   relayout-версия) — фиксируем как осознанно принятое; в аудите
   статус A19 будет «частично (шаг 8)».
8. **A14/A15** — статус «приёмка/бэклог», не «исправлено».

## 3. Вердикт

План согласован; реализация — точечные правки без изменения нормальных
путей. Проверки: Debug, новый `test_brd_print`, `test_print_win32`,
full fast, затем `gate.bat`.

## 4. Реализовано (02.12)

Все правки §2 внесены; `test_brd_print` 16/16, `test_print_win32` 16/16,
fast 58/58, `gate.bat` 59/59 + perf 3/3. A14/A15 — приёмка/бэклог.
