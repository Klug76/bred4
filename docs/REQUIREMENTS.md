# bred4 — требования

Источник: поток идей автора (сессия 2026-10-10) + решения по итогам разведки прототипа
(`bred4_deprecated_prototype`) и экспериментов отрисовки (`d2d_two_lines*`).
Статусы: **v1** — первая рабочая версия, **позже** — в плане после v1, **нет** — осознанно не делаем.

## Общие

| # | Требование | Статус |
|---|---|---|
| О1 | Замена notepad; развитие bred2/bred3, разработка с нуля | v1 |
| О2 | Чистый современный C (C17) для ядра и tty. C++ — только платформенные швы Win32: обёртка Direct2D/DirectWrite, print-painter и WinRT-фронтенд, тёмный хром, системные диалоги (+ вендоренный Darkmodelib); mac GUI — Swift | v1 |
| О3 | Проект VisualStudio + CMakeLists рядом; `/W4 /utf-8` и `/WX` — MSVC; `-Wall -Wextra -Werror` — clang/gcc (`bred4_warnings_as_errors`); исключения — bench/probe и вендоренный Darkmodelib. CI-конфиги есть (macOS/Linux core, release по тегам — Windows exe + Linux tar.gz); push/PR-триггеры core-workflow выключены — только `workflow_dispatch` | v1 |
| О4 | Кросс-платформенная готовность: portable-ядро без `windows.h`; таргеты: Windows GUI (v1), macOS GUI (M9), TTY unix/linux (T1–T6, T17 — реализован, `br4`) | v1; TTY — реализован |
| О5 | Минимальная платформа — **Windows 7+** (решение 2026-10-10: база HwndRenderTarget / Direct2D 1.0); целевая — Windows 10/11, ClearType | v1 |
| О6 | Один файл = один экземпляр процесса (одно окно); мультиоконность от одного процесса — нет (решение 2026-10-23) | v1 |
| О7 | Отрисовка через DirectWrite, custom (не стандартные контролы); mac-линия — CoreText; TTY рендерит ANSI-клетками по той же grid-модели (Р5) | v1; mac/TTY реализованы |
| О8 | Window split (несколько панелей на один документ) | v1 |
| О9 | D3D11-бэкенд (DXGI flip, `ID2D1DeviceContext4`) за швом рендерера, включается, если система позволяет; выигрыши — цветные emoji, современный composition-путь | сделано (M8, 19.11; `[settings] renderer=auto\|d2d\|d3d`) |
| О10 | MRU-список последних файлов с восстановлением позиции каретки (механизм bred3: список + payload на запись); хранение — `mru.ini` (D5) | v1, сделано (M5.5) |

## Текст и редактирование

