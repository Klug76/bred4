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
