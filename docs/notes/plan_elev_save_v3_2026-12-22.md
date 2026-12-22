# План: elevated save — modal wait-диалог, topmost child, протокол v3

Статус: ред. 2 — реализовано 22.12 (см. `docs/notes/audit/audit22.12.26/1-3`,
`elevated_save_wait_dialog_summary_2026-12-22.md`). Итоговые решения:
input-gating **не используется**; используется стандартный modal
parent-owned wait-диалог через `DialogBoxIndirectParam` (dialog manager
отключает owner, но активное окно — same-process wait-диалог);
elevated-child TaskDialog — `HWND_TOPMOST`; протокол v3 с parent rect;
«Stop waiting» — backlog. Основание: обсуждение аудитов
`docs/notes/audit/audit22.12.26_1.md`, `..._2.md`, `.../audit1-3.md`.

## 1. Цель

Убрать потерю foreground/focus после elevated save (раньше: ручной
`EnableWindow(owner, FALSE)` без same-process якоря активации), не давать
главному окну/другим приложениям перекрывать elevated-child диалог,
восстанавливать focus на всех исходах, позиционировать child-диалог на
мониторе родителя и передавать геометрию в протоколе.

## 2. Архитектура (реализовано)

### 2.1 Parent-owned modal wait-диалог

- `win_elevate_run_modal()` строит в памяти `DLGTEMPLATE` + один `STATIC`
  (id 1001) с текстом `Waiting for administrator confirmation...`:
  `WS_POPUP | WS_CAPTION | WS_VISIBLE | DS_MODALFRAME`, `WS_EX_TOOLWINDOW`,
  без `WS_SYSMENU`/кнопок; заголовок `Bred4`.
- `DialogBoxIndirectParamW(..., owner=g_main, ...)` — стандартная
  модальность: dialog manager сам отключает owner (не наш
  `EnableWindow`), wait-диалог активен в том же процессе и является якорем
  активации; после его закрытия owner активируется штатно.
- `WM_INITDIALOG`: сохранить контекст, `PostMessage(WM_APP+1)`.
- `WM_APP+1` (`WAIT_DLG_START`, после показа окна): DPI-масштаб/раскладка
  (font Segoe UI 9pt по DPI owner, размер по тексту, центр в work area
  монитора owner, clamp), optional `win_dark_theme_window` hook
  (`win_elevate_set_theme_hook`, выставляется из `win_main.c`), проверка
  foreground (при необходимости `SetForegroundWindow`), **только здесь**
  стартует worker (`_beginthreadex`) с `job.wait_hwnd = wait_dlg`;
  `SetTimer(100 ms)`.
- Worker: `ShellExecuteExW(runas, SEE_MASK_NOCLOSEPROCESS |
  SEE_MASK_NOASYNC)` с `si.hwnd = job->wait_hwnd`, `SW_SHOWNORMAL`,
  absolute exe, `lpDirectory=C:\Windows\System32`.
- `job.wait_hwnd` передаётся в child в request (`wait_hwnd`); child проверяет
  `IsWindow` и `GetWindowThreadProcessId == parent_pid`. В
  `TDN_BUTTON_CLICKED`, пока child-диалог foreground, child вызывает
  `SetForegroundWindow(wait_hwnd)` (плюс `AllowSetForegroundWindow(parent_pid)`),
  чтобы wait-диалог получил foreground до закрытия child и `EndDialog`
  штатно активировал main.
- `WM_TIMER`: по `job.done` зафиксировать foreground, `EndDialog`.
- Пользовательское закрытие заблокировано: `WM_CLOSE`/`SC_CLOSE`/`IDOK`/
  `IDCANCEL` игнорируются; кнопок нет.
- Fallback при отказе создания диалога/потока: `win_elevate_run_modal`
  возвращает false, caller показывает «Cannot start the elevated save.»
  (fail closed), worker не запускается.

### 2.2 Foreground/focus после modal

- `win_elevate_run_modal()` запоминает `owner_was_fg`, `owner_was_iconic`,
  `child_pid` (заполняется worker до завершения). После `DialogBox`:
  - если `minimized_during` (owner стал iconic во время wait) —
    foreground/focus не форсировать;
  - если `fg == owner` — ничего;
  - если wait-диалог был foreground (`ctx.was_foreground`), либо `fg == NULL`,
    либо `fg` принадлежит `child_pid` — `force_owner_foreground(owner)`
    (`SetForegroundWindow`, при отказе gated `AttachThreadInput` fallback;
    при неудаче `FlashWindowEx(owner, FLASHW_TRAY | FLASHW_TIMERNOFG)`);
  - отдельно для `WIN_ELEVATE_CANCELLED_UAC` при `owner_was_fg` и не
    minimized — тот же `force_owner_foreground` (UAC cancel — единственный
    путь без child, где пользователь ждёт возврата в Bred4);
  - если foreground — другое приложение (timeout/уход пользователя): не
    перехватывать, flash при `owner_was_fg`.
- `SwitchToThisWindow` не используется; `AttachThreadInput` — только
  gated fallback внутри `force_owner_foreground` для разрешённых путей,
  не как primary. Диагностика: INFO-строки `elevate: wait shown/wait done/
  modal closed/restore …`.
- `win_main_save.c`: `prev_focus = GetFocus()` перед elevated modal;
  `win_modal_enter()` остаётся поднятым через `win_elevate_run_modal`,
  обработку результата, `win_session_save_committed`/`doc_ui_refresh` и
  восстановление focus; затем `win_modal_leave()`.
