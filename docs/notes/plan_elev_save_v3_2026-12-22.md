# План: elevated save — input-gating, parent-owned wait-окно, протокол v3

Статус: план этапа на 2026-12-22. Основание: обсуждение аудитов
`docs/notes/audit/audit22.12.26_1.md`, `..._2.md` и текущего механизма
`docs/notes/elevated_save_focus_handoff_2026-12-21.md`. Решения
пользователя: input-gating **без** `EnableWindow(owner, FALSE)`,
parent-owned wait-окно (вместо `HWND_TOPMOST` child-диалога), DPI/
multi-monitor и протокол v3 — в этом этапе.

## 1. Цель

Убрать первопричину потери foreground/focus после elevated save (отключение
главного окна на время UAC/child-диалога), вернуть активацию/фокус
предсказуемо на всех путях (Continue, Cancel, X/Esc, UAC cancel/deny,
timeout, OTS), не перекрывать elevated-child диалог главным окном, отдавать
child-диалог на мониторе родителя и добавить в протокол геометрию родителя.
Публичный API `win_elevate_*` и UX подтверждения не менять, кроме
добавляемого parent-owned wait-окна.

## 2. Архитектура

### 2.1 Parent-owned wait-окно (limited parent)

- Новый класс окна `Bred4ElevWaitWnd`, создаётся на UI-потоке parent в
  `win_elevate_run_modal()` до запуска worker-потока:
  - `CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_DLGMODALFRAME, ...,
    WS_POPUP | WS_CAPTION, ..., owner = g_main, ...)`;
  - заголовок `Bred4`, без `WS_SYSMENU` (нет X), без кнопок; текст
    `Waiting for administrator confirmation...`;
  - `WS_EX_TOOLWINDOW`: без taskbar/Alt-Tab; owner = main — окно всегда
    выше main;
  - размер/позиция: по центру owner-окна на его мониторе (рабочая область
    `MonitorFromWindow` + `GetMonitorInfoW`, clamp), DPI-масштаб (PerMonitorV2,
    fallback 96 DPI);
  - отрисовка: стандартные системные цвета/шрифт (`WM_PAINT`,
    `GetSysColor(COLOR_WINDOW/COLOR_WINDOWTEXT)`, `SPI_GETNONCLIENTMETRICS`
    message font) — корректно работает в HC; в тёмной теме приложения
    wait-окно системное (как UAC), допустимо для транзитного окна;
  - `WM_MOUSEACTIVATE -> MA_NOACTIVATE` (клик по wait-окну во время
    elevated-child диалога не поднимает его/родителя над child-диалогом);
  - `WM_CLOSE` / `WM_SYSCOMMAND SC_CLOSE` игнорируются, пока worker не
    завершён;
  - `ShowWindow(SW_SHOWNORMAL)` + `SetForegroundWindow(wait)` (тот же
    процесс/поток, main — владелец), wait-окно становится активным якорем
    активации;
  - `DestroyWindow(wait)` в единственной точке выхода из
    `win_elevate_run_modal` (включая ошибки запуска worker/child).
- Если создание окна не удалось — не валить сохранение: продолжить без
  wait-окна (input-gating + gated restore + flash).
- Главное окно **не** отключается через `EnableWindow(owner, FALSE)`.
  Модальность обеспечивается input-gating (2.2) и parent-owned wait-окном.

### 2.2 Input-gating на время elevated-modal

- В модальном цикле `win_elevate_run_modal` (`MsgWaitForMultipleObjectsEx` +
  `PeekMessage`/`DispatchMessage`) отбрасывать пользовательский ввод,
  не передавая его в `DispatchMessage`:
  - клавиатура: `WM_KEYFIRST..WM_KEYLAST` (включая `WM_SYSKEY*`);
  - мышь: `WM_MOUSEFIRST..WM_MOUSELAST` (явный диапазон `0x0200..0x020E`),
    `WM_NCMOUSEMOVE..WM_NCXBUTTONDBLCLK` (`0x00A0..0x00AD`), hover/leave;
  - IME: `WM_IME_SETCONTEXT..WM_IME_KEYLAST`/unmapped;
  - контекстное меню/touch/pointer/gesture: `WM_CONTEXTMENU`, `WM_GESTURE`,
    `WM_GESTURENOTIFY`, `WM_TOUCH`, `WM_POINTER*` (значения с guard'ами
    Win7 SDK);
  - закрытие: `WM_CLOSE`, `WM_SYSCOMMAND` с `(wParam & 0xFFF0) == SC_CLOSE`;
  - `WM_PAINT`, `WM_TIMER`, `WM_DPICHANGED`, `WM_SETTINGCHANGE` и прочие
    не-ввод сообщения пропускать (main продолжает перерисовываться).
