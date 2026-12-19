# Win7-стенд приёмки печати (Hyper-V)

Живая приёмка GDI-бэкенда печати `bred4` на Win7 SP1 x64: клон замороженного
golden, доставка `ReleaseStatic` и фикстур, CLI-матрица XPS, GUI-драйвер
(реальный ввод, окно печати, `PrintDlgExW`, Save-диалог, отмена, 1000 стр.),
просмотр в XPS Viewer, разбор артефактов и уборка клона.

## Стенд

- Golden: `golden-win7-sp1-x64` (`C:\HyperV\Win7\base\win7-sp1-x64\golden.vhdx`,
  readonly, VM Off), Gen1, 4 ГБ, 2 vCPU, legacy NIC в internal-свитче `Win7Lab`.
- Гость: `ciadmin` / `C1-Testing-VM`, автологин, IP `192.168.88.2/24`
  (хост `vEthernet (Win7Lab)` = `192.168.88.1`), WinRM HTTP 5985, WMF 5.1,
  `C:\testlab\{apps,files,results}`, принтер `Microsoft XPS Document Writer`
  (порт `XPSPort:`, max copies 1), `xpsrchvw.exe` (XPS Viewer).
- Хост: WinRM-служба должна быть Running (запускается elevated-скриптом
  `prep_host.ps1`), `TrustedHosts` содержит `192.168.88.2`.

## Запуск

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_win7\prep_host.ps1   # elevated, один раз / после ребута хоста
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_win7\run-acceptance.ps1 -RunId A-... -Backend auto
powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_win7\run-acceptance.ps1 -RunId B-... -Backend gdi
```

`-Stage all|cli|gui|viewer` (по умолчанию all), `-Backend auto|gdi`
(auto — Win7 сам выбирает GDI; gdi — форсированный `BRED4_PRINT_BACKEND=gdi`),
`-Keep` оставляет клон для отладки (убрать: `vm-clone.ps1 -Action remove`).
Перед запуском нужен `build\ReleaseStatic\bred4.exe` (`build.bat ReleaseStatic`),
Python в PATH и свободный state (`vm-state.json`). Один клон за раз —
per-project lock `accept.lock` (общий `tools/accept_vm/vm-lock.ps1`).

## Что делает `run-acceptance.ps1`

1. Preflight: golden Off/readonly, WinRM Running, нет активного клона.
2. `gen_fixtures.py` → `...\bred4print\fixtures` (`plain3` 150 строк = 3 стр.
   A4; `long1000` 52×1000 строк; `emoji` 11 коробок; `diacritics`; `syntax.c`;
   `mono.txt`; `manifest.json`).
3. Клон/старт (`vm-clone.ps1 -Wait`): ждёт WinRM и `console ciadmin Active`
   в session 1 (холодный старт ~140 с).
4. Push: `bred4.exe`, `guest/*.ps1`, фикстуры (chunked base64 по WinRM, sha256).
5. `driver.cfg` (`backend=...`).
6. Задачи в интерактивной session 1 через `schtasks /IT` + скрытый VBS
   (`invoke-guest`): `cli_matrix.ps1`, `driver.ps1`, `viewer.ps1`; артефакты
   из `C:\testlab\results\<kind>` тянутся в `results\<RunId>\<kind>`.
7. Cleanup клона (если не `-Keep`), `run-meta.json` (golden до/после, тайминги,
   sha256 бинаря, manifest).
8. `verify_run.py` → `checks.json` (130 проверок: CLI 14 кейсов, XPS-разбор,
   лог-поля, GUI 48 проверок, long-замеры, viewer-скриншоты, golden неизменен).
   Стабильность ресурсов в long-замерах считается по сэмплам с `spool > 0`
   (пока задание в спулере): сэмплы открытия/закрытия окна печати несут свои
   транзиентные GDI/USER-объекты и давали ложный разброс (202/147 против
   166/99 в печати, 19.12).

## Гостевые скрипты (`guest/`)

- `ui.ps1` — Win32-обёртка: SendInput (`SetCursorPos`/`mouse_event`, drag —
  относительные `MOUSEEVENTF_MOVE`), `keybd_event`, EnumWindows/дети,
  `WM_SETTEXT`/`BM_CLICK`/`BM_GETCHECK`, `CopyFromScreen`.
- `printer.ps1` — дефолты DEVMODE XPS Writer (`OpenPrinter` с
  `PRINTER_ALL_ACCESS`, `DocumentPropertiesW`, `SetPrinter`): A4/Letter,
  portrait/landscape, copies, color.
- `cli_matrix.ps1` — 14 CLI-кейсов `--print ... --out` (A4/Letter/landscape/
  range/copies/margins/syntax color-monо/emoji/diacritics/mono-default),
  пишет `cli_result.json` и `bred4_dbg.log`.
- `driver.ps1` — GUI: Ctrl+P, окно печати (страницы/флажки/поля), навигация,
  реальные клики, `PrintDlgExW`, диапазон 2–3, проба copies (XPS Writer
  сообщает «cannot support this many copies», сбрасывает в 1), Save-диалог
  `XPSPort:`, 1000 страниц с замерами WS/Private/Handles/GDI/USER/spool
  каждые 250 мс, отмена на 1000-страничном задании, `flo exit: 0`. В конце —
  секция E: редактор с `emoji.txt` (Win7 = монохромная цель HwndRT):
  скриншот `18_editor-emoji.png`, проверки `render: target=d2d` и
  `font slot 3: 'Segoe UI Symbol'` (non-BMP эмодзи в Win7-Symbol — тофу-боксы,
  `⚠` рисуется; сетка/слоты не нарушены).
- `viewer.ps1` — открывает ключевые `.xps` в `xpsrchvw.exe`, снимает экран
  (`viewer_result.json`, PNG).

## Особенности и грабли

- CUA-координатные клики WT/окон игнорируются — только реальный SendInput.
- WinRM = session 0; UI — только через задачу `/IT` в session 1, запуск
  скрытый (VBS `Run(..., 0, True)`), лог задачи — в `_tasks\<run>`.
- `XPSPort:` без `--out` показывает «Save the file as» (Edit id 1001, Save) —
  драйвер сам заполняет путь и жмёт Save.
- XPS Writer: max copies = 1 (диалог печати показывает message box и
  сбрасывает copies в 1); copies/collate — только на реальных принтерах.
  CLI-`--out` с дефолтным `dmCopies=2` кладёт copies=2 в DEVMODE-снимок
  Job Ticket, но MXDC выдаёт один документ.
- TZ: гость UTC+3, хост UTC+4 (UTC синхронен); время в артефактах — локальное
  гостя/хоста соответственно.
- Тема Basic (DWM off), 1024×768, DPI 96; ассерты — по окнам/контролам/логу/
  XPS, скриншоты — визуальное подтверждение.
- Печать логирует INFO только при `BRED4_LOG=info` (в Release по умолчанию
  лог выключен); драйверы выставляют env и `BRED4_LOG_FILE=$logPath`
  (app-дефолт — `%LOCALAPPDATA%\Bred4\bred4_dbg.log`).
- `⚠` (U+26A0) в Consolas отсутствует: GDI-canvas делает fallback на
  `Segoe UI Symbol` (по сетке через `lpDx`); non-BMP по-прежнему `□`.
- Debug-бинарь на Win7 не запускается (dynamic CRT) — только `ReleaseStatic`.
