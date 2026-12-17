# Приёмка Win7 VM ×2 — печать (GDI-бэкенд), 2026-12-18

**Статус: PASS.** Два полных прогона чек-листа на свежих клонах
`golden-win7-sp1-x64`: **A** — бэкенд auto (Win7 выбирает GDI), **B** —
форсированный `BRED4_PRINT_BACKEND=gdi`. Верификация каждого прогона —
**125/125** проверок; код-гейт Windows — **76/76 + perf 6/6** (см. ниже).

Артефакты (вне git):
`C:\HyperV\Win7\projects\bred4print\results\A-20261218\` и `...\B-20261218\`
(`run-meta.json`, `checks.json`, `orchestrator.log`, `cli/`, `gui/`,
`viewer/`). Бинарь прогонов — `build\ReleaseStatic\bred4.exe`
(6 639 104 Б, SHA256 `7B6A712D…`), собран из коммита этой правки.

## Чек-лист

| Пункт (handoff 04.12 §8) | Результат | Доказательство (A / B) |
|---|---|---|
| XPS Document Writer: стр. 1 открывается в XPS Viewer, в т.ч. emoji-файл → квадратики | PASS | `viewer/emoji.png`, `viewer/diacritics.png`, `viewer/a4.png`, … (9 файлов, все `found=true` в `viewer_result.json`); в `emoji.xps` non-BMP=0, U+25A1=12 (11 коробок + литерал `□`), лог `boxes=11` |
| A4 / Letter | PASS | `cli/a4.xps` 3 стр., 793.76×1122.56; `cli/letter.xps` 4 стр., 816×1056; Job ticket: paper 9 / 1; GUI-сессия A4: `area 4961x7016` |
| landscape | PASS | `cli/landscape.xps` 5 стр., 1122.56×793.76, `landscape=true`, ориентация в Job ticket = 2; `viewer/landscape.png` |
| color / mono | PASS | `syntax_color.xps`: 107 не-серых заливок; `syntax_mono.xps`: 0; `viewer/syntax_color.png` / `syntax_mono.png`; флажки GUI переключаются реальным кликом и пишутся в `settings.ini` (`print_syntax_colors=0`, `print_page_numbers=1`) |
| range | PASS | CLI `--pages 2-3` → 2 стр., футеры `2 / 3`, `3 / 3`; GUI `PrintDlgExW` → Pages 2-3 → `gui/range23.xps` 2 стр., те же футеры; Cancel в диалоге возвращает в окно печати |
| copies | PASS с оговоркой (см. «Ограничения») | CLI с дефолтным `dmCopies=2` → Job ticket snapshot `copies=2`, но 1 документ (3 стр.); GUI: драйвер XPS Writer отвечает «This printer cannot support this many copies… maximum of 1» (`12_copies_warning.png`), copies сбрасывается в 1 |
| отмена внутри длинной страницы | PASS | GUI-задание 1000 стр., Cancel в окне: лог `job pages 1-1000 printed=531` (A) / `537` (B) `result=canceled`, окно остаётся живым, выходного файла нет, скриншоты `16_cancel_before.png` / `17_cancel_after.png` |
| текст `e + U+0301` и `⚠ + U+FE0F` — без тофу и без пропавших диакритиков | PASS (после правки fallback) | `cli/diacritics.xps`: `café résumé naïve`, `à é î õ ü` (U+00E9=5, U+00E0/EE/F5/FC), `⚠` U+26A0=2, VS16 U+FE0F=0; `⚠` — отдельный Glyphs-ран с fallback-шрифтом (Segoe UI Symbol); `viewer/diacritics.png` — без тофу, диакритики на месте |
| «Black and white» снят на моно-принтере | PASS с оговоркой | `syntax_color_on_mono_default.xps`: дефолт драйвера `dmColor=mono` (Job ticket color=1), но приложение оставляет цвет — 107 не-серых заливок; конвертация — на стороне драйвера (XPS Writer/MXDC цвет не конвертирует); реальный моно-принтер — чек-лист тестера |
| 1000 страниц: время/память/спул без роста | PASS | `gui/long1000.xps`: 1000 стр., 1 775 048 / 1 774 797 Б, футеры `1 / 1000 … 1000 / 1000`; замеры каждые 250 мс (13 сэмплов): 3.13 с / 3.08 с; WS 49.4–59.0 / 50.0–57.6 МБ; Private 24.2–33.3 / 26.4–32.0 МБ; handles 312–324 / 313–337; GDI 159–168 / 157–173; USER 83–99 / 83–107; spool 1832 Б → 0 |
| `flo exit: 0` | PASS | CLI: 14/14 процессов `flo exit: 0 live blocks, 0 bytes`; GUI: appA/appB `exit=0` + те же строки в логе; `=== CRASH` отсутствует |
| лог: принтер, dpi, геометрия, фактический шрифт, `emoji_boxes`, страницы, итог | PASS | `print: backend gdi`; `default printer Microsoft XPS Document Writer`; `margins x=20 y=15 mm, dpi 600x600, …, insets 472x354 px, text area 4017x6308`; `font Consolas`; `session of … pages, cell 55x117, area 4961x7016`; `job pages 2-3 printed=2 result=done boxes=0 font=Consolas`; `job pages 1-1 printed=1 result=done boxes=11 font=Consolas`; `direct … -> … ok=1` |

Дополнительно (GUI-драйвер, 43 проверки в каждом прогоне): заголовок и
контролы главного окна; Ctrl+P → окно печати (`1 of 3`, «Syntax colors»
снят, «Page numbers» включён, поля 20/15, `|<`/`<<`/`>>`/`>|`); реальные
клики по флажкам (превью/состояние/`settings.ini`); `PrintDlgExW` показывает
принтер по умолчанию, `All`, copies=1; Cancel; диапазон 2–3; Save-диалог
`XPSPort:`; длина 1000; отмена; штатные выходы.

## Что исправлено/добавлено в коде

1. **Fallback для отсутствующих BMP-глифов** (`win_gdi_canvas.{c,h}`):
   `GetGlyphIndicesW` по санитизированному рану; кластер, которого нет в
   основном шрифте (Consolas Win7 не содержит U+26A0 и др.), рисуется
   `Segoe UI Symbol` (затем `Segoe UI Emoji`) с сохранением сетки через
   `lpDx`; санитайз non-BMP → `□` не изменён. Без этого `⚠ + U+FE0F` давал
   `.notdef`-тофу. Тест `missing_symbol_uses_the_fallback_face` (+
   `win_gdi_canvas_debug_fallback`).
2. **Лог GDI-печати** (`win_print_gdi*.{c,h}`): фактический шрифт в setup;
   итог задания `job pages A-B printed=K result=done|canceled|failed
   boxes=N font=…` у direct и window-пути (счётчик напечатанных страниц);
   счётчик `emoji_boxes` из `win_gdi_sanitize_ex`/`win_gdi_canvas_emoji_boxes`.
   Тесты: `CountsOnlyReplacedNonBmpClusters`, `counts_emoji_boxes_drawn`.
3. **Стенд** `tools/accept_win7/`: `run-acceptance.ps1` (клон/деплой/3
   интерактивные задачи/сбор/verify/cleanup), `prep_host.ps1`,
   `vm-clone.ps1`, `win7-common.ps1` (WinRM, xfer, hidden task), `guest/`
   (`ui.ps1`, `printer.ps1`, `cli_matrix.ps1`, `driver.ps1`, `viewer.ps1`),
   `gen_fixtures.py`, `xps_inspect.py`, `verify_run.py`, `README.md`.

## Наблюдения и ограничения

- **copies/collate:** XPS Document Writer на Win7 поддерживает максимум
  1 копию (message box диалога и сброс в 1); CLI передаёт `dmCopies=2` в
  Job ticket, но MXDC печатает один документ. Копии/дуплекс остаются пунктом
  приёмки на реальном принтере (тестер).
- **Моно-режим:** приложение не форсирует B&W при выключенном флажке; на
  XPS Writer `dmColor=mono` не конвертирует растр (MXDC), поэтому вывод
  остаётся цветным при `color=1` в Job ticket. Реальная конвертация — на
  драйвере принтера.
- **TZ:** гость UTC+3, хост UTC+4 (UTC синхронен) — время в артефактах
  локальное для своего узла.
- **Окружение:** тема Basic (DWM off), 1024×768, DPI 96; `PrintDlgExW(
  PD_RETURNDEFAULT)` в логе даёт WRN `0x80070057`, приложение штатно
  переходит на DC по имени принтера; в XPS Viewer заголовок для `long1000`
  — просто `XPS Viewer` (файл открыт, стр. 1/1000).
- **Гигиена:** golden до/после не изменён (Off, readonly, размер/mtime те же),
  оба клона удалены, временный dev-клон тоже; хост-служба WinRM переведена в
  Automatic (prep_host).

## Воспроизведение

```
build.bat ReleaseStatic
powershell -File tools\accept_win7\prep_host.ps1            # elevated, один раз
powershell -File tools\accept_win7\run-acceptance.ps1 -RunId A-... -Backend auto
powershell -File tools\accept_win7\run-acceptance.ps1 -RunId B-... -Backend gdi
```