- Экспортировать из `win_elevate.c` флаг активного elevated-modal
  (`win_elevate_modal_active()`); в `win_main.c` в `WM_CLOSE` добавить
  ранний guard: во время elevated-modal закрытие игнорировать с логом (это
  ловит также синхронно посланные `WM_CLOSE` от taskbar/Task Manager).
  `WM_CLOSE` от taskbar/Alt+F4 через DefWindowProc→SC_CLOSE также покрыт
  guard'ом в pump и WndProc.
- На main WndProc добавить guard `WM_MOUSEACTIVATE`: во время
  elevated-modal возвращать `MA_NOACTIVATE`, чтобы клик по видимой части
  main не активировал/не поднимал его над child-диалогом (ввод всё равно
  отбрасывается в pump).
- Drag-and-drop уже отсекается `win_main_drop.c` по `g_dlg_depth > 0`.
- Курсор: `IDC_WAIT` на время modal, восстановление прежнего курсора в
  единственной точке выхода.

### 2.3 Foreground/focus после завершения

- До показа wait-окна запомнить:
  - `prev_fg = GetForegroundWindow()`;
  - `prev_focus = GetFocus()` (это может быть не панель, а find bar/menu —
    вернуть именно его);
  - `owner_was_fg = (prev_fg == owner)`;
  - `owner_was_iconic = IsIconic(owner)`;
  - `child_pid` из worker (заполняется до ожидания; читается после join
    потока).
- После `job.done` и `DestroyWindow(wait)`:
  - `fg = GetForegroundWindow()`;
  - если `fg == owner` — ничего;
  - если wait-окно было foreground при destroy, либо `fg == NULL`, либо `fg`
    принадлежит `child_pid` — вызвать `SetForegroundWindow(owner)` (тот же
    процесс; при необходимости заранее child делает
    `AllowSetForegroundWindow(parent_pid)` в `TDN_BUTTON_CLICKED`, оставляем);
  - если `fg` — другое приложение (пользователь ушёл во время ожидания):
    **не** перехватывать focus; при `owner_was_fg` — `FlashWindowEx(owner,
    FLASHW_TRAY | FLASHW_TIMERNOFG)`; не делать `SW_RESTORE`, если owner
    стал iconic во время ожидания (`!owner_was_iconic && IsIconic(owner)`);
  - `AttachThreadInput` из primary-пути убрать (unsupported, риск зависания
    на чужом потоке); `SwitchToThisWindow` не использовать; fallback —
    flash + пользовательский клик.
- Focus:
  - в `win_main_save.c` захватить `prev_focus` до elevated modal;
  - `g_dlg_depth` держать поднятым (`win_modal_enter`) через
    `win_elevate_run_modal`, обработку `er`, commit/`win_session_save_committed`/
    `doc_ui_refresh` и восстановление focus; затем `win_modal_leave`;
  - на **всех** исходах (OK, CANCELLED_UAC/CHILD, CHANGED, WRITE_FAILED,
    VERIFY_FAILED, LAUNCH_FAILED) после обновления состояния вызвать
    `SetFocus(prev_focus)` если окно ещё существует и является child of
    `g_main`, иначе `SetFocus(g_active_pane)`;
  - для `WIN_ELEVATE_CHANGED` перед focus: `win_session_note_disk_notice` +
    `doc_ui_refresh` (как сейчас), затем focus; на не-success путях после
    `win_modal_leave` — существующее поведение/один явный
    `activate_disk_check` не добавлять (проверить, что тост остаётся без
    автоконфликта);
  - рефакторинг `write_and_commit_meta`: один выход из elevated-ветки/флага,
    чтобы `win_modal_leave` не потерялся при early return.

### 2.4 Протокол v3 и DPI/multi-monitor

- `win_elevate.h`:
  - `WIN_ELEVATE_PROTOCOL_VERSION 3u`;
  - `WIN_ELEVATE_REQ_FIXED 132u` (v2 116 + 4 × int32);
  - `WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED 1u`,
    `WIN_ELEVATE_REQ_FLAG_PARENT_RECT 2u`;
  - в `WinElevateRequestHeader` добавить
    `int32_t parent_left, parent_top, parent_right, parent_bottom`.
