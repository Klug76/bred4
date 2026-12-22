# VM-приёмка elevated save (S9) — 2026-12-21

## Стенд и метод

- Hyper-V клон `bred4win32-20261219-153927-01` (Windows 11 Pro 24H2,
  headless, `ciadmin`, session 1), сборка `DebugStatic` от 21.12.
- Сценарий `S9` добавлен в `tools/accept_vm/guest/driver.ps1`; запуск:
  `powershell -File tools/accept_vm/run-acceptance.ps1 -Mode smoke -Scenarios S9`.
- Гость: политика UAC до/после — `1|5|3|1` (`EnableLUA=1`,
  `ConsentPromptBehaviorAdmin=5`, `ConsentPromptBehaviorUser=3`,
  `PromptOnSecureDesktop=1`). На время автоматического прогона
  выставлялось `ConsentPromptBehaviorAdmin=0` (UAC auto-approve, как в
  probe), затем восстановлено; `s9-policy-restored` PASS.
- Ограниченный `bred4.exe` запускался scheduled task `RunLevel Limited` и
  открывал `C:\Program Files\Bred4ElevTest\target.txt` (наследуемые ACL:
  чтение разрешено, запись обычному токену запрещена). Драйвер работал с
  `RunLevel Highest`, клики — реальной мышью, скриншоты — изнутри гостя.
- Всего 29/29 шагов PASS; после добавления проверок foreground/focus и
  фонового окна — 32/32 PASS (`20261221-170508`). Артефакты:
  `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261221-151915\`
  (первый прогон) и `...\20261221-170508\` (с фоновым окном и проверкой
  `s9-foreground`/`s9-focus`).

## Что проверено (S9)

| Проверка | Результат |
|---|---|
| Первый Save в Program Files: TaskDialog «Cannot save file / … access is denied», кнопки `Save with administrator rights`, `Save As...`, `Cancel`; default — `Cancel` (фокус на Cancel) | PASS |
| UAC auto-approve, elevated-child TaskDialog видим: полный путь, `Size: 12 bytes`, `Action: replacing existing file`, инструкция; default — `Cancel` (фокус) | PASS |
| Cancel в child: child завершён, target не изменён, dirty сохранён, главное окно снова enabled; seen-флаг не выставлен (повторный Save снова показывает первый диалог) | PASS |
| Continue: запись выполнена, `saved elevated ok: … (tier 1)`, dirty снят, `Abase line\r\n` (12 байт), временных файлов в каталоге нет | PASS |
| Второй Save после успеха: первый диалог пропущен (seen), сразу child-подтверждение; файл обновлён (`ABbase line\r\n`, 13 байт), dirty снят | PASS |
| Read-only target: диалог «The file is read-only. Save under a different name?» с `Save As...`/`Cancel`; Cancel — файл не изменён, dirty сохранён, child не запускался; в логе `read-only target` | PASS |
| Target изменён другим процессом при открытом child-диалоге → Continue: child вернул `changed`, внешнее содержимое сохранено, dirty остался, тост «The file changed on disk and was not saved. Press Ctrl+S again to resolve.» видим (`Bred4ToastWnd`), автоматического конфликт-диалога нет | PASS |
| Штатное закрытие (dirty → «Don't Save»): `flo exit: 0`, `LEAK` отсутствует; в логе два `saved elevated ok` (tier 1), `read-only target`, `elevated changed on disk` | PASS |
| Kill parent во время открытого child-диалога: child завершился `cancelled`, target не изменён, child-процесс не остался | PASS |
| Политика UAC после прогона | `1|5|3|1` PASS |
| Фоновое окно за Bred4 (эмуляция другого приложения): после Continue foreground возвращается главному окну Bred4 (`s9-foreground`), фокус — edit-панели (`s9-focus`) | PASS |

Отдельный smoke `-Scenarios S1,S5` на той же сборке/клоне — 8/8 PASS
(`20261221-152243`).

## Найденные и исправленные дефекты

1. **Elevated-child TaskDialog был невидим.** `launch_elevated_child()`
   запускал child через `ShellExecuteExW(runas)` с `si.nShow = SW_HIDE`;
   окно `#32770` создавалось (`visible=False`), процесс child жил, но
   пользователь диалога не видел. Исправлено: `si.nShow = SW_SHOWNORMAL`
   (у child нет своего главного окна, только TaskDialog).
