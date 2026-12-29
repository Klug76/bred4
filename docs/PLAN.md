# bred4 — план разработки

Контекст: замена notepad (наследник bred2/bred3), с нуля. Провал предыдущего прототипа
(`bred4_deprecated_prototype`) разобран в `docs/legacy/DESIGN_prototype.md`; рабочий алгоритм
рендера доказан экспериментом `d2d_two_lines1`. Требования — `docs/REQUIREMENTS.md`,
архитектура — `docs/ARCHITECTURE.md`.

**Статус на 2026-12-25.** Аудит-этапы 1–6 закрыты: tty safety, recovery
snapshot v2, тест-инфраструктура/Release mac, Win32, документация/провенанс
(10.12) и гигиена/прунинг истории (11.12). Windows-прогон этапов 5–6
зелёный (`test.bat fast` 70/70, `gate.bat` 73/73 + 4/4 perf,
`test_print_win32` 13/13, `test_recovery_win32` 15/15); tty проверен в WSL
(Ubuntu 24.04 и 22.04 — по 63/63), релизный workflow публикует вторым
ассетом Linux-сборку `br4` (ubuntu-22.04, glibc 2.35+).
Реализованы и сданы: Win32 GUI (M0–M8, D3D-бэкенд 19.11), mac GUI (M9),
TTY `br4` (T1–T6, паритетные хвосты Т18 15.12, recovery Т19 16.12), печать
M8.5/M8.6 (Win 02.12, mac 03.12, Win7 GDI 04.12, tty 09.12). Win7 VM ×2
принята 18.12 (GDI-бэкенд, ReleaseStatic, XPS Document Writer: A4/Letter/
landscape/range/color-monо/отмена/1000 стр.; отчёт
`docs/notes/acceptance_win7_print_2026-12-18.md`, стенд `tools/accept_win7`).
Открыты живые приёмки: физический принтер (Win Q10 — у тестера; mac-приёмка
принтера отложена в backlog 16.12 — принтера нет), copies/collate на реальном
принтере, ручная печать/отмена; live GDI `--out` закрыт 18.12 (headless
Microsoft Print to PDF, `exit 0`, 1 страница, `flo exit: 0`).
TUI-приёмка `br4` и tty-recovery пройдены 16.12 в Terminal.app и WSL
(SIGKILL/SIGTERM/SIGHUP, SIGTSTP+`fg`, закрытие окна Terminal, два инстанса;
WSL-находки — `memo/log-windows.md`); WT-direct 16.12 (Windows Terminal 1.25:
реальная мышь, OSC52 → буфер Windows, SIGWINCH, клавиши) — найденный дефект
сплита (мёртвая строка над статусом) исправлен; реальный logout/shutdown mac
закрыт 16.12 (контейнер пережил выход, Restore → Save); живая приёмка `lp` на
CentOS 7 отложена в backlog 16.12 (нет Linux-машины с принтером). Остаточные
P2 Win32-аудита 14.12 (11 пунктов, включая граничный guard clipboard) закрыты
18.12 по плану `docs/notes/plan_p2_remaining_2026-12-18.md` (аудит плана —
`audit_plan_p2_remaining_2026-12-18.md`); `test.bat fast` 75/75, P3 аудита —
backlog. Релиз 0.3.0 опубликован 18.12 (tag `v0.3.0`, ReleaseStatic 78/78,
WSL 65/65, Windows/Linux-ассеты и macOS-артефакт проверены; прогон
release-workflow — `50315816501`). CI core-workflow —
только `workflow_dispatch` (push/PR выключены). Числа ctest — в
«Стратегия тестов». Релизы 0.3.1–0.3.3 опубликованы 21–24.12 (pre-release,
Windows/Linux-ассеты); 0.3.3 — auto-recovery, TTY elevated save и word
classes. Апдейтер из меню (M10) реализован 24–25.12 и принят на HTTPS-стенде;
документы закрыты 25.12, выпуск отложен решением автора — детали и остаток
приёмки в M10.

Принятые решения (2026-10-10):
- Рендер v1 — **HwndRenderTarget** (Direct2D 1.0), минимальная платформа **Windows 7+**.
- D3D11/DXGI/DeviceContext4-бэкенд — позже (M8, сделано 19.11), за vtable-швом
  рендерера, включается по
  возможностям системы (цветные emoji, flip-модель). Оживлённый образец — `d2d_two_lines2`.
- Deliverable-дисциплина: каждый этап заканчивается проверяемыми критериями приёмки и записью
  в журнал `memo/log-<os>.md` (дежурные факты — `memo/facts-*.md`).

Принятые решения (2026-11-06):
- T7 и T10 входят в v1: после M7 идут **M7.5** (парные скобки) и **M7.6**
  (синтаксическая подсветка), затем приёмка v1.
