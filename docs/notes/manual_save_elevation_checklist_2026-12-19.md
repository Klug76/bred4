# Ручной чек-лист: elevated save / pipe (пункт 3) — 2026-12-19

Автоматизированная функциональная VM-приёмка `S9` (UAC auto-approve,
TaskDialog, Cancel/Continue, read-only, changed, kill parent) пройдена
21.12 — см. `docs/notes/vm_save_elevation_2026-12-21.md`. Пункты ниже
остаются ручными: реальный secure desktop UAC, OTS/credentials, DPI/HC/bidi.

Ручная host-приёмка v3 (22.12): UAC Yes+Continue/Cancel без flash и с
возвратом ввода в Bred4; taskbar/Alt-Tab/Win+D при child — topmost;
OTS под стандартным `bred4std` (admin credentials) — PASS; тёмная тема и
High Contrast `Night sky` — читаемо; Save As нового файла в Program Files
блокируется shell-диалогом (ограничение, `creating new file` только
unit-тест). Pending/not available на хосте: minimize/timeout, DPI 150%/
multi-monitor.

Выполняется вручную на **интерактивном** рабочем столе VM-клона с
**штатным UAC** (`EnableLUA=1`, `ConsentPromptBehaviorAdmin=5`,
`ConsentPromptBehaviorUser=3`, `PromptOnSecureDesktop=1`). На host не
запускать; политику UAC для этого чек-листа не менять; `PromptOnSecureDesktop`
оставить включённым. Пробник: `E:\cpp\work\elevate_probe`.

## Подготовка VM

1. Взять чистый Hyper-V клон (например, через `tools/accept_vm` или
   `vm-ui-test`), подключиться к интерактивному рабочему столу
   (VMConnect/RDP/консоль). Не оставлять другие прогоны/задачи на этом
   клоне.
2. Проверить политику UAC (должны быть значения по умолчанию):
   ```powershell
   Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' |
     Select-Object EnableLUA, ConsentPromptBehaviorAdmin, ConsentPromptBehaviorUser, PromptOnSecureDesktop
   ```
   Ожидается `1, 5, 3, 1`. Если нет — остановиться и восстановить
   дефолт перед тестом.
3. Создать локальные аккаунты:
   - `elevuser` — обычный пользователь (только `Users`, не
     `Administrators`);
   - `elevadmin` — администратор (`Administrators`) с известным паролем.
