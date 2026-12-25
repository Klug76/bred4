# VM UI-приёмка bred4 (Hyper-V + WinAppDriver)

Одноразовый клон golden-образа, деплой `bred4.exe`, GUI-smoke, артефакты на хост, удаление
клона. Метод и лаборатория — скилл `vm-ui-test` (`C:\Users\admin\.zcode\skills\vm-ui-test`).

## Сценарии

`-Scenarios` — список через запятую (по умолчанию `S1,S5`):

- **S1**: старт `bred4.exe` с файлом, окно `Bred4MainWnd`, скриншот; структура всех меню
  (`GetMenu`/`GetMenuItemInfoW`): File/Edit/Search/View/Tools/Help, пункты Print..., Replace...,
  Show Line Numbers, About Bred4, отсутствие NULL-попапов; открытие каждого меню (SC_KEYMENU) +
  скриншот (WAD меню не адресует).
- **S2**: Replace All. Виджет `Bred4FindWnd` открывается WM_COMMAND (Ctrl+H эквивалент), паттерн и
  замена — `WM_SETTEXT` с проверкой; кнопка Replace All — реальный клик мышью. При 20 совпадениях
  появляется app-modal TaskDialog (`#32770`, заголовок `Bred4`); проверяются disabled виджета и
  отсутствие второго диалога при повторной команде. Cancel → файл не изменён; Replace → ровно 20
  замен (проверка сохранением и чтением байт); Ctrl+Z возвращает исходник.
- **S3**: окно печати GDI (`BRED4_PRINT_BACKEND=gdi`): 5 циклов открыть/закрыть, превью и счётчик
  страниц, флажок Syntax colors (реальный клик, пишет prefs); рост HANDLE/GDI ≤ 4. Если в VM есть
  принтер — CLI `--print --out` и проверка непустого PDF (реальный GDI-джоб); нет принтера — skip.
- **S4**: View → Line Numbers переключается, `%LOCALAPPDATA%\Bred4\settings.ini` содержит
  `show_line_numbers` и print-ключи; после рестарта галочка на месте.
- **S5**: штатное закрытие WM_CLOSE, `flo exit: 0` в `bred4_dbg.log` (`BRED4_LOG_FILE` → `$AppDir\bred4_dbg.log`), отсутствие `LEAK`.
- **S6**: живая смена системной темы light → dark → light; toolbar (`ToolbarWindow32`)
  остаётся видимым, HWND/размер/число кнопок не меняются; скриншоты before/after.
- **S7**: dirty-документ + read-only `BRED4_RECOVERY_DIR`; `WM_QUERYENDSESSION`
  возвращает 0 и пишет `endsession: blocked`; после Save повторный query — 1;
  штатное закрытие, `flo exit: 0`.
- **S8**: эмодзи вписываются в слот. Открыть `assets\render\emoji_slot.txt`
  (`😂😂❤️❤️`), скриншот, в логе `render: target=d3d`, `font slot 3: 'Segoe UI
  Emoji'` и `color: run A -> B px (scale S)`; затем `assets\render\foo3.txt`
  (VS16-сердце, флаги, ZWJ-семейство, keycap) — скриншот. Правый край эмодзи не
  срезан клипом слота. Затем `[settings] renderer=d2d` (монохромная цель,
  HwndRT/Win7-подобная) и `🫠` U+1FAE0: у `Segoe UI Symbol` advance обычных
  эмодзи 1.0 em (16.0 px) меньше слота 17.33, но этого глифа в Symbol нет,
  фолбэк несёт 1.37 em — `s8-emoji-mono` показывает его вписанным
  (`draw_mono_fitted`), в логе `render: target=d2d`, `font slot 3: 'Segoe UI
  Symbol'` и строка `color: run ... (scale ...)`; settings удаляются после.
- **S9**: elevated save end-to-end. Ограниченный (`RunLevel Limited`)
  `bred4.exe` открывает `C:\Program Files\Bred4ElevTest\target.txt`;
  `ConsentPromptBehaviorAdmin` временно `0` (auto-approve, восстанавливается в
  `finally` до исходного `1|5|3|1`). Проверяются: первый диалог доступа с
  кнопками `Save with administrator rights`/`Save As...`/`Cancel` (default
  Cancel), видимость и содержимое elevated-child TaskDialog (полный путь,
  размер, `replacing existing file`, default Cancel), parent-owned modal
  wait-диалог (owner=main, текст, кнопка Cancel видима, блокировка
  WM_CLOSE/IDOK/SC_CLOSE), Cancel из wait-модала (фаза A2: wait и child
  закрываются, файл и dirty не меняются, фокус возвращается, seen не
  ставится), `HWND_TOPMOST` child и клик по main во время child-диалога,
  Cancel без
  записи и без seen-флага, Continue с записью и `saved elevated ok … (tier 1)`,
  возврат foreground главному окну и фокуса edit-панели после
  Continue/Cancel/CHANGED (с фоновым WinForms-окном за Bred4), пропуск первого
  диалога после успеха, read-only → Save As offer, изменение файла при
  открытом child-диалоге → `changed` + тост без автоконфликта, kill parent →
  child cancels без записи, `flo exit: 0` без `LEAK`. Реальный secure-desktop
  UAC (Cancel/OTS/standard deny), DPI/HC/bidi остаются ручным чек-листом
  `docs/notes/manual_save_elevation_checklist_2026-12-19.md`.

