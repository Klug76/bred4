# План шага 5: NULL print ticket в direct-пути (A8)

Дата: 2026-12-02. Основание: аудит
`audit_print_win32_2026-12-02.md`, находка **A8**. Шаги 1–4 закрыты.

## 1. Проблема

`win_print_direct` (`win_print.cpp:1370-1376` до правок) при ошибке
`brd_print_default_ticket` только пишет лог и передаёт `ticket.Get()`
(NULL) в `brd_print_job_begin_named`. Заголовок
`win_d2d_print.h:136-146` прямо фиксирует: «ticket may be NULL, but the
driver-side code crashes without one» (наблюдение probe A на MS Print to
PDF). То есть при драйвере без print-ticket-провайдера, offline-принтере
или битом имени процесс падает внутри
`CreateDocumentPackageTargetForPrintJob`, вместо exit 1.

## 2. Решение

1. **Direct-путь завершается ошибкой**, если ticket не построен:
   лог с hr, тост (в headless — no-op), `return false` до создания
   package target. CLI получает exit 1.
2. **Контракт машины ужесточается**: `brd_print_job_begin_named`
   требует непустой `ticket` (`E_POINTER`), заголовок больше не
   допускает NULL. Единственный вызывающий — `win_print_direct`, он
   всегда строит ticket через `brd_print_default_ticket`; защита в
   глубину не ломает API.
3. Тест: в `test_print_win32/invalid_args_null` —
   `brd_print_job_begin_named(g_m, L"no such printer", L"job", NULL,
   NULL, 300)` возвращает `E_POINTER` (гард срабатывает до
   OpenPrinter/CoCreateInstance).

## 3. Правки

- `src/platform/win32/win_print.cpp` — ticket-блок direct-пути.
- `src/platform/win32/d2d_com/win_d2d_print.cpp` — `!ticket` в аргументном
  гарде `_named`.
- `src/platform/win32/d2d_com/win_d2d_print.h` — контракт ticket.
- `tests/test_print_win32.c` — asserts в `invalid_args_null`.

## 4. Проверки

Полная Debug-сборка exe, `test_print_win32` (16 кейсов: новый assert
внутри существующего `invalid_args_null`), `test.bat fast` 58/58.
Реальный принтер без ticket-провайдера — в приёмку (exit 1, не крэш).

## 5. Риски

- **Принтер, которому ticket не нужен**: контракт теперь требует ticket;
  платформа всегда его строит, поэтому регрессии нет. Если появится
  второй потребитель `_named` без ticket — сначала проверить драйвер.
- **`brd_print_default_ticket` может быть медленным** (OpenPrinter/
  DocumentProperties/prntvpt) — это уже было; ошибка просто раньше
  завершает путь.

## 6. Статус — СДЕЛАНО 2026-12-02

Direct-путь завершает печать с логом hr и тостом при ошибке ticket;
`_named` требует непустой ticket (`E_POINTER`), контракт заголовка
обновлён; assert в `invalid_args_null`. Полная Debug-сборка,
`test_print_win32` 16/16, fast 58/58. Приёмка на принтере без
ticket-провайдера — за автором.
