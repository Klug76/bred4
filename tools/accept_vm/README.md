# VM UI-приёмка bred4 (Hyper-V + WinAppDriver)

Одноразовый клон golden-образа, деплой `bred4.exe`, GUI-smoke, артефакты на хост, удаление
клона. Метод и лаборатория — скилл `vm-ui-test` (`C:\Users\admin\.zcode\skills\vm-ui-test`).

## Что проверяет smoke

- старт `bred4.exe` с файлом, окно `Bred4MainWnd`, скриншот;
- структура всех меню (`GetMenu`/`GetMenuItemInfoW`): File/Edit/Search/View/Tools/Help,
  пункты Print..., Replace..., Show Line Numbers, About Bred4, отсутствие NULL-попапов;
- открытие каждого меню (SC_KEYMENU) + скриншот (best-effort: WAD меню не адресует);
- попытка attach WinAppDriver-сессии (`appTopLevelWindow`) — информационно, не критерий;
- штатное закрытие WM_CLOSE, `flo exit: 0` в `bred4_dbg.log`, отсутствие `LEAK`;
- счётчики HANDLE/GDI до/после (информационно для smoke).

Первый прогон — только L0 (пробы лабы) + smoke. Replace/печать/настройки (S2–S4) — следующим
этапом харнесса.

## Параллельные запуски

- **Разные проекты** не конфликтуют: у каждого свой slug, клон, диски, state-файл и гостевые пути.
  Глобального лока, как у Windows Sandbox, нет. Ограничение — свободная RAM: при 4 ГБ на клон
  харнесс требует `MemoryGB + 2` ГБ свободных (проверка в `04` и при старте остановленной VM).
- **Один проект** сериализуется machine-wide lock-файлом
  `C:\HyperV\WinRT\projects\<project>\accept.lock` (PID + время). Второй прогон того же проекта
  падает с понятным сообщением; протухший lock (процесс умер или TTL 120 мин) перехватывается.
  `-CleanupVm` берёт тот же lock, поэтому не удалит VM под работающим прогоном.
- **Golden** общий: харнесс требует `golden.vhdx` с `IsReadOnly=$true` и golden-VM в состоянии Off;
  иначе падает до создания клона.

## Пауза / удаление VM

- В ZCode: `/pausevm` — пауза (штатное выключение, VM и диск сохраняются, следующий прогон поднимет
  ту же VM); `/stopvm` — удаление (stop + снятие регистрации + differencing-диск + state; артефакты
  на хосте остаются, следующий прогон создаст свежий клон). Обе появляются в `/` после перезапуска
  клиента.
- **Per-project:** обе ищут state текущего workspace (`temp\accept_vm\vm-<slug>.json` вверх от cwd),
  проверяют имя VM и берут lock `<slug>`; чужие VM не трогаются, при нескольких state нужен `-Project`.
- Напрямую: `powershell -File C:\Users\admin\.zcode\skills\vm-ui-test\scripts\vm_ctl.ps1
  -Action pause|remove|status` (алиасы `stop`/`cleanup`; `status` — только чтение).
- Пауза/удаление берут тот же per-project lock и отказываются работать во время прогона.

## Требования

- Windows 11 Pro/Enterprise, Hyper-V, golden `C:\HyperV\WinRT\base\win11-24h2\golden.vhdx`
  (`IsReadOnly=$true`, VM `golden-win11-24h2` Off), WinAppDriver в golden.
- Сборка `DebugStatic` (static CRT, чистая машина): `build.bat DebugStatic`.
- Запуск `bred4.exe` в VM разрешён пользователем 2026-12-12 (L0 + smoke).

## Запуск (elevated)

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_vm\run-acceptance.ps1
```

Параметры: `-Mode all|l0|smoke` (по умолчанию `all`), `-Project bred4win32`, `-Config DebugStatic`,
`-SkillDir <путь к vm-ui-test>`, `-MemoryGB 4`, `-KeepClone`.

Артефакты: `C:\HyperV\WinRT\projects\<Project>\results\<clone>\` (`result.json`, `screens\`,
`bred4_dbg.log`, `host_<tag>.txt`). Клон удаляется в `finally`, если не задан `-KeepClone`.

## Границы

- Скрипты гостя — ASCII-only (PowerShell 5.1 читает BOM-less файл как ANSI).
- Гонка «воркер печати пережил окно» стрессом не гарантируется; её закрывают unit-тест хелпера и
  code review, VM даёт интеграционный smoke.
- WAD-клики по кастомному виджету поиска — будущий S2; в smoke используется нативный fallback
  (`WM_COMMAND`/`SC_KEYMENU`), как согласовано.