- Определения — TextMate/VS Code грамматики, движок собственный (Pike-VM); captures +
  begin→end heredoc; backrefs/subroutines не поддерживаются (Markdown/C# деградируют).
- C/C++ — первым после v1 (сделано 2026-11-11, волна 2); первая волна: JS/TS, JSON,
  HTML/CSS/XML, INI/Markdown/bat, CSV, C#, PowerShell, PHP.

Порядок этапов — по убыванию риска: ядро текста и рендер-сетка (главные источники провала
прототипа) идут сразу после каркаса, удобства — после.

## M0 — Каркас сборки и пустое окно

CMake (C17, `/W4 /utf-8`) + структура каталогов из ARCHITECTURE §2; манифест
(PerMonitorV2 + common-controls v6, деградация на Win7); пустое top-level окно
(класс `Bred4MainWnd`), тулбар/статусбар-заглушки; C++-обёртка заведена и
компилируется; тестовый раннер (utest.h) с одним тривиальным тестом; сборка через
`build.bat` (cmake) и из VS.

**Приёмка:** пустое окно открывается/закрывается на целевой машине Win10 и на Win7-VM;
`cmake --build` зелёный с `/W4`; тест-раннер проходит; в `memo/` описано, как собирать.

## M1 — Ядро текста (portable, без windows.h)

Перенос из прототипа с тестами: `flo_pool` (+бенч, режимы FLO_DEBUG), `brd_file`
(raw_lines с пер-строчным EOL, детект BOM/NUL), `brd_gap` (пер-строчные gap-буферы),
`brd_doc` (чистые строки → raw, правка через gap, `split_line_at`/`merge_lines_at`,
ленивый декод-кэш), `brd_history` (undo без лимита, коалесцирование, группы,
range-аннотации, no-text ENTER/MERGE). Решение D2 (UTF-32 vs UTF-16) — до начала M2.

**Приёмка:** все перенесённые тесты прототипа (96) проходят + новые на lenient-декод;
нативный запуск тестов ядра работает; бенч flo_pool не хуже прототипа; сборка ядра без
`windows.h` в include-путях (проверяется скриптом).

## M2 — Рендер-ядро «сетка» (наивысший риск)

Порт алгоритма d2d_two_lines1 в структуру редактора (vtable `EditRendererVtbl`,
HwndRenderTarget, identity 96 DPI, снап 1/3 px): измерение cell (`12×'M'`), полная
EAW-таблица, кластеризация (суррогаты/ZWJ/RI/combining), быстрая проверка `< 0x1100`,
слайсинг видимого окна (+запас, порог ~8000 симв., края по кластерам), кастомный
`IDWriteTextRenderer` с переписыванием advance'ов, кластерный кэш на ряд,
**coerced widths** (`cells = max(1, round(w/cell_w))`; заменены 28.10 точной таблицей
покрытия `brd_width_cells`, см. Backlog), каретка по trailing edge,
`pixel_to_col`/`col_to_x`/`col_step`. Ручной выбор шрифта по диапазонам (Win7 —
нет автоматического fallback). Отрисовка содержимого `BrdDoc` без редактирования
(данные — из ассетов, в т.ч. `sample_minified.js`).

**Приёмка:** программный прогон `h_scroll` по 2.3-МБ строке (sample_minified.js) тест-харнессом
— серия позиций `BrdView.h_scroll` → кадры: ни одного layout длиннее слайса (счётчик
дебаг-сборки = 0), кадры в бюджет времени; скроллбары/интерактивный скролл — M3;
в дебаг-логе все `newAdvance` кратны `cell_w`;
ASCII-таблица и ASCII-art не разъезжаются при скролле; CJK и emoji занимают ровно 2 ячейки
(автотест на ассетах foo.txt/frames); клик/каретка попадают в колонку под глифом
(юнит-тесты pixel_to_col/col_to_x на симметрию).

## M3 — Окно редактора: ввод, селекция, скролл

`Bred4EditCtrl`: клавиатура (Char/Enter/Backspace/Delete/стрелки/Home/End/PgUp/PgDn,
sticky goal_cell как доля ячейки), мышь (клик, double-click слово, drag-селекция,
автоскролл выделения за край окна — вертикаль и горизонталь,
колесо: обычное/Ctrl-зум/Shift-горизонталь), `h_scroll` в клетках (пиксели считает
рендер, §8 ARCHITECTURE), grow-sync/shrink-background `max_line_width` (QPC-бюджет),
скроллбары (`GetScrollInfo` SIF_TRACKPOS), селекция кластеро-осознанная с режимами
STREAM/BLOCK с самого начала (BLOCK — прямоугольник в клеточных координатах,
реализация блочных операций — M7/Т12; каретка — визуальная клетка рядом с байтовым
смещением, клетки внутри мульти-клеточных кластеров валидны — E3 закрыл позиции
за EOL, E4 — внутри кластеров;
конвертор байт↔клетка — только кластерная карта M2), crosshair-подсветка строки
и колонки каретки (Т15, опция — инструмент визуальной отладки; заливки рендера
из M2), каретка (вкл. блок-режим overwrite), standard-клавиши через WM_CHAR
(мёртвые клавиши/раскладки — по прототипу).

**Приёмка:** ввод/удаление/undo в многострочном миксе EOL работает (тесты через doc-ядро);
ввод на Win7-VM и Win10; скролл больших файлов (10+ МБ) плавный, без дёрганья `max_width`,
в т.ч. горизонтальный скролл 2.3-МБ строки за скроллбар и Shift-колесо — без фризов;
зум меняет размер шрифта с сохранением позиции каретки; опция crosshair подсвечивает
строку и колонку каретки, следует за кареткой при скролле.

## M4 — Split

Две панели на один `BrdDoc`, независимые `EditorView`; `WM_APP_DOC_CHANGED` синхронно
(SendMessage, range-корректировка курсора соседней панели: однострочный/split-merge/range);
перетаскиваемый разделитель (D4; СДЕЛАНО 2026-11-05: `win_main_split.c`, drag через
линию-превью + отложенный D2D-ресайз после паузы, доля `split_permille` в `settings.ini`).
DPI-изменения пересылаются панелям.

**Приёмка:** правка в одной панели видна во второй немедленно, каретка второй панели
корректно смещается на всех трёх видах правки (тесты + ручная проверка); split работает
на разных-DPI мониторах.

## M5 — Файлы и кодировки: открытие и бережное сохранение

Решения 2026-10-23 (обсуждение плана): детект на весах по слайсу 16 КБ (UTF-8 —
максимальный вес), koi8-r возвращён, UTF-16 без BOM детектится, ext-таблица
(md/json/yml/yaml → UTF-8 без BOM; bat/cmd → 866; ps1/psm1/psd1/reg/cmake → UTF-8),
единая генерируемая `brd_file_types` (`tools/file_types.py`; Windows-адаптер —
`win_file_type`) на детект/строку `Detected`/save-тосты, предупреждения — немодальные тосты,
Reload As — в меню File (клик по статус-бару не делаем), мультиоконность исключена
навсегда (один файл = один процесс = одно окно), File New — всегда UTF-8 без BOM.
UI — на английском языке (локализация в backlog).

**Э1. Пробник диалога — ЗАВЕРШЁН (2026-10-23), механизм выбран**: legacy
`GetOpenFileName` + кастомный шаблон со **stc32-плейсхолдером (ID 1119)** —
стандартное содержимое диалога докается внутрь stc32, правая полоса шаблона =
превью-колонка (Bred4EditCtrl прямо из шаблона), нижняя — строка кодировки
(живой комбо + «Автодетект» + «Определено: …»); растяжка высоты превью — единственный
геометрический код (экранная формула combo.top − preview.top, как в bred3). Отвергнуты:
IFileOpenDialog (неотключаемый системный preview pane; кастом-контролы без событий;
посадка хаком не работает на Win11 23H2 — probe1) и IExplorerBrowser (слишком много
своего кода на оболочку, глючит ресайз — probe3). Пробники: `E:\cpp\work\filedlg_probe1`
(probe2 = выбранный механизм). Preview-режим панели начат в bred4:
`win_edit_set_preview` (скроллбары+гуттер выключены; каретка/мышь — дописать в Ф6).

**СДЕЛАНО 2026-11-18: опция системных диалогов.** `system_file_dialogs`
(default off, `[settings]`, `PREF_FILE_DIALOGS`) включает нативные
`IFileOpenDialog`/`IFileSaveDialog` в `win_dlg_system.{h,cpp}` (C++/COM,
`ole32 uuid`); встроенные шаблоны остаются default. Open имеет
Encoding/Auto-detect и отдаёт `BRD_ENC_AUTO` или выбранную кодировку; Save
инициализирует и возвращает encoding/EOL/BOM; ошибка COM — fallback на
встроенный, путь > `MAX_PATH` — тост и отказ. Наш live preview в системный
Open не встраивается (только shell preview-pane); встроенный Open остаётся
с превью. Системные
диалоги следуют теме Windows, не `dark_theme`; preview-pane не убирается.
Save-контролы Encoding/EOL/BOM добавлены: `Advise` до `Add*`, live-включение
BOM по кодировке через `IFileDialogControlEvents` (реальный ввод; программные
`Set*` события не эмулируют), значения читаются на `OnFileOk`.
Детали и скриншоты — `docs/notes/dark_probe_2026-11-18.md`.

**Кодек (core)**: таблицы 1251/866/koi8-r в существующие ветки `brd_sesc_decode/encode`
(шов заложен в M1; 866/koi8 полные, в 1251 нестандартен только 0x98 → escape).

**Автодетект** (слайс первых 16 КБ, один проход без аллокаций): BOM → своя; иначе
UTF-8-проход: mb = валидные мультибайтовые последовательности, bad = байты, ломающие
структуру (обрыв на краю слайса не считается); bad=0 → UTF-8 (максимальный вес: всё,
что читается как UTF-8, — UTF-8); чистый ASCII не несёт свидетельств — решает
ext-подсказка (bat/cmd → 866, иначе UTF-8); bad>0 при mb≥K·h и bad≤ε·h (h — байты ≥0x80;
пороги тюнятся на корпусе) → UTF-8, битые байты = тусклый `×`; иначе скоринг однобайтовых
{1251, 866, koi8-r} по образцу uchardet nsSBCharSetProber в минимуме: биективная
таблица байт→кодпоинт + частоты русских букв + жёсткие маркеры (псевдографика 866
0xB0–0xDF; типографика 1251 «»—…нбп); ничья → ext-подсказка (bat/cmd → 866) → 1251.
UTF-16 без BOM: доля нулей в чётных/нечётных позициях слайса (сырые логи, старые
экспорты); кириллический UTF-16 без BOM (юниты 0x04xx, нулевой половины нет) — отдельная
ветка по вайтлисту юнитов и доле кириллицы (26.10). Калибровка — тест-корпус (ассеты +
синтетика: 866-арт, 1251/koi8-письма, смешанные, битый UTF-8).

**Preview mode** (win_edit, полноценный — без хаков; решение 2026-10-23 по итогам
Э1-проб): флаг панели для превью-использования в диалоге открытия — каретка не
рисуется и не ставится, ввод/правки мышью отключены, выделение мышью для копирования
и скролл (включая Ctrl-wheel zoom) живут. Хак-субкласс пробника заменить этим
режимом.

**Диалог открытия** (по итогам Э1): выбор кодировки (дефолт — автодетект), превью
первых ~64 КБ в Bred4EditCtrl (preview mode), строка «определено: <кодировка>[, BOM]»,
подсказка при отклонении детекта от ext-таблицы. Открытие: диалог, DnD
(несколько файлов — первый, замена текущего документа с промптом), командная строка
(только имена файлов; ключи — backlog), лимит 256 МБ.

**Бережное сохранение**: нетронутые строки — raw passthrough (смешанные EOL
сохраняются), изменённые — в кодировку файла (escape'ы → исходные байты только при
сохранении в ту же кодировку; в другую — `?` и тост со счётчиком). Диалог Save As: кодировка (дефолт — файла), EOL [как есть|LF|CRLF|CR] (дефолт
«как есть»), BOM (только UTF, дефолт «как было»). Смена кодировки — полная
перекодировка всех строк (raw→decode→encode), точность на уровне символов (обе
таблицы биективны), не байтов. Предупреждения — минимальные тосты (строка над
статус-баром, таймер, стек 2–3): непредставимые введённые символы → замена на `?`,
тост с количеством; escape'ы старой кодировки при смене → замена на `?` + тот же
счётчик; конфликт с ext-таблицей по конечному расширению → тост. Запись через
`TRUNCATE_EXISTING`, не `CREATE_ALWAYS` — сохраняет NTFS-ADS и хардлинки (урок bred3).

**Reload As** (File → «Переоткрыть как ▸»: авто / UTF-8 / UTF-16 LE/BE / 1251 / 866 /
koi8-r; UTF-16 при нечётном размере файла разрешён force — информационный тост,
хвостовой байт показывается escape-маркером `×`; в статус-баре — `×N`/`bin`, новых
load-time тостов нет): повторная загрузка того же пути
без диалога; dirty → промпт; undo сбрасывается; позиция каретки/скролла сохраняется
(clamp по строке/колонке).

**Файловый слой**: меню File (New/Open/Save/Save As/Reload As/Exit; локализация —
backlog); File New — пустой документ UTF-8 без BOM (EOL CRLF); dirty («*» в заголовке);
WM_CLOSE — промпт о несохранённом (для dirty-документа окно перед промптом
восстанавливается и выводится на передний план; при отказе foreground — `FlashWindowEx(FLASHW_TRAY)`;
при открытом модальном диалоге крестик поднимает сам диалог через `GetLastActivePopup`);
завершение сеанса Windows (`WM_QUERYENDSESSION`) —
без модальных вопросов: dirty-буферы тихо пишутся в recovery
(`%LOCALAPPDATA%\Bred4\Recovery`: снимок документа + путь, кодировка/EOL/BOM, каретка/
скролл, геометрия окна), после следующего запуска документы восстанавливаются веером
окон (один документ = одно окно, один сводный тост в первичном окне); повторный запуск
уже открытого файла активирует существующее окно (скрытый маркер `Bred4DocPath`), второго
не создаёт; детект «файл изменён на диске» (размер/mtime при активации и перед
сохранением): поведение на активации задаёт `reload_on_activate` — Auto (default;
молчаливое перечитывание чистого с тостом `Reloaded: <путь>`, для dirty — диалог),
Ask (TaskDialog `Reload` / `Not Now` для чистого, `Reload and Discard` /
`Keep Changes` для dirty) и Toast (тост); конфликт на
Save — TaskDialog `Reload from Disk` / `Save Over` / `Cancel` (default Cancel);
статус-бар: секция «кодировка +BOM», секция «EOL».

**Приёмка (круговые тесты):** open→save-без-правок = побайтовое совпадение на корпусе
тест-файлов (все кодировки, смешанные EOL, кривые байты, unpaired surrogates);
open→правка одной строки→save: байты нетронутых строк идентичны, изменённая строка в
исходной кодировке/EOL; 866-арт: правка соседней строки → арт побайтово цел;
1251 → Save As UTF-8 → последующие Save в UTF-8; детект: корпус 1251/866/koi8 +
битый UTF-8 → UTF-8 (`<xx>`) + UTF-16-без-BOM лог; reload-as без диалога сохраняет
позицию; тосты не крадут фокус; Win7-прогоны выполнены на VM в M8.6 (04.12,
GDI-печать); физические принтеры остаются открытыми.

## M5.5 — MRU последних файлов (О10, раньше M6) — актуально на 2026-11-25

Список до 16 путей в `%LOCALAPPDATA%\Bred4\mru.ini` (`version=2`, секция `[recent]`).
Запись: `used_ft`, `encoding`, `view_flags`, `caret_row/col/cell`, raw-file offsets,
`src_at_eol`/`caret_affinity`, `h_scroll`/`v_scroll`, lang, percent-escaped путь. Позиция —
единый `BrdViewPersist` (source anchor → cell → byte col), тот же блок используют
recovery v3 и reload-anchor. Ключ — абсолютный путь в написании вызывающего на момент
открытия/сохранения (win — `GetFullPathNameW`, tty — `realpath`); идентичность — сравнение
ядра с учётом регистра ФС (простая Unicode-свёртка на NTFS/APFS, байтовое на Linux), при
совпадении запись усыновляет новое написание. Канонизации и проверок существования по
путям списка нет нигде: load/меню/save/forget трогают только свой файл; симлинки, жёсткие
ссылки, 8.3 и NFC/NFD дают отдельные записи осознанно. При показе Open Recent никаких
ФС-вызовов по путям списка, при старте список читается лениво. Файлы на сетевых
и отключаемых носителях не добавляются (класс тома проверяется при открытии); битая
запись удаляется при первом клике с окончательной ошибкой (файл/путь/диск не найден).
Запись атомарная (`.tmp` + `MoveFileExW` с retry) под `Local\Bred4Mru`, read-merge-write;
`win_mru_clear` — намеренная глобальная очистка, `win_mru_forget` — read-modify-write с
сохранением записей другого экземпляра.

**Приёмка:** список переживает рестарт; клик открывает файл и восстанавливает каретку;
записи с USB/сети не появляются; меню открывается мгновенно при отключённом носителе;
`test_mru_win32` зелёный.

## M5.5.1 — кодировка в Recent — актуально на 2026-11-05

В записи `mru.ini` поле `encoding`: `-1` = auto, `0..5` = `BrdEncoding`; допустимость
проверяется реестром `brd_enc_is_valid`. Хранится **запрошенная** кодировка: Auto
остаётся Auto, явный выбор Open/Save As/Reload As сохраняется; детектированное значение
при Auto не фиксируется. Recovery имеет приоритет: при восстановлении снимка кодировка
MRU не применяется, в запись попадает `save_encoding` снимка. Открытие из Recent
передаёт сохранённое значение в `doc_open_with_recovery` вместо `BRD_ENC_AUTO`.

**tty (15.12):** E1 выбрал mac-like actual-семантику — после auto open в MRU
пишется фактическая BOM-resolved кодировка, Open Recent с валидным значением
форсит её, plain Open перезаписывает. Win-семантика «хранить запрошенную»
остаётся win-only; см. `docs/notes/plan_tty_parity_2026-12-15.md`.

## M5.6 — инвариант «не будить диск» в остальном коде

Пути из метаданных больше не открываются: recovery-скан сравнивает сохранённые
канонические строки (`CompareStringOrdinal`), канонизирует только запрашиваемый файл и
только если лексическое сравнение не совпало; `activate_existing` делает лексический
первый проход. Канонический путь документа кэшируется в `DocMeta.canon` (load/save, копия
из recovery-заголовка) — маркер и session-end recovery не открывают оригинал.
Open-диалог: исправлен неинициализированный размер превью, добавлен `OFN_NOCHANGEDIR`,
`lpstrInitialDir` = папка текущего документа. Recovery cleanup выполняется только в
primary-процессе. Политику закрепляет статический тест `fs_policy`; добавлен regression-
тест с recovery-заголовком на несуществующий UNC.

**Приёмка:** `ctest` 26/26; Process Monitor на тестовом диске: старт без файлов,
восстановление dirty-документа, CLI-активация, Open Recent и Open-диалог не открывают
чужие документы; спящий диск не будится до явного действия пользователя.

## M6 — Word wrap (СДЕЛАНО 2026-10-28)

Реализовано в объёме, согласованном при обсуждении: per-view `BrdWrap` (блоки строк +
Fenwick над блоками вместо чистого Fenwick — вставка/удаление строк без пересборки),
жадный word wrap по кластерам с кэшем точек `{cell, byte}`, ресинк правкой, фоновый
скан оценок с QPC-бюджетом (отключается одной точкой — статика bred3), `v_scroll` —
визуальные ряды, `goal_cell` — экранная колонка, `caret_affinity` на точках переноса,
window-wide тоггл (Alt+Z, меню View), пол ширины wrap = 16 клеток (ниже пола панель
снова горизонтально скроллится, как в bred3), BLOCK-селекция недоступна,
MRU/recovery остаются логическими (get_view конвертирует, restore в wrap игнорирует
v_scroll). Детали — ARCHITECTURE §8.

В меню View добавлен window-wide пункт `Show Invisibles` (Ctrl+8): команда панели
передаёт состояние родителю, обе панели переключаются синхронно; галочка обновляется
на смену фокуса и при открытии меню.

Сверх исходного объёма (это был backlog «оптимизация ввода на длинных строках»):
инкрементальные клетки в мутациях (правка больше не ходит всю строку), сдвиг landmarks
правкой и их сохранение при пересборке от нуля, seeded-окно карты для визуального ряда
(кадр не пересобирает карту на каждый ряд), кэш flatten `brd_doc_line_bytes` по
(row, version, gap-позиция), gap-резерв 1/8 для больших блоков, точный пересчёт строки
на стыке кластеров (extend/ZWJ/RI — вставка/удаление комбинирующего или невидимого
символа; иначе кэш клеток завышался до перезагрузки).

**Приёмка:** minified в wrap скроллится без пересчёта раскладки (кадры 7–48 мс Debug
против 16–64 мс в no-wrap; брейки кэшированы, маппинг O(log n)); обычные тексты — тесты
рендера/платформы; переключение не теряет каретку (тест); быстрый путь `< 0x1100`
не затронут (core-тесты/бенч); ctest 29/29.

## M7 — Полировка и «фишки v1»

Таблицы ASCII-графикой (генератор + вставка); статусбар (позиция, кодировка, EOL, размер);
тулбар/меню полностью рабочие (серы пункты недоступных действий — правка бага из
меморандума; иконки — `res/tools24.bmp` из bred3); поиск и замена (Т11: направления,
регистр, целое слово, «по кругу» — по умолчанию выключено, «заменить всё» с
подтверждением; история строк поиска/замены в settings.ini; алгоритм — Two-Way вместо
bred3-БМ; поиск в выделении — сделан Q1 24.11: `BrdFindRange` в ядре, тогл «In selection» в win-виджете, BLOCK запрещён); переход на строку (сделано 18.11, см. ниже); колоночная селекция (Т12:
Alt+мышь/Shift+Alt+стрелки, посегментное копирование — табы целиком `\t`, разрезанные
пробелами, добивка хвостов только при vspace on; вырезание/удаление, печать поверх
прямоугольника = замена на всех строках, Tab/Shift+Tab в зоне отступов — сдвиг блока,
все операции одной undo-группой, недоступна при активном word wrap; модель заложена
крючками в M3); финальный прогон smoke-набора.

**Обязательство по «заменить всё» (из M1):** многострочные вхождения, серия замен — только
bulk-примитивом: собрать все совпадения → пересобрать `BrdLine[]` одним проходом в новый
блок пула → swap handle (измерено: 11/29/59 мс на 1M/2.5M/5M строк) → одна undo-группа,
один content_version. Наивный цикл «нашли → заменили» даёт N × O(rows) memmove (16 ГБ
перемещений на 1M строк × 1000 вхождений) — запрещён. Поиск — по байтам через
`brd_doc_line_bytes` — по ВНУТРЕННИМ UTF-8+escape байтам (файл декодирован при загрузке,
кодировка файла в поиске не участвует); серия чистых строк = непрерывный ран raw_buf →
memmem; паттерн из UI конвертируется UTF-16 → UTF-8 и санируется
(`brd_sesc_sanitize_external`).

**Поиск/замена — СДЕЛАНО (2026-10-31, M7.1).** Core: `brd_search` — точное сравнение
Two-Way (Crochemore–Perrin, мусевский memmem эталон), caseless — Unicode simple fold
(таблица из CaseFolding C+S, `tools/gen_fold_table.py`), целое слово через `brd_word`;
перечисление совпадений вперёд без перекрытий общее для навигации, счётчика «N of M» и
replace-all, один линейный проход на действие. `brd_doc_replace_matches` +
`BRD_OP_REPLACE_SERIES`: одна undo-операция, один `content_version`, одно
series-уведомление (`BrdEditInfo.is_series`, квады `{row,col_before,old_len,new_len,
col_after}`) — серия однострочная (v1), число строк не меняется. Многострочные
вхождения закрыты 25.11: замена — `BrdEditInfo.is_block`/`BRD_OP_REPLACE_BLOCK` (B1),
поиск по шаблону с `\n` — сегментный матчер и спан `BrdFindMatch.end_row/end_col` (B2);
замена многострочного *шаблона* (спан через строки) осталась backlog. Win-панель
догнала 26.11: escape-конвенция `\n`/`\\` в полях, многострочный поиск и замена,
F3 через `brd_edit_find_next` с отложенным `brd_find_count` (счётчик «N of ?»
до досчёта), `Alt+Shift+PgUp/PgDn` для блока. Платформа: виджет
`win_find.c` (оверлей в правом верхнем углу активной панели, комбо с историей 16,
тогглы Aa/ab/↻ — loop включён по умолчанию, кнопка отключает, кнопка ×,
счётчик, тосты, TaskDialog на «заменить всё»; Ctrl+F всегда открывает строку
замены свёрнутой, Ctrl+H — раскрытой, состояние не персистится), per-pane текущее
совпадение, Esc-цепочка через `BRED4WM_ESCAPE`, settings.ini v4 (`[find]`/`[replace]`,
опции, паттерн пишется и при безрезультатном поиске; v3 отвергается — формат
сброшен ради нового дефолта loop). Клавиши: Ctrl+F/Ctrl+H,
F3/Shift+F3. Приёмка: Debug ctest 33/33, DebugAsan 33/33; бенч `bench_search`
(Debug): memmem 2.3-МБ строка 0.79 мс, периодический worst case 1 МБ 5.1 мс,
find_search 10 МБ (455 903 совпадения, fold + счётчик) 92 мс, replace-all 10 МБ
(455 903 замены + undo) 2.3 с — числа зависят от числа вхождений (Debug; Release не
мерился); кириллица 1251/866/UTF-8 покрыта тестами. Reveal совпадения
(`ensure_match_visible`, после caret-reveal): короткое совпадение показывается
целиком, даже когда h_scroll оставил слово левее/правее края; длинное — каретка +
~8 клеток (`MATCH_PEEK_CELLS`) у каретки; wrap — те же правила в визуальном ряду
(или оба ряда переноса), совпадение выше экрана — fallback на caret-reveal.
**Перекрытие виджета** (2026-10-31; поведение изменено 2026-11-06):
авто-переезд в свободный угол — опция Settings → Application
(`settings.ini` → `find_avoid_occlusion`, default 0). По умолчанию виджет,
как в VSCode, стоит на месте и тускнеет до 75%, если перекрывает совпадение.
Контракт `win_edit_match_rect` + `find_avoid_occlusion` в `win_find.c`, вызовы
на поиск/замену/открытие/смену панели/ресайз/DPI/wrap-скан; скролл и раскладка
панелей не меняются, см. `docs/notes/handoff_find_occlusion.md`. Виджет
полупрозрачен (75%, `WS_EX_LAYERED` + `find_update_alpha`) без фокуса и над
совпадением.

**Меню, контекстное меню и тулбар — СДЕЛАНО (2026-11-04).** Меню File/Edit/Search/View;
пункт Debug с устаревшим сканом `assets` удалён. Edit: Undo/Redo, Cut/Copy/Paste/Delete,
Select All с серыми недоступными пунктами; View: Show Line Numbers (скрывает gutter,
оставляя 1px inset) и Split View с галочкой. Контекстное меню
панели повторяет Edit (правый клик ставит каретку в точку клика, Shift+F10/VK_APPS — у
каретки); в preview-панели диалога открытия меню нет. Тулбар (`win_toolbar.c`): 11 кнопок
по иконкам `res/tools24.bmp` (24px, кнопки 32px при 96 dpi), Open — кнопка с MRU-дропдауном,
Paste обновляется по `WM_CLIPBOARDUPDATE`, Undo/Redo/Save/Cut/Copy и Wrap синхронизируются
с панелью; при смене DPI тулбар пересобирается с масштабированными иконками. Недоступные
действия серятся, а не скрываются; новые Edit-команды не добавлены в HACCEL, чтобы не
отбирать Ctrl+Z/C/X/V/A у поля ввода виджета поиска. Help → About — TaskDialog с именем и
версией; на пустом документе серые Select All, пункты Search и кнопки Find/Replace тулбара.
**Settings — СДЕЛАНО (2026-11-05; Apply — 2026-11-14; Indentation — 2026-11-16):** модальный диалог `win_dlg_settings` (слева список
разделов, справа дочерние страницы): Application (`reload_on_activate`: Auto (default) /
Ask / Toast, `Show line numbers`, `Highlight matching brackets`, `Syntax highlighting`,
`Dark theme`, font size; сохраняются в `[settings]` settings.ini) и
Current type (`.txt (default)` или ext файла): syntax policy Auto/On/Off + язык,
группа Indentation (`Tab size` 1…16; `Indent` Auto/Spaces/Tabs; `Virtual space`;
`[indent]` `tab.`/`indent.`/`vspace.<ext>@<syntax>`) и
группа Diagnostics (`Highlight errors`, `Show error tooltips`; `[diagnostics]`). Кнопки
Apply/OK/Cancel: Apply применяет и сохраняет не закрывая диалог, OK — финальная дельта,
Cancel отбрасывает изменения после последнего Apply (применённое остаётся).

**Переход на строку — СДЕЛАНО (2026-11-18).** Search → Go to Line... (`Ctrl+G`,
акселератор кадра): модальный диалог с номером строки 1-based; текущая строка
подставлена и выделена, диапазон показан в label. Пустое/нечисловое поле не
закрывает диалог, 0 и слишком большое число молча клампятся в `[1, line_count]`.
Каретка ставится в байтовый col 0, stream-выделение и BLOCK-ось схлопываются,
виртуальная позиция сбрасывается, goal пересчитывается; reveal и статус-бар —
общим `finish_caret`. Под wrap цель — логическая строка документа (нумерация
gutter), reveal сам маппит её в визуальный ряд. Правки документа и undo-записи
нет; применяется к активной панели, соседняя панель split не синхронизируется.
Реализация: `win_edit_goto_line` (`win_edit_ctl.c`), диалог
`win_dlg_goto.c`/`IDD_GOTO_LINE`, тесты `Edit.GotoLine*` в `test_edit_win32`.

**Приёмка:** ASCII-таблица
вставляется и выровнена; поиск/замена корректны на кириллице в 1251/866 и UTF-8,
«заменить всё» на 10+ МБ файле без фризов; блочная селекция на строках разной длины:
форма прямоугольника сохраняется в буфере (хвосты добиты пробелами), печать поверх
заменяет на всех строках, Ctrl+Z откатывает операцию целиком, при активном wrap блок
недоступен;
все пункты меню либо работают, либо недоступны явно; smoke-набор зелёный.

## M7.5 — Парные скобки (T7)

**СДЕЛАНО (2026-11-06).** Core `brd_bracket`: скобка под кареткой (байт в `col`, затем
`col-1`), вложенность по однотипным скобкам, лимит 256 КБ / 4096 строк (превышение =
«пары нет»). Наборы пар зашиты в `brd_bracket.c` (JSON `{}[]`, CSV/Plain — нет, прочие
`()[]{}`) — вендоринг `language-configuration` в H4 заменит таблицу. Кэш в `EditState`
по `(doc_id,content_version,row,col)`, пересчёт в `set_caret`/`set_doc`/`DOC_APPLY`;
результат — `BrdView.brk_*`. Рендер — две заливки `BRD_FILL_BRACKET` (wrap-aware через
`brd_wrap_row_of_cell`), кисть `COL_BRACKET`, ниже селекции. Настройка
`highlight_brackets` (default on) в `[settings]` + чекбокс Application.
T7.1 и пары из `language-configuration` — A7.5 (сделано 2026-11-07).

**Приёмка:** пара подсвечивается мгновенно; лимит не фризит мега-строку; wrap/split;
toggle; core/win32-тесты (`test_brd_bracket`, `render.bracket_fills`,
`Edit.BracketHighlightFollowsCaret`).

## M7.6 — Синтаксическая подсветка (T10)

**СДЕЛАНО (2026-11-07; волна 2, VM-perf и CSV-flat — 2026-11-12; Python (M7.7) — 2026-11-12; V9/V2-fin — 2026-11-13; reg/CMake/WinSCP — 2026-11-14; Shell/Swift — 2026-11-19; Diff/Git/Docker/Make — 2026-11-20; SystemVerilog/Tcl/Surfer — 2026-12-04; LS-DYNA/LS-PrePost — 2026-12-07; LaTeX — 2026-12-07).**
B — 43 языка (JSON, INI, BAT, CSV, HTML, JS, TS, C#, PS, CSS, XML, MD, PHP,
YAML/Unity, ShaderLab, HLSL, Haxe, AS3, C/C++, SCSV, TSV, Python, Registry,
CMake, WinSCP, Shell, Swift, Diff, Git Commit, Git Rebase, Docker,
Makefile, Nginx, Apache, Samba, systemd, SSH Config, SystemVerilog, Tcl,
Surfer Script, LS-DYNA, LS-PrePost, LaTeX); A — 31
(те же без CSV/SCSV/TSV/WinSCP/Surfer Script/LS-DYNA/LS-PrePost: CSV-семейство
обслуживает flat-сканер столбцов в B, WinSCP, Surfer, LS-DYNA и LS-PrePost —
B-тир; новые серверные конфиги — тоже B-тир). A — TextMate/Pike-VM с watermark/`pad`/
фоном/капами, B — фолбэк для длинных строк и отказа A. H4 (реестр/sniff,
`lang` в MRU/recovery, UI, тема) и T7.1 — A7.1–A7.5; A7.7 (A-таблицы TS/C#/PS)
и A8 (trie/AC, память MD, мега-строки) закрыты 07.11. VM-perf 11–13.11:
V4 — обратный матчер bounded lookbehind (Debug ×2.05/×2.31), V5 — канонизация
possessive; **V8** (12.11) — `first_mask` проходит `\G`, явная nullable и
`min_len`-префильтр (блоб v2): md 10 МиБ Debug 29.87→**10.78 с**, `sample.cpp`
516→**433.6 мс** (`docs/notes/lex_vm_prefilter_2026-11-12.md`); **V9 + V2-fin**
(13.11) — fence-family (одна запись вместо 62 begin'ов, блоб v3) и
path-sensitive `first_mask` с run-skip в paragraph: md 10 МиБ Debug
10.78→**4.77–5.53 с**, `sample.cpp` 419.6→412–423 мс, `brd_doc.c`
571.9→545–570 мс (`docs/notes/md_fence_fastpath_2026-11-13.md`). Release
`sample.cpp` 130.9 мс, `brd_doc.c` 167.2 мс (×4.96/×4.37 к baseline V1; до V8).
Golden 69/69 (33 фикстуры): cpp 99.44/98.4, MD 100/93.9, PHP 100/99.6,
Python 99.12/99.7, Shell 99.35/98.1, Swift 98.40/97.7, Git Commit
99.01/100, Git Rebase 98.64/100, Docker/Make/Diff 100/100, Registry/CMake
100/100, LaTeX 99.71/98.1, остальные 100/100. Остаток — **A9**: финальные доки (сделаны 12.11) и ручная
GUI/Release-приёмка по указанию автора; V6 — backlog.

Определения — TextMate/VS Code грамматики (исходники в `tools/grammars/` + сгенерированные
таблицы). Движок — bytecode Pike-VM: lookahead + bounded lookbehind (≤16 Б), `\G` =
scan-start, фон контекста из `contentName`/`name`, captures (суб-спаны), begin→end heredoc
(PHP); backrefs/subroutines не поддерживаются (Markdown/C# деградируют); trie/AC для
крупных литеральных альтернатив обязателен (r5: 4.7 µs/попытка без него). Документ:
состояние u16 в `BrdLine.pad`, watermark `lex_valid_to`, `brd_doc_touch_content`; спаны
эфемерны; фон-скан по шаблону `max_scan_*`; ярусы authoritative/approx, капы 32 КБ/16 МБ,
gap-first, sync-кусок ~50 мс. Первая волна: JS/TS, JSON, HTML/CSS/XML, INI/Markdown/bat,
CSV, C#, PowerShell, PHP (вложенные HTML↔JS/CSS, PHP↔HTML, Markdown fences). UI: per-type
3-state + синтаксис, кнопка-иконка Syntax ▼ и View → Syntax; MRU/recovery `lang`.

**Два яруса (решение 06.11).** Ярус B — отдельный упрощённый построчный C-лексер по
per-language таблицам (комментарии, строки, числа, ключевые слова; без
lookaround/backrefs/`while`/captures), `BrdLine.pad` не пишет, состояние — байт на
строку. Он даёт цвета видимого кадра, approx длинных строк и качество 80–99% уже в
первой поставке; **50 МБ/с — гейт яруса B**, таблицы per-language. Ярус A —
TextMate/Pike-VM (точность, watermark, фон-скан) — следующим этапом; переход B→A
меняет только цвета. Порядок: B-only вертикальный срез (core `brd_lang`/`brd_lex` +
style-plumbing рендера + расширение → язык), затем A.

**Приёмка:** видимые строки ≤2 мс Debug; инкремент ≡ полный релекс (property-тест, A);
ввод p95 не хуже текущего; +2 Б/строку (A); **B**: Release ≥50 МБ/с, Debug ≥10, approx
8 КБ ≤1 мс, качество ≥80% и кадр ≤2 мс на всей волне; **A**: покрытие vs
`vscode-textmate` ≥99% на JSON-подобных, ≥95% на XML/INI; off-switch; ручная приёмка.
Бенчи/эталон — `lex_probe1` (r1/r4/r5/r3/b_runtime).

## M7.7 — Python (B+A)

**СДЕЛАНО (2026-11-12).** В pinned-коммите VS Code `90ca413d` взята встроенная
грамматика `extensions/python` — MagicPython (MIT, MagicStack; `MagicRegExp`
не вендорен — MagicPython его не включает);
B-таблица (комментарии `#`, ключевые слова/builtins, тройные кавычки с
состоянием `LS_MLTRIPLE`), A-блоб 29 247 Б comp / 158 440 raw (479 программ,
19 backref, 0 skip/approx), расширения `.py/.rpy/.pyw/.cpy/.gyp/.gypi/.pyi/
.ipy/.pyt`, файлы `SConstruct`/`SConscript`, shebang. Markdown-грамматика
встраивает `source.python`, поэтому md-блоб перегенерирован (Python в
```` ```python ```` fence; 1 433 808 comp / 6 452 072 raw), `markdown.gold`
пересобран — 100/97.0 без изменений.
Golden vs
vscode-textmate: 99.12 % agree, 0 FP, 17 FN, class 99.7 % (FN — escaped
triple-quote и `meta.member.access` на `.upper()`); Debug-профиль 157 строк
4.0 мс. Тесты: `lex.lang_from_path`, `LexFixture.python_triple_quote`,
`lex_a_tables.python`, `lex_a_golden.python`, `lex_a_golden.coverage`.
Ручная GUI/Release-приёмка Python — за автором; handoff —
`docs/notes/handoff_lex_md_2026-11-12.md`.

## M7.8 — Shell и Swift (B+A)

**СДЕЛАНО (2026-11-19).** В pinned-коммите VS Code `90ca413d` взяты
`extensions/shellscript` (`source.shell`, `shell-unix-bash.tmLanguage.json`,
56 КБ) и `extensions/swift` (`source.swift`, `swift.tmLanguage.json`, 133 КБ),
MIT; `language-configuration` перенесён в `langdefs.py`. B-таблицы: sh —
комментарий `#`, ключевые слова (`if/then/case/esac/...`); Swift — `//` и
`/* */`, ключевые слова и типы, `F_TRIPLE` для `"""`; в мега-строках SH
красит `$VAR`/`${...}`/`$1/$?`, Swift — `@Attribute`. A-блобы: sh 18 065 comp /
97 182 raw (62 состояния), swift 188 578 comp / 834 032 raw (136 состояний,
286 backref); skip — только неопределённые в самих грамматиках include
(`#arithmetic_dollar`, `#constraint`, `#member-references`) и 6 дублей
PCRE-callout в Swift. Расширения `.sh/.bash/.zsh/.ksh`, файлы
`.bashrc/.zshrc/.profile`, shebang; Swift — `.swift`. Markdown встраивает
`source.shell`/`source.swift`, поэтому md-блоб перегенерирован (1 647 485 comp /
7 385 728 raw): ```` ```bash ```` теперь красится shell-классами, из-за чего
class-метрика markdown 97.0→94.8 при agree 100%. Golden: sh 99.35/98.1
(FN — heredoc), swift 98.40/97.7 (FP — разделители интерполяции `\(...)`:
oracle сбрасывает `meta.embedded.*`). Oracle снят локально
`tools/gen_lex_a_oracle.js` (Node внутри VS Code, vscode-textmate 9.3.2).
Тесты: `lex.lang_from_path`, `lang_sniff`, `lex_a_tables.sh/swift`,
`lex_a_golden.sh/swift`, `lex_a_doc.incremental_sh/swift`, tier-B мега-строки.
Семплы для ручного просмотра — `assets/lex/scripting/sample.sh`,
`assets/lex/programming/sample.swift`.

## M7.9 — Diff, Git Commit/Rebase, Docker, Makefile (B+A)

**СДЕЛАНО (2026-11-20).** В том же pinned-коммите `90ca413d` вендорены
`extensions/diff` (`source.diff`), `extensions/git-base` (`text.git-commit`,
`text.git-rebase`; exec-строки встраивают `source.shell`), `extensions/docker`
(`source.dockerfile`) и `extensions/make` (`source.makefile`), MIT.
Фикстуры: `diff.diff`/`COMMIT_EDITMSG`/`git-rebase-todo` из
`highlighting-tests` + синтетические `docker.dockerfile`/`make.makefile`.
A-блобы: diff 2 308 comp / 9 384 raw, git_commit 3 363 / 13 848,
git_rebase 18 584 / 98 958 (shell инлайнится для `exec`), docker 1 126 /
4 824, make 6 363 / 29 724. B-тир: diff — plain без keywords; git-commit —
plain c `#`; git-rebase — `#` + keywords `pick/…/merge`; docker
переиспользует `BRD_LEX_MODE_SH` (`$VAR`/`${...}`, `F_ICASE` keywords);
make — plain, `#`, `F_ICASE` keywords. Детект: `.diff/.patch`,
`COMMIT_EDITMSG/MERGE_MSG/TAG_EDITMSG/NOTES_EDITMSG`, `git-rebase-todo`,
`.dockerfile`/`Dockerfile`, `.mk/.mak/.mkfile/.dsp` +
`Makefile/GNUmakefile/BSDmakefile/Makefile.txt`, shebang make.
Markdown встраивает все четыре scope'а — md-блоб перегенерирован
(1 658 252 comp / 7 430 664 raw), markdown golden без изменений.

**Фикс движка (генератор):** `[^\]$`-ends (makefile target/recipe) съедают
LF строки, после чего `$`-assert в VM проверялся против line_end и
проваливался — контекст target утекал и все следующие строки кодировались
как prerequisites (make golden 89.40, «всё серое после первой цели»).
Вендоренная грамматика переписана на эквивалентный zero-width end
`(?!\)$` (та же семантика, LF не съедается) — make 100/100, регрессий
нет. Общий фикс VM-assert `$`-после-`
` не делался: он ломал markdown
fence-family (129→104 спана).

**Метрики:** diff/docker/make 100.00/100.0; git_commit 99.01/100 (FP —
invalid-подсветка длинной summary); git_rebase 98.64/100 (FP — наш движок
применяет shell-include внутри match-captures, vscode-textmate 9.x — нет;
проверено контрольно-позитивным тестом markdown-fence, где content-level
include работает).

**Кап меню Windows:** 64 слота (`IDM_VIEW_SYNTAX_FIRST..+63`), занято 37;
новые языки добавляются в конец enum без расширения капа
(`win_main_internal.h`).

## M8 — D3D-бэкенд (опциональный)

За тем же `EditRendererVtbl`: D3D11+DXGI flip+`ID2D1DeviceContext4` (образец —
оживлённый `d2d_two_lines2`), QI-детект возможностей, цветные bitmap/COLR-глифы,
обработка потери устройства, ресайз через ResizeBuffers; A/B-замер CPU с HwndRT на
скролл-бенче; переключение бэкендов опцией.

**Приёмка:** на Win10/11 emoji цветные, сетка не нарушена (те же тесты кратности advance);
потеря устройства переживается; A/B-числа записаны в `memo/facts-windows.md`; на системах без D3D11 —
автоматический откат на HwndRT.

**Срез 1 — СДЕЛАНО 2026-11-19.** `BrdRenderTarget` в `win_d2d_wrap` —
непрозрачный объект-цель (Hwnd/WIC/D3D), выбор бэкенда process-wide
(`brd_render_set_backend`; default D2D для тестов, приложение просит AUTO
после настроек). D3D11+DXGI flip + `ID2D1DeviceContext4` живут в том же
C++ TU, который компилируется с Win10-дефинишенами
(`_WIN32_WINNT=0x0A00`, `NTDDI_VERSION=NTDDI_WIN10_RS2`), интерфейсы —
только runtime QI: на Win7/без DC4 — откат на HwndRT. Реализованы
создание, resize (`ResizeBuffers`), present, классификация device-loss
(`DXGI_ERROR_DEVICE_REMOVED/RESET`), PNG-путь сохранён (WIC-цель).
Импорт-аудит: d2d1/DWrite/d3d11 (`D3D11CreateDevice`), без dxgi.dll и
Win10-only экспортов. Тест `render.backend_targets_and_color_capability`
(создание на дочернем окне, как у панелей; `BRED4_EXPECT_D3D=1` требует
D3D-цель), `test.bat full` 52/52, `gate.bat` perf 3/3. Дальше — срез 2:
`FONT_EMOJI` + `TranslateColorGlyphRun`/`DrawColorBitmapGlyphRun`/COLR с
клипом по кластеру. План — `docs/notes/plan_m8_d3d_2026-11-19.md`.

**Срез 2 — СДЕЛАНО 2026-11-19.** Слот `FONT_EMOJI` (Segoe UI Emoji →
Symbol → UI; на нецветной цели порядок обратный, HwndRT-картинка
прежняя) для `U+1F000..1FAFF` и `U+2600..27BF`; шрифты выбираются после
создания цели, при смене возможностей цели пересобираются. Цветной
кластер рисуется отдельным под-раном через
`IDWriteFactory4::TranslateColorGlyphRun`: bitmap-слои —
`ID2D1DeviceContext4::DrawColorBitmapGlyphRun`, COLR — `DrawGlyphRun`
цветом слоя, SVG — монохромный контур; всё под
`PushAxisAlignedClip` по прямоугольнику кластера, сетка сохраняется.
PNG-дампы остаются монохромными (WIC-цель). Проверка: весь
`test_render_win32` (69 тестов) под `BRED4_RENDERER=d3d` зелёный, лог
`target=d3d` + `font slot 3: 'Segoe UI Emoji'` + `color: color glyph
layers drawn`; на D2D — Symbol, `test.bat full` 52/52, `gate.bat` perf
3/3. Срез 3: `[settings] renderer`, пункт Settings, A/B-замер, ручная
приёмка emoji.

**Срез 3 — частично 2026-11-19.** Ключ `[settings] renderer=auto|d2d|d3d`
(`WinRenderBackend`, default Auto; `win_main` маппит его в
`brd_render_set_backend` до создания окон), тест
`PrefsFixture.RendererRoundTrip`. A/B на `sample_minified` (Debug,
скрытое окно, draw + EndDraw/Present): wrap-скролл median 33.35 → 2.66 мс,
range-edit 33.36 → 1.39 мс, row-end caret 0.46 мс в установившемся режиме
(worst 2.15), thumb-drag worst 23.21 → 19.15 мс, холодный wrap-кадр
314.9 → 257.4 мс. Пункт Settings (перезапуск приложения для смены) и
ручная приёмка emoji — после визуальной приёмки; пока ключ правится в
`settings.ini`.

**Пункт Settings — СДЕЛАНО 2026-11-19** (вместе с ре-дизайном диалога,
см. backlog «Settings dialog UI»): `renderer` — radio-строка
Auto/Direct2D/Direct3D на вкладке General с пометкой «Takes effect
after restart.»; apply только persist, смена бэкенда — после
перезапуска. Гейт: Debug 52/52 + perf 3/3; живая приёмка диалога —
пройдена 19.11 (CUA): вкладки, Apply/dirty, смена renderer + перезапуск
(`target=d2d`/`d3d`), тёмная тема live.

**Release-гейт и Release A/B — СДЕЛАНО 2026-11-20.** `gate.bat release`
(чистая сборка под /WX, 52/52 + perf 3/3), `test.bat full Release`
52/52. A/B на Release (perf-тесты, `BRED4_RENDERER=d2d/d3d`, то же
скрытое окно): wrap v_scroll median 16.66 → 1.77 мс, range-edit
16.72 → 1.02, row-end caret 16.6 → 0.31, h_scroll median 16.66 → 9.48,
two-pane keystroke worst 33.09 → 16.78; thumb-drag (8.51 ↔ 9.16) и
cold-кадры — паритет. d2d-кадры в Release упёрлись в floor ~16.6 мс
(throttling DWM), d3d — под floor: вывод Debug-замера подтверждён.
Импорт-аудит Release: без dxgi.dll и Win10-only. Остаток этапа:
Win7-VM/Win10-стенд, реальный сброс драйвера, A/B на видимом окне
(опционально).

**Приёмка emoji — 2026-11-19.** Живой запуск Debug: 🚀, ❤️, ZWJ-семейство
цветные, сетка 2 клетки, клип по кластеру без наездов, Maximize
(`ResizeBuffers`) переживается; лог `target=d3d` + `font slot 3: Segoe UI
Emoji` + `color: color glyph layers drawn`; закрытие по PID, `flo exit: 0`.
Флаг-пара RI рисуется двумя RI-глифами (лигатуры флага нет — как и в
монохроме). Найден и исправлен дефект диспетча: `DWRITE_GLYPH_IMAGE_FORMATS`
— битовые флаги, COLR-слой приходит как `TRUETYPE|COLR` (0x5), `switch`
по одиночным значениям уводил его в монохромную ветку; теперь проверки
битов (bitmap-набор → `DrawColorBitmapGlyphRun`, чистый SVG → контур,
иначе цвет слоя/ink). Остались пункт Settings и проверка потери
устройства.

  Keycap/VS16: слот выбирался по первому кодпоинту, и `1️⃣`/`#️⃣`/`©️`
  (ASCII-база + VS16/`U+20E3`) шли в base-шрифт без цвета. На цветной
  цели слот теперь учитывает следующий кодпоинт (`FE0F`/`20E3`) и уводит
  кластер в `FONT_EMOJI`; на монохромной целью правило выключено, картинка
  HwndRT прежняя. Живая проверка `assets/render/foo3.txt` — keycap-строка и
  `©️` цветные, сетка 2 клетки; render-набор 69/69 на D2D и D3D,
  `test.bat full` 52/52, гейт зелёный.

  Флаги RI: системные шрифты Windows флаг не лигатят — зонд DWrite дал
  2 RI-глифа у `Segoe UI Emoji`/`Symbol`/`UI` и 0 лигатирующих среди всех
  231 семейства. Решение автора 19.11 — шрифт не вендорить, RI-буквы
  остаются; флаги возможны только с Twemoji Mozilla (COLR, ~2 МБ,
  CC-BY) или Noto Color Emoji (CBDT, ~10 МБ, OFL) и приватным font
  collection — отдельный этап при желании.

  Косметика (19.11): цветной кластер рисуется естественными advances и
  центрируется в зарезервированном слоте (`(slot − run)/2`, клип по
  слоту); ядро и сетка не меняются. Лигатуры вроде `🏳️‍🌈` встают по
  центру резерва, нелигатящееся семейство почти не двигается; проверено
  живьём на foo3, тесты 69/69 на D2D/D3D, полный набор и гейт зелёные.

  Handoff этапа — `docs/notes/handoff_m8_d3d_2026-11-19.md`.

## M8.5 — Печать (frontend B; план 2026-12-01; реализовано 02.12, mac 03.12, tty 09.12; принято частично)

Печать документа через системный WinRT print UI (frontend B, решение
автора 01.12 по итогам проб A/B — планы/отчёты
`docs/notes/plan_print_probes_2026-12-01.md` (§12 — решение, threading),
`print_probe_a_2026-12-01.md`, `print_probe_b_2026-12-01.md`;
контракт/тексты — `docs/notes/design_print_threading_2026-12-01.md`,
архитектура — `docs/ARCHITECTURE.md` §13).

**Слои:** core `brd_print` (C17, без `windows.h`: `BrdPrintGeom`,
`BrdPrintStyle`, `BrdPrintPageRange`, `BrdPrintLayout` — снапшот с
собственным `BrdWrap`, ключ `(content_version, geom)`) → painter (Win32 —
command list поверх общего D2D row/glyph engine, без второго
layout/glyph-кода) → WinRT-frontend (печатный TU с per-TU Win10-дефайнами
по образцу `win_d2d_wrap.cpp`; `IPrintManagerInterop` по окну; рантайм-гейт:
нет фабрики → пункты печати неактивны, загрузка exe не страдает —
импорты WinRT идут через `api-ms-win-core-winrt-*`). Win7 (М8.6, СДЕЛАНО
2026-12-04): второй бэкенд `win_print_gdi*` на GDI — своё окно печати
(IDD_PRINT + превью) и классический `PrintDlgExW`, общий core-снапшот;
диспетчер `win_print.c` выбирает бэкенд раз на процесс (`BRED4_PRINT_BACKEND`
форсирует) — публичные `win_print_*` не меняются.

**Срез 1 — СДЕЛАНО 2026-12-01.** `src/core/brd_print.{h,c}` + 
`tests/test_brd_print.c` (11 кейсов, fast/ctest 56/56). Контракт:
`brd_print_layout_create(doc, geom, hooks)` (с шага 1 пост-аудита —
`+ vmem`, клон в приватном FloPool, см. ниже) — клон документа через
`brd_doc_snapshot`/`brd_doc_from_snapshot` (иммутабельная материализация,
пул-колбэки никогда не трогают исходный doc) + wrap-замер всех строк
через `brd_wrap_scan_step` (caps 256 строк / 65 536 кластеров на шаг,
хуки прогресса/отмены между шагами); `rows/page_count/row_at`
(строгие границы, последняя страница — остаток ceil, без clamp'а
`visual_to_row`); пустота — по Σ `brd_doc_line_len` (не `text_bytes`,
который включает EOL). Аудит-находка: `brd_doc_close` не освобождает
`doc->file` — cleanup берёт файл ДО doc_close (use-after-free ловили
живьём на Debug-CRT: 0xDDDD-заливка). План/аудит:
`docs/notes/plan_m8_5_print_core_2026-12-01.md`,
`audit_plan_m8_5_print_core_2026-12-01.md`. Срез 2 (painter A5) —
command list на реальном engine + accessor байтов клона для painter'а.

**Срез 2 — СДЕЛАНО 2026-12-01.** `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}`
(painter-машина: print device на задачу, command list на страницу,
footer `N / M`, mono/color, спаны как контракт фронта; per-TU Win10
дефайны), bridge `brd_d2d_cmdlist_target_*` в `win_d2d_wrap`, core
accessors `brd_print_layout_geom/line_bytes`, `BrdDisplayCluster`
получил `first_cell/cells` (painter без doc-доступа), общий
`render/win_edit_fonts.h`, объектная библиотека `bred4_print_objs` (без
WinRT) + тест `test_print_win32` (12 кейсов: build-тождество с экранным
build, escape-политика, footer, partial-страница, determinism replay,
mono/color, job begin/add/close/cancel против in-memory фейка — XPS-OM
writer → реальный OPC-пакет; fast 57/57, gate 58/58, импорт-аудит
WinRT clean). План/аудит/факты:
`docs/notes/plan_m8_5_print_painter_2026-12-01.md`,
`audit_plan_m8_5_print_painter_2026-12-01.md`, `memo/facts-windows.md`
блок «Print painter M8.5 срез 2».

**Срез 3 — WinRT-frontend:** `PrintManagerInterop::GetForWindow` +
`ShowPrintUIForWindowAsync` (возвращает `IAsyncOperation<bool>`), source
(`IPrintDocumentSource` + `IPrintDocumentPageSource` +
`IPrintPreviewPageCollection`; preview через
`IPrintPreviewDxgiPackageTarget::DrawPage` по ленивым `MakePage`), печать
через `CreatePrintControl`/`AddPage`/`Close` в системный job target;
тумблеры B&W/Page numbers (`CreateToggleOption` + `OptionChanged`),
A4-default (`put_MediaSize(IsoA4)` до показа UI), диапазоны
(`PageRangeOptions` `Allow*` + чтение `CustomPageRanges`, INT32).
Threading-контракт — `design_print_threading_2026-12-01.md` §5:
`PrintJobContext` на shared_ptr (колбэк берёт локальную копию на входе),
иммутабельный `BrdPrintStyle` (атомарная замена), единый токен отмены
(системный Cancel + content_version mismatch + teardown), teardown по
трём дверям (`Completed`/закрытие окна/таймаут), `Close` и `Cancel()` —
вне UI-потока. Печать в рабочем потоке: `Close` блокирующий (9.8 с на
100 стр. в Probe B). `File → Print` без `File → Print Preview` (пункт
удалён — preview живёт в системном flyout, решение 01.12).

**Срез 3 — СДЕЛАНО 2026-12-02.** `src/platform/win32/win_print.{h,cpp}`
(WinRT-frontend, per-TU Win10-дефайны; 5 функций combase резолвятся
через `GetProcAddress` — в exe ни одного api-ms-win-core-winrt-*/
combase/runtimeobject-импорта, Win7 грузится как раньше, пункт печати
серый из `win_print_available()` только там, где нет ни WinRT, ни GDI-бэкенда
(с М8.6 Win7 печатает через GDI); `win_print_spans.{h,c}` (pure C:
lex-спаны клона, whole-line ≤32K раз на страницу + per-slice мега-строки,
scoping `BrdPrintSpanStyle.line`, painter фильтрует per-row —
page-массив без scoping смешивал одинаковые line-relative байты разных
строк); ядро: `brd_print_layout_doc()` + lex attach клона в create
(best-effort, free в doc_close); машине preview-швы
(`preview_texture`/`draw_preview`); threading по дизайну §5
(`PrintJobContext` shared_ptr, стиль атомарно, marshal через
WS_CHILD-окно + WM_APP-очередь с таймаутом, mismatch 1 Гц-таймером,
teardown по трём дверям, persist `[print]` на дверях); `File → Print…`
(Ctrl+P, grey без WinRT/текста), A4-дефолт, тумблеры
`CreateToggleOption`, диапазоны `CustomPageRanges` (INT32);
`settings.ini [print]`. Тесты 15 (print) + PrintStyleRoundTrip (prefs);
fast 57/57, gate 58/58 + perf 3/3. **Побочный фикс срез 2**: wrap-ряды
рисовали кластеры с абсолютными клетками — второй+ ряды уезжали за
imageable; draw теперь row-relative (`build_draw_clusters(base_cell)`).
План/аудит: `docs/notes/plan_m8_5_print_frontend_2026-12-02.md`,
`audit_plan_m8_5_print_frontend_2026-12-02.md`; факты —
`memo/facts-windows.md` блок «Print frontend M8.5 срез 3». **CLI-печать
(02.12; пересмотрено: headless-only)**: `bred4 --print <файл>
--printer <имя>` — молчаливая прямая печать и выход (окно и message
loop не создаются, recovery/MRU не трогаются); `--printer` обязателен,
`--out <файл>` захватывает jobOutputStream (PDF через MS Print to PDF),
`--pages A|A-B|A-`, `--bw`/`--no-bw`, `--page-numbers`/
`--no-page-numbers`, `--encoding <name>` (явная кодировка входа вместо
MRU; имена как в редакторе + `cp1251`/`cp866`, ошибка = exit 1); bad
`--pages` и пустое пересечение диапазона —
exit 1; `--print-exit` удалён; flyout — только из меню GUI
(`win_print_show` без `session_done`). Старый план
`docs/notes/plan_m8_5_print_cli_2026-12-02.md` — исторический. Приёмка —
автором. `gate.bat release` и `test.bat full Asan` пройдены 03.12:
Release 59/59 + perf 3/3 (`/WX`-чисто), полный Asan 59/59 (slow 19.3 с,
ASan-репортов нет). Остаток win-этапа: GUI-приёмка печати автором,
чек-лист с физическим принтером. **mac-слайс СДЕЛАН 03.12** (план
`docs/notes/plan_print_mac_2026-12-03.md`): `CoreTextGrid`/
`PrintPainter`/`PrintGeometry`, `PrintJob`/`PrintView`/`PrintController`,
`Page Setup…`, accessory B&W/Page numbers, `[print]` в SettingsStore,
headless e2e PDF; Debug 61/61, Asan 49/49, strict perf; GUI-приёмка на
`print_wrap_pages.txt` (preview 10 стр., landscape, range 2–2 → 1 лист,
footer `2 / 10`, `flo exit: 0`). Остаток mac: физический принтер (Q10);
тёмная тема, Split и lifecycle панели проверены 07.12.

**M1 mac-плана (03.12) — СДЕЛАНО.** `BrdPrintSpanStyle`,
`BrdPrintSpansResult` и сборщик спанов перенесены из
`src/platform/win32/win_print_spans.{h,c}` в
`src/core/brd_print_spans.{h,c}` (функция — `brd_print_page_spans`):
общий источник для win- и mac-painter'ов, core-тест попадает под Asan.
Обновлены `win_d2d_print.h` (включает core-заголовок, дубли struct/enum
удалены), `win_print.cpp`, `test_print_win32` (остался только
wrapped-row paint), CMake (`bred4_core` +, `bred4_print_objs` −),
bridging-umbrella mac (`brd_print.h`, `brd_print_spans.h`). Span-кейсы —
`test_brd_print/PageSpansFromLex` (OK/NO_LEXER/ERROR, NULL out,
plain-with-lexer). Гейт: Debug, `test_brd_print`, `test_print_win32`,
fast. Трим пустых хвостовых страниц сделан по решению автора 03.12:
`brd_print_page_count` вычитает хвостовые страницы, все ряды которых —
пустые строки (страница с контентом, даже частичная, остаётся);
тесты `TrailingEmptyRowDropsBlankPage`, `TrailingEmptyRowsKeepPartialPage`,
`TrailingEmptyPagesDropped`.

**Пост-аудит 02.12, шаг 1 (A1+A7) — СДЕЛАНО.** Снапшот печати больше не
живёт в пуле документа: `brd_print_layout_create(doc, geom, hooks, vmem)`
строит клон в приватном `FloPool` layout'а (резерв
`brd_doc_line_array_bytes` + 2 MB, `VMemOps` вызывающего), который
уничтожается в `brd_print_layout_destroy`; разрушение с любого потока
безопасно. Сняты UAF при File → New/Open/Reload (пул документа
уничтожается, клон — нет) и освобождение блоков общего пула с потока
печати. Регрессия — `test_brd_print/LayoutOutlivesDocumentPool`.
План/аудит: `plan_print_fix_pool_2026-12-02.md`,
`audit_plan_print_fix_pool_2026-12-02.md`; fast 58/58. Остальные находки
аудита (`audit_print_win32_2026-12-02.md`) — шаги 2+.

**Пост-аудит 02.12, шаг 2 (A3+A4+A5) — СДЕЛАНО.** Сеанс закрывается на
`PrintTask.Completed` (для `Submitted` — без Cancel, job дорабатывает
`Close`); teardown уничтожает message-окно, чистит `cache` и роняет
UI-ссылки (утечка machine/клонов на каждую печать снята), а `closed`-флаг
отсекает поздние колбэки. Удалены `ui_done`/10-секундный show-cap; 5-мин
session-cap остался страховкой открытого flyout'а. `msg_wnd` — atomic
(чтение с пула, запись с UI). Замена документа централизована хуком
`WinSession` (`win_session_set_replace_hook` в `session_release` до
`brd_doc_close`): `win_main` регистрирует `win_print_session_abort`,
поэтому `src_doc` не читается после освобождения документа; таймер
mismatch остался для правок того же документа. Тест шва —
`test_session_win32/ReplaceHookRunsBeforeClose`. План/аудит:
`plan_print_fix_lifetime_2026-12-02.md`,
`audit_plan_print_fix_lifetime_2026-12-02.md`; fast 58/58.

**Пост-аудит 02.12, шаг 3 (A2) — СДЕЛАНО.** Общий глифовый движок
(`brd_dw_draw_grid_text`) больше не делит пер-поточное состояние:
`GridGlyphRenderer::g_target` и пять scratch-векторов `DrawGlyphRun` —
`thread_local`, разовый лог цветных слоёв — atomic; общий инстанс
рендерера без полей. Экран на UI и печать из пула больше не перетирают
target/scratch. Стресс `test_print_win32/glyph_renderer_threads_isolated`
(две машины и два потока, эталон на каждую машину). План/аудит:
`plan_print_fix_threadsafe_glyphs_2026-12-02.md`,
`audit_plan_print_fix_threadsafe_glyphs_2026-12-02.md`. Новая находка
A20 (refcount `s_dw_factory` без синхронизации) — шаг 7.

**Пост-аудит 02.12, шаг 4 (A6) — СДЕЛАНО.** `brd_print_job_cancel` больше
не берёт page-lock: `pkg`/`job_open` переехали под отдельный
`cancel_mutex`, Cancel идёт через package target и во время
блокирующего `Close` (probe A2), `Close` отпускает pkg только после
возврата. Teardown на UI (правка/замена/выход) не ждёт `Close`.
План/аудит: `plan_print_fix_cancel_2026-12-02.md`,
`audit_plan_print_fix_cancel_2026-12-02.md`; `test_print_win32` 16/16,
fast 58/58. Полная Debug-сборка exe временно блокирована запущенным
`bred4.exe` (LNK1168), тестовые цели собираются.

**Пост-аудит 02.12, шаг 5 (A8) — СДЕЛАНО.** `win_print_direct` при
ошибке `brd_print_default_ticket` пишет hr, показывает тост и
завершается до создания package target (CLI exit 1); NULL ticket больше
не доходит до драйвера. `brd_print_job_begin_named` требует непустой
ticket (`E_POINTER`), контракт `win_d2d_print.h` обновлён; assert в
`test_print_win32/invalid_args_null`. План/аудит:
`plan_print_fix_ticket_2026-12-02.md`,
`audit_plan_print_fix_ticket_2026-12-02.md`; полная Debug-сборка,
`test_print_win32` 16/16, fast 58/58.

**Пост-аудит 02.12, шаг 6 (A9+A10) — СДЕЛАНО.** `win_print_direct` берёт
геометрию страницы у принтера: дефолтный DEVMODE + `CreateDCW(WINSPOOL)`
+ `GetDeviceCaps` (PHYSICALWIDTH/HEIGHT, PHYSICALOFFSET, HORZRES/VERTRES)
→ page/imageable rect в DIP; отказ → WARN и A4-фолбэк. Layout и ticket
строятся из одного дефолта, AddPage больше не расходится с бумагой
(на стенде MS Print to PDF дефолт может быть Letter — зафиксировать в
приёмке). Таймаут relayout теперь возвращает NULL → `Paginate` E_FAIL
вместо печати старой геометрии. План/аудит:
`plan_print_fix_direct_geom_2026-12-02.md`,
`audit_plan_print_fix_direct_geom_2026-12-02.md`; Debug,
`test_print_win32` 16/16, fast 58/58.

**Пост-аудит 02.12, шаг 7 (A11+A12+A20) — СДЕЛАНО.** `win_log` получил
рекурсивную критическую секцию (`INIT_ONCE`) вокруг записи, `g_size`,
ротации и закрытия, флаг `g_closed` (логи после shutdown отбрасываются),
crash-filter `fflush` под локом; `g_level` — volatile. `MakeDocument` и
`MakePage` держат `work_mutex` на spans+paint (один лок на все чтения
layout'а, порядок work_mutex → machine-lock), гонка кэшей клона
(`brd_grid_line_cells`) снята. Глобальный refcount DWrite-фабрики
(`s_dw_factory`) — под `s_dw_mutex` (machine может освобождаться на
потоке пула). План/аудит: `plan_print_fix_shared_state_2026-12-02.md`,
`audit_plan_print_fix_shared_state_2026-12-02.md`; Debug,
`test_print_win32` 16/16, `test_render_win32`/`test_session_win32`/
`test_brd_print` зелёные, fast 58/58.

**Пост-аудит 02.12, шаг 8 (A16-A19) — СДЕЛАНО.** Геометрия печати
считается в float и клампится до приведения (UB при малом imageable
снят); клон получает `geom.tab_size` до wrap/lex (тест
`test_brd_print/CloneUsesGeomTabSize`); `rt`/`dc`/`render` освобождаются
при C++ exception в paint/replay; удалён сломанный `HR_OK`, поправлены
комментарий `win_print_spans.h`, `doc_basename` (`\` и `/`) и проверка
`RoInitialize`. Приняты без кода: `-`-значения CLI, MRU-кодировка,
5-мин cap, relayout-версия; A14 (preview с диапазонами) — только
приёмка, A15 (автотесты frontend) — бэклог. План/аудит:
`plan_print_fix_p3_2026-12-02.md`, `audit_plan_print_fix_p3_2026-12-02.md`.
**Гейт после шага 8: 59/59 + perf 3/3.**

**Шаг 9 (по замечаниям автора) — СДЕЛАНО.** CLI: `--encoding <name>` —
явная кодировка входа вместо чтения MRU (`auto` по умолчанию, имена как в
редакторе плюс `cp1251`/`cp866`, неизвестное имя — exit 1). Сеанс:
фиксированный 5-минутный cap заменён idle-timeout 15 мин; активность
(`PrintTaskRequested`, `GetPreviewPageCollection`, `OptionChanged`,
`Paginate`, `MakePage`, `MakeDocument`) сбрасывает таймер, поэтому живой
flyout не рвётся, а потерянное событие освобождает machine и клоны.
План/аудит: `plan_print_fix_cli_encoding_idle_2026-12-02.md`,
`audit_plan_print_fix_cli_encoding_idle_2026-12-02.md`. Гейт — после
шага 9.

**Пост-аудит 02.12, шаг 10 (A21) — СДЕЛАНО.** Снапшот сеанса
заморожен: `PrintJobContext` пиннит первый `LayoutEntry`, все relayout'ы
строятся из `brd_print_layout_doc` этого клона, а не из живого
`src_doc`; `content_version` входит в `LayoutEntry` и проверяется в
`ensure_layout`/`MakeDocument`. `job_started` ставится после успешного
`brd_print_job_begin`; mismatch-блок из `option_handler` удалён, тик
после старта job пишет INFO «printing the snapshot» и не отменяет
(до старта — прежний тост и teardown). T16/ARCHITECTURE/design
обновлены. Debug, `test_print_win32` 16/16, fast 58/58. План серии:
`plan_print_snapshot_series_2026-12-02.md`; аудит плана:
`audit_plan_print_snapshot_series_2026-12-02.md`.

**Пост-аудит 02.12, шаг 11 (A22) — СДЕЛАНО.** `MakeDocument` читает
`ranges`/`job_pages` до `job_begin`, пустой диапазон → `E_INVALIDARG`;
`page_failed` сильнее успешного `Close` (частичное задание не
отправляется), при ошибке paint/AddPage — Cancel с учётом уже
выставленного `ctx->cancel`; direct делает Cancel→Close и не пишет
`--out` при ошибке страницы. Литерал `0x8007003F` заменён на
`HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)`. Debug,
`test_print_win32` 16/16, fast 58/58.

**Пост-аудит 02.12, шаг 12 (A23) — СДЕЛАНО.** `add_Completed`
регистрируется сразу после `CreatePrintTask`; fatal только ошибки
создания task/options/completion, optional details/toggles/media/range
остаются best-effort. `teardown_async` (weak-capture в очередь +
`PostMessage`), teardown drain'ит очередь и чистит окно/подписки,
`submitted` — atomic; show-handler делает teardown при неудаче и
проверяет `Callback.Get`/`put_Completed`; `s_sess` ставится после
подписки, `SetTimer` — только на живом окне. Busy-ветка не рвёт живой
flyout; watchdog: 2 мин idle без задачи + 60 мин backstop на потерянный
`Completed`. Debug, `test_print_win32` 16/16, fast 58/58.

**Пост-аудит 02.12, шаг 13 (A24) — ЛОГИРОВАНИЕ СДЕЛАНО.** `log_tid`
пишет `tid/ui/is_ui` для control-plane (`PrintTaskRequested`,
`SourceRequested`, `OptionChanged`, `Completed`, `ShowUI`,
`GetPreviewPageCollection`), data-пути (`MakeDocument`, `Paginate`,
первый `MakePage`), очереди/таймера и teardown. Ручная проба и решение
по маршалингу — за автором (нужен запуск exe).

**Пост-аудит 02.12, шаг 14 (A25) — СДЕЛАНО.** `ensure_layout` ждёт до
30 с шагами 100 мс, проверяет `closed/cancel/msg_wnd` и результат
`PostMessage`, `future` вынесен из цикла; `build_and_publish` не
публикует layout после teardown. Геометрия читается общим
`dims_from_options` (`JOB_PAGE_APPLICATION_DEFINED`) в `Paginate` и
`MakeDocument`; при несовпадении ключа `MakeDocument` делает relayout,
перечитывает `entry`, стиль остаётся снятым один раз. Debug,
`test_print_win32` 16/16, fast 58/58.

**Пост-аудит 02.12, шаг 15a (A26+A28) — СДЕЛАНО.**
`win_print_page_spans` возвращает `BrdPrintSpansResult`
(`OK`/`NO_LEXER`/`ERROR`): out-параметры проверяются до записи,
`end <= start` отбрасывается, `n == 0` — норма, `NO_LEXER` — только
отсутствие лексера, `ERROR` — невалидные аргументы/страница/OOM.
Call sites логируют `ERROR` и печатают plain. Direct проверяет
`Seek`/`Read`, `--out` пишется через `win_file_write_atomic`
(fs policy), layout-ошибка и пустой документ различаются. Preview
делает белый `Clear`; `FakeXpsTarget::factory_` инициализирован;
`BrdPrintMachine` — explicit nullptr; ветки `option_handler` слиты.
`test_print_win32` 16/16 (plain/tabs/NULL out-параметры), fast 58/58.

**Пост-аудит 02.12, шаг 15b (A27) — СДЕЛАНО.** Header-only
`win_dll.h`: `win_load_system_dll` грузит combase/prntvpt/dbghelp по
полному system32-пути (`GetSystemDirectoryW` + `LoadLibraryExW(...,0)`,
Win7-safe, без поиска в cwd/PATH); `win_log.c` включает helper под
`_DEBUG`. Импорт-аудит exe чист: WinRT/combase/documenttarget не в
статических импортах, `WINSPOOL.DRV` на месте, добавлен только
`GetSystemDirectoryW`. Debug, `test_print_win32` 16/16, fast 58/58.

**Итог серии 10–15b — СДЕЛАНО 02.12.** Финальный `gate.bat`: 59/59 +
perf 3/3. Ручная GUI-проверка 02.12: снапшот-политика (187 стр., правка
во время job не попала в PDF, `printing the snapshot`, `Submitted`);
закрытие flyout без печати → `Completed(Canceled)` + повторный Ctrl+P
сразу; tid-проба A24 — control-plane UI, data-путь пул (маршалинг не
нужен); Legal на 187-страничном документе — preview/PDF 154 страницы
612×1008 pt, без `relayout wait timed out`; direct `--out` — exit 0,
PDF 4 страницы Letter, `win_file_write_atomic`. Осталось: pre-start
тост/отмена (GUI-модалка недостижима, только синтетика), системный
Cancel во время job, 2-мин idle/60-мин backstop, чек-лист диапазонов;
Release/Asan — по указанию автора.

**Приёмка:** печать на Microsoft Print to PDF (3 и 100 страниц, footer
`N / M`, векторный текст), отмена из системного UI, смена тумблеров с
live-обновлением превью, A4 доезжает до PDF, правка до старта job →
`Cancel` + тост, правка после старта — снапшот без Cancel, Win7 —
пункты печати серые, импорт-аудит exe (WinRT
только api-ms), полный гейт + Asan. Физический принтер (margins/origin)
— чек-лист тестера. mac slice — отдельный этап после win32
(`NSPrintOperation`, симметричный painter; handoff mac без него не
начинаем).

**Поля печати (15.12).** План `docs/notes/plan_print_margins_2026-12-15.md`
(v3; аудиты — `audit_plan_print_margins_2026-12-15.md` и `..._2.md`):
пользовательские поля мм `0..50`, default `20/15`; отступ внутрь печатной
области, эффективное поле на бумаге = аппаратное + заданное (`0` —
вплотную к аппаратному краю). P1–P7 закрыты (ядро-кламп
`brd_print_margins_fit`, GDI `WinGdiPageSetup.inset_*`, WinRT
`ensure_layout`, prefs `PREF_PRINT_MARGIN` + API `WinPrintParams` + CLI,
поля в окне Win7 и Settings → Print, доки/харнес/`gate.bat`, VM S3
16/16). Осталась физическая приёмка Win7 (тестер, Q10).

**Поля печати на mac (15.12).** Паритет с tty/win: те же ключи `[print]
print_margin_x_mm/print_margin_y_mm` и кламп; `PrintPageGeometry` хранит
insets и текстовую область, пейнтер сдвигает тело/футер, слишком широкий
футер не рисуется; поля L/R/T/B в print accessory и Settings → Print,
`NSPrintInfo` margins остаются 0, поля врезаются в imageable. План/аудит
— `docs/notes/{plan,audit_plan}_print_margins_mac_2026-12-15.md`;
Debug 76/76 + strict perf 2/2. Осталось: живая GUI-приёмка (по
разрешению автора); физический Win7 — у тестера.

## M10 — Обновление из меню (Windows), 2026-12-24/25

**Спека.** `docs/notes/app_update/bred4-update-plan.md` (v2.1; аудит v2 —
`bred4-update-audit.md`), остаток работ — `plan_remaining_2026-12-25.md`.
Пункт `Help → Check for Updates…`; фича включена только в Release/ReleaseStatic,
в Debug — dev-гейт `BRED4_UPDATE_ENABLE`, в остальных конфигурациях пункта нет.

**Реализовано (этапы 1–6).** Core `brd_update`: разбор версий и тегов, выбор
кандидатов, разбор и проверка подписанного манифеста, санитайзер notes. Подпись
ECDSA P-256: ключ — офлайн PFX (`tools/update_keygen.ps1`, публичный ключ в
`win_update_key.h`), манифест — `tools/sign_release.ps1` после публикации ассета,
с `gh attestation verify` по репозиторию, workflow, коммиту тега и ref
(attestation-шаг в `release.yml`). WinHTTP-проверка релизов, URL ассетов — из
ответа API. Диалог с версиями и notes, прогресс и отмена; скачивание exe в память
с проверками размера/`sha256`/PE/`VERSIONINFO`. Установка без elevation:
уникальные `.new`/`.old-*`, lock-файл по пути exe, гейт по версии на диске,
проверка `VERSIONINFO` записанного `.new`, замена с откатом. Для `Program Files` —
`win_elevate` v4: payload в пайпе, та же проверка и замена в дочернем процессе,
UAC-консент или отмена. После установки — пункт `(restart required)` без похода в
сеть; `.old-*` в пользовательском каталоге убирается после показа окна при
следующем старте, а в защищённом (`Program Files`) при неудачном удалении
`MoveFileExW(..., MOVEFILE_DELAY_UNTIL_REBOOT)` планирует удаление при
перезагрузке/холодном старте (Fast Startup может отложить до полной
перезагрузки) и его подметает следующее elevated-обновление. Фикс 29.12:
`docs/notes/bug_old_exe_cleanup_after_elevated_update_2026-12-29.md`
(unit `test_file_io_win32`, `gate.bat` Debug и VM-прогон 0.3.2-with-fix →
0.4.0: `PendingFileRenameOperations` до ребута, `.old-*` исчез после полного
`shutdown /r`).

**Приёмка.** HTTPS-стенд в одноразовом клоне Hyper-V (`tools/accept_vm/update_stand`,
отчёт `docs/notes/acceptance_update_stand_2026-12-25.md`): happy path, UAC
approve/cancel, битая подпись, битый хеш, `404`, даунгрейд, пункт меню после
установки. Не закрыты: отмена на медленном канале, нехватка места, не-PE payload
(unit), отказы путей, второе окно и гейт по версии на диске; credential-prompt —
вручную.

**Документы (25.12).** `PRIVACY.md` — единственный сетевой запрос и хосты;
Т20 в `REQUIREMENTS.md`; release-skill — attestation, шаг подписи и маркер notes.

**Осталось.** Релиз с апдейтером (версия — решение автора) и E2E по реальной
цепочке attestation+подпись, затем остаток матрицы отказов. Ключ подписи —
`%USERPROFILE%\.bred4\update-signing-key.pfx`; офлайн-бэкап PFX и пароля обязателен
до релиза: потеря останавливает канал обновлений у установленных копий.

## Backlog (после v1)

- ~~**macOS: эмодзи не вписываются в слот (19.12).**~~ — **СДЕЛАНО 23.12:**
  `CoreTextGrid.slotFit` — одно-глифовый юнит центрируется в своём слоте, а
  при `advance > boxW + 0.5` (допуск на снап `cellW` 1/3 px) масштабируется к
  слоту и клипается по нему (flush батча до клипа); стандартные эмодзи на
  Menlo/AppleColorEmoji и так влезали, фикс закрывает широкие fallback-глифы.
  Тесты `testUnitSlotFit` (арифметика, 1x/3x/печать, scaled color emoji,
  `U+0604`, batch parity, GB11), `testGlyphBatchParity` + `U+0604`. План/аудит:
  `docs/notes/{plan,audit_plan}_emoji_slot_mac_2026-12-23.md`. **Ink-only и
  много-глифовые (23.12):** `UnitShape` несёт natural-позиции глифов
  (`CTRunGetPositions`), advance и ink-bounds (`CTLineGetBoundsWithOptions`);
  общий `slotFit(advance:inkMin:inkMax:boxW:)` применяется к одно- и
  много-глифовым юнитам (центрирование, сдвиг/масштаб по ink, клип), закрыты
  152 ink-only кодпойнта и перелив компонентов GB11/combining-кластеров.
  Тесты `testUnitSlotFit` (ink-арифметика, `U+0104`, `U+20DE`, `x◌́`,
  GB11 `ZWJ+👩` vs `👩` и batch parity), `testGlyphBatchParity` (GB11/combining).
  Вертикальный клип scaled-юнита может срезать ~0.21 px у `U+1F747` —
  **accepted limitation** (решение автора 23.12; не чиним).

- **Радужные скобки по глубине (B2) — не делаем сейчас, возможность
  зафиксирована.** Сейчас есть пара под кареткой + enclosing-пара +
  `UNMATCHED` (T7, 19.12). Если тестерам понадобится видеть все пары одного
  оператора одновременно: окрашивать открывающую/закрывающую по глубине в
  пределах логического оператора (обратный скан до `;`/`begin`/`end`, строки и
  комментарии — по lex-спанам), непарные — `theme.error`. Палитру держать
  отдельной (`theme.bracket_depth[N]`), **не** новыми `BrdLexKind` — иначе
  ломается инвариант 15 классов; нужен рендер на Win32/Mac/TTY и тесты на
  переносы/мега-строки. В текущий объём не входит.

- **mac: приёмка на физическом принтере — отложено 16.12.** Принтера на
  mac-машине нет; проверялось только PDF (Dummy_PDF_Printer) и панель.
  Когда железо появится: `PHYSICALOFFSET`, рамка внутри листа, поля L/R/T/B,
  цвет/ч-б, 300/600/1200 dpi без дрейфа, copies/collate, дуплекс, отмена из
  очереди CUPS, размер спула (чеклист — `handoff_print_win7_gdi_plan_2026-12-04.md`
  §8, «Реальные принтеры»). До тех пор — GitHub issue от тестеров; код
  mac-печати менять не нужно.

- **tty-печать: живая приёмка `lp` на CentOS 7 — отложено 16.12.** Linux-
  машины с бумажным принтером нет ни у автора, ни у тестеров. Связка
  CUPS 1.6 + cups-filters/gs 9.07 проверена только пробой PDF-фильтра на mac
  (`docs/notes/print_probe_tty_2026-12-09.md`); при появлении железа прогнать
  `lp` на реальный принтер и отдельно машину без cups-filters (ожидается
  внятный отказ `TTY_PRINT_SUBMIT`, без зависания). До тех пор — рассчитываем
  на GitHub issue от тестеров; код пути `tty_print`/`tty_print_exec` готов.

- ~~**Живая GUI-приёмка этапа памяти (20.11, Windows)**~~ — СДЕЛАНО 20.11
  (CUA): 3.6М-строчный tier-A файл, split, прокрутка ~19К строк — 98 строк
  `deriv evict: N rows (live 16384)` с ровным 1-Гц интервалом, live на
  водяной марке; Ctrl+Home/Ctrl+End — отрисовка после эвикции точная
  (скриншоты); превью-пул — диалог с 5 перевью подряд (rebuild каждые
  ~400 мс) и Cancel; закрытие по PID, `flo exit: 0`.

- **Диагностика: этап 1 + UX-этап 2 + HTML/XML сделаны (2026-11-13/14).** Сделано:
  `core/diag` с язык-агностичным registry (`BrdDiagImpl`,
  `brd_diag_supports`), JSON-валидатор (strict/JSONC/JSONL), красная волна,
  gutter-маркеры, нативный tooltip с текстом ошибки, `N err`/`100+ err` в
  статус-баре, F8/Shift+F8, per-type настройки `[diagnostics]` —
  `Highlight errors` и `Show error tooltips` на вкладке Current type
  (полное отключение скана/счётчика/навигации). Cap снижен до 100; runtime-
  лимит `brd_diag_attach_limit` оставлен для тестов/будущего, Unlimited в UI
  сознательно не выводим (безлимит — O(n²)-вставка и O(n) F8 на
  патологических файлах). Отдельный цвет диагностик от токена `invalid` уже
  структурно есть (`BrdTheme.error`), RGB не меняли. HTML-валидатор сделан
  14.11 в общем `brd_diag_markup.c` (стек тегов, void/optional end tags, raw
  text, custom elements; XML well-formedness — mismatched/unclosed, QName,
  entities, CDATA/PI/DOCTYPE, multiple roots/text outside root); там же
  исправлены повторная запись чекпоинта в конце boundary-строки и
  инвалидация EOF-зависимых спанов (`BRD_DIAG_SPAN_EOF`). Content model
  HTML, intra-row чекпоинты, CSS/CSV-валидаторы и JSON Schema сделаны
  14.11 (см. ниже). Диагностические остатки backlog закрыты. **22.12:**
  severity WARN (`SV_POSSIBLE_COMMENT`, `CSV_COLUMN_MISMATCH`,
  `MARKUP_UNEXPECTED_TAG`, `MD_UNCLOSED_FENCE`, `INI_INVALID_LINE`,
  `SV_MISSING_BACKTICK`), жёлтая волна/бейдж и `N err`/`M warn` на
  Win32/TTY/mac, SV-запятая в порт-листе; backlog: локализация
  потерянной скобки/возможный интервал, fix-by-AI, отложенные warn-проверки
  (табы Makefile, дубликаты меток BAT, `setlocal`/`pushd`).

- **СДЕЛАНО 2026-11-14: JSON Schema (встроенные схемы).** Привязка без
  проекта: builtin по basename (`package.json`, `tsconfig.json`,
  `jsconfig.json` — вендорены из SchemaStore `e2606e03`, MIT; tsconfig/
  jsconfig — производные MIT-схемы TypeScript; `docs/third_party.md`) и
  явный локальный `"$schema"` в документе (относительный путь от файла,
  cap 1 МБ, ключ `local:<путь>`; http(s) игнорируется — сети нет).
  Приоритет: локальный `$schema` > builtin. Диспетч в `win_session.c`
  (`schema_key_for`: значение `$schema` из head 16 строк; ключ хранится в
  `WinSession.diag_schema_key`, `configure_diagnostics` переаттачит по
  нему). Ядро: `brd_json_dom` (read-only DOM, строки декодированы в пуле)
  + `brd_schema` (поднабор draft-07: type/enum/const/properties/required/
  additionalProperties/items+tuple/min-max/$ref+allOf; oneOf/anyOf —
  pruning по типу значения, несколько type-совместимых веток =
  без ограничений; pattern/format/if-then-else/dependencies/not
  деградируют в «без ограничения» — без ложных срабатываний). Стриминг:
  `DiagFrame.sch/seen/child_count`, захват скаляров (`last[64]`) в
  lex-циклах, ошибки на opener'е/ключе/значении (`SCHEMA_TYPE/REQUIRED/
  ENUM/UNKNOWN_PROP/RANGE/COMBINED`); blob v3 — секция схемы целиком или
  чекпоинты отключаются; tsconfig/jsconfig открываются в JSONC-режиме
  (`allowTrailingCommas`). Тесты: DOM-парсер, registry, checks (тип/
  enum/required/unknown/range/items/nested), oneOf-pruning, $ref+allOf,
  инкремент ≡ свежий, структурные ошибки unaffected, сессионные
  builtin/local, acceptance `schema_violation.json` (2 TYPE против
  builtin package.json). Ручная GUI-приёмка — за автором.

- **СДЕЛАНО 2026-11-14: intra-row чекпоинты для мега-строк.** Правка в
  минифицированной JSON-строке больше не пересканирует строку с нуля.
  Драйвер: `DiagIntraCkpt` — снимок состояния парсера каждые 64 КБ внутри
  строки (`BRD_DIAG_CKPT_BYTES`, в тот же arena; только точные попадания
  в кратный офсет — чанк драйвера 16 КиБ делит интервал). `brd_doc_touch_content_at`
  передаёт байтовый диапазон правки; опубликованные спаны правленой
  строки с `end <= col_min` сохраняются, рескан восстанавливается с
  ближайшего intra-чекпоинта `<= col_min` и молча реплеит до точки правки
  (флип `emit` по колонке, чанк режется точно по ней). Правка API:
  `brd_diag_note_content_change_range` получил `col_min/col_max`.
  Blob JSON — v2: полное состояние (lex-фаза, счётчики токенов, отложенная
  trailing-comma с позицией, позиции открытых кадров — первые 110 кадров,
  глубже аппроксимация) — intra-чекпоинт корректен в любой точке строки,
  заодно закрыта латентная дыра конвергенции с `pending_comma`. Шов
  `state_clean` в `BrdDiagImpl` (NULL = всегда) — для будущих имплементаций
  с несериализуемыми фазами. Тесты: `intra_row_checkpoint_resume`
  (300 КБ строка, правка на 150 КБ, resume с 128 КБ, спаны ≡ свежему),
  randomized-проб мега-строкой (8 сидов).

- **СДЕЛАНО 2026-11-14: валидаторы CSS и CSV.** `BRD_DIAG_CSS`/`BRD_DIAG_CSV`
  в `brd_diag_css.c`/`brd_diag_csv.c` (список core-исходников CMakeLists,
  доступоры в `brd_diag_internal.h`). CSS: баланс `{}` (`STRAY_CLOSE` на
  лишней, `UNCLOSED` на каждом незакрытом opener'е при EOF), незакрытые
  комментарии (спан на `/*`), строки без пересечения EOL
  (`INVALID_STRING` на кавычке, эмитится в `row_end` — EOL не входит в
  байты строки). CSV: число полей записи против первой непустой записи
  (`COLUMN_MISMATCH` на её начале), пустые строки пропускаются, `""` —
  escape, мультистрочные записи в кавычках легальны; закрывающая кавычка
  последним байтом строки закрывает поле (`row_end` резолвит `CV_QUOTED_DQ`),
  незакрытая кавычка на EOF — `UNCLOSED_QUOTE` (`BRD_DIAG_SPAN_EOF`).
  Диалект — mode: `BRD_DIAG_CSV_COMMA/SEMICOLON/TAB` по `BrdLang`
  (CSV/SCSV/TSV) в `win_session.c::diag_mode_for`. Blob'ы полные
  (state_clean не нужен). Тесты: css_valid/errors/budget/incremental,
  csv_valid/errors/dialects/incremental, сессионные DiagnosticsCss/Csv,
  фикстуры `invalid_css.css` (3), `invalid_csv.csv` (2).

- **СДЕЛАНО 2026-11-14: content model HTML.** Проверка родителя в
  `start_tag()` (`brd_diag_markup.c`) ДО неявных закрытий: обход стека,
  optional-кадры и неизвестные (кастомные) контейнеры пропускаются — без
  ложных срабатываний. Таблица `k_content` (18 пар: li/dt/dd/td/th/tr/
  thead/tbody/tfoot/caption/colgroup/option/optgroup/source/track/param/
  summary/legend), код `MARKUP_UNEXPECTED_TAG`, сообщение "Tag is not
  allowed inside its parent". Дополнены правила неявных закрытий:
  `caption`/`colgroup` закрываются секционными тегами таблицы; `caption`
  добавлен в `k_tags` (MK_OPTIONAL). Тесты: content-model набор,
  инкрементальная эквивалентность, сортировка `k_content`, randomized-
  проб с td/li, фикстура `assets/acceptance/invalid_content.html`.

- **СДЕЛАНО 2026-11-19: тёмная тема UI (этап 1).** Настройка
  `WinThemeMode` (`theme=auto|light|dark`, legacy `dark_theme=0|1`
  мигрирует в явные Light/Dark, default Auto); Settings → Application —
  radio-группа Auto/Light/Dark. Тёмный chrome на darkmodelib 0.77.0
  (`third_party/darkmodelib`, MPL-2.0; цель `bred4_darkmodelib`, C++20,
  `/W0`): title bar, menu bar, popup-меню (Win10 1809+), тулбар,
  статус-бар. C-шов `win_chrome.{h,c}` (палитра из `BrdTheme`, кисти,
  хук) + C++-шов `win_dark.{h,cpp}` (только `bred4`; тесты dmlib не
  линкуют). Тёмные также Settings, Go to Line, find, toast и TaskDialog
  (`darkTaskDialogIndirect`); светлая тема — `DarkModeType::classic`,
  pass-through. Live-переключение (Apply/OK) и Auto-follow по
  `WM_SETTINGCHANGE`; `win_chrome_set` строго до apply. На Win7 chrome
  остаётся светлым (тёмный только редактор). Встроенные Open/Save
  **не** темизируются, системные `IFileDialog` следуют теме Windows.
  Детали, решения и ловушки — `docs/notes/plan_dark_theme_2026-11-18.md`.

  Остаток: иконки тулбара — решение автора 19.11: оставлена
  HSL-перекраска глифов («новый лучше»), отдельный тёмный набор — позже
  по желанию автора; Win7-VM-прогон (`DebugStatic` +
  `dumpbin /imports` — уже чист, запуск и открытие/сохранение на VM).
  Handoff — `docs/notes/handoff_dark_theme_2026-11-19.md`.

- **СДЕЛАНО 2026-11-19: High contrast.** HC перекрывает настройку темы:
  chrome всегда `classic` (без dmlib), редактор — новая палитра
  `WIN_THEME_SYSTEM` в `render/win_theme.c` целиком из `GetSysColor`
  (`COLOR_WINDOW/WINDOWTEXT/GRAYTEXT/BTNFACE/HIGHLIGHT`); цвета синтаксиса
  сведены к цвету текста, выделение и скобки — системный highlight,
  подмешанный наполовину к фону (рендер не умеет менять цвет текста под
  выделением, иначе на светлых HC-схемах текст терял контраст), зигзаг
  диагностики — цвет текста. Резолв переехал из header-only
  `win_prefs_theme_effective` в `win_ui_theme_kind(mode, system_dark,
  high_contrast)` (`win_ui.c`, тестируемый шов); `apply_theme_dark`
  в `win_main.c` стал `apply_theme_kind`. Детект — `win_dark_high_contrast()`
  (`SPI_GETHIGHCONTRAST`), живая смена — существующий `WM_SETTINGCHANGE`.
  Тулбар: перекраска глифов теперь также при тёмном фоне системной темы
  (HC-схемы) и не трогает пиксели цвета кнопочной грани (ключ прозрачности).
  Проверка: `gate.bat` Debug 52/52 + perf 3/3, `test.bat fast` 51/51,
  тесты `EditUi.ThemeKindResolvesModeAndEnvironment` и
  `render.system_theme_uses_system_colors`. GUI-приёмка 19.11 (Computer
  Use, Night sky): тема живая, редактор/хром из системных цветов,
  синтаксис без цветов, тулбар без артефактов, возврат на None — снова
  тёмная тема; light-HC-схема и цвета owned-popup'ов (Settings, find)
  глазами не проверены (CUA их не снимает).
  Детали — `docs/notes/handoff_hc_theme_2026-11-19.md`.

  Проба 2026-11-18 (`docs/notes/dark_probe_2026-11-18.md`, darkmodelib 0.77.0):
  тёмный хром, popup-меню и live-переключение в открытом Settings работают;
  системные `IFileDialog` следуют теме Windows (на Win11 при тёмной системе
  тёмные, при светлой — светлые; preview-pane не убирается); кастомные
  Encoding/EOL/BOM в системном Save рисуются и читаются на `OnFileOk`;
  real-ввод даёт QI `IFileDialogControlEvents` и live-события (программные
  `Set*` их не эмулируют); legacy `GetOpenFileName` + stc32 красится
  только частично (shell светлый).
  Probe-exe прошёл импорт-аудит без Win10-only статических импортов; финальный
  Win7-гейт — `DebugStatic` + `dumpbin /imports` по `bred4.exe` и, при
  наличии VM, запуск.

- Бюджет flo_pool и деградация при исчерпании (обзор — `docs/notes/pool_budget.md`):
  исчерпание пула **фатально во всех конфигурациях** — `brd_oom_report` (лог через
  `brd_oom`-хук) + `abort()`; graceful-отказы идут только по C-куче через `brd_alloc`
  (мутации документа возвращают false до первой правки), рендер-кэши живут на обычном
  `malloc`. Undo-история тримится целыми группами при давлении пула и на байтовом
  cap (`BRD_HIST_BYTES_MAX`, чанковое хранение; см. ARCHITECTURE §3);
  гап-буферы без reserve — рост двигает блоки и гоняет дефраг по всем блокам
  (паст-стормы). Кандидаты по возрастанию трудозатрат: сигнализирующие
  flo_alloc/flo_realloc (если понадобится graceful-пул) → трим истории целыми группами.
  Обсуждено 20.11 (`docs/notes/pool_preview_squeeze_2026-11-20.md`): превью-диалог —
  на отдельный пул — СДЕЛАНО 2026-11-20 (win_dlg_open.c: приватный
  `flo_pool_create(512, win_vmem_ops())`, wholesale-destroy на закрытии диалога
  вместо «squeeze после диалога», параметр pool у `win_dlg_open_file` удалён);
  squeeze на save отвергнут (serialize — C-куча), условный `flo_fragmented()`-шов —
  открытый хвост.
- Память: тихие остатки (аудит 20.10, memo (9)): ~~BrdDeriv (~4 КБ минимум) держится
  за каждую когда-либо прокрашенную строку до её удаления — прокрутка файла на
  сотни тысяч строк оседает в сотни МБ C-кучи~~ — СДЕЛАНО 2026-11-20: эвикция
  deriv по водяной марке — `brd_doc_deriv_evict` (курсорный проход, бюджет строк
  за вызов; эвиктируются строки вне всех bands±256 при `deriv_count > 16384`;
  строки > 64 КБ не эвиктируются — лендинды/чекпоинт дороги в перестройке, их
  немного по капе файла). Mac — таймер 1 Гц в AppController собирает bands всех
  панелей; win32-подключение — СДЕЛАНО 2026-11-20: акцессор
  `win_edit_visible_band` (wrap→логические строки, кламп в документ) +
  `EVICT_TIMER` 1000 мс (TIMERPROC на g_main, гейт IsWindowVisible панелей),
  бюджет 4096, эвикции логируются разреженным INFO; живая приёмка — отдельной
  задачей. ~~`doc->scratch` растёт до самой
  длинной развёрнутой строки и не сжимается до закрытия документа~~ — СДЕЛАНО
  2026-11-20: `scratch_fit` в `brd_doc_line_bytes` — рост с резервом гэпа
  (набор текста больше не реаллочит буфер на каждый байт) и ленивое сжатие с
  гистерезисом 64 КБ. Дополнено 20.11 (Windows): сжатие срабатывало только на
  flatten-вызове — чтение неактивной/припаркованной строки оставляло мега-кап
  до закрытия документа; `scratch_fit(0)` добавлен на путях, не использующих
  scratch (найдено Windows-only `_DEBUG` heap-тестом mac — на mac `_DEBUG`
  не определяется, тест не компилировался). Попутно закрыт пункт «lineCells
  unbounded fallback» (handoff 20.11 §6.3) анализом: edit-пути ограничены
  кэшем скаляра `cells` (1 проход O(line) на строку×версию) и deriv-эвикцией;
  повторный проход после правки мега-строки — остаток M6, осознанно точный.
- ~~Оптимизация ввода на длинных строках~~ — СДЕЛАНО в M6: клетки строки ведутся
  инкрементально в мутациях (обход только района правки + следующий ран табов), landmarks
  кластерной карты сдвигаются правкой и переживают пересборку, окно карты визуального ряда
  строится от начала ряда, flatten активной строки кэшируется, gap больших блоков растёт
  с резервом 1/8. Остаточные лимиты: правка в начале мега-строки ресинкает брейки до конца
  строки (O(хвоста), как и раньше); live-resize панели с видимой мега-строкой в wrap
  перемеряет её на каждый шаг (known issue v1).
- Клавиатурная полировка (23.10, решения автора): smart Home по образцу VS Code
  (первое нажатие — первый непробельный символ, повторное — col 0);
  column-select по образцу «большой» Visual Studio (Alt+Shift+все стрелки,
  прямоугольник, ввод затирает область; вытеснит нынешний блок Alt+Shift+↑/↓).
  Связанное: команды BRED4CMD_BLOCK_CHAR_LEFT/RIGHT (угол блока) привязаны
  23.10 к Alt+Shift+←/→ как временное решение до column-select; в схеме
  column-select будут вытеснены вместе с блоком.
- ~~Опция `insertSpaces`~~ — СДЕЛАНО 2026-11-16: режим `Indent`
  Auto/Spaces/Tabs; Tab при пробелах вставляет до таб-стопа по клеточной
  колонке (multi-line indent — пробелами, Shift+Tab удаляет таб или до
  `tab_size` пробелов); Auto — доминирующий отступ текущей и соседних строк
  (ничьи — табы); per-type `[indent] indent.<ext>@<syntax> = auto|spaces|tabs`.
- ~~Settings dialog UI (после E1): список разделов слишком широк для двух пунктов
  (текст `Current type: ext @ Lang` обрезается), под списком много пустого места;
  пересмотреть раскладку — узкий список, эластичная ширина/высота, возможно
  слияние страниц~~ — СДЕЛАНО 2026-11-19 иначе: список слева заменён таб-стрипом
  сверху, три вкладки (General/Editor/Current type), ≤5 опций на вкладке; тип и
  язык — в подписи вкладки Current type, Font size — в Editor, добавлен пункт
  Renderer (General, «Takes effect after restart»). Мокап —
  `temp/settings_redesign/` (не коммитится).
- ~~Переименование модели настроек `BrdMru`→`BrdPrefs`~~ — СДЕЛАНО 2026-11-05 иначе:
  агрегат разрезан. `BrdMru` теперь означает ровно recent-list (`mru.ini`),
  настройки — `win_prefs` (`settings.ini`), история поиска — `win_find_store`
  (`find.ini`); переименование больше не нужно.
- Внешнее изменение файла при dirty-документе: Ask/Auto предлагают только
  «перечитать, потеряв правки» или «оставить». Подумать над reload с применением
  текущего буфера как diff поверх новой версии файла (3-way merge от базы
  `g_meta.disk` / патч), вместо выбора «потерять правки» или «перезаписать чужое» —
  это заметно удобнее принятого в редакторах сценария.
- **Невидимки внутри кластера** (отложено 29.10 до решения автора): ZWNJ/ZWJ/VS,
  входящие в кластер (extend/GB11), не маркируются в режиме показа невидимых —
  маркер ставится только для базы кластера. Поэтому после вставки пробела перед
  U+200C маркер исчезает, хотя данные целы (проверено headless-пробой). Варианты:
  overlay-маркер (подчёркивание/уголок), отдельная клетка, «всегда символ в сетке».
  Там же — точное удаление такой невидимки: сейчас Delete/Backspace удаляют весь
  графемный кластер, а каретка не останавливается между базой и extend-символом.
- **Архитектурный вопрос: невидимки как постоянные клетки сетки** (отложено 29.10).
  В `brd_invis_base` 19 кодпоинтов (ZWNJ, ZWJ, FEFF, VS1–VS16); Unicode
  `Default_Ignorable` — порядка 4 100–4 200 (из них 4 096 — U+E0000–E0FFF:
  теги/VS supplement/резерв), практически встречающихся ~30–40. Постоянные клетки
  дают дыры в обычном тексте (ZWNJ в персидском/индийском, ZWJ/VS16 в эмодзи);
  view-dependent ширины ломают общую карту документа (две панели, wrap, каретка,
  выделение, `max_cells`); разрыв кластера ломает эмодзи и шейпинг. Отдельная
  архитектурная веха, не фикс.
- Hex-редактор для bin-файлов (Т9).
- Атрибуты bold/italic/underline (Markdown) — font-варианты на ран, не только ink overflow.
- Импорт тем (в v1 одна встроенная), статусбар-секция языка, хоткей переключения языка.
- Ключи командной строки (M5 — только имена файлов; разбор — `CommandLineToArgvW`, как
  в bred3); когда появятся ключи — формы `/x`, `-x`, `--x`, терминатор `--` и тост о
  bad command line с текстом аргумента для неизвестных/пустых аргументов (сейчас они
  молча игнорируются); полировка тостов и предупреждений о кодировках (минимальный
  вариант — M5); клик по секции кодировки статус-бара как ярлык Reload As; расширение
  списка кодировок (koi8-u, iso-8859-5, …) и ext-таблицы.
- Причина файловой ошибки в тосте — **сделано 27.11 (W10)**: read/write-API
  отдают Win32-код, `win_file_error_kind` маппит его в общий `BrdFileErrorKind`
  (`src/core/brd_file_error.h`), тост — `Cannot open/save file (<reason>):
  <brief path>`, код и тег — в логе. Общий enum готов для TTY/mac; их мапперы —
  отдельные срезы.
- Share mode чтения — **сделано 27.11**: `win_file_read_bytes` открывает с
  `FILE_SHARE_READ|WRITE|DELETE`, поэтому файл, который другой процесс пишет
  (UnityHub log), читается как снимок. Запись оставлена строгой
  (`GENERIC_WRITE, FILE_SHARE_READ`): Save на живой файл падает с причиной,
  оригинал не трогается. TTY/POSIX уже не имеют мандаторного шаринга; mac —
  отдельный срез проброса `NSError`.
- Recovery: ~~снимок пишется только на завершении сеанса Windows; падение процесса или
  принудительное убийство покрываются, лишь если recovery уже лежит на диске (после
  восстановления или отменённого выключения). Периодический autosave с debounce —
  кандидат.~~ **СДЕЛАНО 23.12: периодический autosave.** `win_recovery_sched.{h,c}` —
  чистый планировщик (debounce 3 с, hard 15 с, лимит 16 МиБ по оценке
  `32 + 8·lines + text_bytes`), `RECOVERY_TIMER 3` в `win_main_recovery.c`, снимок
  при `WM_ACTIVATEAPP` (тот же лимит), session end — forced без лимита; undo-to-clean
  удаляет контейнер; `recovered`-маркер в заголовке и время снимка в тосте; статус
  `recovery off: large file`/`recovery failed`; liveness — `Global\` named mutex на
  контейнер (claim/cleanup пропускают живой файл). Тесты: политика/liveness/
  cross-process в `test_recovery_win32`, session-флаги; gate 83/83 + 6/6 perf;
  GUI-приёмка S10 — Hyper-V. План/аудит — `docs/notes/plan_win_recovery_autosave_2026-12-23.md`,
  `audit_plan_win_recovery_autosave_2026-12-23.md`.
  Не переносятся split-состояние, выделение и undo-история; NoName-окна пока
  неразличимы по заголовку (первая строка/номер); Open/DnD файла, уже открытого в другом
  экземпляре, окно не активирует (только CLI); hardlink'и с разными путями канонизация не
  объединяет; несколько recovery на один путь не дедуплицируются; baseline конфликта —
  size+mtime без hash (P3).
- **macOS: неблокирующий end session + recovery — сделано 30.11.** Recovery-
  контейнер вокруг `brd_doc_snapshot` (`RecoveryStore.swift`: UTF-8 path,
  encoding/BOM/EOL, disk baseline, `BrdViewPersist`; атомарная замена) живёт в
  `Application Support/Bred4/Recovery` (override `BRED4_RECOVERY_DIR`) и
  существует, пока документ dirty (debounce 3 с; resign-active/power-off —
  немедленно; save/reload/Don’t Save удаляют, session end оставляет).
  `applicationShouldTerminate` читает `kAEQuitReason` (`MacQuitPolicy.swift`):
  `kAEReallyLogOut`/`kAEShutDown`/`kAERestart` пишут снимок синхронно и
  возвращают `NSTerminateNow` без диалога (сбой записи не блокирует выход);
  `kAEQuitAll` пока не считается session end, обычный `⌘Q` — прежний
  Save/Cancel/Don’t Save. Restore — `openWithRecovery` для CLI/Open/Recent:
  запрошенный путь stat-ится (класс 2), совпал baseline → Restore/Discard,
  разошёлся/нет файла → Restore Buffer / Open from Disk / Cancel; no-arg —
  Restore/Discard по метаданным, путь из заголовка не stat-ится (конфликт при
  первом Save; baseline `missing` + появившийся файл — changed-конфликт).
  Политики (`MacRestorePolicy`, `MacQuitPolicy`) — чистые, тест
  `test_recovery_mac`; `RecoveryStore` — новый FS-владелец в
  `check_fs_policy_mac.cmake`. Порог автоснимка 16 MiB / forced 64 MiB.
  Не входит: split/выделение/undo в контейнере, fan-out нескольких recovery,
  NSDocument/autosave/Versions. Живая приёмка: автоматизируемая часть
  (Quit/Save/Don't Save, disk-changed, snapshot lifecycle, `quia`-шов)
  пройдена 07.12; реальный logout/shutdown/restart и fast user switching
  пройдены 11.12/14.12, logout повторён 16.12 на текущей сборке;
  реальный `kAEQuitAll` не требуется — система не присылает
  `kAEQuitReason` (см. `memo/facts-macos.md`). План и отклонения:
  `docs/notes/plan_mac_end_session_2026-11-30.md`.
- Сохранение без прав (СДЕЛАНО 21.12, pipe-вариант): `win_elevate.[ch]` —
  CSPRNG named pipe с DACL `SYSTEM/Administrators/user`, `ShellExecuteExW(runas)`
  + `hProcess`/PID-check и именно этого клиента, SHA-256, framed request/result,
  подтверждение в elevated-child (TaskDialog, default Cancel, 10-мин таймер и
  parent-liveness), handle-verified запись (`ReplaceFileW`/direct/`CREATE_NEW`,
  `win_file_write_verified`), Tier 1 byte-compare / Tier 2 hash+identity+fresh
  `FILE_READ_ATTRIBUTES`, preflight `GENERIC_READ`; parent-диалог первый раз на
  target (in-memory seen по identity), затем сразу UAC; скрытый
  `--elevated-save` до `win_log_init`/session/prefs; `DLG_BTN_ELEVATE`,
  `save_as_flow_at`; guard'ы read-only/каталог/remote/device/ADs/уже elevated.
  Тесты `test_elevate_win32`, `test_cli_win32`, gate Debug зелёный. План/аудит:
  `docs/notes/plan_save_elevation_2026-12-19.md`,
  `docs/notes/audit_plan_save_elevation_2026-12-19.md`; S0-пробы —
  `docs/notes/probe_save_elevation_2026-12-19.md`; ручной чек-лист UAC/TaskDialog —
  `docs/notes/manual_save_elevation_checklist_2026-12-19.md` (pending).
- tty elevated save (СДЕЛАНО 23.12; план и аудит —
  `docs/notes/plan_tty_elevate_2026-12-22.md`,
  `docs/notes/audit_plan_tty_elevate_2026-12-22.md`): `tty_elevate.[ch]`
  (UDS-протокол с nonce/SHA-256, `SO_PEERCRED`, poll сокета+pidfd,
  same-pgrp sudo без setpgid/tcsetpgrp, child prompt в `/dev/tty`) и
  `tty_sha256.[ch]`, FS-примитивы в `tty_file_io.[ch]` (trusted-walk
  canonical path, guard hardlink/special/caps/readonly/immutable,
  `temp+renameat` с exact xattr, fsync-dir статус, read-back),
  `TTY_CONFIRM_ELEVATE` (Enter/Esc=No) и `TtySaveResult` в session/keys/
  prompt/render, `--elevated-save` в `tty_main` до app init; статусы
  `NOT_WRITTEN`/`COMMITTED`/`COMMITTED_UNVERIFIED`/`COMMITTED_NOT_DURABLE`/
  `UNKNOWN`; тесты `test_tty_elevate` + 4 сценария `test_tty_app`; WSL
  ctest 66/66, реальный sudo 1.9.15p5 `use_pty` pty-smoke happy path и
  child-cancel зелёные. Остался ручной чек-лист (пароль/Ctrl+C/Z, kill
  child, 0600 read-back, ACL/SELinux, use_pty off, sudo-rs).
- Шифрование payload save elevation: при pipe-транспорте payload идёт по
  named pipe в памяти (на диск не пишется); для v1 `CryptProtectData` не нужен.
  Если вернётся temp-вариант — учесть, что DPAPI CurrentUser ломает
  over-the-shoulder (standard user вводит credentials другого админа),
  Machine scope не защищает от других локальных пользователей.
- Длинные пути >MAX_PATH (Win10): платформа везде на legacy MAX_PATH (`DocMeta.path`,
  `nMaxFile` диалогов Open/Save, буфер DnD, лог-пути), манифест без `longPathAware`,
  `CreateFileW` без `\\?\`. Для поддержки нужны opt-in манифеста, нормализация префикса
  и расширение перечисленных буферов; `TOAST_TEXT` в `win_toast.c` привязан к `MAX_PATH`
  и вырастет вместе с политикой.
- Recovery fan-out: `win_recovery_claim_next(NULL)` в цикле пересканирует каталог и
  перечитывает заголовки всех оставшихся `.brd` (O(N²) на N dirty-документов);
  однопроходный сбор claims — кандидат на оптимизацию (app-state I/O).
- MRU: cloud-плейсхолдеры OneDrive (`FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS`) не
  фильтруются; исчезнувшая запись не помечается серой до клика; открытие сетевого пути
  синхронно и может подвиснуть на SMB-таймаут (нужен worker-слой).
- Мульти-файловый DnD (решение автора 24.10): M5 берёт первый файл; разбор остальных —
  каждый в своём экземпляре процесса (один файл = один процесс, О6).
- Корпусный ctest open→save по всем `assets/` (побайтовое равенство): сейчас покрыто ручным
  probe R1 и юнит-кейсами по кодировкам; отложено 26.10 — прогон долгий.
- Виртуальное пространство (Т13): E3 закрыт — каретка за EOL клеткой, шаг стрелками
  за пределы текста, клик правее EOL, sticky-колонка на коротких строках, End одним
  тактом возвращает к реальному EOL; паддинг материализуется только при вводе/paste/Tab
  (пробелы, одна undo-запись), Enter без паддинга; выделение остаётся байтовым и
  клампится у EOL; под wrap vspace выключен. E4 закрыт (2026-11-16): каретка в любую
  клетку (шаг по клеткам внутри таба и CJK/emoji), правки изнутри — по ближайшей
  границе, таб режется на пробелы при вводе/Tab/Enter/overwrite, Delete удаляет кластер
  под кареткой; persist клетки. E5 закрыт (2026-11-16): Enter копирует ведущий
  пробельно-табовый прогон в новую строку (байт-в-байт, ≤4096, без двойного
  отступа внутри прогона), одна undo-запись. E6 закрыт (2026-11-17): BLOCK в
  cell-first модели — copy/cut/delete, ввод и Tab/Shift+Tab по прямоугольнику
  одной серией правок (`brd_doc_replace_spans`, одна undo-группа, undo возвращает
  блок); края таба режутся на пробелы, целиком попавший таб сохраняется как `\t`,
  частично выбранный wide-глиф исключается, короткие строки добиваются пробелами
  только при vspace on; под wrap блок по-прежнему
  недоступен; колоночная вставка/block paste — Т14, clipboard-часть закрыта
  2026-11-17 (MSDEV/vscode-editor-data, plain-команда, overwrite-paste). План и handoff —
  `docs/notes/plan_vspace_tabs_2026-11-16.md`,
  `docs/notes/handoff_e3_vspace_2026-11-16.md`,
  `docs/notes/handoff_e5_autoindent_2026-11-16.md`,
  `docs/notes/handoff_e6_2026-11-17.md`.
- Аудит E1–E4 (2026-11-16/17): закрыты — сброс per-type override (выбор дефолта
  очищает ключ); top-row при смене tab size под wrap; вертикаль на границах с
  intra/virtual (клетка и goal сохраняются); bounded-резолв `line_cells` на stale
  мега-строках (`brd_grid_line_cells_bounded`, vspace-пути, doc-правки без
  полного прохода); визуальная колонка статус-бара для cell-first; `BRD_TAB_SIZE`
  в `brd_word`. Sibling intra-клетка сохраняется, если правка не затрагивает
  строку каретки (правка той же строки по-прежнему снимает клетку; решение
  автора 2026-11-17 — оставить как есть: при F6 каретка остаётся в табе);
  тестовые
  пробелы закрыты — render vspace/overwrite, collect диалога, perf смены tab
  size на мега-строке. Детали — plan_vspace_tabs, «После E5 — аудит E1–E4».
- **Cell-first и stale мега-строки (2026-11-19, mac-фикс; апстрим
  `setCaretCell` — 2026-11-30).** Core `brd_grid_col_of_cell` больше не
  вызывает unbounded `brd_grid_line_cells`: сначала bounded-счётчик,
  затем goal-anchored окно; `UINT32_MAX` — «разрешить не удалось»,
  `line_len` — только при доказанном конце
  (`docs/notes/plan_macos_caret_unknown_cells_2026-11-19.md`). Win32:
  `col_of_cell` уже отдаёт `-1` и вертикальные переходы сохраняют колонку.
  **`brd_edit_set_caret_cell` (30.11) принял контракт «unknown ≠ конец
  строки»**: неразрешимая клетка = отказ (false, каретка не тронута),
  размещение — по byte_col или goal-окну; фолбэки вызывателей — движение
  сохраняет колонку arms, клик — byte-позицию hit, block finish — кламп
  `es_block_col_of_cell` (Swift-обёртка сведена к мосту, конец «Win32
  cell-first fallback» — он был тем же core-кодом). Новый тест
  `EditState.MegaSetCaretCellRefuses`; осевые клампы к `line_len`
  (`AxisEnterStaleMegaLineSplitsAtEnd`) остались осознанным поведением
  правки.
- Convert indentation — **СДЕЛАНО 2026-11-17** (отдельно от нормализации paste).
  Edit → Convert Indentation → To Spaces / To Tabs; подменю в главном и
  контекстном меню, на пустом документе popup серый. Область — строки
  stream-выделения (строка с концом выделения в col 0 не входит), строки BLOCK
  (прямоугольник сохраняется: конверсия инвариантна по клеткам), без выделения —
  весь документ. Ведущий пробельно-табовый прогон каждой строки пересчитывается
  по визуальной колонке и `doc->tab_size`: to spaces — все пробелы, to tabs —
  полные табы + остаток пробелами. Whitespace-only строки конвертируются
  наравне с текстовыми (флаг `include_ws_only` примитива), пустые — нет;
  trailing whitespace команда не трогает (для него отдельная команда ниже).
  Одна series-запись `BRD_OP_REPLACE_SPANS` (нет отличий — нет записи и нет
  нотификации), каретка/выделение мапятся через series EI (`brd_view_apply_edit`
  + `brd_view_apply_edit_point`), виртуальная каретка сохраняет `caret_cell/voff`,
  wrap-кэш инвалидируется `wrap_note_edit`. Реализация: `convert_indent_lines`
  (`src/platform/win32/win_edit_edit.c`), `BRED4CMD_CONVERT_SPACES/TABS`,
  `IDM_EDIT_CONVERT_*`; тесты `Edit.ConvertIndent*`, core
  `ConvertIndentWhitespaceOnlyRows`, perf `Edit.MegaConvertIndentCost`;
  решения — `docs/notes/plan_convert_indent_2026-11-17.md`.
- Trim trailing whitespace — **СДЕЛАНО 2026-11-18**: Edit → Trim Trailing
  Whitespace (главное и контекстное меню, на пустом документе серый). Область —
  как у Convert indentation: строки stream-выделения (строка с концом в col 0 не
  входит), строки BLOCK, без выделения — весь документ. Удаляются хвостовые
  пробелы и табы; whitespace-only строка становится пустой, пустые и уже чистые
  пропускаются, NBSP/Unicode-пробелы не трогаются. Одна series-запись
  `BRD_OP_REPLACE_SPANS` (нет отличий — нет записи и нет нотификации),
  каретка/выделение мапятся через series EI, виртуальная каретка сохраняет
  `caret_cell/voff`, BLOCK-прямоугольник сохраняется, wrap-кэш инвалидируется.
  Реализация: core `brd_doc_trim_trailing_ws`, платформенный `trim_trailing_ws`,
  общий хвост line-команд — `line_command_rows`/`line_series_commit`; тесты
  `Edit.TrimTrailing*`, core `TrimTrailingWhitespaceRows`, perf
  `Edit.MegaTrimTrailingCost` (200k строк, Debug ≈126 мс).
- Paste: нормализация отступов — **закрыто 2026-11-17** (отдельно от Convert
  indentation). После успешной вставки ведущий пробельный прогон вставленных
  строк приводится к эффективному стилю документа. Целевой стиль фиксируется
  **до** вставки (`brd_doc_indent_style`: explicit mode, иначе Auto по строке-
  приёмнику; Auto без непустых образцов — не конвертировать). Область — только
  строки, которые после вставки начинаются с col 0 (первая — если вставка была
  в col 0); внутристрочное выравнивание и whitespace-only строки не трогаются;
  исходные табы считаются по `doc->tab_size`. Вставка остаётся первой
  undo-записью, конвертация — второй (нет отличий — нет записи); отказ
  конвертации после вставки — multi-step-конвенция (вставка остаётся, тост).
  Реализация: общий core-примитив `brd_doc_convert_indent` поверх
  `brd_doc_replace_spans` (разные `new_len`/байты на строку, одна series-запись);
  он же используется Convert indentation. Тесты: `Edit.PasteSpacesIntoAutoTabs*`,
  `PasteTabsIntoAutoSpaces*`, `PasteMidLineKeepsFirstLineIndent`,
  `PasteAutoWithoutSamplesDoesNotConvert`, `PasteOverSelection*`,
  `PasteAtVirtualCell*`, `PasteIndentConversionUnderWrap`,
  `PasteIndentConversionMapsSiblingCaret`; core `ConvertIndent*`,
  `IndentStyleReportsAutoSamples`.
- Overwrite-каретка в CJK/emoji (наблюдение 17.11): сейчас в vspace+overwrite
  внутри wide-кластера блок рисуется на одну клетку (как intra-tab), на границе —
  на весь кластер. Альтернатива для решения автора: блок на весь кластер +
  внутренний бар на точной клетке (честно показывает и scope замены, и позицию;
  визуально может напоминать selection с кареткой внутри). Пока оставить как есть.
- Мультикурсор VS-стиля (Т14) — **СДЕЛАНО 2026-11-18**: выровненная ось
  кареток (`BLOCK` нулевой ширины) поверх блочной селекции; ввод, Backspace/
  Delete, Tab/Shift+Tab, Enter и paste на всех строках; End/Home схлопывают
  выделение и двигают общую клетку по активной строке (VS box, без desync);
  склейки строк сохраняют текст и схлопывают ось в одну каретку. Детали —
  `docs/notes/plan_multicursor_axis_2026-11-18.md`. Осталась опция Classic N≠M
  и независимые каретки (Alt+click/Ctrl+D) — backlog.
- Из bred3 («Бредовые предложения» + код): бэкапы с лимитом (Backup/BackupLimit); номера
  строк / левое поле; smart HOME; кликабельные ссылки; локализация интерфейса
  (механизм lng: меню через LoadMenuIndirect);
  WM_MENUCHAR-фикс мнемоник меню на всех раскладках; настраиваемый набор кнопок тулбара.
- IME-позиционирование (CJK-ввод): составное окно сейчас висит в углу экрана —
  `WM_IME_*` + `ImmSetCompositionWindow(CFS_RECT)` по прямоугольнику каретки
  (аудит 24.10, `docs/notes/audit_2026-10-24.md`).
- Аудит 2026-11-04 (`docs/notes/audit_2026-11-04_merged.md`): поиск делал полный
  проход O(doc) ради total/rank — **СДЕЛАНО 30.11**: `BrdFindCountCache` в core
  (ключ — вся идентичность запроса: doc_id, content_version, flags, range, байты
  паттерна; счёт запоминается и без свежего хита), mac-навигация переведена на
  `brd_edit_find_next` + кэш, forward-miss отдаёт точный total из того же скана;
  MAX_PATH и IME остаются зафиксированными ограничениями (см. выше и REQUIREMENTS Я1).
- Отложено по аудиту 24.10: эвикция `BrdDeriv` (строки вне вьюпорта) + сжатие
  `doc->scratch` — согласовать с M6 (wrap меняет модель строк); сигнальные
  `flo_alloc/realloc` с graceful-пропагатацией — только если abort-семантика пула
  (Ф2, memo 25.10) окажется недостаточной.
- Escape/fallback (аудит 2026-10-28, `docs/notes/audit_2026-10-28.md`): live-счётчик
  `BrdDoc.escape_count` и меню `Search` с переходом к битому байту сделаны; копирование
  escape'ов остаётся `U+FFFD` (private-format — backlog); точная таблица покрытия
  Consolas (`brd_width_cells`: 1 клетка для кодпоинтов с одноместным глифом в основном
  шрифте, генерируется `tools/gen_width_table.py`; остальное — 2) сделана 28.10,
  рендерер больше не измеряет ширину; точный размер декодера (P3.3), escape-аудит,
  snapshot-валидатор и вынос выбора глифа в render-policy (P3.4), переименование
  `brd_sesc` — сделаны 28.10; per-font таблицы для Cascadia/Courier и Win7-проверка —
  backlog; многоюнитовые кластеры; поиск по `×` (M7).
- P3.2 — многоюнитовые кластеры (`comp_count`/`BRD_CLUSTER_MAX_COMP`): карта суммирует
  компоненты, но шейпинг может оказаться шире `cells` и наехать на соседа. Триггер
  возврата — реальный наезд на целевом тексте (латиница/кириллица/греческий, ja/zh,
  emoji), не «любой multi-unit кластер». Кандидаты: `glyph_count`, потолок ширины,
  clip/scale; полный GB9a/GB9c — только при решении поддерживать Indic/Arabic.
  **Цветной путь (D3D+DC4) закрыт 19.12:** прогон шире своего бокса вписывается
  равномерным масштабом, клип остаётся по слоту (`plan_emoji_slot_2026-12-19.md`,
  `audit_plan_emoji_slot_2026-12-19.md`); **mac (23.12):** `CoreTextGrid`
  общий ink-aware `slotFit` для одно- и много-глифовых юнитов (natural
  позиции/ink-bounds, сдвиг/масштаб+клип; закрыты ink-only 152 и GB11/combining)
  (`plan/audit_plan_emoji_slot_mac_2026-12-23.md`,
  `plan_glyph_unit_fit_mac_2026-12-23.md`); монохромный путь Win — отдельная
  запись в Backlog.
- Per-font/Win7: `brd_width_table.c` сгенерирован из Consolas 7.00; таблицы для
  Cascadia/Courier и проверка покрытия Consolas на Win7 — регенерация/проверка в M8.
- Stage 2 — configurable glyph policy и backend hooks: таблица маркеров (escape/TAB/
  space/invisible), стиль (dim/underline/цвет), порядок fallback-шрифтов и версия
  политики в ключе `RowCache` — в данные/настройки, чтобы D3D/GDI-бэкенды и темы
  отображали ту же карту клеток без правок core (см. §5 `handoff_p3_tails.md`).
- P3.5 — поиск/замена и видимый `×`: решить в M7, ищется ли `×`, нужен ли режим «битый
  байт»; F3 остаётся под Find.
- P3.6c — детерминированный soak `test_brd_soak` (50–200 корпусов, env
  `BRED4_SOAK_ITERS`/`BRED4_SOAK_SEED`, decode→edit→save→reload+snapshot) — backlog.
- **СДЕЛАНО 2026-11-14:** `CMakeLists.txt`/`*.cmake` — A+B; `.reg` — A+B;
  WinSCP-скрипты в `.txt` — B-тир с автоопределением по первым строкам
  (`BrdLangEntry.head`, до 16 строк/4 КБ).
- **СДЕЛАНО 2026-11-14: ext+syntax в настройках.** Ключи
  `type.<ext>@<syntax>` / `tooltip.<ext>@<syntax>` (syntax — распознанный id
  или `none`; `@`, потому что `+` допустим в `.c++`), приоритет: ручной выбор →
  exact ext+syntax → legacy `type.<ext>` wildcard → глобальный
  `syntax_highlight`. `WinSession.auto_lang` хранит автоопределение до политики,
  Save As с новым расширением перезапускает детект; `WIN_PREFS_TYPE_MAX` 16→64
  (in-memory cap, INI без миграции); Current type показывает `.txt @ CMake`.
- **Подсветка вхождений выделения (как в VSCode).** Find-оверлей
  (сделано 25.12) подсвечивает совпадения запроса через
  `BRD_FILL_FIND_MATCH`/`FIND_CURRENT`; вхождения текста, выделенного без
  поиска, по-прежнему не видны. Нужен отдельный слой со своим fill kind
  (enum поисковой подсветки занят), кэш совпадений по `(content_version,
  selection text, flags)`, обновление при смене выделения/правке, лимит
  подсвеченных и отключение на мега-строках. После v1.

- **Длины путей и Windows long paths (24.11, отложено автором — пока не делаем).**
  Win32 GUI держит `MAX_PATH` = 260 сквозь всю линию: `WinDocMeta.path/canon`,
  `RecoveryInfo.path`, MRU-буфер `MAX_PATH*3`, диалоги; в манифесте
  (`res/app.manifest`) нет `longPathAware`, префикс `\\?\` срезается и
  отвергается, поэтому ОС не откроет путь >259 даже при `LongPathsEnabled=1`.
  Системный IFileDialog отказывает честно (`WIN_DLG_SYS_TOO_LONG` + тост),
  legacy `GetOpenFileName` длиннее не вернёт, но CLI-путь (`cli_path[MAX_PATH]`)
  и `win_session_install_*`/recovery копируют `wcsncpy(..., MAX_PATH-1)` —
  молчаливая обрезка (латентный риск «сохранить не туда»). TTY:
  `TtySession.path[4096]` = Linux `PATH_MAX` (macOS 1024) — реально открываемый
  путь не режется; слабости — `snprintf` в `tty_app_install` без guard и
  конфиг-пути `dir[1024]/path[1200]`. mac GUI своего лимита не имеет
  (Swift String/URL, предел ОС 1024). Порядок работ:
  (1) Windows — явный отказ вместо обрезки на CLI/install/recovery; (2) tty —
  guard длины в `tty_app_install`, расширить конфиг-буферы; (3) при реальной
  потребности — long paths (`longPathAware` + динамические буферы + `\\?\`);
  (4) mac GUI — **СДЕЛАНО 30.11**: `PathBrief` (win-правила с `…/`, бюджет
  65, лист целиком) в Recent-меню + `toolTip` полного пути, alert открытия
  тоже с brief-путём. Аудит и цифры — `memo/facts-common.md` (24.11).

- **Паритетные хвосты (15.12).** mac GUI: batch print CLI — у win и tty
  есть `--print` (+ `--out`/`--pages`), у mac только `--open-path`; в
  `plan_print_mac_2026-12-03.md` CLI-печать сознательно вынесена за срез,
  нужен отдельный этап, если batch-сценарий нужен. Windows: long paths —
  подробный разбор в пункте «Длины путей и Windows long paths» выше;
  статус тот же (отложено автором; сначала — явный отказ вместо обрезки,
  затем при потребности `longPathAware`/динамические буферы). TTY-хвосты
  (encoding/Reload As, per-type settings, поля печати в Settings,
  Find/Replace) — **СДЕЛАНО 15.12**,
  `docs/notes/plan_tty_parity_2026-12-15.md`; tty recovery —
  **СДЕЛАНО 16.12** (`docs/notes/plan_recovery_tty_2026-12-16.md`,
  `audit_plan_recovery_tty_2026-12-16.md`): полный recovery с
  периодическими снапшотами (3/15 с, 16/64 MiB), claim на flock,
  startup/Open restore-промптом, списком `File → Recovery...`, cleanup и
  `.done/.bad/.unsupported`; открыта живая приёмка.

### Инженерный долг (после B3, 07.12)

- **B3b — атомарность debug-счётчиков `g_walk` — СДЕЛАНО** (коммит
  `7d27189`): поля `BrdWrapWalkStats`/`BrdGridWalkStats` в
  `brd_wrap.c`/`brd_grid.c` — `_Atomic uint64_t`, инкременты и геттеры
  через relaxed load/store.
- **TSan-гейт (mac clang) — СДЕЛАНО 09.12.** `BRED4_TSAN` по образцу UBSan:
  `-fsanitize=thread` на C/CXX, MSVC и комбинации с ASan/UBSan →
  `FATAL_ERROR`, Swift-таргеты не создаются, `./build.sh TSan` →
  `build/TSan`, гейт `ctest -LE perf` **59/59** на 09.12 (после этапа 5 —
  **64/64**, включая изолированный
  `test_brd_doc_threads`: полный прогон инициализирует общее состояние
  до старта workers и может маскировать гонку). Apple clang без
  `<threads.h>` получил pthread-плечо `tests/test_threads.h`, поэтому
  `threads.*` в `test_brd_doc` снова идут на mac. Первый прогон нашёл
  ленивую гонку `page_size()` в `tests/posix_vmem.c` (исправлено
  атомиком). Windows-печать (GDI `job_thread`, WinRT pool) вне гейта:
  у MSVC TSan нет, там покрытие — атомики B3, контракт `brd_print.h`
  и код-ревью.

## Стратегия тестов (сквозная)

- **`build.bat`**: собирает все цели и запускает только тривиальный `test_core`; это не
  smoke-набор, а проверка, что бинарники собрались.
- **Быстрый цикл** (2026-11-05): `test.bat fast` — метка `fast`, все лёгкие кейсы
  (~20 с Debug). Модульный быстрый срез — `test.bat core` / `test.bat win32`.
- **Полный `ctest`** (2026-12-18: mac Debug — 78 записей, 76 блокирующих;
  Windows — 78 блокирующих + 6 perf, fast — 75; Linux/WSL — 64 блокирующих,
  65 записей с perf): core +
  render numeric + edit/matrix/monkey +
  recovery/MRU/prefs/find_store + policy-проверки (`core_pure`/`fs_policy`/
  `test_hermetic`/`generated_tables`/`generated_lex_vm`/`grammars_manifest`) — гейт после
  крупных изменений. Тяжёлые `test_brd_doc_stress` (мега-строки, paste storm) и
  `generated_lex_vm` (~45 с, сверка tier-A таблиц) помечены
  `slow` и в fast не входят. Бенчи и perf-прогон — отдельно (`gate.bat`, non-blocking).
- **ReleaseStatic** — поставляемая конфигурация (static CRT, паритет с тегом), а
  **Release** — dev-сборка с динамическим CRT; обе собираются и тестируются только
  по явному указанию пользователя (`gate.bat release` / `test.bat full ReleaseStatic`).
- **TSan (mac clang)** — `./build.sh TSan`, гейт `ctest --test-dir
  build/TSan -LE perf`; C+tty набор без Swift, потоки покрывают
  `threads.*` в `test_brd_doc` (pthread-плечо `tests/test_threads.h`).
- **PNG/визуальные критерии**: пиксельные эталоны — env-gated/manual (`BRED4_PNG`,
  `BRED4_PNG_ASSET`, `BRED4_PNG_PT`, `BRED4_PNG_ROW`); ASCII-таблицы и slot-тесты
  автоматизированы в ctest.
- **Подсветка (M7.5/M7.6)**: `test_brd_lex` (golden-токены, инкремент ≡ полный
  релекс), `test_brd_bracket`; oracle-golden `vscode-textmate` — маленькие JSON-дампы
  в `tests/assets`, Node остаётся только в пробнике `lex_probe1`; `bench_lex`
  (MB/s по языкам, кадр, approx). Числа-ориентиры — r1/r4/r5/r3.
- **Fuzz/soak** decode→edit→save→reload — backlog (P3.6c).

## Риски и меры

| Риск | Мера |
|---|---|
| Повтор провала прототипа: дробные ширины emoji/CJK | Точная таблица покрытия `brd_width_cells` (Consolas, `tools/gen_width_table.py`) + собственная сетка как истина; numeric slot-тесты в ctest; ASCII-таблицы как визуальный критерий |
| Тормоза на длинных строках | Слайсинг с порогом и запасом; счётчик «layout длиннее слайса» как ассерт; стресс sample_minified.js с M2 |
| Win7-специфика (нет fallback DWrite, системный DPI) | Свой выбор шрифта по диапазонам в сегментации; Win7 VM-прогоны GDI-печати — 04.12 (M8.6); физические принтеры — открыты; per-font таблицы Cascadia/Courier и проверка Consolas на Win7 — backlog |
| O(rows) memmove на Enter в огромных файлах | Осознанный лимит v1 (256 МБ); задел — будущий piece-массив строк (не в v1) |
| Потеря байтов при сохранении (дыра U+FFFD прототипа) | D1 закрыт в M5 (круговые побайтовые тесты); остаточный риск — `odd_tail_shifted` после правки за нечётным UTF-16-хвостом, предупреждение при save (audit 28.10) |
| Расползание объёма M2 | Рендер-ядро принимается без редактирования; ввод/селекция — M3 |
| Тосты не покрыты тестами (load/save/recovery в `win_main.c`) | Шов `WIN_TOAST_TEST` пишет pushes в тестовых целях с `win_toast.c`; тосты `win_main.c` остаются manual (нет тестовой цели с `win_main.c`) |
| Визуальные регрессии рендера | Numeric-кейсы в ctest (`test_render_win32`, `test_render_glyphs`, edit/matrix/monkey); PNG-эталоны — env-gated/manual |
| Нет fuzz/soak decode→edit→save→reload | Random-корпус кодека и отдельные save/snapshot/edit-тесты; комбинированный soak — backlog P3.6c |
| Ink overflow многоюнитового кластера | P3.2 backlog: `comp_count`/`BRD_CLUSTER_MAX_COMP`; триггер — реальный наезд на целевом тексте; кандидаты `glyph_count`/потолок/clip. Цветной путь Win закрыт 19.12 (fit-to-box масштабом, клип по слоту); mac закрыт 23.12 (общий ink-aware `CoreTextGrid.slotFit` для одно-/много-глифовых); монохром Win — Backlog |
| Regex-подмножество TextMate против реальных грамматик | r1: без lookaround проходит 4/16, с lookahead+lookbehind — 15/16; backrefs/subroutines — локальная деградация (Markdown 23%, PHP/C# 6%); спайк `lex_probe1` |
| Крупные литеральные альтернативы (CSS property-names и т.п.) | r5: 4.7 µs/попытка без trie; trie/AC + first-byte dispatch обязательны в M7.6 |
| Лицензии грамматик/тем | `docs/third_party.md`; MIT VS Code + поштучная проверка upstream (PHP/PS/Markdown/XML/INI/bat/CSV) |
