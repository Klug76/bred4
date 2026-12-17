# План: Win7 SP1 стенд приёмки и живая приёмка печати (Win7 VM ×2)

Дата: 2026-12-17; обновлён 2026-12-18 после ретеста golden. Статус: golden
готов и проверен, реализация стенда не начата.
Входы: `docs/notes/handoff_print_win7_gdi_plan_2026-12-04.md` §8 (чек-лист),
`docs/notes/plan_print_win7_gdi_2026-12-04.md` §6, `docs/PLAN.md` (открытые
приёмки), `C:\HyperV\Win7\base\win7-sp1-x64\golden.meta.json`,
`C:\HyperV\Win7\results\accept-20261218-retest\report.md`.

## 0. Что готово

**Golden `golden-win7-sp1-x64`** (Gen1, 2 vCPU, 4 ГБ, 60 ГБ, Off, readonly
13 560 184 832 Б) — Win7 Ultimate SP1 x64, `ciadmin`/`C1-Testing-VM`;
`C:\testlab\{apps,results}`. **Ретест 18.12 PASS** (клон `accept-w7-20261218-01`,
холодный старт + перезагрузка), улики
`C:\HyperV\Win7\results\accept-20261218-retest\` (и первый прогон
`accept-20261217\`):
- автовход: `AutoAdminLogon=1/ForceAutoLogon=1/DefaultPassword`,
  `console ciadmin 1 Active`, `explorer` в session 1, `LogonUI` нет — после
  холодного старта и после reboot (блокер 17.12 починен maintenance-правкой
  Winlogon 00:24, golden перезаморожен, meta обновлена);
- сеть/изоляция: один legacy NIC `Win7Lab` `192.168.88.2/24`, без GW/DNS/
  default route, внешний TCP/DNS недоступны, DVD/floppy пусты;
- службы/задачи: WinRM и Spooler Running/Automatic; WU/Search/Defender/
  wscsvc/WerSvc Stopped/Disabled; задач Mozilla/Firefox/WMF_/FF_/W7_ нет;
- интерактивная session 1: 1024×768, DPI 96, DWM disabled (Basic),
  Consolas и Courier New видны GDI; Windows OEM_SLP активирована (водяного
  знака/попапов нет); `%LOCALAPPDATA%\Bred4` и хвостов app нет; окна только
  Start/Program Manager; `desktop_idle.png` не чёрный;
- принтеры: `Microsoft XPS Document Writer` — **Default=True** (проверено из
  session 1; WMI из WinRM/session 0 показывает Default=False — проверять
  только интерактивно), драйвер XPS Writer, **порт `XPSPort:`** (не
  `PORTPROMPT:`); рядом штатный Fax (Default=False);
- печать smoke: `build\ReleaseStatic\bred4.exe` 0.2.1 (6 636 544 Б) —
  `--print … --out test.xps` → exit 0, `test.xps` 49 187 Б, PK-заголовок,
  спул пуст; **XPS Viewer** (`xpsrchvw.exe`) открыл `test.xps` (окно
  `test.xps - XPS Viewer`, стр. 1/1, скриншот);
- диск/спул: C: свободно 45.6 ГБ, `spool\PRINTERS` пуст; PnP ошибок 0.

**Принятые WARN golden:** TZ гость Russian Standard Time (UTC+3) vs хост
Russia Time Zone 3 (UTC+4) — UTC синхронен, локальные метки расходятся на 1 ч;
порт `XPSPort:` вместо `PORTPROMPT:` (печать `--out` работает); тема Basic
(Aero msstyles при выключенном DWM). Firefox 115.21.0esr остаётся установлен
без автозапуска/задач (инертен).

**Грабли:** `build\bred4.exe` (Debug, dynamic CRT) на Win7 падает
0xC0000135 — для Win7 только `build\ReleaseStatic\bred4.exe` (там же
`bred4_dbg.log` рядом с exe).

**Хост:** `vEthernet (Win7Lab)` = `192.168.88.1/24`; `TrustedHosts` уже
`192.168.88.2`; служба `WinRM` — **Stopped/Manual**, текущий шелл не
elevated → нужен один elevated запуск `Start-Service WinRM` (+ желательно
`StartupType Automatic`, чтобы пережить ребут хоста).

**Проверенные паттерны** (временные скрипты `%TEMP%\win7-setup\40–61`, в
репозиторий не входят — вынести в `tools/accept_win7`):
- клон: `New-VHD -Differencing -ParentPath golden.vhdx`; `New-VM -Generation 1
  -MemoryStartupBytes 4GB -VHDPath <diff>`; `Set-VM -ProcessorCount 2
  -AutomaticCheckpointsEnabled $false -AutomaticStartAction Nothing
  -AutomaticStopAction ShutDown`; `Set-VMMemory -DynamicMemoryEnabled $false`;
  снять дефолтный `Network Adapter`, `Add-VMNetworkAdapter -Name 'Lab NIC'
  -IsLegacy $true -SwitchName Win7Lab`; state JSON (54);
- интерактивный запуск: VBS `WScript.Shell.Run("powershell.exe -NoProfile
  -ExecutionPolicy Bypass -File ""<script>""", 0, True)`; `schtasks /create
  /TN <name> /TR "wscript.exe C:\testlab\run_probe.vbs" /SC ONCE /ST 23:59
  /RU ciadmin /RP ... /IT /RL HIGHEST /F` + `/run`; опрос маркера по WinRM
  каждые 3 с; удаление задачи/VBS; вывод — в маркер-файл (57);
- upload — chunked base64 через `Invoke-Command`/сессию (64–256 КБ; 08/26);
- download — `New-PSSession`, чтение файла чанками 128 КБ (base64) с
  файловым потоком, append на хосте, сверка размера (60);
- cleanup — штатное `shutdown /s /t 0`, `Remove-VM -Force` + diff-диск,
  пометка state removed (61).

## 1. Цель и объём

Закрыть открытую живую приёмку **«Win7 VM ×2»** (`ReleaseStatic`, GDI-бэкенд
печати) по чек-листу §8 handoff от 04.12:
XPS Document Writer — стр. 1 открывается в XPS Viewer (в т.ч. emoji-файл →
квадратики), A4/Letter, landscape, color/mono, диапазон, copies; отмена внутри
длинной страницы; текст с `e + U+0301` и `⚠ + U+FE0F` — без тофу и без
потерянных диакритиков; печать со снятым «Black and white» на моно-принтере;
1000 страниц — время/память/спул без роста; `flo exit: 0`; лог содержит
принтер, dpi, геометрию, фактический шрифт, `emoji_boxes`, страницы, итог.

Вне объёма: физические принтеры (тестер), Win11 live GDI `--out` и ручная
печать/отмена (Win11), mac/tty `lp`, 32-битная Win7, новая функциональность
печати.

**«×2»** — принимается как два полных прогона чек-листа на свежих клонах:
A — бэкенд auto (на Win7 выбирается GDI), B — `BRED4_PRINT_BACKEND=gdi`
принудительно. Если автор имел в виду две разные Win7-VM (или 32-бит), нужен
второй golden; стенд параметризуется `-GoldenPath`.

## 2. Архитектура стенда

### 2.1 Канал хост↔гость

- WinRM HTTP `:5985`, `-Authentication Negotiate`, `ciadmin`
  (`192.168.88.1` → `192.168.88.2`, свитч `Win7Lab` internal, интернета в
  госте нет). `TrustedHosts` уже настроен.
- Один elevated шаг на хосте (`prep_host.ps1`): `Start-Service WinRM`
  (+ `StartupType Automatic`; альтернатива — Manual и поднимать elevated
  перед прогоном).
- Доставка/выгрузка — chunked base64 (паттерны 08/26 и 60), sha256 на обеих
  сторонах.

### 2.2 Клон VM

- Differencing VHDX от `golden.vhdx` → `C:\HyperV\Win7\projects\bred4print\
  runs\<runid>\disk.vhdx`; Gen1, 2 vCPU, 4 ГБ, legacy `Lab NIC` на `Win7Lab`
  (паттерн 54); checkpoints off; golden Off + readonly — guard в preflight.
- Один клон за раз (статический IP `.2`) — per-project lock
  `C:\HyperV\Win7\projects\bred4print\accept.lock` (PID/TTL, паттерн
  `tools/accept_vm/vm-lock.ps1`); state `vm-state.json`.
- Boot → poll TCP 5985 (до 4 мин) → готовность: `qwinsta` = `console
  ciadmin 1 Active`, `explorer` в session 1, `C:\testlab\results`.
- Cleanup: `shutdown /s /t 0` → wait Off → `Remove-VM -Force` + diff-диск +
  state; артефакты остаются в `...\results\<runid>\`; golden не трогать
  (сверка readonly/размера/mtime).

### 2.3 Интерактивный запуск (session 0 → session 1)

WinRM = session 0 (нет рабочего стола). UI-драйвер запускается задачей с `/IT`
(паттерн 57: VBS со скрытым `Run`, `/RL HIGHEST`, маркер-файл, опрос).
Перед запуском — дождаться session 1 (`qwinsta`), т.к. после ребута/холодного
старта автовход занимает время. Завершение: `result.json` + маркер; хост
поллит до таймаута (10–15 мин), по таймауту тянет частичные логи/скриншот и
убирает задачу в `finally`.

### 2.4 Ввод, окна, скриншоты

- `ui.ps1` (guest): C# `Add-Type` P/Invoke — `SetCursorPos` + `mouse_event`
  (drag — относительные `MOUSEEVENTF_MOVE`), `keybd_event`,
  `AttachThreadInput` + `SetForegroundWindow`, `EnumWindows`/
  `EnumChildWindows`, `GetWindowText/GetWindowRect/ClientToScreen`,
  `WM_COMMAND`/`WM_SYSCOMMAND`/`SC_KEYMENU`, `BM_CLICK`/`BM_GETCHECK`,
  `WM_SETTEXT`/`WM_GETTEXT`, `GetGuiResources(GDI/USER)`,
  `GetProcessMemoryInfo`.
- Скриншоты: `CopyFromScreen` (экран/rect окна) → PNG в
  `C:\testlab\results\<runid>\`; PNG на каждый шаг диалога.
- Ожидания — опрос окна/текста/файла с таймаутом; без слепых `Sleep`.
- Без WAD/UIA: Win7 их не поддерживает; диалоги — стандартные `#32770`,
  контролы ищутся по `GetDlgCtrlID`/тексту (образ en-US).

### 2.5 Принтер, XPS, Viewer

- Принтер по умолчанию — `Microsoft XPS Document Writer`, порт `XPSPort:`
  (не `PORTPROMPT:`). Дефолты драйвера (A4/Letter, portrait/landscape,
  copies, dmColor) меняются guest-хелпером `printer.ps1` (`OpenPrinter` +
  `DocumentPropertiesW` + `SetPrinter`), исходные значения сохраняются и
  восстанавливаются в `finally`. Проверку `Default` делать из session 1
  (WinRM-WMI врёт).
- CLI: `bred4.exe --print <file> --printer "Microsoft XPS Document Writer"
  --out C:\testlab\results\<runid>\<name>.xps [--pages A-B]
  [--syntax-colors|--no-syntax-colors] [--page-numbers|--no-page-numbers]
  [--margin-x-mm N --margin-y-mm N]` — `lpszOutput` на Win7 подтверждён
  smoke-тестом (49 КБ, exit 0).
- GUI: Ctrl+P → окно печати (`IDD_PRINT`) → [Print…] → `PrintDlgExW`
  (`#32770`, принтер по умолчанию, `nMaxPage` = M, диапазон, Cancel) → Print.
  **Поведение `XPSPort:` без `--out` проверить в этапе 0**: если всплывает
  `Save Print Output As` — автоматизировать ввод пути + Save; если пишет
  молча — найти файл/порт; fallback — локальный file-порт XPS Writer.
- Разбор `.xps` — host-side `xps_inspect.py` (OPC zip): число страниц
  FixedDocument, размеры FixedPage (A4 793.7×1122.5, Letter 816×1056,
  landscape swapped), Glyphs/UnicodeString (наличие `⚠`, отсутствие VS16 и
  non-BMP для emoji), цвет/серый, шрифты.
- XPS Viewer `xpsrchvw.exe` подтверждён: `xpsrchvw.exe <file>` → окно
  `<file> - XPS Viewer` → скриншот стр. 1 → закрыть.

## 3. Состав (новое в репозитории)

`tools/accept_win7/`:
- `README.md` — стенд, требования, команды, ограничения, где артефакты.
- `prep_host.ps1` — elevated, идемпотентно: WinRM service (+Auto),
  TrustedHosts, проверка Win7Lab.
- `run-acceptance.ps1` — оркестратор (`-Stage smoke|cli|gui|all -Run A|B
  -Keep -GoldenPath ... -OutDir ...`): preflight → clone → boot/wait → push →
  interactive run → pull → разбор/ассерты → отчёт → cleanup.
- `vm-lock.ps1` (порт `tools/accept_vm/vm-lock.ps1`), `vm-clone.ps1`
  (clone/boot/wait/stop/remove/state; паттерн 54/61), `xfer.ps1`
  (push/pull chunked + sha256; паттерны 08/26 и 60), `invoke-guest.ps1`
  (WinRM-run + interactive task runner; паттерн 57).
- `xps_inspect.py` — OPC-разбор .xps, JSON-сводка.
- `gen_fixtures.py` — детерминированные фикстуры: `plain3.txt` (3 стр.),
  `syntax.c`, `emoji.txt`, `diacritics.txt` (`e`+U+0301, `⚠`+U+FE0F),
  `long1000.txt` (подбор объёма по `rows_per_page` из лога/XPS).
- `guest/` (деплой в `C:\testlab\apps`): `run_hidden.vbs`, `ui.ps1`,
  `driver.ps1`, `cli_matrix.ps1`, `printer.ps1`.

Результаты — `C:\HyperV\Win7\projects\bred4print\results\<runid>\` (вне git):
`*.xps`, `*.png`, `bred4_dbg.log`, `run.log`, `result.json`, `xps/*.json`.
В git — стенд и итоговый отчёт приёмки (`docs/notes/acceptance_win7_*.md`).

## 4. Этапы и выходные критерии

### Этап 0 — хост-преп и уточнения по golden (0.25 дня; разведка golden снята)

1. Elevated `prep_host.ps1`: `Start-Service WinRM` (+ `Automatic`), проверка
   `TrustedHosts=192.168.88.2`, `vEthernet (Win7Lab)=192.168.88.1`.
2. Клон/холодный старт (паттерн 54) → замер времени до `console ciadmin 1
   Active` + WinRM; убедиться, что после холодного старта автовход стабилен.
3. **`XPSPort:` без `--out`**: напечатать пробный документ через GUI/диалог
   или CLI без `--out` — понять, просит ли порт путь (`Save Print Output As`)
   и куда пишет; зафиксировать выбор способа для GUI-части.
4. Зафиксировать трактовку TZ (метки guest +03 / host +04; артефакты
   сверять по UTC или хранить обе метки) и подтвердить вопрос моно-принтера
   (этап 3, п. 10: `dmColor=mono` в дефолте XPS Writer в клоне).
5. Cleanup клона.

**Выход:** WinRM с хоста работает; известны тайминги автовхода и поведение
`XPSPort:`; решения по TZ/моно зафиксированы.

### Этап 1 — каркас стенда (1 день)

- Вынести проверенные паттерны 54/57/60/61 в `vm-clone.ps1`,
  `invoke-guest.ps1`, `xfer.ps1`, `vm-lock.ps1`, `run-acceptance.ps1`.
- Smoke: clone → boot → push `ReleaseStatic/bred4.exe` + `ui.ps1` →
  interactive launch с файлом → скриншот окна `Bred4MainWnd` → закрытие →
  `flo exit: 0` в `bred4_dbg.log` → pull → cleanup; `-Keep` для отладки.

**Выход:** одна команда проходит smoke и убирает клон; golden нетронут.

### Этап 2 — логи и мелкие доработки (0.5 дня)

- Сверить лог с чек-листом. Есть: `print: gdi: session of M pages, cell
  WxH, area AxB`, `margins … dpi … hw … insets … text area`, `default
  printer …`, `direct … ok=…`, ошибки/диапазон. Нет: фактический шрифт
  (`GetTextFaceW`), счётчик `emoji_boxes`, явный итог задания
  (`ok/canceled/failed`, отпечатано страниц) — добавить:
  - лог фактического шрифта сессии/задания;
  - счётчик non-BMP-кластеров, заменённых на `□` (`emoji_boxes`) из
    `win_gdi_sanitize`/canvas;
  - итог задания (страницы, статус).
- Юнит-тесты на счётчик/санитайз; `build.bat Debug`, `test.bat fast`,
  `gate.bat`.
- `build.bat ReleaseStatic` (текущий 0.2.1 уже прошёл smoke на Win7;
  пересобрать от HEAD), sha256; `dumpbin /imports` — Win7-safe.

**Выход:** лог покрывает пункты чек-листа; Win-гейт зелёный; ReleaseStatic
собран.

### Этап 3 — CLI-матрица XPS (1–2 дня)

CLI-кейсы через интерактивную задачу, `--out`; `xps_inspect.py` + лог:
1. `plain3.txt`, A4/portrait → exit 0, 3 стр., размер A4, footer `N / 3`.
2. Letter (дефолт драйвера) → размер Letter.
3. landscape → swapped, cols/rows из лога.
4. `--pages 2-3` → 2 стр., абсолютные футеры `2 / 3`, `3 / 3`.
5. copies=2 (дефолт драйвера) → зафиксировать фактическое поведение writer
   (дубли страниц/пары); если драйвер не дублирует — записать и решить, как
   закрывается пункт «copies».
6. color/mono: `--syntax-colors`/`--no-syntax-colors` на `syntax.c`;
   `--page-numbers`/`--no-page-numbers`.
7. margins: `--margin-x-mm/--margin-y-mm` 0 vs 20/15 → сдвиг текста в .xps +
   строки лога.
8. `emoji.txt`: лог `emoji_boxes`, в .xps non-BMP=0, `□` U+25A1; XPS Viewer
   скриншот стр. 1 с квадратиками.
9. `diacritics.txt`: `e`+U+0301 и `⚠`+U+FE0F — XPS Viewer скриншот (диакритик
   и `⚠` на месте, без тофу); в .xps `⚠` есть, VS16 нет.
10. mono-принтер: дефолт `dmColor=monochrome` XPS Writer в клоне, печать с
    выключенным «Black and white» в приложении → серый/чёрный вывод, лог
    `dmColor`/mono; трактовка подтверждается в этапе 0.

**Выход:** матрица зелёная; JSON по каждому .xps; PNG XPS Viewer.

### Этап 4 — GUI-сценарий (1–2 дня)

1. Запуск `bred4.exe <file>` (env для Run B), ожидание `Bred4MainWnd`,
   foreground, скриншот.
2. Ctrl+P (SendInput) → окно печати: превью, «N / M», флажки, кнопки;
   навигация `<<`/`>>`, PgUp/PgDn; скриншоты.
3. Флажки «Black and white» / «Page numbers» — реальный клик, обновление
   превью/счётчика, после закрытия `settings.ini`
   (`[print] print_monochrome/print_page_numbers`).
4. [Print…] → `PrintDlgExW`: принтер по умолчанию XPS Writer (`Default=True`
   из session 1), `nMaxPage`; Cancel → возврат; range (2-4) → Print → вывод
   (по поведению `XPSPort:` из этапа 0) → задание идёт, окно «Printing page
   n of m», успех закрывает окно; .xps валиден, диапазон соблюдён.
5. Cancel: длинный документ → после старта задания [Cancel] → отмена (лог
   `canceled`, файл не считается успехом), окно остаётся, процесс жив;
   повторная печать после отмены успешна.
6. Правка при открытом окне печати не меняет снапшот (опционально).
7. 1000 страниц (`long1000.txt`, путь GUI/CLI фиксируется в отчёте): время,
   стр/с, WS/Private, HandleCount, GDI/USER, спул; выборка каждые 250–500 мс;
   критерий — завершение, 1000 стр. в .xps, без монотонного роста, спул
   дренируется; цифры в отчёт.
8. Закрытие, `flo exit: 0`, сверка `bred4_dbg.log` (принтер, dpi, геометрия,
   фактический шрифт, `emoji_boxes`, страницы, итог, cancel).

**Выход:** GUI-чек-лист пройден, скриншоты и логи собраны.

### Этап 5 — прогон ×2, отчёт, гигиена (0.5 дня)

- Run A (auto → GDI) и Run B (`BRED4_PRINT_BACKEND=gdi`) — свежие клоны,
  полный чек-лист, оба зелёные.
- Cleanup (если не `-Keep`); golden Off/readonly/не изменён; процессов/VM/
  дисков/задач не осталось.
- Отчёт `docs/notes/acceptance_win7_*_2026-12-18.md`: таблица чек-листа
  (пункт → прогон → доказательство), цифры 1000 стр., WARN golden (TZ,
  XPSPort, Basic), остатки; `memo/log-windows.md`, статус `docs/PLAN.md`,
  коммит+push.

## 5. Чек-лист → проверка → доказательство

| Пункт | Как проверяем | Доказательство |
|---|---|---|
| стр. 1 открывается в XPS Viewer (в т.ч. emoji → квадратики) | `xpsrchvw.exe <xps>` в session 1, скриншот | PNG viewer, лог `emoji_boxes`, xps JSON (non-BMP 0) |
| A4 / Letter | дефолт DEVMODE + печать | xps JSON: page size |
| landscape | дефолт DEVMODE orientation=2 | xps JSON swapped; лог cols/rows |
| color / mono | `--syntax-colors`/флажок B&W | xps JSON, лог, PNG |
| range | `--pages` / `PrintDlgExW` | xps JSON count/футеры; скриншот диалога |
| copies | дефолт DEVMODE `dmCopies=2` | xps JSON/лог; поведение writer зафиксировать |
| отмена внутри длинной страницы | [Cancel] в окне во время job | лог `canceled`, PNG, отсутствие полного файла; повторная печать ok |
| `e`+U+0301, `⚠`+U+FE0F | `diacritics.txt`, CLI+GUI | PNG XPS Viewer; xps JSON: `⚠` есть, VS16 нет |
| «Black and white» снят на моно-принтере | `dmColor=mono` XPS Writer (вопрос 2) | xps JSON серый вывод, лог |
| 1000 страниц | `long1000.txt` | время, WS/handles/спул (сэмплы), 1000 стр. в xps |
| `flo exit: 0` | закрытие GUI | `bred4_dbg.log` |
| лог: принтер, dpi, геометрия, шрифт, `emoji_boxes`, страницы, итог | grep лога | лог + этап 2 |

## 6. Риски и открытые вопросы

1. **Смысл «×2»:** два прогона (A/B) или две разные Win7-VM/32-бит? План —
   A/B на одном golden; второй образ — отдельный вход.
2. **Моно-принтер:** в golden только XPS Writer (цветной) + Fax. Трактовка —
   `dmColor=monochrome` в дефолте XPS Writer в клоне; подтвердить до этапа 3.
3. **`XPSPort:`:** печать `--out` работает; поведение GUI без `--out`
   (диалог сохранения или молча) — выяснить в этапе 0; fallback — локальный
   file-порт.
4. **Хост WinRM:** TrustedHosts уже `.2`; служба Stopped/Manual, шелл не
   elevated — один elevated запуск (UAC); `Automatic` снимает вопрос после
   ребута хоста.
5. **TZ:** гость UTC+3 / хост UTC+4 (UTC синхронен) — в артефактах держать
   UTC/обе метки; таймауты — от `Get-Date` своего узла, `/run` для задач.
6. **Диалоги Win7:** `PrintDlgExW`/Save — стандартные `#32770`; ожидание по
   окну/тексту, реальный ввод; fallback для Save — file-порт.
7. **1000 страниц на 2 vCPU/4 ГБ:** длительность неизвестна; предзамер на
   50–100 стр., таймаут с запасом; критерий — завершение и отсутствие
   утечек, не абсолютное время.
8. **Тема/DPI:** Basic (DWM off), 1024×768 — скриншоты не эталон; ассерты по
   окнам/контролам/логу/.xps.
9. **Безопасность/гигиена:** golden read-only/Off; один клон за раз (IP .2);
   после прогона — удалить VM/диск/задачу, проверить процессы; Firefox в
   golden инертен.
10. **Грабли бинаря:** только `ReleaseStatic` (Debug падает 0xC0000135);
    `bred4_dbg.log` рядом с exe.

## 7. Оценка

Этап 0 — 0.25 дня (разведка golden снята ретестом); 1 — 1 день; 2 — 0.5 дня;
3 — 1–2 дня; 4 — 1–2 дня; 5 — 0.5 дня. Итого ~4.25–5.25 рабочих дней;
основная неопределённость — автоматизация `PrintDlgExW`/вывода `XPSPort:` и
1000-страничный замер.