| # | Требование | Статус |
|---|---|---|
| Т1 | Undo/Redo с группировкой (коалесцирование ввода, явные группы); бюджет истории — 32 МиБ на документ (`BRD_HIST_BYTES_MAX`), старейшие группы вытесняются | v1 |
| Т2 | Большие файлы с разумным лимитом (v1: 256 МБ, как в прототипе; весь файл в RAM) | v1 |
| Т3 | Быстрая работа с файлами в одну строку (minified html/json): скролл не тормозит, строку не рвать; разумные лимиты на длину строки (ориентир — 16 МБ) | v1 |
| Т4 | Word Wrap поддерживается (взаимоисключим с «длинной строкой» построчно) | v1 |
| Т5 | Моноширинный текст: ширина tab настраивается 1…16 клеток (E1: per-type `[indent] tab.*`, по умолчанию 4); ширины emoji/CJK **строго кратны ширине одного символа** (целые ячейки, никаких дробных ширин) | v1 |
| Т6 | Навигация клавиатурой и мышью, sticky-колонка при Up/Down | v1 |
| Т7 | Подсветка парных скобок | v1 |
| Т8 | Таблицы ASCII-графикой (рисуются/держат выравнивание — заодно визуальный тест моноширинности) | v1 |
| Т9 | Hex-редактор для bin-файлов | позже |
| Т10 | Синтаксическая подсветка: зацепить известный формат определений, свой набор не поддерживать | v1 (06.11): TextMate/VS Code грамматики; первая волна — JS/TS, JSON, HTML/CSS/XML, INI/Markdown/bat, CSV, C#, PowerShell, PHP |
| Т11 | Поиск и замена: вверх/вниз, учёт регистра, целое слово, «по кругу» (по умолчанию включено, кнопка ↻ отключает), «заменить всё» с подтверждением; история строк поиска/замены (`find.ini` v1); переход на строку (отдельный пункт M7); поиск в выделении — STREAM-диапазон (Q1 24.11; BLOCK запрещён); алгоритм — Two-Way (не bred3-БМ) | v1, поиск/замена сделано 2026-10-31 (M7.1); переход на строку — сделан 2026-11-18; поиск «в выделении» — Q1 2026-11-24; шаблон с `\n` (многострочный поиск) — B2 2026-11-25, win-панель 2026-11-26 (escape-конвенция, многострочная замена, F3 fast path); замена многострочного шаблона — backlog |
| Т12 | Колоночная (блочная) селекция: Alt+мышь / Shift+Alt+стрелки; прямоугольник в клеточных координатах, может выходить за концы коротких строк; копирование посегментно: таб целиком — `\t`, разрезанный границей — пробелы; при Virtual space on хвосты коротких строк добиваются пробелами (off — без добивки); вырезание/удаление посегментно; печать поверх прямоугольника заменяет выделение на всех строках; Tab/Shift+Tab: в зоне отступов — сдвиг блока, на прямоугольнике с текстом — замена шагом отступа; все операции — одна undo-группа; при активном word wrap недоступна (в выделении — вопрос D7 ARCHITECTURE) | v1, закрыто 2026-11-17 |
| Т13 | Виртуальное пространство (Delphi-семантика, `docs/notes/vspace.md`): каретка в любую клетку за пределами текста; реальные пробелы материализуются только при вводе/paste/Tab (клик в пустоте не раздувает файл — урок «грязного сохранения»; Enter паддинг не создаёт); стрелки шагают по клеткам внутри мульти-клеточных кластеров — таба и CJK/emoji (ширины из core-таблицы дают целые клетки, внутрикластерные позиции строго определены); правки изнутри кластера (Enter, вставка) действуют по ближайшей границе — глиф не разрезается никогда, исключение — таб (режется на пробелы); End одним тактом возвращает к реальному концу текста и снимает виртуальный отступ (решение E3, VS Code-паритет) | E3+E4 (2026-11-16): за EOL, клик, sticky-колонка, клетки внутри таба/CJK/emoji, split таба, Delete кластера, persist клетки; End одним тактом; paste-конверсия отступов (2026-11-17) |
| Т14 | Мультикурсор поверх блочной оси (семантика большой Visual Studio): `Alt+Shift+↑/↓` создаёт выровненную ось, `Alt+Shift+←/→` расширяет прямоугольник; короткие строки уходят в виртуальные клетки, X-координата не рассыпается. Вставка/Backspace/Delete на всех каретках; Tab в середине кода вставляет символ на каждой строке, Shift+Tab удаляет пробелы слева (игнор при не-пробеле); End/Home схлопывают выделение и двигают общую клетку по активной строке (End — EOL, Home — первый печатный символ, повторно col 0); Enter расщепляет все строки. Склейка строк и другие структурные правки сохраняют текст, но схлопывают набор в одну каретку. Clipboard-часть закрыта 2026-11-17: MSDEV/vscode-editor-data, блочный копипаст (N==M/N==1 построчно, N≠M — full-дубль), колоночная вставка в каретку/на stream-выделение, Paste as Plain Text, overwrite-paste | закрыто 2026-11-18 (ось и операции); Classic N≠M и независимые каретки — backlog |
| Т15 | Crosshair: подсветка строки и колонки каретки (Vim cursorline/cursorcolumn), опция вкл/выкл; в M3 — инструмент визуальной отладки каретки/скролла | v1 (M3) |
| Т16 | Печать: системный WinRT print UI (frontend B, решение 01.12); core `brd_print` — пагинация по клеткам (footer-полоса `line_h + 8 DIP` резервируется всегда), snapshot по ключу `(content_version, geom)`; тумблеры Print syntax colors (default off) и Page numbers (default on; footer `N / M` — N абсолютный, M весь документ); A4-default (`put_MediaSize(IsoA4)` до показа UI; сохранённый выбор > системный UI > A4); page range из системного UI; печать в рабочем потоке (Close блокирующий, ~10 с на 100 стр.), правка до старта `MakeDocument` (flyout/preview) → тихая отмена + тост, после старта `MakeDocument` правка не отменяет job — печатается замороженный снапшот сеанса, изменение только в логе; GDI-окно (Win7) и mac-панель — политика «снапшот по открытию» (решение 08.12): правки во время открытого окна/листа не отменяют печать и не переснимают layout, печатается то, что было при открытии; threading-контракт — `design_print_threading_2026-12-01.md`; пустой документ — пункты серые; `File → Print` без `Print Preview` (пункт удалён — preview живёт в системном flyout); Win7 — свой GDI-бэкенд: то же меню активно, своё окно печати (превью страницы, флажки) + классический PrintDlgExW, CLI direct через GDI (handoff `handoff_print_win7_gdi_plan_2026-12-04.md`; без цветных emoji — санитайз в `□`); Win10 без фабрики (`api-ms-win-core-winrt-*`) — пункты неактивны, загрузка exe не страдает; PDF — только системный принтер; CLI — headless batch (окно и message loop не создаются): `--print <файл>` требует `--printer <имя>` — молчаливая прямая печать (probe-A таргет) и выход, код 0 = Close OK (+ непустой `--out`, если задан) / 1 = ошибка, включая пустой диапазон страниц; `--out <файл>` захватывает вывод задания через jobOutputStream (для MS Print to PDF — настоящий PDF; без `--out` Save As показывает сам драйвер); `--pages A|A-B|A-` (1-based, пустое пересечение — ошибка); `--syntax-colors`/`--no-syntax-colors`, `--page-numbers`/`--no-page-numbers`, `--encoding <auto|utf-8|utf-16le|utf-16be|windows-1251|cp866|koi8-r>` (явная кодировка входа, как ручной выбор в GUI; без флага — auto; MRU не читается); print-only опции без `--print` и неизвестные флаги в print-команде — ошибка (exit 1); `--print-exit` удалён (выход обязателен); recovery и MRU в CLI не используются; flyout-печать — только из меню GUI — принято 02.12; пользовательские поля (15.12) — `[print] print_margin_x_mm/print_margin_y_mm` (0..50 мм, default 20/15), отступ внутрь печатной области: на бумаге эффективное поле = аппаратное + заданное (`0` — вплотную к аппаратному краю), кламп «строка тела + подвальная полоса» в общем ядре (`brd_print_margins_fit`); окно Win7 — поля L/R/T/B с пересборкой layout из снапшота по подтверждению, Settings → Print (Windows) — те же значения, CLI `--margin-x-mm/--margin-y-mm` (print-only, невалидное — exit 1); mac (15.12) — те же ключи/default, поля L/R/T/B в print accessory (ввод обновляет job сразу, пересборка превью по Enter/kill focus) и Settings → Print, `NSPrintInfo` margins остаются 0, поля врезаются в imageable; при Page Setup scale ≠ 100% поля масштабируются вместе с контентом; не в v1: печать выделения, номера строк, Page Setup как контрол/диалог, свой PDF-writer, GDI/EMF как основной путь Win10+ (GDI — только бэкенд Win7), tty-печать | принято 01.12 (PLAN M8.5, пробы `docs/notes/print_probe_a_2026-12-01.md`, `print_probe_b_2026-12-01.md`); реализовано: Win 02.12, mac 03.12, Win7 GDI 04.12, tty 09.12, поля 15.12; открыты физическая приёмка (Q10; mac-принтер отложен в backlog 16.12 — нет железа), ручная печать/отмена, live GDI `--out`) |
| Т17 | Печать в tty (br4): свой PDF 1.4-writer (Type0/Identity-H, FontFile2 без модификаций, ToUnicode) поверх общего ядра (`brd_print`/`brd_print_row`/`brd_print_spans`/`brd_glyphs`; ядро не меняется); шрифт — вендоренный DejaVu Sans Mono 2.37 блобом в бинарнике (`assets/fonts/` + `tools/gen_font_blob.py`; ридер cmap fmt 4/12 + hmtx + head), непокрытые глифы (CJK/emoji) — `□` U+25A1 на клетку, escape — `×`, таб — пустая клетка; геометрия — A4/Letter/Legal × portrait/landscape, поля x/y мм (default 20/15), footer-полоса 6 pt, `print_font_pt` 6..24 pt (default 10 → 80 колонок на A4); page setup без диалога — опции `--paper/--orientation/--margin-x-mm/--margin-y-mm` и ключи `[print] print_paper/print_orientation/print_margin_x_mm/print_margin_y_mm`, Paper/Orientation — строки страницы Print в Settings; при отправке `lp -o media=<Paper>` (без orientation-requested — PDF уже повёрнут); UI — File → Print... (минибуферы Printer [default из `lpstat -d`] → Pages [All]: `A|A-B|A-`; пусто — все) и File → Print to PDF... (путь, default `<имя>.pdf`); Syntax colors/Page numbers/размер шрифта/Paper/Orientation — страница Print в Settings, ключи `[print] print_syntax_colors/print_page_numbers/print_font_pt/print_paper/print_orientation/print_margin_x_mm/print_margin_y_mm` (bool-ключи — те же, что win/mac; settings.ini merge-паттерн «[tty]+[print], чужие секции не трогаются»); CLI — `br4 --print FILE [--printer NAME] [--out PDF] [--pages A|A-B|A-] [--syntax-colors|--no-syntax-colors] [--page-numbers|--no-page-numbers] [--encoding auto|utf-8|utf-16le|utf-16be|windows-1251|cp866|koi8-r] [--paper …] [--orientation …] [--font-pt N] [--margin-x-mm N] [--margin-y-mm N]` — headless-ветка до alt-screen, win-строгость (неизвестные флаги и print-опции без `--print` — ошибка, exit 0/1), `--encoding` через `brd_file_from_mem_force`, auto — детектор с ext-hint; `--printer` опционален (CUPS default), `--out` без принтера — только PDF; терминал, MRU, settings и recovery не трогаются; отправка — exec-сейм `lp`/`lpstat` (fork+execv без shell, temp-PDF в TMPDIR, `-t` — имя файла), успех — строка job id, отказ/нет CUPS — сообщение в статусной строке; пустой документ — пункты серые, `page_count == 0` — «Nothing to print.»; hotkey нет (Ctrl+P занят Find Previous, пункты menu-only); синхронный job на главном цикле; не в v1: печать выделения, номера строк, preview, цветные emoji, fc-match fallback | реализовано 09.12 (план `docs/notes/plan_tty_print_2026-12-09.md`, аудит `audit_plan_tty_print_2026-12-09.md`; тесты `test_print_tty`, `test_tty_app`; Debug 75/75, Asan 64/64 — 10.12, после этапа 5; WSL/Ubuntu 22.04 — 63/63, релизный ассет linux-x86_64 — 11.12); CLI-печать и page-опции добавлены 09.12 (`tty_cli`, паритет с win `--print` + расширения); живая приёмка `lp` на бумажном принтере CentOS 7 отложена в backlog 16.12 (нет Linux-машины с принтером, ждём GitHub issue) |
| Т18 | Паритетные хвосты редактора tty (br4), E1–E7 15.12: encoding — в MRU пишется фактическая BOM-resolved кодировка, plain Open авто-детектит, Open Recent с валидной stored форсит её (`from_mem_force`), Reload использует кодировку сессии, File → Reload As (Auto/список) и Save As с выбором encoding/BOM/EOL (BOM только UTF-8/UTF-16, EOL As-is/LF/CRLF/CR), при ошибке записи опции откатываются; Settings — страницы Global/Current type/Print (Tab/Shift+Tab), глобальные Syntax/Diagnostics, per-type Syntax/Diagnostics/Tab size/Indent/Virtual space, Margin X/Y и print-строки; приоритет per-file MRU > per-type > master/auto, diagnostics per-type > master, язык diagnostics per-file > per-type > auto; `settings.ini` — mac-совместимый `[syntax]` (`syntax`/`diagnostics` 0\|1, `syntax.<ext>`, `diag.<ext>`) и `[indent]` (`tab.<ext>`, `indent.<ext>=spaces\|tabs`, `vspace.<ext>=1\|0`), read-merge-write сохраняет чужие ключи (`diag_tips`, win `type.*`, `@syntax`), `[print]`-булевы в формате win/mac 0\|1; Find/Replace — `\n`/`\\` в запросе и замене, multi-line find с кареткой по `end_row/end_col`, Find in Selection (Alt+S, STREAM, снимок сбрасывается правкой/сменой документа/панели), Replace All с подтверждением при ≥16, multi-line matches — search only; печать — поля Margin X/Y в Settings; recovery — отдельный этап (решение 16.12), в Т18 не входит; DnD, IME, мультибуферность/вкладки, дочерние процессы — не входят | реализовано 15.12 (план `docs/notes/plan_tty_parity_2026-12-15.md`, аудит E1 — `audit_plan_tty_e1_2026-12-15.md`; тесты `test_tty_app` 201 кейс; финальный Debug **76/76**, strict perf **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic` зелёные); живая приёмка Terminal.app/WSL — за автором |
| Т19 | Recovery в tty (br4), 16.12: полный этап, не minimal/accepted limitation. Контейнер `TCR4` v1 — заголовок (CRC32, timestamp, pid/session_start, path, encoding/BOM/`eol_policy`, `lang`/`lang_manual`, `BrdViewPersist`, disk baseline) + общий core snapshot `BDR4` v2 (`brd_doc_snapshot`); каталог `${XDG_STATE_HOME:-$HOME/.local/state}/bred4/recovery` (0700, файлы 0600, `BRED4_RECOVERY_DIR` — override), claim — `flock` на `<container>.lock` на всю жизнь процесса, scanner пропускает залоченные. Periodic snapshot только для dirty: debounce 3 с, жёсткий максимум 15 с непрерывного набора, лимит 16 MiB (один раз `recovery paused: document >16 MiB`), suspend ≤64 MiB, SIGINT/SIGTERM/SIGHUP и EOF — flush без лимита, SIGTSTP — flush затем suspend; ошибки записи не блокируют выход (stderr после alt-screen / notice после resume), повтор по дебаунсу. Штатные save/discard/reload/New/quit удаляют контейнер (`.done` при неудаче); undo к clean тоже удаляет. Restore — всегда по prompt: requested path (CLI/Open/Open Recent) со совпавшим baseline — `Restore / Discard / Cancel`, разошедшимся/исчезнувшим — `Restore Buffer / Open from Disk / Cancel` (последний скрыт без файла); старт без аргумента — один контейнер `Restore / Discard / Not now`, несколько — список (новейший сверху, `↑/↓`, Enter, `d` с подтверждением, Esc); `File → Recovery...` после Open Recent, menu-only, серый без контейнеров, при dirty — обычный Save/Discard/Cancel. Восстанавливаются текст/EOL, encoding/BOM/`eol_policy`, язык (`lang_manual` побеждает MRU), view и baseline; буфер dirty до первого Save; источник удаляется только после успешной записи собственного контейнера. Cleanup на старте: `.done` подметается, `.tmp` >24 ч и `.bad` >30 дней удаляются, неизвестная версия → `.unsupported`, битое → `.bad`, валидные не трогаются. Не входят: opt-out, worker/fork, win/mac контейнеры, межплатформенный формат, DnD/IME/вкладки | реализовано 16.12 (план `docs/notes/plan_recovery_tty_2026-12-16.md`, аудит `audit_plan_recovery_tty_2026-12-16.md`; тесты `test_tty_recovery` 8 кейсов, `test_tty_app` recovery-кейсы; gate Debug **77/77**, strict perf **2/2**, DebugAsan tty **12/12**, `fs_policy_tty`/`test_hermetic` зелёные); живая приёмка Terminal.app пройдена 16.12 (SIGKILL/SIGTERM/SIGHUP, SIGTSTP через `kill -TSTP` + `fg`, закрытие окна Terminal, два инстанса, restore → Save, Not now, список/меню); WSL — за автором; Ctrl+Z в br4 — Undo (CUA), suspend только внешним SIGTSTP |

**Т10 — уточнение (2026-11-06).** «Известный формат» — TextMate/VS Code грамматики;
движок собственный, без внешнего рантайма. Ручной выбор языка, per-type 3-state и
синтаксис, перенос per-file выбора в MRU/recovery. С 14.11 per-type настройки
различают extension+syntax (`type.<ext>@<syntax>`), поэтому `CMakeLists.txt`,
WinSCP-скрипт и обычный `.txt` настраиваются отдельно. Подсветка отключаема и не ухудшает
ввод. Строка ≥32 КБ или документ ≥16 МБ — упрощённый режим (approx) или без подсветки.
Markdown-списки/emphasis и C#-tuple-паттерны могут подсвечиваться неполно — осознанно;
C/C++ — сделано 2026-11-11 (волна 2, A/B-язык `cpp`); Python — M7.7
(2026-11-12, B+A).

**Статус (2026-12-07):** ярус B — 43 языка (добавлены Nginx, Apache, Samba,
systemd, SSH Config — CONF/INI-сканеры без VM; SystemVerilog, Tcl и Surfer
Script — 04.12, Surfer на CONF-сканере; LS-DYNA и LS-PrePost — 07.12,
deck-сканер без VM; LaTeX — 07.12, A-тир); ярус A (TextMate/Pike-VM) — 31 язык,
включая TS/C#/PowerShell (A7.7, 07.11), C/C++ (волна 2, 11.11), Python (M7.7,
12.11), Registry и CMake (14.11), Shell и Swift (19.11), Diff, Git
Commit/Rebase, Docker и Makefile (20.11), SystemVerilog и Tcl (04.12),
LaTeX (07.12). CSV/SCSV/TSV
обслуживает flat-сканер столбцов в B (без VM, число столбцов не ограничено;
диалект `.csv` выбирается по первой строке). WinSCP — B-тир с автоопределением
по первым строкам. T7.1 (скобки с
учётом строк/комментариев) и пары из `language-configuration` — сделаны (A7.5).
Golden: 33 фикстуры (reg/cmake 100/100, LaTeX 99.71/98.1); VM-perf V4/V5 (11–12.11) ускорили подсветку в ~2 раза на cpp;
V8 (12.11, `first_mask`/nullable/`min_len`) — md 10 МиБ Debug 29.87→10.78 с,
`sample.cpp` 516→434 мс; V9/V2-fin (13.11, fence-family + path-sensitive
`first_mask`) — md 4.77–5.53 с, `sample.cpp` 412–423 мс.
Диагностика: JSON/JSONC/JSONL (+schema), HTML/XML, CSS, CSV/SCSV/TSV,
SystemVerilog, Tcl; Batch/CMD (блоки, `for`/`if`, метки), Registry
(заголовок, секции, типы), INI/Samba/systemd, nginx, Apache, SSH config,
CMake, Dockerfile и Makefile, YAML (tabs/flow), Markdown (fence) и LaTeX
(окружения/математика) — с 07.12.

## Layout и рендер (архитектурные запреты)

| # | Требование | Статус |
|---|---|---|
| Р1 | Лёгкий пред-расчёт layout без DirectWrite (у DWrite расчёт медленный) | v1 |
| Р2 | Запрещён расчёт layout всей длинной строки средствами DirectWrite — только видимый слайс + запас на скролл | v1 |
| Р3 | Запрещён вызов DirectWrite для отрисовки символов по одному — рисовать группами (ранами) по видимому диапазону | v1 |
| Р4 | Word wrap: быстрый расчёт положения скролла (индекс визуальных строк, а не пересчёт всего) | v1 |
| Р5 | Истина раскладки — собственная сетка (cols × cellWidth), DirectWrite используется как производитель глифов; advance'ы принудительно приводятся к сетке | v1 |

## Файлы и кодировки

| # | Требование | Статус |
|---|---|---|
| Ф1 | Бережное обращение с файлом: при сохранении без явных команд/опций не портить оригинальные переводы строк (в т.ч. смешанные), нераскодируемые байты и прочее | v1 |
| Ф2 | Кодировки: UTF-8, UTF-16 (LE/BE), windows-1251, KOI8-R, OEM-866 (кириллица РФ) | v1 |
| Ф3 | Авто-обнаружение кодировок: BOM + эвристики + типы файлов; минимальный набор сразу | v1 |
| Ф4 | UTF-8 + surrogateescape (PEP 383): недекодируемые байты сохраняются как escape'ы U+DC00–U+DCFF и при обратной конвертации выдают те же байты (памятка автора, `docs/legacy/bred4memo_utf8.md`) | v1 |
| Ф5 | Привязка ожидаемых кодировок к расширениям файлов: md/json/yml/yaml → UTF-8 без BOM, bat/cmd → 866, ps1/psm1/psd1/reg/cmake → UTF-8 (современное поведение, BOM не навязывается); единая генерируемая таблица `brd_file_types` (`tools/file_types.py` → `src/core/brd_file_types.{c,h}`, Windows-адаптер — `win_file_type`) питает детект, строку Detected и save-тосты (подсказка детекту для чистого ASCII и при тай-брейке + предупреждение при сохранении в другое, только когда байты реально различаются; идея «Бредовых предложений» bred3); расширение списка и настройка — позже | v1-минимум (M5) |

## Языки и глифы

| # | Требование | Статус |
|---|---|---|
| Я1 | Японский: отображение иероглифов (CJK), ввод через IME не требуется | v1 |
| Я2 | RTL (арабский) — не планируется | нет |

## Тесты

| # | Требование | Статус |
|---|---|---|
| А1 | Большой набор тестов: подмножество «smoke» для постоянных прогонов от регрессий + полный прогон после больших изменений | v1 |
| А2 | Ядро тестируется нативно (портабельные тесты, как в прототипе — `VMemOps` с POSIX-бэкендом) | v1 |
| А3 | Стресс-ассеты: файл в одну строку ~2.3 МБ (`sample_minified.js` из прототипа), emoji/CJK/RI-файлы | v1 |