2. **После успешной записи показывался ложный «changed on disk» вместо
   commit.** `SetFocus(g_active_pane)` вызывался сразу после
   `win_elevate_run_modal` до обработки результата и
   `win_session_save_committed`; активация главного окна запускала
   `activate_disk_check`, который видел новый файл на диске против старой
   меты и открывал модальный диалог «Reload and discard your unsaved
   changes?», оставляя документ dirty. Исправлено: фокус возвращается
   только после commit и `doc_ui_refresh()` (флаг `elevate_ok`).
3. **После результата `changed` автоматически открывался конфликт-диалог**
   (из-за того же `activate_disk_check` при активации), хотя по решению
   Q23 нужен только тост и dirty. Исправлено: ветка `WIN_ELEVATE_CHANGED`
   логирует событие, помечает текущее состояние диска через
   `win_session_note_disk_notice()` + `doc_ui_refresh()` (статусбар
   «changed on disk»), показывает тост; следующий Ctrl+S открывает
   обычный диалог разрешения конфликта.
4. **После Continue ввод уходил в фоновое окно (обнаружено на host).**
   `win_elevate_run_modal()` отключает главное окно через
   `EnableWindow(owner, FALSE)`; Windows активирует следующее окно в
   z-order (на host — ZCode за Bred4), и после закрытия elevated-child
   диалога foreground остаётся у него. Edit-панель получает фокус
   (`SetFocus`, каретка мигает), но клавиатурный ввод идёт в фоновое окно.
   Воспроизведено в VM с фоновым WinForms-окном: `s9-focus` PASS,
   `s9-foreground` FAIL. Исправлено: child в `TDN_BUTTON_CLICKED` вызывает
   `AllowSetForegroundWindow(parent_pid)`; parent после `EnableWindow(owner,
   TRUE)` вызывает `restore_owner_foreground()` (`SetForegroundWindow` +
   fallback `AttachThreadInput`). VM S9 — 32/32 PASS (`s9-foreground`
   PASS, `s9-focus` PASS); повторная ручная проверка на host подтвердила
   возврат фокуса в Bred4 после Continue. Подробное описание механизма и
   вопросы для аудита — `docs/notes/elevated_save_focus_handoff_2026-12-21.md`.

Добавлены логи исходов elevated-save: `elevated cancelled`,
`elevated changed on disk`, `elevated failed: status … winerr …`.

## Реализация v3 (22.12): modal wait-диалог, topmost child, протокол v3

По итогам аудитов (`docs/notes/audit22.12.26/1-3`, см.
`docs/notes/plan_elev_save_v3_2026-12-22.md`) механизм переработан:

- Вместо `EnableWindow(owner, FALSE)` + ручного pump — стандартный modal
  parent-owned wait-диалог (`DialogBoxIndirectParam`, в памяти
  `DLGTEMPLATE` + `STATIC` id 1001 «Waiting for administrator
  confirmation...», без кнопок/WS_SYSMENU). Worker стартует после показа
  диалога (`WM_APP+1`), `ShellExecuteExW.hwnd = wait hwnd`, `WM_TIMER`
  закрывает диалог по `job.done`; `WM_CLOSE`/`IDOK`/`IDCANCEL`/`SC_CLOSE`
  пользователем игнорируются. Owner отключает dialog manager; wait-диалог —
  active same-process якорь. Fallback отказа создания — fail closed
  («Cannot start the elevated save.»).
- Elevated-child TaskDialog получает `HWND_TOPMOST` и позиционируется по
  центру work area монитора родителя (rect передан в протоколе v3);
  foreground проверяется/флашится (`FlashWindowEx`), child делает
  `AllowSetForegroundWindow(parent_pid)`.
- Протокол v3: `WIN_ELEVATE_PROTOCOL_VERSION=3`, `REQ_FIXED=140`
  (+`int32 parent_left/top/right/bottom`, флаг `PARENT_RECT`,
  `uint64 wait_hwnd`), response version=3, codec отвергает
  v2/неизвестные флаги. Child валидирует `wait_hwnd` (`IsWindow` +
  PID родителя) и в `TDN_BUTTON_CLICKED`, пока child-диалог foreground,
  вызывает `SetForegroundWindow(wait_hwnd)`, чтобы wait-диалог получил
  foreground до закрытия child.
