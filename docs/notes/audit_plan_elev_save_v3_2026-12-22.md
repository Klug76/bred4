# Аудит плана: elevated save — input-gating, parent-owned wait-окно, протокол v3

Аудит `docs/notes/plan_elev_save_v3_2026-12-22.md` (2026-12-22).
Вердикт: **changes-required** — направление верное (убрать disable main,
parent-owned якорь активации, focus на всех путях, v3 для DPI), но в
текущем виде есть P1-дыры в активации/перекрытии elevated-child диалога и
непроверенные UAC-пути; их надо закрыть до реализации.

## P1 — требуют решения/правки плана

**P1-1. Modeless parent-owned wait-окно + input-gating не защищает
elevated-child диалог от перекрытия главным окном.**
`WM_MOUSEACTIVATE -> MA_NOACTIVATE` и отбрасывание ввода в pump не
останавливают активацию main через taskbar/Alt-Tab/шелл: main может быть
поднят над unowned child-диалогом (другой процесс, не owned), а owned
wait-окно остаётся выше только main, не выше child. Клик по taskbar-кнопке
Bred4 или Alt-Tab на Bred4 во время child-диалога может скрыть
подтверждение (UX/security-регрессия). Варианты:
- (a) стандартный **modal** parent-owned wait-диалог (TaskDialogIndirect с
  `hwndParent=main` или custom modal dialog): dialog manager сам делает
  owner disabled, но активное окно — wait-диалог в нашем процессе, поэтому
  первопричина (disabled foreground без same-process якоря) не возникает;
  input-gating становится избыточным/вторичным. Это не ручной
  `EnableWindow(owner, FALSE)`, но формально owner отключается менеджером
  диалога — нужно подтвердить, что это не противоречит решению «без
  EnableWindow(FALSE)».
- (b) `HWND_TOPMOST` на wait-окно или child-диалог (ранее отклонено из-за
  поведения при Alt-Tab; можно временно только на child);
- (c) дополнительная логика возврата foreground на wait/child при
  `WM_ACTIVATE` main + guard taskbar/Alt-Tab — хрупко и может осциллировать.
План должен выбрать вариант и явно описать, что защищает child-диалог от
перекрытия; в текущем виде пункт 2.1/2.2 этого не гарантирует.

**P1-2. Не доказан возврат foreground после реального secure-desktop UAC
(Cancel/deny/OTS).**
VM S9 использует `ConsentPromptBehaviorAdmin=0` (auto-approve), поэтому не
проверяет: возвращается ли foreground к parent-owned wait-окну после
закрытия UAC secure desktop (Cancel/deny) и после over-the-shoulder
child-диалога (другой токен/пользователь). Особенно слаб UAC Cancel: child
не запускается, `AllowSetForegroundWindow(parent_pid)` не вызывается;
`SetForegroundWindow(owner)` из parent может быть отклонён foreground lock,
а `AttachThreadInput` из плана удалён. Нужно:
- явно запланировать host-тесты UAC Cancel/deny и OTS с ZCode за Bred4;
- предусмотреть fallback при отказе `SetForegroundWindow`: `FlashWindowEx`
  (уже есть) +, возможно, вернуть gated `AttachThreadInput` только когда
  foreground == wait/наш процесс/NULL (не к чужому приложению) или
  `SwitchToThisWindow` как последний шанс; не считать auto-approve
  доказательством;
- проверить, что wait-окно действительно стало foreground сразу после show
  (`GetForegroundWindow()==wait`); если нет — зафиксировать fallback.

**P1-3. Не определён сценарий «пользователь ушёл в другое приложение во
время ожидания» + timeout/minimize.**
Plan говорит «gated restore + flash», но:
- wait-окно остаётся owned-окном main; timeout auto-cancel происходит через
  10 минут; если пользователь Alt-Tab в ZCode, wait-окно и main в фоне;
  после закрытия wait-окна `DestroyWindow` не должен активировать owner
  поверх ZCode; нужно проверить это на host/тесте (или скрывать/не
  активировать owner при `fg != owner/wait`);
- если main минимизирован во время ожидания (taskbar minimize), owned
  wait-окно скрывается вместе с owner; после завершения нельзя делать
  `SW_RESTORE`/`SetFocus` вопреки желанию пользователя; `SetFocus` на
  iconic/inactive окно может быть бесполезен — описать точное поведение и
  проверить;