- `win_elevate.c`:
  - явный little-endian codec v3 (magic/version/size), `_Static_assert`;
    decode отвергает v2/другой размер; response version/public magic — 3,
    размер `WIN_ELEVATE_RES_FIXED` (144) не меняется;
  - parent заполняет rect из `GetWindowRect(owner)`; если `owner` iconic
    или rect невалиден/вне монитора — флаг не ставится (fallback primary);
  - child после decode сохраняет rect; в `confirm_cb` `TDN_CREATED`:
    `SetForegroundWindow(hwnd); BringWindowToTop(hwnd);` затем
    `position_confirm_dialog(hwnd, parent_rect_valid, rect)`:
    `MonitorFromRect(..., MONITOR_DEFAULTTONEAREST)` (fallback
    `MonitorFromPoint(0,0,...)`), `GetMonitorInfoW` work area, размер окна
    `GetWindowRect`, центр в рабочей области, clamp в границы work area,
    `SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER |
    SWP_NOACTIVATE)`;
  - если после `SetForegroundWindow/BringWindowToTop` foreground != hwnd —
    `FlashWindowEx(hwnd, FLASHW_TRAY | FLASHW_TIMERNOFLASH)` (как fallback
    для UAC/OTS);
  - `ShellExecuteExW`: `fMask |= SEE_MASK_NOASYNC`;
  - child открывает handle родителя (`OpenProcess`) и сверяет
    `parent_creation_time` сразу после decode request (до чтения payload),
    держит handle до конца; liveness проверки как сейчас.
- DPI: manifest уже `PerMonitorV2`; проверить, что TaskDialog на целевом
  мониторе после `SetWindowPos` получает корректный DPI/размер; при
  необходимости обработать `WM_DPICHANGED`/повторный position в child.

### 2.5 Файлы

- `src/platform/win32/win_elevate.h` — v3, поля/флаги, API
  `win_elevate_modal_active`.
- `src/platform/win32/win_elevate.c` — codec v3, wait-окно/класс/paint/
  position, input filter, modal pump, foreground/focus restore, child
  positioning/flash, parent handle early, SEE_MASK_NOASYNC.
- `src/platform/win32/win_main.c` — `WM_CLOSE` guard, `WM_MOUSEACTIVATE`
  guard на elevated-modal.
- `src/platform/win32/win_main_save.c` — захват focus, удержание
  `g_dlg_depth` до commit, restore focus на всех исходах, рефакторинг
  выходов.
- `tests/test_elevate_win32.c` — codec v3 (roundtrip/tamper/version
  mismatch), size asserts, pure helper для blocked-input классификатора,
  при возможности pure rect-clamp.
- `tools/accept_vm/guest/driver.ps1` — S9 расширить: фоновое окно за Bred4,
  проверка wait-окна (класс/owner/visible), клик по main во время child-
  диалога не перекрывает/не ломает его, после Continue — foreground==main,
  focus==edit pane, wait-окно уничтожено; проверить отсутствие регрессии
  Cancel/CHANGED/read-only/parent-kill.
- `docs/notes/vm_save_elevation_2026-12-21.md`, `tools/accept_vm/README.md`,
  `memo/facts-windows.md`, `memo/log-windows.md` — обновить после прогонов.

## 3. Тестирование

- Unit: `test_elevate_win32` (v3 codec, размеры/версии, classifier,
  rect-clamp при наличии); `test_cli_win32` без изменений.
- `build.bat Debug`, `test.bat fast` / `gate.bat` (Debug `/WX`, 83+ тестов,
  perf, fs_policy, hermetic).
- VM `S9` (auto-approve, `DebugStatic`): все существующие 32 шага + новые
  проверки foreground/focus/wait-window/клика по main; фоновое окно
  `Bred4BgWindow` обязательно.
- Ручные host-проверки (чек-лист):
  - UAC Cancel / deny: после Cancel Bred4 активен, ввод идёт в Bred4 без
    клика; `saved elevated cancelled`; файл не изменён.
  - UAC Yes + child Cancel/Enter/Continue, default Cancel; после Continue
    ввод в Bred4, ZCode нормально активируется кликом; `saved elevated ok`.
  - OTS (standard-пользователь + admin credentials) — проверить
    активацию/фокус и `AllowSetForegroundWindow`/`OpenProcess`.
  - Minimize во время wait-окна; timeout/уход в другое приложение (если
    проверяемо); не должно быть кражи фокуса/разворачивания.
  - DPI 150% и multi-monitor (если доступен второй монитор): child-диалог
    на мониторе Bred4, не обрезан, читаем.
  - Тёмная тема/HC: wait-окно и child-диалог читаемы.
- Артефакты VM: `C:\HyperV\WinRT\projects\bred4win32\results\<clone>\<tag>\`.

## 4. Вне рамок

- Кнопка Cancel в wait-окне (отмена UAC/child из parent-процесса) — не в
  этом этапе (нужен отменяемый worker/pipe abort).
- Early «confirmed/dismissed» сообщение в pipe (не нужно при parent-owned
  wait-окне; протокол v3 только геометрия/DPI).
- Cross-process `hwndParent` elevated-диалога (аудиты: нежизнеспособно).
- Смена UX подтверждения/формулировок child-диалога.
