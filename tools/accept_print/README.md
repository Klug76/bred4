# Харнес ручной приёмки печати (Windows Sandbox)

Одноразовая песочница с `bred4`, тестовыми документами и меню сценариев:
приёмка идёт в отдельном рабочем столе, хост не перехватывает фокус,
логи/PDF складываются в `temp/accept-print/out`. Рецепт песочницы —
`E:/cae/AviaForm/notes/sandbox-howto.md`.

## Требования

- Windows 10/11 Pro/Enterprise, включённая «Песочница Windows»
  (`Containers-DisposableClientVM`, `vmcompute` RUNNING).
- Собранный **ReleaseStatic** (static CRT, работает на чистой машине):
  из корня репозитория `build.bat ReleaseStatic` →
  `build/ReleaseStatic/bred4.exe`. `Debug` в песочнице обычно не
  запускается (нет debug-CRT); `Release` может требовать VC-редистрибутив.
- В песочнице есть `Microsoft Print to PDF` (пункт меню **L** проверяет).

## Запуск

```bat
tools\accept_print\run-acceptance.cmd
```

Обёртка `run-acceptance.cmd` вызывает `sandbox_run.py`: он берёт общий
машинный лок `%USERPROFILE%\.wsb\wsb_lock` (одна песочница на машину,
TTL 45 мин, heartbeat), ждёт teardown чужой песочницы и только затем
запускает `run-acceptance.ps1`. Коды: 3 — лок занят, 4 — чужие процессы
не завершились. Параметр `--lock-wait SEC` — ждать лок. Харнес закрывает
свои процессы в `try/finally`; если после этого остался `vmwp` (24H2),
он печатает PID и готовую elevated-команду.

Для отладки можно запускать PS1 напрямую (без лока):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_print\run-acceptance.ps1
```

Параметры:

- `-Config ReleaseStatic|Release|Debug` — какой `bred4.exe` стейджить;
- `-MemoryMB 4096` — память песочницы (для heavy-документа можно 8192);
- `-HeavyMB 200` — размер тяжёлого документа для пункта **9**;
- `-TimeoutMin 90` — ожидание `result.txt`;
- `-PrepareOnly` — только собрать `stage/out/job.wsb`, не запускать GUI;
- `-KeepOut` — не чистить `out` прошлого прогона;
- `-Smoke` — авто-прогон без меню: bred4 запускается, Ctrl+P, детект
  окна печати, скриншоты, Esc, закрытие — WinRT и GDI; затем CLI direct
  обоих бэкендов в PDF. Артефакты и `result.txt` — автоматически
  (`out/screens`, `out/pdf`). По умолчанию запуск **скрытый** (клиент
  песочницы на приватном Win32-десктопе, фокус не отбирается), после
  `result.txt` хост закрывает песочницу сам — без модалки «Windows
  Sandbox is shutting down…».
- `-PreviewStress` — smoke с удержанием WinRT-flyout: гость пишет
  `out\print-ready.txt` и ждёт `out\finish.txt`, хост делает
  `winapp target screenshot sandbox` и `target exec` (нужен winapp,
  Windows 11 24H2+). Гость также пробует `capture_dxgi.exe`
  (`PrintWindow` по HWND flyout, затем DXGI Desktop Duplication).
  В WSB flyout не захватывается (`ACCESS_LOST`/пустой кадр), поэтому
  клики по нему остаются ручными; режим диагностический.
- `-Visible` — показать окно песочницы (отладка/наблюдение).
- `-KeepOpen` — не закрывать песочницу после `result.txt` (только для
  видимого режима; скрытая закрывается всегда).
- `-NoPrinterRedirection` — не пробрасывать принтеры хоста (по
  умолчанию `PrinterRedirection=Enable`).

Хост собирает `temp/accept-print/stage`, пишет `job.wsb` с абсолютными
путями и запускает `WindowsSandbox.exe` **видимо** (для ручной приёмки).
Окно песочницы не закрывается автоматически — закройте его сами после
проверки. `result.txt` пишет гость по клавише **F**.

## Что внутри песочницы

`C:\stage` (mapped, RW): `bred4.exe`, `docs/` (accept.md, long.txt,
minified.js, mixed-eol.txt, empty.txt), `run.ps1`, `checklist.md`,
`config.txt`, `heavy_mb.txt`.
`C:\out` (mapped, RW): `logs/`, `pdf/`, `settings/`, `recovery/`,
`run.log`, `result.txt`.

Гостевое меню:

```
1 WinRT flyout, mixed doc         6 CLI direct WinRT -> out\pdf
2 GDI window, mixed doc           7 CLI direct GDI   -> out\pdf
3 WinRT flyout, 9000 lines        8 WinRT flyout, minified mega-line
4 GDI window, 9000 lines          9 Heavy doc (F5), WinRT flyout
5 WinRT flyout, mixed EOL         L printers / K checklist / O out
C clear settings+recovery         F finish / Q quit
```

Перед сценарием выставляются `BRED4_SETTINGS_DIR=C:\out\settings`,
`BRED4_RECOVERY_DIR=C:\out\recovery`, при необходимости
`BRED4_PRINT_BACKEND=gdi`. После каждого выхода `bred4_dbg.log`
копируется в `out\logs\<сценарий>-<время>.log` и удаляется из stage,
поэтому логи сценариев не смешиваются.

## Приёмка

Чек-лист — `guest/checklist.md` (копируется в stage, открывается
пунктом **K**). Он покрывает S1/S3/S4/G1/S6/CLI/F5 из
`docs/notes/handoff_print_fixes_2026-12-08.md` §3. После прохода нажмите
**F**; хост дождётся `result.txt` и покажет артефакты.

Проверка логов: `flo exit: 0`, отсутствие `LEAK`/assert/ASan, штатные
`print: teardown`/`task completion`; `machine destroyed with an open
control` допустим только при shutdown с активной печатью.

## Правила проекта

`AGENTS.md` требует общий лок песочницы: запуск `bred4.exe` для приёмки —
только с разрешения пользователя. Для Windows GUI-приёмки (когда
песочница допустима) используйте `run-acceptance.cmd` / `sandbox_run.py`:
он берёт `%USERPROFILE%\.wsb\wsb_lock`, ждёт teardown чужой песочницы и
закрывает по PID только собственные процессы после `result.txt`. Чужие
процессы песочницы (`WindowsSandboxRemoteSession`, `vmmemWindowsSandbox`
и старые имена) не убивать; `WindowsSandboxServer.exe` — долгоживущий
broker, не маркер занятости. Подробности —
`%USERPROFILE%\.wsb\sandbox-howto.md`.

## Ограничения

- Принтеры хоста проброшены (`PrinterRedirection=Enable`): в песочнице
  видны `Microsoft Print to PDF` и другие принтеры хоста. Для приёмки
  выбирайте **Microsoft Print to PDF**, не отправляйте задания на
  физические принтеры. F15 (offline-принтер) — на хосте с реальным
  драйвером/состоянием очереди.
- Windows Sandbox допускает **один экземпляр**; хост падает fail-fast,
  если песочница уже запущена.
- Песочница одноразовая: настройки/состояние не переживают закрытие.
- Нет интерактивного канала хост→гость; обмен только через mapped
  folders (stage/out).
- Скриншоты — изнутри песочницы; хост при видимом запуске их не снимает.
- Mapped folders медленнее диска: heavy-документ создаётся уже внутри
  песочницы (пункт **9**), а не стейджится хостом.
