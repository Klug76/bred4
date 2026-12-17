# План: Win7 SP1 стенд приёмки и живая приёмка печати (Win7 VM ×2)

Дата: 2026-12-17. Статус: план, реализация не начата.
Входы: `docs/notes/handoff_print_win7_gdi_plan_2026-12-04.md` §8 (чек-лист),
`docs/notes/plan_print_win7_gdi_2026-12-04.md` §6, `docs/PLAN.md` (открытые
приёмки), `C:\HyperV\Win7\base\win7-sp1-x64\golden.meta.json`.

## 0. Что готово

**Golden `golden-win7-sp1-x64`** (Gen1, 2 vCPU, 4 GB RAM, 60 GB, Off):
Win7 Ultimate SP1 x64, `ciadmin`/`C1-Testing-VM`, автологин
(`AutoAdminLogon=1`, `ForceAutoLogon=1`), UAC и firewall выключены, WSearch /
WU / Defender / WER выключены, screensaver и sleep выключены, pagefile 2 GB;
WMF 5.1 (PS 5.1.14409.1005, .NET 4.8.03761, KB4490628/KB4474419);
integration services включены; legacy NIC в internal-свитче `Win7Lab`;
гость статически `192.168.88.2/24`; `WinRM` в госте настроен (Auto, HTTP
listener `*`, quickconfig); `C:\testlab\apps` и `C:\testlab\results` созданы.
`golden.vhdx` заморожен (readonly, 13.56 ГБ), бэкап
`C:\HyperV\Win7\backups\golden-pre-accept-wmf-20261217`.

**Хост:** `vEthernet (Win7Lab)` = `192.168.88.1/24`; `C:\HyperV\Win7\{base,
backups,iso,projects,results,tools}`. Отработаны (временными скриптами в
`%TEMP%\win7-setup`, в репозиторий не входят): WinRM `Invoke-Command` /
`New-PSSession -Authentication Negotiate` к `192.168.88.2`; chunked base64
upload (64/256 КБ) в `C:\testlab\...`; запуск в интерактивной сессии через
`schtasks /create /IT /RU ciadmin /RP ... /SC ONCE /ST 23:59` + `/run`
(проверено на Firefox); скриншот из гостя `CopyFromScreen`
(`07_screenshot.ps1`).

**Чего нет / что мешает:**
- На хосте служба `WinRM` — `Stopped` (`Manual`), `TrustedHosts` —
  `192.168.77.2` (старая подсеть). Текущий шелл не elevated.
- WinAppDriver 1.2.1 — только Win10+; PowerShell Direct — только гость
  Win10+; Copy-VMFile (Guest Service Interface) на Win7 нет. UIA/WAD в
  стенде не используются.
- Готового harness нет: скрипты 01–34 одноразовые, лежат в `%TEMP%`.
- Наличие в образе `Microsoft XPS Document Writer` и XPS Viewer
  (`xpsrchvw.exe`) не проверено — проверка в этапе 0.
- В текущем GDI-коде не видно логирования фактического шрифта и счётчика
  `emoji_boxes` (чек-лист требует их в логе) — сверить и добавить (этап 2).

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

- WinRM HTTP `:5985`, `-Authentication Negotiate`, `ciadmin` (хост
  `192.168.88.1` → гость `192.168.88.2`, свитч `Win7Lab` internal, интернета
  в госте нет).
- Один elevated шаг на хосте (`prep_host.ps1`): `Start-Service WinRM`
  (+ `StartupType Automatic`, чтобы после ребута хоста не повторять UAC),
  `TrustedHosts += 192.168.88.2`, проверка `vEthernet (Win7Lab)` = `.1`.
- Доставка файлов: chunked base64 через `Invoke-Command`/сессию
  (как `08_push_file.ps1`/`26_upload_wmf.ps1`), sha256 на обеих сторонах;
  выгрузка — обратным chunked read.

### 2.2 Клон VM