- timeout 10 минут тяжело тестировать; стоит хотя бы вынести решение
  restore/flash в pure helper и покрыть unit-тестами, а сам timeout
  проверить с тестовым укорочением (если допустимо) или пометить manual.

**P1-4. `WM_CLOSE`/`WM_SYSCOMMAND` и synchronous sent messages.**
План блокирует `WM_CLOSE`/`SC_CLOSE` в pump и добавляет guard в
`win_main.c`, но не перечисляет:
- `WM_SYSCOMMAND` с `SC_CLOSE` приходит и напрямую в WndProc (DefWindowProc
  только потом шлёт WM_CLOSE); guard только на WM_CLOSE может не покрыть
  прямой `SendMessage(WM_SYSCOMMAND, SC_CLOSE)`;
- taskbar/Task Manager `PostMessage(WM_CLOSE)` — покрыт pump/WndProc;
- `WM_COMMAND`/меню/ускорители: при отбрасывании клавиатуры/мыши не
  возникают, но `TranslateAccelerator` в modal pump не вызывается — ок;
  `WM_DROPFILES` уже отсекается `g_dlg_depth`; стоит явно проверить
  `WM_COPYDATA`/shell-команды и accessibility-`WM_COMMAND`, если они
  возможны;
- wait-окно: `WM_CLOSE`/`SC_CLOSE` игнорировать в его proc; `WM_MOUSEACTIVATE`
  возвращать `MA_NOACTIVATE` (но не мешать первому показу/активации).

**P1-5. `g_dlg_depth` и focus при early-return.**
В `write_and_commit_meta` много early-return в elevated-ветке
(cancelled/changed/verify_failed/revision). Если удерживать `win_modal_enter`
до commit/focus, легко получить утечку `g_dlg_depth` или пропуск
`win_modal_leave` на одном из путей. Нужен один выход (helper/флаги) и
тесты/проверка всех исходов; иначе `activate_disk_check` останется
заблокированным навсегда/наоборот сработает до commit.

## P2 — важные уточнения

**P2-1. Захват/восстановление focus.**
`GetFocus()` до modal может вернуть `NULL` (нет фокуса) или окно find bar;
нужно: `prev_focus` валидировать (`IsWindow`, child of owner, не
wait-окно), fallback `g_active_pane`; не вызывать `SetFocus` на
minimized/inactive owner (или вызывать, но проверять, что это не активирует
и не меняет foreground); на `WIN_ELEVATE_CHANGED` порядок
`win_session_note_disk_notice` -> `doc_ui_refresh` -> focus; на остальных
не-success путях — focus после обработки статуса и до `win_modal_leave`.
Проверить, что `WM_SETFOCUS`/очередной `WM_ACTIVATE` не запускает
`activate_disk_check` раньше времени.

**P2-2. Input filter — полнота и границы.**
Явно зафиксировать точные диапазоны для Win7/Win11 SDK: `WM_MOUSELAST`
варьируется (`0x0209`/`0x020D`), `WM_MOUSEHWHEEL=0x020E`,
`WM_NCMOUSEMOVE..WM_NCXBUTTONDBLCLK` (0xA0..0xAD), `WM_NCMOUSEHOVER/LEAVE`
(0x2A0/0x2A2), IME (`WM_IME_SETCONTEXT..WM_IME_KEYLAST`), `WM_GESTURE`,
`WM_TOUCH`, `WM_POINTER*` (Win8+, guard по SDK/`#ifdef`).
`WM_CONTEXTMENU`/`WM_PARENTNOTIFY`? Решить, какие non-input сообщения
пропускать; paint/timer/dpi/settingschange — пропускать.
Убедиться, что `PeekMessage`-фильтр не отбрасывает `WM_QUIT`/внутренние
синхронные сообщения, и что курсор `IDC_WAIT` не остаётся на других окнах.

**P2-3. Wait-окно: тема, доступность, создание.**
Custom-paint текст не читается Narrator/UIA; в тёмной теме приложения
системное окно будет светлым (как UAC — допустимо для транзитного, но
зафиксировать). Если это приемлемо — ок; иначе использовать `STATIC`
ребёнка или стандартный TaskDialog. Проверить создание/регистрацию класса
при отказе (fallback без wait-окна), DPI-масштаб, центрирование на
мониторе owner, clamp в work area, отсутствие taskbar/Alt-Tab
(`WS_EX_TOOLWINDOW`) и owner(GWL_HWNDPARENT) в S9.