- `restore_elevation_focus(prev_focus)` на всех исходах (OK, cancelled,
  changed, failed, !ran): вернуть `prev_focus`, если это child `g_main`,
  иначе `g_active_pane`; `SetFocus` только если owner foreground и не
  iconic. Для `WIN_ELEVATE_CHANGED` — `win_session_note_disk_notice` +
  `doc_ui_refresh` до focus.
- Обработка результата вынесена в `handle_elevate_result` с одним
  контрактом; все early-return освобождают `win_modal_leave`.

### 2.3 Elevated-child TaskDialog

- `TDN_CREATED`:
  - `position_confirm_dialog(hwnd, parent_rect, has_parent_rect)`: монитор
    через `MonitorFromRect` (fallback `MonitorFromPoint(0,0)`),
    `GetMonitorInfoW.rcWork`, центр окна, clamp в work area,
    `SetWindowPos(hwnd, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE |
    SWP_NOACTIVATE)`;
  - `SetForegroundWindow(hwnd); BringWindowToTop(hwnd);`;
  - если `GetForegroundWindow() != hwnd` — `FlashWindowEx(hwnd, TRAY|
    TIMERNOFG)`.
- Child не владеет parent HWND (только rect/parent_pid); parent-owned
  owner-chain не используется.
- `OpenProcess(parent_pid)` + `process_creation_time` перенесены сразу
  после валидации target (до чтения payload), handle держится до конца и
  закрывается на всех ранних выходах.

### 2.4 Протокол v3

- `WIN_ELEVATE_PROTOCOL_VERSION 3u`, `WIN_ELEVATE_REQ_FIXED 140u`
  (v2 116 + 4×int32 + uint64 wait_hwnd), `WIN_ELEVATE_RES_FIXED 144u` без
  изменений.
- Флаги: `WIN_ELEVATE_REQ_FLAG_TARGET_EXISTED 1u`,
  `WIN_ELEVATE_REQ_FLAG_PARENT_RECT 2u`.
- `WinElevateRequestHeader`: `int32_t parent_left, parent_top,
  parent_right, parent_bottom`, `uint64_t wait_hwnd` (little-endian codec;
  decode отвергает чужую версию/размер/неизвестные флаги; response тоже
  version=3).
- Parent заполняет rect из `GetWindowRect(owner)` только если owner не
  iconic и rect валиден; иначе флаг не ставится (child fallback primary).
- `test_elevate_win32`: v3 sizes, roundtrip полей/rect, tamper
  magic/version/flags; response version mismatch.

### 2.5 Прочее

- `ShellExecuteExW`: `SEE_MASK_NOASYNC` (worker уже делает
  `CoInitializeEx(APARTMENTTHREADED|DISABLE_OLE1DDE)`).
- `win_elevate_run_modal`: без `EnableWindow(owner, FALSE)`, без input
  filter/WM_CLOSE guard (owner disabled самим modal dialog); старый
  `restore_owner_foreground`/AttachThreadInput удалён.
- «Stop waiting»/Cancel в wait-диалоге — backlog: таймауты worker
  (child confirm 10 мин, result 15 мин, process wait 30 с) ограничивают
  ожидание; wait-диалог закрывается автоматически.
- `docs/notes/vm_save_elevation_2026-12-21.md`, `tools/accept_vm/README.md`,
  `memo/facts-windows.md`, `memo/log-windows.md` обновлены.

## 3. Тестирование

- Unit `test_elevate_win32` — 8/8 (v3 codec/roundtrip/tamper, REQ_FIXED 140).
- `gate.bat` Debug — 83/83 + perf 6/6, skip нет, `/WX` чисто.
- VM S9 (`DebugStatic`, auto-approve, фоновое окно `Bred4BgWindow`) — **38/38
  PASS**: wait-диалог найден/owner=main/текст/не закрывается
  WM_CLOSE/IDOK/IDCANCEL/SC_CLOSE; child `WS_EX_TOPMOST`; клик по main не
  снимает child с топа; foreground/focus после Continue, Cancel и CHANGED;
  Cancel/CHANGED/read-only/parent-kill прежние; artifact
  `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261222-172021\`.
- Host manual (22.12): UAC Yes + Continue — окно возвращается без мигания,
  ввод в Bred4 (`restore skip`, wait foreground); UAC Cancel — `restore
  setfg=1 fg=owner cancelled_uac=1`, без мигания, ввод в Bred4; taskbar/
  Alt-Tab/Win+D при открытом child — подтверждение остаётся видимым
  (topmost); OTS под `KLUG\bred4std` — UAC credentials admin, child
  диалог/запись `saved elevated ok (tier 1)`, focus вернулся, без flash;
  тёмная тема и High Contrast (`Night sky`) — wait-/child-диалоги читаемы.
  Ограничение: Save As нового файла в защищённый каталог блокируется
  shell-диалогом до elevated-save (`creating new file` только unit-тест).
  Остаётся pending/not available на хосте: minimize/timeout и DPI 150%/
  multi-monitor (один монитор 1920x1200 @96 DPI).

## 4. Вне рамок

- Кнопка Cancel/«Stop waiting» в wait-диалоге (отменяемый worker/pipe
  abort, результат unknown) — backlog.
- Early «confirmed/dismissed» pipe message (не нужен при modal wait-диалоге).
- Cross-process `hwndParent` elevated-диалога.