4. Войти интерактивно как **`elevuser`** (пароль standard-пользователя).
5. Скопировать `elevate_probe.exe` и (если уже собраны для S0.2)
   скрипты в `C:\elevate\`; дать `elevuser` чтение/запуск этого каталога и
   свой рабочий каталог `C:\elevate\work` (запись). Создать
   `C:\elevate\payload.bin` и `C:\elevate\work\sample.txt` (например,
   `Set-Content C:\elevate\work\sample.txt 'old'`). Удалить старые
   `C:\elevate\*_m*.log` и `child_*`, чтобы не путать прогоны.

## M1. UAC Cancel / Continue / over-the-shoulder (уже есть в пробнике)

В PowerShell/CMD под `elevuser`:
```powershell
C:\elevate\elevate_probe.exe uac-test --child-log C:\elevate\child_m1.log --exit 7 --log C:\elevate\uac_m1.log
```

- **M1a. Cancel в UAC:** нажать `No`/`Cancel` (или закрыть UAC). Ожидать
  в `uac_m1.log`: `shell_ok=0`, `shell_err=1223`
  (`ERROR_CANCELLED`), `child_m1.log` отсутствует; target не создан.
- **M1b. Over-the-shoulder:** повторить; в UAC ввести credentials
  `elevadmin`. Ожидать: `shell_ok=1`, `hprocess` не NULL, `child_pid=N`,
  `pid_match=1`, `exit_code=7`, `child_m1.log` существует; в
  `child_m1.log`: `elevated=1`, `admin_group=1`, пользователь
  `elevadmin` (не `elevuser`). Зафиксировать, совпали ли `pid` в логе
  child и `hprocess`.
- **M1c (опционально, same-user admin):** если есть возможность войти
  админом в его filtered-сессии (Admin Approval Mode), запустить тот же
  `uac-test`, нажать `Yes`; проверить `elevated=1`, `pid_match=1`,
  `exit_code=7`.

## M2. TaskDialog elevated-child: видимость, фокус, Cancel/Continue

Под `elevuser`:
```powershell
C:\elevate\elevate_probe.exe shell-run --exe C:\elevate\elevate_probe.exe --args "confirm --target C:\elevate\work\sample.txt --size 1048 --log C:\elevate\confirm_m2.log" --wait --log C:\elevate\shellrun_m2.log
```

- На UAC нажать `Yes`/ввести `elevadmin` (OTS); дождаться TaskDialog
  elevated-child.
- Проверить глазами и зафиксировать: диалог на переднем плане поверх
  всех окон, читается **полный** путь (не сокращённый), есть размер
  `1048 bytes`, кнопки `Continue`/`Cancel`, default = Cancel (Enter
  должен отменять); после закрытия фокус возвращается в исходное окно.
  В `confirm_m2.log` записать `hr`, `button`, `fg_before`/`fg_after`.
- Нажать `Cancel` → лог содержит `button=IDCANCEL`; повторить и нажать
  `Continue` → `button=100`.
- Повторить визуальную проверку при **150% DPI** и **High Contrast**;
  создать файл с bidi/управляющими символами (например, имя с U+202E:
  `C:\elevate\work\a‮txt.exe`) и убедиться, что отображение пути
  экранировано/не маскирует расширение; если доступен Narrator —
  проверить чтение полного пути.

## M3. Полный pipe-сценарий (после сборки S0.2 `pipe-parent --confirm`)

Точные имена флагов сверить с отчётом S0.2; ориентировочно под
`elevuser`:
```powershell
C:\elevate\elevate_probe.exe pipe-parent --confirm --target C:\elevate\work\pipe_target.txt --payload C:\elevate\payload.bin --child-log C:\elevate\pipe_child_m3.log --log C:\elevate\pipe_m3.log
```

- UAC `Cancel` → parent `shell_err=1223`, child log отсутствует, target
  не создан.
- UAC `elevadmin` (OTS) → child TaskDialog с полным final path/размером/
  `replacing`/`creating`; `Cancel` → child `status=cancelled`, exit 12,
  target не изменён; повторить → `Continue` → target побайтово равен
  payload, `status=ok`, exit 0, parent Tier-проверка успешна, временных
  файлов транспорта нет.
- Изменить target другим процессом, пока открыт TaskDialog → child
  должен вернуть `changed` и не перезаписать target.
- Убить parent во время открытого TaskDialog (из другого окна
  `tasklist`/Task Manager, по PID) → child должен завершиться
  `cancelled` без записи target (проверить `pipe_child_m3.log`).
- Read-only target → `write_failed`/ошибка 5, target не изменён.
- При наличии DPI/high-contrast повторить проверку диалога; для OTS
  проверить `pid_match=1` в `pipe_m3.log`.

## M4. Опасные/необязательные проверки (только если удобно)

- Logoff/переключение пользователя/RDP-дисконнект во время открытого
  диалога/ожидания: зафиксировать, что target не пишется, процессы не
  остаются висеть. Не делать на рабочей VM.
- Запуск при `TokenElevation=0` `pipe-child` вручную (не обязательно,
  есть в TP4).

## Что собрать и как завершить

- Сохранить `uac_m1.log`, `child_m1.log`, `shellrun_m2.log`,
  `confirm_m2.log`, `pipe_m3.log`, `pipe_child_m3.log` (и скриншоты, если
  делали) в хостовый каталог рядом с отчётом/результатами приёмки.
- Заполнить таблицу: сценарий → PASS/FAIL → фактические поля логов/
  наблюдения; всё непроверенное явно `pending`.
- Очистить: удалить `C:\elevate` и test-процессы `elevate_probe`; если
  поднимали отдельный клон — удалить клон по правилам VM-стенда; если
  использовали общий клон — удалить локальных пользователей `elevuser`/
  `elevadmin` и проверить, что политика снова `1|5|3|1`.
- Не выдавать M1–M3 за автоматические тесты: это ручная приёмка
  secure desktop и визуального диалога.
