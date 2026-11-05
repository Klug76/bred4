## 2026-11-05 — герметичные тесты: фокус/модификаторы эмуляцией, Release по указанию

**Правило.** `gate.bat` теперь по умолчанию только Debug (сборка + полный блокирующий ctest + perf); Release-сборка и тесты — только по явному указанию пользователя: `gate.bat release` (или `test.bat full Release`). Когда Release запускают, `/WX` обязателен. Обновлены AGENTS.md, ARCHITECTURE §11, PLAN и Дежурное memo.

**Фокус.** В headless-режиме реальные SetFocus больше не вызываются: `edit_focus_window` — no-op при `st->headless`; фокус задаётся явно `win_edit_debug_focus(edit, true/false)`, который прогоняет те же `edit_gain_focus`/`edit_lose_focus`, что WM_SETFOCUS/WM_KILLFOCUS (с guard'ами от повторного применения). В `win_find` появился эмулированный `F.headless_focus`: `find_focus()` вместо `GetFocus()`, `find_set_focus()` вместо `SetFocus`; `win_find_set_pane` в headless переводит фокус на панель. Тест `WidgetDimsWhenFocusLeaves` переведён на `win_edit_debug_focus`; оба autoscroll-теста больше не зависят от побочного SetFocus (Block-тест берёт фокус явно).

**Модификаторы и среда.** `EditState` получил `headless_ctrl/alt/shift` и `headless_time`; добавлен шов `win_edit_debug_modifiers`. В headless: WM_CHAR/WM_KEYDOWN/WM_LBUTTONDOWN берут модификаторы только из этих полей (KF_ALTDOWN по-прежнему учитывается), колесо использует фиксированные `WHEEL_LINES` вместо `SPI_GETWHEELSCROLLLINES`, двойной клик — фиксированное время (шаг 1000 мс, порог 500 мс) вместо `GetMessageTime`/`GetDoubleClickTime`. Из тестов убраны `SetKeyboardState`/`SetFocus`; Alt- и Alt+Shift-сценарии используют шов. Поведение продукта вне headless не изменилось.

**Аудит недерминизма.** Проверены все `tests/*.c`: прямых `SetFocus`/`GetFocus`/`GetKeyState`/`GetAsyncKeyState`/`GetMessageTime`/`GetDoubleClickTime`/`SystemParametersInfo`/`SetKeyboardState`/`GetSystemMetrics`/`MessageBox`/`TaskDialog` не осталось. Новый policy-тест `test_hermetic` (`tests/check_test_hermetic.cmake`) валит ctest при их появлении; проверен на пробном файле. Остаточные зависимости, не влияющие на текущие проверки: шрифт виджета поиска из `SPI_GETNONCLIENTMETRICS` (стабилен в рамках сессии), `Sleep(50)`+QPC в autoscroll-кейсах, strict-timing только в perf-метке, timestamps (`GetSystemTimeAsFileTime`) в MRU/recovery. `ShowWindow(SW_HIDE/SW_SHOWNOACTIVATE)` в monkey оставлен — он не активирует окно.

**Проверка.** Debug: `test.bat fast` — 39/39 (~14 с), `gate.bat` — 40/40 блокирующих + 3/3 perf, `/WX` чисто. DebugAsan: fast 39/39 (~20,5 с). Release после перехода на новое правило не собирался. `test_hermetic` — зелёный. Ранее висевший `bred4.exe` (PID 10368) закрыт штатным WM_CLOSE для линковки; новых запусков не было; SVN не трогался.

**Файлы.** `gate.bat`, `CMakeLists.txt`, `tests/check_test_hermetic.cmake`, `src/platform/win32/win_edit_input.c`, `win_edit_internal.h`, `win_edit.h`, `src/platform/win32/win_find.{h,c}`, `tests/test_edit_win32.c`, `tests/test_find_win32.c`, `AGENTS.md`, `docs/ARCHITECTURE.md`, `docs/PLAN.md`, `memo.md`.

## 2026-11-05 — автоскролл в тестах: виртуальные часы вместо Sleep(50)

**Почему Sleep(50).** Автоскролл (`autoscroll_drive`) считает приращение по QPC: `dt` с последнего шага, `hold` с начала направления; таймер `TIMER_AUTOSCROLL` — 50 мс, ramp 20→160 строк/с за 800 мс. Тесты эмулировали тик реальным `Sleep(50)` перед `WM_TIMER`: 29 тиков × 50 мс в четырёх кейсах ≈5,8 с из 6,2 с `test_edit_win32`. Просто уменьшить Sleep нельзя: при меньшем `dt` шаг не набирается, и падают пороги `early >= 2`, `late > early * 3`.

**Решение.** В headless-режиме QPC заменён виртуальными часами `EditState.headless_us`; шов `win_edit_debug_advance_ms(edit, ms)` двигает их. `autoscroll_arm`/`autoscroll_drive` читают время через `autoscroll_clock()` (headless — виртуальные микросекунды, иначе QPC). Тесты вместо `Sleep(50)` вызывают `advance_ms(50)` перед `WM_TIMER`/`WM_MOUSEMOVE`; ramp, mousemove-flood и no-op-тики сохранены. Поведение вне headless не изменилось.

**Результат.** `test_edit_win32` 6,2 → 1,6 с (Debug) и 6,9 → 2,6 с (ASan); fast-набор 14,1 → 9,7 с (Debug) и 20,5 → 15,5 с (ASan). Debug-гейт 40/40 + 3/3 perf. `grep Sleep` по `tests/` пуст, `test_hermetic` зелёный.

**Файлы.** `src/platform/win32/win_edit_input.c`, `win_edit_internal.h`, `win_edit.h`, `tests/test_edit_win32.c`, AGENTS.md, docs/ARCHITECTURE.md, memo.md.
## 2026-11-05 — handoff по кандидатам аудита

**Документ.** Заведён `docs/notes/handoff_audit_2026-11-05.md`: статус F1/F2/F6 и малой части F4, оставшиеся F3/F5/F7/F8, `g_dlg_depth`, владелец статусбара, `brd_doc_source_offsets` vs `emit_line`, test-only `brd_hist_push`, naming trap `BrdFile.raw`; порядок работ и проверка. Ссылки — на текущее дерево после split.

**Проверка.** Код не менялся; предыдущий `gate.bat` (Debug/Release 39/39 + 3/3 perf) остаётся в силе. Ручная GUI-приёмка не выполнялась.