**P2-4. Протокол v3/DPI.**
- `GetWindowRect(owner)` при minimized/offscreen даёт координаты вне
  экрана (-32000); план уже говорит «флаг не ставить», но нужно явно
  проверять `!IsIconic(owner)` и валидность rect/пересечения с монитором;
  `MonitorFromRect` для мусорного rect может вернуть ближайший монитор —
  fallback primary.
- TaskDialog создаётся на primary-мониторе и в `TDN_CREATED` переносится
  на монитор родителя; `PerMonitorV2` manifest есть, но comctl32 TaskDialog
  не обязан пересчитывать DPI при `SetWindowPos` после создания. Нужен
  ручной тест 150%/multi-monitor; если диалог остаётся в DPI primary,
  предусмотреть `TD`-позиционирование до показа (недоступно в
  `TASKDIALOGCONFIG`) или обработать `WM_DPICHANGED` в callback/принять
  известное ограничение.
- v3 request: `_Static_assert(132)`, обновить `WinElevateRequestHeader`
  поля/флаги, encode/decode, тесты roundtrip/tamper/version-mismatch,
  `test_cli_win32`/`test_elevate_win32`; response magic/version 3 и
  `WIN_ELEVATE_RES_FIXED` (144) — проверить, что старый child/response
  отвергается, а `win_elevate_proto_exit_code` не меняется.
- `parent_left..bottom` — UI-hint, не security-граница; child обязан
  clamp'ить, parent rect не использовать для path/ACL.

**P2-5. Ранний OpenProcess родителя в child.**
Перенести `OpenProcess`/`process_creation_time` сразу после decode (до
payload/identity checks) — меньше окно PID-reuse; но проверить:
`parent_pid == 0` (сейчас допустим), ошибки `OpenProcess` (`ERROR_ACCESS_DENIED`
в OTS/другом токене), закрытие handle на всех ранних выходах, что
`pipe_alive`/liveness таймер использует тот же handle, и что сообщение
`WIN_ELEVATE_PROTO_CANCELLED` не изменилось. `AllowSetForegroundWindow`
оставить только после `parent_proc`/`parent_pid` валидации.

**P2-6. `SEE_MASK_NOASYNC` и worker.**
Добавить флаг и проверить, что `ShellExecuteExW` на worker-потоке всё ещё
возвращает `hProcess`, `ERROR_CANCELLED` (1223) при UAC Cancel и
`GetProcessId(hProcess)` для PID-проверки pipe; `CoInitializeEx` уже есть.

## P3 — мелкие/после этапа

- Кнопка Cancel в wait-окне: plan сознательно исключает; это значит, что
  при зависшем child/UAC пользователь может отменить только через
  UAC/child-диалог (wait-окно не закрывается). Записать как известное
  ограничение/backlog; если добавлять — нужен отменяемый worker/pipe abort.
- Wait-окно может мелькнуть на 1 кадр при auto-approve/быстром cancel;
  проверить, что нет визуального мусора (ShowWindow только после
  успешного старта worker? — решить).
- `AttachThreadInput` убран из primary: fallback только flash; проверить
  Cancel/OTS на host; если restore часто не срабатывает — вернуть gated
  attach только для «нашего» foreground (wait/NULL), не для чужого окна.
- После реализации обновить `docs/notes/vm_save_elevation...`,
  `tools/accept_vm/README.md`, `memo/facts-windows.md`, `memo/log-windows.md`;
  добавить host-протокол проверки UAC Cancel/OTS/DPI в отчёт.

## Что исправить в плане до кода

1. Выбрать и описать защиту child-диалога от перекрытия (modal wait-диалог
   через dialog manager / topmost / activation guard) — сейчас P1-1 не
   закрыт.
2. Явно включить host-тесты UAC Cancel/deny и OTS как обязательный гейт,
   предусмотреть fallback `FlashWindowEx`/gated attach на отказ
   `SetForegroundWindow` (P1-2).
3. Описать поведение wait-окна при уходе в другое приложение/minimize и
   единый выход с `win_modal_leave` (P1-3/P1-5).
4. Уточнить фильтр сообщений и guard'ы `WM_SYSCOMMAND`/`WM_MOUSEACTIVATE`
   (P1-4/P2-2).
5. Проверить DPI-позиционирование в `TDN_CREATED` на multi-monitor и
   зафиксировать fallback (P2-4).
