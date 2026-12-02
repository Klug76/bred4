# Аудит плана шага 7 (общее состояние печати) — 2026-12-02

Проверка `plan_print_fix_shared_state_2026-12-02.md` против кода до
реализации.

## 1. Подтверждено

- **`win_log`** (`win_log.c:13-15,85-121,244-306`): глобальные `g_file`,
  `g_size`, `g_level`; `ensure_file`/`rotate_file` вызываются только из
  `win_log` (`118,291,298`). Логирование из пула — `win_log` в
  `MakeDocument`/`CreatePrintControl`/`job close`/`paint` ошибках.
- **`win_log_shutdown`** (`258-271`) логирует exit-строку и закрывает
  файл; `atexit` может вызвать его после позднего пул-лога. Нужны
  рекурсивный лок и `g_closed`.
- **Crash-filter** (`log_crash_stack`, `240`) делает `fflush(g_file)` в
  обход будущего лока — обернуть.
- **`win_log_prof`** имеет `static int cached` (`46`); вызывается из UI
  (`brd_dw_factory_create`), печать из пула его не зовёт — гонки нет,
  не трогаем.
- **A12**: `MakeDocument` собирает spans под `work_mutex` (`573-579`),
  затем `paint_page` вне него (`585`); `MakePage` — так же
  (`696-709`). `brd_print_row_at` в paint идёт в
  `brd_grid_line_cells` → `brd_cells_publish` (`brd_grid.c:288-318`),
  который пишет `line->cells/flags`, `doc->max_cells`. Два лока не
  сериализуют один layout.
- **A20**: `s_dw_factory`/`s_dw_factory_refs` (`854-857`) меняются в
  `brd_dw_factory_create/release` (`883-912`) без лока; `release`
  вызывается из `brd_print_machine_destroy`, который после шага 2 может
  идти на потоке пула. `s_d2d_factory` печать не использует.
- **Тесты**: `test_render_win32` и `test_print_win32` линкуют
  `bred4_log_test_objs`/общую фабрику; поведение single-thread не
  меняется.

## 2. Правки плана (внесены до реализации)

1. **Рекурсивный `CRITICAL_SECTION`** через `INIT_ONCE`: `win_log_init`,
   `win_log_shutdown` и crash-filter могут входить в `win_log` с того
   же потока; SRWLOCK не рекурсивен.
2. **`g_closed` проверяется после взятия лока**, ставится в shutdown
   после exit-строки; `win_log_init` сбрасывает его.
3. **`g_level` — `volatile WinLogLevel`**: дешёвый гейт без лока; записи
   `set_level`/shutdown — выровненные int.
4. **`win_log_shutdown`** целиком под локом (включая exit-лог и
   `fclose`); `win_log_set_level` внутри не берёт лок (просто запись).
5. **A12**: `free(spans)` — внутри work_mutex после paint; `draw_preview`
   в `MakePage` — снаружи (command list уже закрыт, layout не нужен).
   `brd_print_page_count` снаружи — read-only.
6. **A12 lock order**: work_mutex → machine-lock (paint);
   `draw_preview`/`preview_texture`/`add_page` work_mutex не берут.
7. **A20**: `<mutex>` добавить в `win_d2d_wrap.cpp`; `f->Release()` при
   refs==0 — под s_dw_mutex; `win_log` под ним не вызывает обратного
   захвата s_dw_mutex.
8. **Автотест A11** не добавляем: проверка — отсутствие крэшей в
   `test.bat fast`/ASan и ручной TRACE-режим; парсинг общего тест-лога
   сделал бы тест хрупким.

## 3. Вердикт

План согласован; реализация — лог-лок/`g_closed`, единый work_mutex на
spans+paint, s_dw_mutex. Проверки: Debug, `test_print_win32`,
`test_render_win32`, full fast; ASan — в конце серии.

## 4. Реализовано (02.12)

Правки §2 внесены; Debug, `test_print_win32` 16/16,
`test_render_win32`/`test_session_win32`/`test_brd_print` зелёные,
`test.bat fast` 58/58. Автотеста A11 нет (осознанно, §2.8).
