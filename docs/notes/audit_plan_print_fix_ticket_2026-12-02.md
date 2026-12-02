# Аудит плана шага 5 (NULL print ticket) — 2026-12-02

Проверка `plan_print_fix_ticket_2026-12-02.md` против кода до
реализации.

## 1. Подтверждено

- **Единственный вызывающий `brd_print_job_begin_named`** —
  `win_print_direct` (`win_print.cpp:1414`); тесты `_named` не зовут.
  Ужесточение контракта никого не ломает.
- **Заголовок действительно допускает NULL**, но предупреждает о крэше
  драйвера (`win_d2d_print.h:136-146`); probe A наблюдал это на MS Print
  to PDF. Ошибка `brd_print_default_ticket` (нет prntvpt/OpenPrinter/
  DocumentProperties/конвертации) — реальный путь к NULL.
- **Direct-путь уже логирует ошибку ticket** (`win_print.cpp:1411-1413`),
  но продолжает; `machine`/`ctx` освобождаются при `return false`.
- **Гард `_named`** (`win_d2d_print.cpp:577-578`) проверяет m/printer/
  job_name; `output` законно может быть NULL (физический принтер), ticket
  — нет. Добавление `!ticket` не задевает `output`.
- **Тест без реального принтера возможен**: с непустым фиктивным именем
  и NULL ticket аргументный гард вернёт `E_POINTER` до
  `CoCreateInstance`/OpenPrinter. `invalid_args_null` уже тестирует
  `brd_print_job_begin`; добавим `_named`.
- **CLI-путь**: `win_print_direct == false` → `cli_print_direct` вернёт
  exit 1; тост в headless — no-op (`g_wnd == NULL`), лог остаётся.

## 2. Правки плана (внесены до реализации)

1. **План говорил «17 кейсов»** — на самом деле число UTEST-кейсов не
   меняется (assert добавляется в существующий `invalid_args_null`,
   `test_print_win32` остаётся 16).
2. **Логировать hr** ошибки ticket (`hr=0x%08lX`) — сейчас hr не пишется.
3. **Тост тот же**, что у финальной ошибки direct-печати
   («Printing failed (see bred4_dbg.log).»), чтобы поведение было
   единым; в headless он no-op.
4. **Возврат `false` до `brd_print_job_begin_named`**, но после создания
   `output` — ComPtr освободит поток; порядок безопасен.
5. **Заголовок `_named`**: убрать «may be NULL», написать «must not be
   NULL … brd_print_default_ticket builds it».

## 3. Вердикт

План согласован; реализация — два гарда + тест. Проверки: полная
Debug-сборка (exe освобождён пользователем), `test_print_win32`,
`test.bat fast`.

## 4. Реализовано (02.12)

Оба гарда и assert внесены; полная Debug-сборка прошла, `test_print_win32`
16/16, fast 58/58.