Первый прогон — L0 (пробы лабы) + S1/S5. Второй — S1–S8 (S6 — тема/toolbar,
S7 — end-session, S8 — эмодзи) на той же VM после зелёного smoke. S9
запускается отдельно: `-Mode smoke -Scenarios S9`.

- **S10**: периодический recovery. Изолированный `BRED4_RECOVERY_DIR`;
  набор в редакторе -> через 3-4 с появляется `rec-*.brd`; `Stop-Process
  -Force` -> перезапуск с тем же файлом -> startup restore (в заголовке
  `(recovered)`, тост со временем снимка), Save очищает маркер, текст на
  диске содержит введённое. Затем undo-to-clean -> контейнер удалён, kill
  -> перезапуск без маркера; Don't Save без ожидания дебаунса -> контейнера
  нет; второй экземпляр без аргументов не захватывает живой контейнер
  (в логе `skipped live container`), а владелец продолжает обновлять снимок.
  Запускается только один: `-Mode smoke -Scenarios S10`.

- **S11**: word delete. Харнесс пишет `s11\worddel.txt` (`\t\t\t\t\t$r=2` +
  CRLF) и `s11\wordback.txt` (`foo;  ` + CRLF), поднимает отдельный
  экземпляр `bred4.exe` на каждый файл (главный `doc.txt` не трогается),
  проверяет `SetForegroundWindow` + фокус edit-панели (`GetFocusOf`) и
  шлёт реальные клавиши через `keybd_event`: Home + Ctrl+Del + Ctrl+S ->
  в файле `$r=2`; End + Ctrl+Backspace + Ctrl+S -> в файле `foo;`.
  Проверяются байты на диске, скриншоты и штатное закрытие каждого
  экземпляра; пропущенный Ctrl+S оставляет документ dirty, и шаг `close`
  падает на диалоге сохранения — это ожидаемый сигнал. Пример:
  `-Mode smoke -Scenarios S11`.

- **S12**: подсветка всех совпадений поиска. В главном окне открывается
  `Bred4FindWnd` (WM_COMMAND 404), паттерн `alpha` и Next — WM_COMMAND 108;
  счётчик должен показать `N of 20`. Скриншот и подсчёт пикселей заливки по
  ROI панели: светлая тема — teal `#D6F5F0` (>200 px), тёмная (живая смена
  системы) — `#4A421F` и ноль teal, после возврата света teal снова есть;
  после закрытия виджета — ноль teal/amber (оверлей снят). Дополнительно
  проверяется, что текст в поле поиска виден на каждом этапе (контраст к
  доминирующему фону поля > 10 px и `GetWindowText` = `alpha`) — это
  регресс-сторож для перерисовки combo-edit при живой смене темы. Пиксельный
  счёт идёт в гостевом C#-хелпере `Bred4Pixel` (LockBits, допуск ±2).
  Пример: `-Mode smoke -Scenarios S1,S2,S12,S5` (S12 после S2 — в документе
  снова 20 `alpha`).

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
- Запуск `bred4.exe` в VM разрешён пользователем 2026-12-12 (L0 + smoke и второй прогон S1–S5).

## Запуск (elevated)

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_vm\run-acceptance.ps1
```

Параметры: `-Mode all|l0|smoke` (по умолчанию `all`), `-Scenarios S1,S5` (набор GUI-сценариев),
`-Project bred4win32`, `-Config DebugStatic`, `-SkillDir <путь к vm-ui-test>`, `-MemoryGB 4`.

Артефакты: `C:\HyperV\WinRT\projects\<Project>\results\<clone>\` (`result.json`, `screens\`,
`bred4_dbg.log`, `host_<tag>.txt`). Клон удаляется в `finally`, если не задан `-KeepClone`.

## Границы

- Скрипты гостя — ASCII-only (PowerShell 5.1 читает BOM-less файл как ANSI).
- Гонка «воркер печати пережил окно» стрессом не гарантируется; её закрывают unit-тест хелпера и
  code review, VM даёт интеграционный smoke.
- WAD-клики по кастомному виджету поиска — будущий S2; в smoke используется нативный fallback
  (`WM_COMMAND`/`SC_KEYMENU`), как согласовано.