- Focus: `GetFocus()` до modal, `g_dlg_depth` держится через обработку
  результата/commit/`doc_ui_refresh`, focus восстанавливается на всех
  исходах (OK/cancelled/changed/failed); CHANGED-уведомление ставится до
  focus. Gated restore foreground: не форсировать после minimize/ухода в
  другое окно; для `WIN_ELEVATE_CANCELLED_UAC` при `owner_was_fg` —
  `force_owner_foreground` (`SetForegroundWindow` + gated
  `AttachThreadInput` fallback; UAC cancel — путь без child). Добавлены
  диагностические INFO-строки `elevate: wait shown/wait done/modal closed/
  restore …`.
- Child раньше открывает `OpenProcess(parent_pid)` (до чтения payload),
  сверяет creation time, закрывает handle на всех ранних выходах;
  `SEE_MASK_NOASYNC`.

VM S9 (фоновое окно `Bred4BgWindow` + проверки wait-диалога/owner/текста/
блокировки закрытия, `HWND_TOPMOST` child, клика по main во время child-
диалога, foreground/focus после Continue/Cancel/CHANGED) — **38/38 PASS**,
artifact
`C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261222-172021\`.
Найден и исправлен в ходе VM-прогона дефект раскладки wait-диалога:
`SetWindowPos` в `WM_INITDIALOG` перекрывался менеджером диалога (окно
оказывалось вверху слева); раскладка/центрирование перенесены в
`WM_APP+1` после показа. Host-прогон v3 выявил ещё два момента:
(1) после обычного Continue Windows активировал другое приложение (Total
Commander) вместо wait-диалога, и gated restore делал flash; исправлено
передачей `wait_hwnd` и `SetForegroundWindow(wait_hwnd)` из child в
`TDN_BUTTON_CLICKED`; (2) UAC Cancel (child=0) тоже давал flash — для
`WIN_ELEVATE_CANCELLED_UAC` добавлен `force_owner_foreground`
(`restore setfg=1`, без flash). Host-лог подтверждает: Continue —
`wait done was=1` → `modal closed fg=owner` → `restore skip`; Cancel —
`restore setfg=1 fg=owner cancelled_uac=1`; ввод идёт в Bred4 в обоих
случаях. Дополнительно на host проверены: OTS под `KLUG\bred4std`
(стандартный пользователь, UAC просит credentials admin; лог standard-
пользователя: `wait shown fg=wait`, `wait done was=1`, `modal closed
fg=owner child=10424`, `restore skip`, `saved elevated ok (tier 1)`, файл
18 байт, без flash); тёмная тема и High Contrast (`Night sky`) — wait- и
child-диалоги читаемы, путь не обрезан (скриншот dark child-диалога).
Найдено ограничение: Save As в защищённый каталог для нового файла
shell-диалог блокирует сам («You don't have permission to save in this
location») до входа в elevated-save; `creating new file` остаётся
unit-tested (`win_file_write_verified`), не UI-достижим. Unit
`test_elevate_win32` 8/8; `gate.bat` Debug — 83/83 + perf 6/6. Остаётся
pending/not available на этом хосте: minimize/timeout и DPI 150%/
multi-monitor (хост 1920x1200 @96 DPI, один монитор).

## Гейт

- `gate.bat` Debug: 83/83 + perf 6/6, skip нет, `/WX` чисто.
- `build.bat DebugStatic` — чисто.

## Осталось ручным (не покрыто S9)

- Реальный интерактивный secure desktop UAC: Cancel (`ERROR_CANCELLED`
  1223), over-the-shoulder credentials, standard-user auto-deny — см.
  `manual_save_elevation_checklist_2026-12-19.md` M1–M3.
- Визуальная проверка TaskDialog при 150% DPI, High Contrast,
  bidi/управляющих символах, Narrator.
- Ветки `Save As...` из первого диалога и read-only/unreadable предложения
  Save As; создание нового файла (`creating new file`) через elevated-save.