- `New-VHD -Differencing -ParentPath golden.vhdx` →
  `C:\HyperV\Win7\projects\bred4print\runs\<runid>\disk.vhdx`; `New-VM`
  Gen1, 2 vCPU, 4 ГБ (dynamic memory off), 1 legacy NIC `Win7Lab`;
  checkpoints off; VM Off у golden — guard в preflight.
- Только один клон за раз (статический IP `.2` у всех клонов) — per-project
  lock `C:\HyperV\Win7\projects\bred4print\accept.lock` (PID/TTL, паттерн
  `tools/accept_vm/vm-lock.ps1`); state `vm-state.json`.
- Boot → poll TCP 5985 (до 4 мин) → `Invoke-Command` готовности (PS 5.1,
  `explorer.exe` в session 1, `C:\testlab\results`).
- Cleanup: `shutdown /s /t 0` через WinRM → wait Off → `Remove-VM -Force` +
  удалить diff-диск и state; артефакты остаются в
  `C:\HyperV\Win7\projects\bred4print\results\<runid>\`. Golden не трогать
  (сверка readonly/mtime).

### 2.3 Интерактивный запуск (session 0 → session 1)

WinRM-сессия — session 0, там нет рабочего стола (SendInput/CopyFromScreen
не работают). UI-драйвер запускается задачей с `/IT`:
`schtasks /create /TN Win7Accept /TR "wscript.exe C:\testlab\apps\run_hidden.vbs"
/SC ONCE /ST 23:59 /RU ciadmin /RP ... /IT /F` + `/run`; VBS вызывает
`WScript.Shell.Run("powershell.exe -NoProfile -ExecutionPolicy Bypass -File
C:\testlab\apps\driver.ps1", 0, False)` — консольное окно скрыто и не пачкает
скриншоты. Перед запуском — дождаться `explorer.exe` с SessionId 1
(`qwinsta` = console Active). Завершение: `result.json` + маркер `done.flag`
в `C:\testlab\results\<runid>\`; хост поллит WinRM до таймаута (10–15 мин),
по таймауту тянет частичные логи и скриншот. Task удаляется в `finally`.

### 2.4 Ввод, окна, скриншоты

- `ui.ps1` (guest): C# `Add-Type` P/Invoke — `SetCursorPos` + `mouse_event`
  (drag — относительные `MOUSEEVENTF_MOVE`), `keybd_event`, `AttachThreadInput`
  + `SetForegroundWindow`, `EnumWindows`/`EnumChildWindows`, `GetWindowText`/
  `GetWindowRect`/`ClientToScreen`, `WM_COMMAND`/`WM_SYSCOMMAND`/`SC_KEYMENU`,
  `BM_CLICK`/`BM_GETCHECK`, `WM_SETTEXT`/`WM_GETTEXT`,
  `GetGuiResources(GDI/USER)`, `GetProcessMemoryInfo`.
- Скриншоты: `CopyFromScreen` (полный экран или rect окна) → PNG в
  `C:\testlab\results\<runid>\`. Для каждого шага диалога — отдельный PNG.
- Ожидания: только опрос состояния окна/файла/текста с таймаутом; без слепых
  `Sleep` (кроме коротких задержек между press/release).
- Без WAD/UIA: на Win7 их нет; диалоги — стандартные `#32770`, кнопки/поля
  ищутся по `GetDlgCtrlID`/тексту (образ английский).

### 2.5 Принтер и XPS

- Основной принтер — `Microsoft XPS Document Writer` (проверить в этапе 0;
  `PORTPROMPT:`). Умолчания драйвера (A4/Letter, portrait/landscape, copies,
  dmColor) меняются guest-хелпером `printer.ps1` через `OpenPrinter` +
  `DocumentPropertiesW` + `SetPrinter`; исходные значения сохраняются и
  восстанавливаются в `finally`.
- CLI-путь: `bred4.exe --print <file> --printer "Microsoft XPS Document Writer"
  --out C:\testlab\results\<runid>\<name>.xps [--pages A-B]
  [--syntax-colors|--no-syntax-colors] [--page-numbers|--no-page-numbers]
  [--margin-x-mm N --margin-y-mm N]` — проверяет `lpszOutput` (на Win7 он
  «ведёт себя по-разному» — это один из обязательных пунктов).
- GUI-путь: Ctrl+P → окно печати (`IDD_PRINT`) → [Print…] → `PrintDlgExW`
  (диалог `#32770`, принтер по умолчанию, `nMaxPage` = M, диапазон, Cancel) →
  Print → у XPS Writer всплывает `Save Print Output As` (`#32770`, Edit +
  Save) — путь вводится в Edit и Save нажимается; либо, если диалог
  нестабилен, локальный file-порт XPS-писателя (параметр стенда, fallback).
- Разбор .xps — host-side `xps_inspect.py` (OPC zip): число страниц
  `FixedDocument`, размеры `FixedPage` (A4 793.7×1122.5, Letter 816×1056,
  landscape — swapped), число/текст `Glyphs` (UnicodeString), non-BMP = 0 для
  emoji-файла, цвет vs серый, наличие шрифтов.
- XPS Viewer: `xpsrchvw.exe <file>` в интерактивной сессии → окно → скриншот
  стр. 1 (и, при необходимости, стр. 2) → закрыть (Alt+F4).

## 3. Состав (новое в репозитории)

`tools/accept_win7/`:
- `README.md` — стенд, требования, команды, ограничения, как читать артефакты.
- `prep_host.ps1` — elevated, идемпотентно: WinRM service, TrustedHosts,
  проверка Win7Lab.
- `run-acceptance.ps1` — оркестратор (`-Stage smoke|cli|gui|all -Run A|B
  -Keep -GoldenPath ... -OutDir ...`): preflight → clone → boot/wait → push →
  interactive run → pull → разбор/ассерты → отчёт → cleanup.
- `vm-lock.ps1` (порт `tools/accept_vm/vm-lock.ps1`), `vm-clone.ps1`
  (clone/boot/wait/stop/remove/state), `xfer.ps1` (push/pull chunked + sha256),
  `invoke-guest.ps1` (WinRM run + interactive task runner).
- `xps_inspect.py` — OPC-разбор .xps, JSON-сводка.
- `gen_fixtures.py` — генерирует детерминированные фикстуры: `plain3.txt`
  (3 страницы), `syntax.c` (цвета/подсветка), `emoji.txt`, `diacritics.txt`
  (`e`+U+0301, `⚠`+U+FE0F + обычный текст), `long1000.txt` (столько строк,
  чтобы вышло ~1000 страниц A4/portrait при дефолтной геометрии; подбор по
  замеру `rows_per_page` из лога/XPS).
- `guest/` (деплой в `C:\testlab\apps`): `run_hidden.vbs`, `ui.ps1`,
  `driver.ps1` (GUI-сценарий), `cli_matrix.ps1`, `printer.ps1`.

Результаты прогонов — `C:\HyperV\Win7\projects\bred4print\results\<runid>\`
(вне git): `*.xps`, `*.png`, `bred4_dbg.log`, `run.log`, `result.json`,
`xps/*.json`, `report.md`. В git — сам стенд и итоговый отчёт приёмки
(`docs/notes/acceptance_win7_*.md`) после прогонов.

## 4. Этапы и выходные критерии

### Этап 0 — разведка golden (0.5 дня)

1. `prep_host.ps1` (elevated): WinRM service + TrustedHosts `.2`; проверить
   доступность по WinRM после старта клона.
2. Клон + boot: зафиксировать время загрузки и готовности WinRM.
3. В госте: `Win32_OperatingSystem` (Win7 SP1 7601), PS 5.1, .NET, IP `.2`,
   `explorer` session 1, `Bred4MainWnd`-независимые вещи: список принтеров
   (`wmic printer get Name,Default,DriverName`), наличие `xpsrchvw.exe`,
   `C:\testlab`, свободный диск, разрешение экрана.
4. Интерактивный дым: task `/IT` → скрытый `driver.ps1` → запуск `notepad.exe`
   → `EnumWindows` + скриншот + закрытие; PNG выгружен на хост и открывается.
5. Cleanup клона; проверить, что golden не изменён.

**Выход:** подтверждено наличие XPS Writer и XPS Viewer (либо зафиксирован
пробел и решение); интерактивная задача, ввод и скриншот работают.

### Этап 1 — каркас стенда (1 день)

- `vm-clone.ps1`, `vm-lock.ps1`, `xfer.ps1`, `invoke-guest.ps1`,
  `run-acceptance.ps1`; smoke-прогон: склонировать, доставить
  `ReleaseStatic/bred4.exe` + `ui.ps1`, запустить GUI bred4 с файлом,
  скриншот окна, закрыть, `flo exit: 0`, выгрузить лог и PNG, cleanup.
- Проверить идемпотентность cleanup, повторный запуск после `-Keep`,
  отсутствие оставшихся VM/процессов.

**Выход:** одна команда поднимает клон, доводит smoke до артефактов и убирает
клон; golden нетронут.

### Этап 2 — логи и мелкие доработки перед приёмкой (0.5 дня)

- Сверить чек-лист с фактическими строками лога (`print: gdi ...` есть:
  принтер, dpi, sheet/area, margins/insets, cell/line_h, session pages, direct
  `ok=`; нет: фактический шрифт, `emoji_boxes`, явный итог задания/cancel).
  Добавить недостающее:
  - фактический шрифт (результат `GetTextFaceW` после `set_font`) — в лог
    сессии/джоба;
  - счётчик non-BMP-кластеров, заменённых на `□` (`emoji_boxes`) — из
    `win_gdi_sanitize`/canvas в итог джоба;
  - итог задания: `ok/canceled/failed`, число отпечатанных страниц.
- Юнит-тесты на счётчик/санитайз (`test_print_win32` или `test_gdi_*` рядом с
  canvas), `build.bat Debug`, `test.bat fast`, `gate.bat`.
- `build.bat ReleaseStatic`; sha256 `bred4.exe`; `dumpbin /imports` —
  Win7-safe (без новых Win8+-импортов).

**Выход:** лог покрывает пункты чек-листа; Windows-гейт зелёный;
ReleaseStatic собран.

### Этап 3 — CLI-матрица XPS (1–2 дня)

Все CLI-кейсы — через интерактивную задачу (как пользователь), с `--out`:
1. `plain3.txt`, A4/portrait → exit 0, .xps непуст, страниц 3, размер A4,
   footer `N / 3`.
2. Letter (дефолт драйвера) → размер Letter.
3. landscape (дефолт драйвера) → размер swapped, колонки/строки из лога.
4. `--pages 2-3` → 2 страницы, содержимое/футер абсолютные (2 / 3, 3 / 3).
5. copies=2 (дефолт драйвера) → задание/выход с двумя копиями (сверить
   фактический .xps: 6 страниц/пары; если writer не дублирует — зафиксировать
   поведение и что копии обрабатывает драйвер; пункт чек-листа — «copies»).
6. color/mono: `--syntax-colors` vs `--no-syntax-colors` на `syntax.c` →
   цветные/серые/чёрные кисти в .xps; `--page-numbers/--no-page-numbers`.
7. margins: `--margin-x-mm/--margin-y-mm` 0 vs 20/15 → сдвиг текста в .xps и
   строки лога `margins ... insets ... text area`.
8. `emoji.txt`: лог `emoji_boxes` = числу не-BMP кластеров; в .xps non-BMP = 0
   (□ U+25A1); XPS Viewer открывает стр. 1 — скриншот с квадратиками.
9. `diacritics.txt`: `e`+U+0301 и `⚠`+U+FE0F — скриншот XPS Viewer (диакритик
   на месте, без тофу), в .xps `⚠` присутствует, VS16 отсутствует; лог без
   ошибок.
10. mono-принтер (открытый вопрос 2): дефолт драйвера `dmColor=mono`, окно/
    CLI с выключенным «Black and white» → вывод серый/чёрный (санитайз
    драйвера), лог `mono`/`dmColor`; подтвердить трактовку.

**Выход:** матрица зелёная; `xps_inspect.py` даёт JSON по каждому файлу;
скриншоты XPS Viewer — по emoji/diacritics и ключевым геометриям.

### Этап 4 — GUI-сценарий (1–2 дня)

1. Запуск `bred4.exe <file>` (env `BRED4_PRINT_BACKEND` для Run B), ожидание
   `Bred4MainWnd`, foreground, скриншот.
2. Ctrl+P (SendInput) → окно печати: заголовок/класс, превью отрисовано,
   «N / M», флажки, кнопки; скриншот. Навигация `<<`/`>>`, PgUp/PgDn, Home/End.
3. Флажки «Black and white» / «Page numbers» — реальный клик, обновление
   превью/счётчика (где применимо), скриншоты; после закрытия —
   `settings.ini` (`[print] print_monochrome/print_page_numbers`).
4. [Print…] → `PrintDlgExW`: принтер по умолчанию = XPS Writer, диапазон
   (nMaxPage), Cancel → возврат в окно; смена range (например 2-4) → Print →
   `Save Print Output As`: ввод пути, Save → задание идёт, окно показывает
   «Printing page n of m», по успеху закрывается; .xps валиден, диапазон
   соблюдён.
5. Cancel: длинный документ (или `long1000`), после старта задания нажать
   [Cancel] в окне → задание прервано (лог `canceled`, частичный/пустой файл
   не считается успехом), окно остаётся, процесс жив; повторная печать после
   отмены успешна.
6. Правка документа при открытом окне печати не меняет снапшот (политика
   «снапшот по открытию») — опционально, как паритет Win10+.
7. 1000 страниц (`long1000.txt`): печать через GUI или CLI (фиксируем
   выбранный путь в отчёте), замер: время, скорость стр/с, WS/Private,
   HandleCount, GDI/USER handles, размер/рост спула (`spool\PRINTERS`) —
   выборка каждые 250–500 мс; критерий: задание доходит до конца, 1000
   страниц в .xps, нет монотонного роста памяти/хендлов, спул дренируется;
   критические цифры — в отчёт.
8. Закрытие приложения (Alt+F4 / File→Exit), `flo exit: 0` в
   `C:\testlab\apps\bred4_dbg.log`; сверить лог: принтер, dpi, геометрия
   (cell/line_h, area, insets), фактический шрифт, `emoji_boxes`, страницы,
   итог, cancel-записи.

**Выход:** GUI-чек-лист пройден на интерактивном драйвере, скриншоты и логи
собраны в results.

### Этап 5 — прогон ×2, отчёт, гигиена (0.5 дня)

- Run A: свежий клон, backend auto (на Win7 → GDI). Полный чек-лист.
- Run B: свежий клон, `BRED4_PRINT_BACKEND=gdi`. Полный чек-лист.
- Оба зелёные; артефакты — в `.../results/A-*`, `.../results/B-*`.
- Cleanup (если не `-Keep`), проверка: golden Off/readonly/без изменений,
  процессов/VM/дифф-дисков не осталось.
- Отчёт `docs/notes/acceptance_win7_print_2026-12-17.md`: таблица чек-листа
  (пункт → прогон → доказательство: файл/скриншот/строка лога/JSON), цифры
  1000 страниц, открытые вопросы/остатки; запись в `memo/log-windows.md`,
  обновление статуса `docs/PLAN.md`; коммит+push.

## 5. Чек-лист → проверка → доказательство

| Пункт | Как проверяем | Доказательство |
|---|---|---|
| стр. 1 открывается в XPS Viewer (в т.ч. emoji → квадратики) | `xpsrchvw.exe <xps>` в session 1, скриншот | PNG viewer, лог `emoji_boxes`, xps JSON (non-BMP 0) |
| A4 / Letter | дефолт DEVMODE драйвера + печать | xps JSON: page size |
| landscape | дефолт DEVMODE (orientation=2) | xps JSON swapped; лог cols/rows |
| color / mono | `--syntax-colors`/флажок B&W | xps JSON (цветные/серые кисти), лог, PNG |
| range | `--pages` / диалог `PrintDlgExW` | xps JSON page count, текст футера; скриншот диалога |
| copies | дефолт DEVMODE `dmCopies=2` | xps JSON/лог, поведение writer зафиксировать |
| отмена внутри длинной страницы | [Cancel] в окне во время job | лог `canceled`, скриншот, отсутствие полного файла; повторная печать ok |
| `e`+U+0301, `⚠`+U+FE0F | `diacritics.txt` через CLI+GUI | PNG XPS Viewer; xps JSON: `⚠` есть, VS16 нет; без тофу |
| «Black and white» снят на моно-принтере | дефолт `dmColor=mono` (открытый вопрос) | xps JSON серый вывод, лог |
| 1000 страниц | `long1000.txt` | время, WS/handles/спул (сэмплы), 1000 стр. в xps |
| `flo exit: 0` | закрытие GUI | `bred4_dbg.log` |
| лог: принтер, dpi, геометрия, шрифт, `emoji_boxes`, страницы, итог | grep лога | лог + этап 2 (добавленные поля) |

## 6. Риски и открытые вопросы

1. **Смысл «×2»:** два прогона (A/B) или две разные Win7-VM/32-бит?
   План исходит из A/B на одном golden; второй образ — отдельный вход.
2. **Моно-принтер на VM:** XPS Writer цветной. Трактовка — `dmColor=mono` в
   дефолте драйвера; подтвердить у автора до прогона.
3. **XPS Viewer:** проверить наличие `xpsrchvw.exe` в golden; если нет —
   включение компонента (нужен .NET 3.5/источник) или правка golden (решение
   автора), до тех пор — только OPC-разбор и скриншоты приложения.
4. **Host WinRM:** служба остановлена, TrustedHosts старый, шелл не elevated —
   нужен один elevated запуск `prep_host.ps1` (UAC). После ребута хоста
   `Automatic` снимает вопрос; альтернатива — Manual + повторный elevated
   запуск.
5. **Диалоги Win7:** `PrintDlgExW` и `Save Print Output As` — стандартные
   `#32770`; автоматизация через Win32-сообщения/реальный ввод, с ожиданием
   появления окна/текста. Fallback для Save — локальный file-порт XPS Writer
   (настраивается в клоне).
6. **1000 страниц на 2 vCPU/4 ГБ:** длительность неизвестна; заранее замерить
   на 50–100 стр. и экстраполировать; таймаут задания — с запасом; критерий
   успеха — завершение + отсутствие утечек, а не абсолютное время.
7. **Тема/DPI Win7:** скриншоты не эталон; ассерты — по текстам окон,
   контролам, логу, .xps; PNG — для визуального подтверждения.
8. **Сеть/изоляция:** `Win7Lab` internal, без интернета; креды лабораторные
   (`ciadmin`/`C1-Testing-VM`), как в Win11-лабе; в клоне — только bred4 и
   фикстуры.
9. **Безопасность/гигиена:** golden read-only/Off; один клон за раз (IP `.2`);
   после прогона — удалить VM/диск/задачу, проверить отсутствие процессов.

## 7. Оценка

Этап 0 — 0.5 дня; 1 — 1 день; 2 — 0.5 дня; 3 — 1–2 дня; 4 — 1–2 дня;
5 — 0.5 дня. Итого ~4.5–6.5 рабочих дней, из них основная неопределённость —
автоматизация `PrintDlgExW`/Save-диалога и 1000-страничный замер.
