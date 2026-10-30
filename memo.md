# memo.md — технический журнал (bred4)

Полная история до 2026-10-19: `archive/memo-full-2026-10-19.md` (записи 2026-10-10…10-17: M0–M3, рендер-ядро, глик-фиксы, крэш-инструменты), 2026-10-19…10-21 (пул 512 МБ, bulk-вставка, каретки-фиксы, M4 split, фейк-клипборд): `archive/memo-full-2026-10-21.md`; 2026-10-24…10-25 (M5 R1–R9, аудит исходников, фазы Ф1–Ф4 плана по аудиту): `archive/memo-full-2026-10-25.md`; 2026-10-26 (Tab/Shift+Tab, anchor, тосты, детект UTF-16 без BOM, приёмка M5, escape при Save As и маркер ⊗): `archive/memo-full-2026-10-26.md`; 2026-10-27 до записи о recovery: `archive/memo-full-2026-10-27.md`; 2026-10-28 (дневной журнал до P3.6a/P3.7): `archive/memo-full-2026-10-28b.md`; 2026-10-29 (фиксы wrap-каретки и производительности, M6): `archive/memo-full-2026-10-29.md`; 2026-10-29 после handoff M6 (фиксы wrap: пробел в мега-строке, пиксельный дребезг ряда, Enter в мега-строке, стрелки на концах под-строк, выделение при тоггле; пол ширины wrap): `archive/memo-full-2026-10-29b.md`; поиск по тексту.

## Дежурное

**Проект**: текстовый редактор на C (Win32, Win7-база `_WIN32_WINNT=0x0601`; единственный C++ TU — шов d2d). Правила — AGENTS.md корня (комментарии в коде только при необходимости, на английском; SVN-репозиторий модифицирует только пользователь; cmake/ninja из VS 18: `C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe`, в PATH нет).

**Сборка**: `build.bat [Debug|Release|DebugStatic]` (в работе ТОЛЬКО Debug): vcvars64 + Ninja; Debug → `build\` (там же `compile_commands.json` для clangd), прочие конфиги → `build\<Конфиг>` (решение автора 17.10; идея CMAKE_EXPORT_COMPILE_COMMANDS_PREFIX урезана — CMake 4.3.1 игнорирует). `build.bat` после сборки запускает только тривиальный `test_core`; полный `ctest` (29 целей) — ручной гейт. Из Git Bash: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` (с `//c` НЕ совмещать). VS-вариант: `cmake -S . -B build/vs -G "Visual Studio 18 2026"`. /W4 зелёно, кроме предсуществующих C4028 в вендоренном tests/ubench.h (только bred4_bench, вне ctest) и C4996/C4100 в test_brd_doc.c (PasteStorm-тесты; к каретке paste не относятся). **DebugStatic** (19.10): копия Debug на статическом CRT (`/MTd`, без нераспространяемых VC debug-DLL) — выкладка на другие машины/VM; путь assets зашит относительным (`assets\` рядом с exe, читается от cwd процесса); на VM брать bred4.exe + assets\ (+ .pdb рядом для краш-стеков). Win7-тест (20.10) пройден, `dist\`-набор удалён; по решению автора DebugStatic не собирается рутинно — только по запросу (`build.bat DebugStatic`). Тесты: ctest 29 (19 core-бинарников, включая `test_brd_wrap`, + test_render_glyphs, test_edit_win32, test_edit_matrix_win32, test_render_win32, test_monkey_win32, test_monkey_split_win32, test_recovery_win32, test_mru_win32 + core_pure + fs_policy).

**Логи**: приложение — `bred4_dbg.log` (append, ротация 10 МБ; пишется рядом с exe, НЕ в cwd — проверено 22.10; открыт `_SH_DENYNO` — читается другими программами на ходу): DEBUG — только аномалии рендера (`DrawGlyphRun rejected`, `grid: cluster sum != width`, `utf16 clusters != map`, `layout exceeds slice`, `no cache/no layout`, краевой p2c, `hwnd %p: caret r:c out of clip (…)` — каретка за правой границей клипа, раз на смену row/col/h_scroll) + INFO-журнал действий пользователя (`key: <хотkey> …`, `clipboard: copy|cut|paste N chars …: "…"`, открытие файла — `load_path`): у всех команд суффикс `(pane %d, caret r:c goal %d scroll h:v[, sel | blk …])` — единицы: h_scroll в ячейках, v_scroll в строках, goal в целых ячейках, caret/sel в байтах; `split: %d (pane %d)`; Enter/Tab логируются после операции, хоткеи — после, clipboard — до; обычные WM_CHAR не журналируются (гейт спама, протокол 17.10); спам рендера — на TRACE (`win_log_set_level(WIN_LOG_TRACE)`). На exit, после free_doc и до flo_pool_destroy — `flo exit: <live blocks>, <bytes>` (INFO при пусто, ERROR + « - LEAK» при живых; перед записью уровень поднимается до INFO ради Release-дефолта OFF). OOM-пути (flo-пул + C-куча) пишут ERROR `OOM: <flo|malloc> <сайт> <байты>[ — detail]` через хук `brd_oom` (ставит win_main; core остаётся без платформенных заголовков). **Исчерпание flo-пула — ФАТАЛЬНО в любой конфигурации**: после отчёта в лог `abort()` (контракт flo_pool.h); malloc-пути — graceful NULL. Тесты — отдельный `bred4_test_dbg.log` (`WIN_LOG_TEST`, truncate, без ротации; headless-гейт не пишет key/clipboard); `win_log_shutdown` идемпотентен и на atexit. DEBUG-краш: стек через StackWalk64 в `win_log.c` (символы bred4.pdb рядом с exe; для 0xC0000005 строка «AV: read/write/execute at …»), финальная запись `=== bred4 exit ===` — на ERROR. Recovery: `recovery: wrote/claimed/restored/dropped/spawned/...`, session end — `endsession: query lParam=...` и `endsession: wParam=...`, активация — `activate: existing window for ...`; ошибки recovery идут в WARN/ERROR.

**Recovery**: `%LOCALAPPDATA%\Bred4\Recovery\rec-<pid>-<tick>-<n>.brd` (override `BRED4_RECOVERY_DIR`); атомарная запись `.tmp` + `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)`; claim — `<name>.<pid>.claim`, дочерний процесс получает claim через env `BRED4_RECOVER_FILE`, веер окон — `CreateProcessW` самого exe. Снимок — core `brd_snapshot.c/h` (внутренние байты строк как есть, исходная кодировка/BOM/EOL, `paste_eol`/`is_mixed_eol`; restore собирает `BrdFile` без декодирования, clean-строки снова ссылаются на `raw_buf`). Контейнер и политика — `win_recovery.c/h` + `win_main.c`: путь канонизируется `win_path_canonical` (`GetFinalPathNameByHandle`, `\\?\` срезается), активация — скрытый child-маркер `Bred4DocPath` + `FindWindowExW`/`GetWindowTextW` (без SendMessage), геометрия — `WINDOWPLACEMENT` с клампом к рабочей области. Тесты — `test_brd_snapshot`, `test_recovery_win32`.

**Утечки malloc (Debug)**: каждый exe (XCU-инициализация в `win_vmem.c`, линкуется во все бинарники) включает `_CRTDBG_LEAK_CHECK_DF` — дамп утечек malloc в stderr в конце процесса (в ctest-выхлопе виден, тесты не заваливает); `BRED4_BREAK_ALLOC=<n>` — int3 на N-й аллокации под отладчиком. На 26.10 набор чист (0 дампов по всем 21 бинарникам); регресс-тест `range_delete_frees_clean_line_deriv` (`_CrtMemCheckpoint`) сторожит BrdDeriv-утечку.

**Serena**: инстанс `serena` — `--project E:\cpp\work\bred4`, language_servers [cpp] (clangd 19.1.2 --background-index, скачан Serena сам), encoding utf-8, ignored_paths [build, out]; compile_commands.json из `build\`. Инстанс `serena-bred3` — `--project E:\cpp\bred3_r1` (экспорт `svn export -r BASE E:\cpp\bred3`, движок в Old/renderer.cpp) с `read_only: true` + excluded_tools: единственный активный пишущий инструмент `replace_in_files`, в bred3 — только с `dry_run: true`. История bred3: единственная ревизия 2015 + полузаброшенная переделка. Оба инстанса (и все 4 проекта) — `--context claude-code` + `--enable-web-dashboard false` (унифицировано 2026-10-19; в AviaForm/TFlex тогда заменён ide-assistant и --open-web-dashboard).

**Пул памяти (норматив)**: пул 512 МБ (`win_main.c: flo_pool_create(512, …)`; ВА резервируется лениво, RAM растёт по факту коммита) ⇒ комфортная зона правки (≈½ пула; запас под one-shot payload'ы Delete/Undo и transient-копии массива линий): файл до **~25–30 МБ текста при строках ~30 байт (≈1 млн активных/редактируемых строк)**, до **~100–110 МБ текста при строках ~1 КБ (≈100 тыс. строк)**; худший случай — короткострочные файлы: активная (когда-либо правившаяся) строка стоит `2·len+~170` б пула (гап-блок 48+len+64, payload insert-операции истории 48+len, массив 32+len/8) против ~36 б у нетронутой — правка дороже «обычной» строки ~в 7 раз. С фиксами (9) вставка в гигантскую строку стоит O(клип + один хвост) вместо O(строк×хвост). M6 (28.10) добавил инкрементальные клетки, flatten-кэш активной строки, gap-резерв 1/8 для больших блоков и wrap-раскладку (malloc, не пул); нормы пула после M6 не перемерялись — кандидат на повторный замер. `flo_squeeze` вызывается на смене файла (win_main load_path, сразу после free_doc): декоммит RAM закрытого документа + один memmove live-блоков нового в префикс (VA-резерв 512 МБ не освобождается); когда появится «File New» — тот же принцип.

**Статус вех**: M0 (каркас CMake/build.bat/окно), M1 (ядро текста: WTF-8, гэпы, история; undo/redo возвращает выделение и каретку), M2 (рендер-ядро «сетка» + гуттер/статус-бар/Ctrl+wheel zoom/невидимые; закрыт программно и по чек-листам) и M3 (окно редактора: ввод/селекция/скролл; drag-автоскролл по обеим осям) — выполнены. M4 (split) выполнена 22.10: синхронизация `brd_view_apply_edit`, перенос вида VSCode-паритетом (принят автором); приёмка — Win7 DebugStatic пройден автором, разные-DPI закрыты программным тестом `SetDpi*` (живой drag между мониторами не проверен — нет стенда, решение автора); eat-undo каретки при undo — норма (VSCode/bred3-паритет); перетаскиваемый разделитель — Backlog. Хвосты: плавность ввода в очень длинных строках закрыта в M6 (инкрементальные клетки, flatten-кэш, seeded-карты, landmarks). **M6** (word wrap + ввод-оптимизация) сделан 28.10 — см. LOG; wrap не персистится (M7), блок-селекция при wrap недоступна, live-resize с видимой мега-строкой — known issue. Приёмка M3 на Win7 закрыта 21.10 — пройдена на VM и на реальной машине. Клавиатура по образцу bred3 перенесена: word-del, скролл без каретки, экран-jumps, CUA-алиасы; bred3-специфика (Ctrl+K-префикс, вертикальное выделение) — см. архив/скрипты. Доки vspace-фич Т12–Т15 — docs/notes/. **M5** (файлы и кодировки) функционально закрыт (Ф1–Ф6, приёмка R1–R9, аудит-план Ф1–Ф4); приёмка Ф7 закрыта 27.10 по чек-листу `docs/notes/acceptance_m5.md` — все пункты `[x]`, единственный `[-]` — авторская пометка о падении, не провал; автодетект UTF-16-без-BOM для кириллицы добавлен (26.10), Win7-VM отложен до M8. 29.10: внешние изменения файла переведены на TaskDialog, на активации чистого документа — вопрос о перечитывании (`prompt_reload_on_activate`, default on); пункты ручной приёмки — в живом `checklist_m7_wrap_visual.md` (раздел «Внешние изменения файла и диалоги»), `acceptance_m5.md` закрыт и не тронут; там же window-wide `View → Show Invisibles` (Ctrl+8) и точный пересчёт клеток на стыке кластеров (extend/ZWJ/RI). **M5.5** (MRU последних файлов, `%LOCALAPPDATA%\Bred4\settings.ini`) сделан 27.10: ctest 25/25, Debug `/W4` чисто; ручная GUI-приёмка ждёт разрешения автора. **M5.6** (инвариант «не будить диск» в остальном коде) сделан 28.10: канонический путь кэшируется, recovery-скан и `activate_existing` сравнивают строки, `fs_policy`; ctest 26/26; GUI-приёмка (Process Monitor) ждёт разрешения.

**Закрытые значимые баги**: «й е́» (foo4, ориентация clusterMap), Shift+wheel sample_lang_jp.hx (конвенции byte_off при h_scroll>0), NULL-write в brd_doc_delete_eol (охрана out-параметров), Ctrl+Backspace вставлял невидимый DEL (WM_CHAR 0x7F), Alt+Tab-фокус (см. LOG 17.10), каретка по Y «мимо строки», регрессия foo3 (якорь маркеров на нарисованных спанах; 14.10 (02:36); продолжение — docs/notes/handoff_m3_polish.md), каретка/выделение в gutter при h-скролле влево + вертикальный drag оставлял каретку за кадром (19.10), **AV read 0x8 при undo после copy+paste×N+Ctrl+A+Del — use-after-move массива строк в split_line_at/activate_line (20.10, см. LOG)**, **OOM при вставке построчного клипа в документ с гигантской строкой (sample_minified.js): каждый split мега-строки реплицировал весь хвост в новый гап-блок, а голова не сжималась (~2.35 МБ/строку клипа, ~1.2 ГБ на одну вставку; + побайтовый brd_gap_extract); фикс — brd_gap_shrink после удалений + bulk-вставка brd_doc_insert_block/INSERT_RANGE (20.10, LOG (9))**, **каретка после paste уходила в конец строки за вытесненным хвостом, а после redo вставала на позицию до вставки (регрессии bulk-рефактора; 20.10, LOG (10))**, **каретка не видна после вставки мега-строки в НЕ-argmax строку (paste 1·млн-клипа sample_mega.json в 1.hx): cells_bump для >64К ставил max_cells = ячейки куска (без префикса строки) и не запускал скан → max_scroll_h урезан → reveal паркует h_scroll за ~40 клеток до каретки; Left на конце строки >8К прыгал на край окна карты (−45), далее качание ±1 без скролла (21.10, см. LOG)**, **undo-восстановление >64K-строки (Ctrl+Z после удаления диапазона; piece-строки insert_range_content без honest added) не росило max_cells и не армило скан → max занижен навсегда → max_scroll_h≈0, каретка/шаги кластеров вне клипа в любой панели; всплыло на приёмке split-фичи 22.10, см. LOG**, **каретка фокусной панели уезжала за фолд при смене DPI (win_edit_set_dpi делал только clamp; reveal был только на смене фокуса/клавише, а смена DPI фокус не меняет); найдена программным DPI-тестом, закрыта ensure_caret_visible в set_dpi по контракту SCAN_PUBLISHED (22.10, см. LOG)**, **каретка исчезала после Home в wrap: float-сокращение `(pl − start·cw) + start·cw` давало x на 1.5e-5 левее pl и строгий `caret_x_on` не создавал CARET-fill, а LINE_START ставил affinity START до поиска ряда и на точке переноса уходил в нижний ряд; фикс — кламп x каретки в границы ряда + допуск 0.5 px в caret_x_on + порядок affinity (29.10, см. LOG)**.

**Инструменты**: PNG-дамп рендера (test_render_win32; env `BRED4_PNG_PT`, дефолт 36, 6–72; на время дампа рендерер возвращается на 12pt), кроп `temp/crop_render.py` (env SRC/OUT/LH/X0/X1/SCALE/ROWS); headless monkey-тест test_monkey_win32; бенчмарк Enter — temp/bench_enter; QPC-щупы старта/кадров `BRED4_PROFILE=1` (строки `prof:` в bred4_dbg.log; временные, снимутся после разбора холодного старта VM, запись 19.10 (4)); **cdbX64** (`%LOCALAPPDATA%\Microsoft\WindowsApps\cdbX64.exe`, поставлен автором 20.10): `MSYS_NO_PATHCONV=1 cdbX64 -g -G -y "<dir с pdb>" -c "g; r; k; q" <exe> [args-после-exe-не-начинающиеся-с-дефиса — опции cdb съедает `--filter`!]` — живой стек с регистрами. Тестовый шов тостов — `WIN_TOAST_TEST` (счётчик, последний текст, `path_off`, `BRED4_TOAST_MS`) в тестовых целях с `win_toast.c`; тосты `win_main.c` (load/save/recovery) — manual. Симулятор session end без logoff — `tools/sim_session_end.ps1` (находит `Bred4MainWnd`, шлёт `WM_QUERYENDSESSION` + `WM_ENDSESSION(TRUE)` + `WM_DESTROY`: recovery пишется и остаётся, процесс выходит штатно; `-List`, `-TargetPid`; запускать с той же целостностью, что и bred4).

**Стеки в bred4_dbg.log**: атрибуция по ближайшим ПУБЛИЧНЫМ символам, статические функции doc-ядра (blob_*, split_line_at…) показываются именами соседей — не доверять именам в стеке без сверки по PDB/дизасму; DebugStatic — /Od без инлайна/RTC, но лог-функция стека (win_log.c) всё равно может промахнуться по функциональному границу.

<!-- LOG -->

## 2026-10-29 — wrap: пол ширины 16 клеток, h_scroll ниже пола

**Мотив.** Ширина wrap-раскладки клампилась только в 1 клетку: на узкой панели мега-строка
распадалась на ряд на клетку — миллионы точек переноса (~19 МБ на sample_minified при ширине 1) и
долгий первый замер. В bred3 был лимит 16 с возвратом горизонтального скролла при выходе за
край — перенесли.

**Платформа** (`src/platform/win32/win_edit.c`):
`WRAP_MIN_WIDTH_CELLS 16`; `wrap_width_cells` = `max(16, floor(area/cw))`;
`max_scroll_h` считает «ширину содержимого» как `brd_wrap_width` в wrap (вне wrap —
`doc->max_cells`), поэтому диапазон положителен только ниже пола; `clamp_scroll` больше не
обнуляет h_scroll в wrap, а клампит общим правилом; `update_scrollbar` держит
disabled-вид только при `wrap_on && max_h == 0`; `ensure_caret_visible` в wrap после
вертикали двигает h_scroll по экранной колонке каретки (`cell − row.start_cell`) той же
формулой, что no-wrap; сняты гейты с WM_HSCROLL, `SCROLL_CHAR_LEFT/RIGHT` (Alt+←/→),
Shift-колеса; горизонтальный автоскролл запрещён только при `max_scroll_h == 0`;
`win_edit_set_wrap(on)` больше не обнуляет h_scroll (кламп + reveal разрулят);
`win_edit_get_view` у wrap-панели пишет `h_scroll = 0` (MRU/recovery остаются логическими).
Заодно `SB_RIGHT` в wrap целится в ширину ряда, а не в `max_cells`.

**Рендер** (`src/render/win_edit_renderer_d2d.c`): окно ряда остаётся полным
`[start_cell, end_cell)` (seeded map, кэш рядов не зависит от h_scroll — горизонтальный
скролл это только repaint), а сдвиг делает `origin_x` (в wrap вычитает
`h_scroll·cell_w`; в plain h_scroll уже сидит в `spans[].left`). `view_wrap` поднят выше
`origin_x`; clamp каретки в `caret_geom` считается от сдвинутого origin.

**Граница пола.** При `fit == 15` ширина уже 16, но `visible_cells = fit + 1 = 16` ⇒
`max_scroll_h = 0`: конец ряда виден в правом паде (PAD_RIGHT_CELLS = 2), реальный скролл
включается с `fit <= 14`.

**Тесты.** `Edit.WrapNarrowPaneKeepsMinimumWidthAndScrollsH` (панель ~10 клеток: ширина 16,
4 ряда на 60 клетках, SB_HORZ nMax > 0, End раскрывает каретку, Alt+←/→ и Shift-колесо
двигают h_scroll, Home возвращает 0); `Edit.WrapWidePaneDisablesHScroll` (шире пола:
h_scroll 0, бар disabled); `Edit.WrapResizeAcrossFloorClampsHScroll` (узкая→широкая→узкая).
Рендер: `render.wrap_row_h_scrolled_geometry` (h_scroll = 5: `col_to_x` = `pl − 5·cw + j·cw`,
клик по экранной колонке j попадает в ту же клетку, каретка на экранной колонке 5 ровно в
`pl`, slice-overflow = 0).

**Гейт (Debug; Release по просьбе не собирал).** test_edit_win32 101/101 (wrap 20),
test_render_win32 36/36, test_brd_wrap 23/23, ctest 29/29. `bred4.exe` не запускался, SVN не
трогался. Доки: ARCHITECTURE §8, PLAN (M6), handoff_m6_wrap §2/зона 13. memo.md ротирован в
`archive/memo-full-2026-10-29b.md` (лог 16.9 КБ, рабочий файл 19.4 КБ).

## 2026-10-29 — handoff для следующей задачи (M7)

Создан `docs/notes/handoff_m7_wrap.md`: таблица шести фиксов wrap/каретки от 29.10
(симптом → причина → фикс → регресс-тест), актуальная карта кода, обновлённые контракты
(ресинк от первого ряда, чьё окно достаёт до клетки правки; точные split/merge;
окно-относительные x в double + сдвиг origin в wrap; двусторонняя позиция переноса для
стрелок; пол ширины 16 и возврат h_scroll ниже пола; STREAM-выделение переживает тоггл;
h_scroll wrap-панели не персистится), 15 подозрительных зон, рецепт проверки с чек-листом
«что гонять после чего» и бюджетами, план следующей задачи (персистенция wrap-флага:
секция `[settings]` в `settings.ini` — парсер уже пропускает неизвестные секции,
применение до `restore_view`, галочка меню, тесты) и числа для сравнения при регрессиях.
Код не менялся; `bred4.exe` не запускался, SVN не трогался.
## 2026-10-29 — чек-лист визуальной приёмки wrap

По `docs/notes/handoff_m7_wrap.md` (§4 подозрительные зоны, §6.2, контракты §3) составлен
чек-лист визуальной проверки wrap: отрисовка каретки на стыках переноса (affinity, клик у
правого края, мигание при полной перерисовке), STREAM-выделение через стыки и его сдвиг при
h_scroll, мега-строки (ввод пробелов, Enter/Backspace split/merge, правка таба, undo), пол
ширины 16 и h_scroll в обе стороны (граница fit 15/14, Shift-колесо, Alt+стрелки,
автоскролл, зум/DPI), табы/CJK/кластеры на стыках, тоггл на проскролленной мега-строке,
сплит с разными ширинами, смена документа с тем же числом строк, preview без wrap,
EOL/EOF/гаттер/статусбар, фоновый скан после idle, live-resize (известный лаг) и будущие
M7-крючки (поиск, скобки, BLOCK). Числовые регрессы покрыты тестами §5 — чек-лист только
про то, что видно глазами; сохранён в `docs/notes/checklist_m7_wrap_visual.md` (блок
«Окружение», чекбоксы по разделам с полем «Замечания», известные дефекты, M7-крючки, итог).
Код не менялся; `bred4.exe` не запускался, SVN не трогался.
## 2026-10-29 — wrap: ресайз не прыгает, goal перепривязывается

**Симптомы.** При ненулевом v_scroll и горизонтальном ресайзе wrap-панели вид прыгал дважды
(foo4): сначала `brd_wrap_set_width` переводил всю раскладку в EST (`total = line_count`),
`clamp_scroll` тянул v_scroll к схлопнутому максимуму, а reveal сфокусированной панели считал
зрительный ряд каретки по оценкам; затем фоновый скан измерял строки выше вьюпорта,
`line_first_row` рос, и тот же номер ряда указывал на другой контент. Второй симптом: после
ресайза Up/Down уходили не в ту колонку — wrap goal это экранная колонка (`caret_cell −
start_cell`), брейки сдвинулись, а goal перевыводился только тогглом.

**Фикс (`win_edit.c`).** Верхний ряд захватывается как `(line, start_cell)` до смены ширины и
перепривязывается после (новый локальный ряд через `brd_wrap_row_of_cell` + `line_first_row`);
пока идёт скан, `wrap_anchor_apply` в TIMER_SCAN пересчитывает v_scroll от якоря на каждом
тике, `max_scroll_v` не опускается ниже якоря, `scroll_to_rows`/`wrap_note_edit` перецепляют
якорь при внешнем сдвиге вида, якорь снимается на завершении скана и на
set_doc/set_wrap/restore_view/copy_view. Видимое окно измеряется синхронно
(`wrap_measure_viewport`) — иначе строки между якорем и кареткой дорастают при уточнении
оценок и каретка сползает из вида. WM_SIZE больше не раскрывает каретку, уведённую скроллом
из вида, и не делает этого на дублирующем WM_SIZE с той же шириной (флаги
`WRAP_SYNC_WIDTH_CHANGED`/`WRAP_SYNC_CARET_VISIBLE`). Goal перепривязывается лениво:
`goal_of_caret` запоминает ширину, `goal_sync_layout` в начале `wrap_move_to_visual`
перевыводит цель при расхождении ширины (покрывает ресайз, зум, DPI; возврат к прежней ширине
цель не портит).

**Тесты.** `Edit.WrapResizeKeepsTopRow` (без фокуса: верхний `(line, start_cell)` тот же сразу
после WM_SIZE и после полного скана, total точный), `WrapResizeFocusedScanKeepsCaret` (с
фокусом: верх стабилен, каретка остаётся в вьюпорте), `WrapResizeReanchorsGoal` (после сужения
Down идёт в экранную колонку каретки, debug_goal совпадает), `WrapResizeOffscreenCaretKeepsView`
(каретка вне вида — ресайз не прыгает к ней). test_edit_win32 105/105, test_render_win32 36/36,
test_brd_wrap 23/23, ctest 29/29; бюджеты: стрелки mega wrap 4.1/4.1 мс (бюджет 50), кадр
sample_minified wrap 391 мс cold. Доки: ARCHITECTURE §8, handoff §3/§4.1/§5. `bred4.exe` не запускался,
SVN не трогался.
## 2026-10-29 — оценка: overwrite-каретка тонкая на EOL

**Вопрос.** В overwrite каретка на конце строки/подстроки рисуется тонкой, как в insert.

**Ответ.** Это заложено в рендере: `caret_geom` отдаёт ширину кластера под кареткой, а за
концом ряда/строки `cwd = 0`; `compute_fills` (`win_edit_renderer_d2d.c:998`) делает блок
только при `overwrite && cwd > 0`, иначе рисует 2px-бар. Поведение закреплено тестом
`render.caret_past_eol_is_thin_bar` (там даже выставлен `.overwrite = true`). На переносе та
же байтовая позиция выглядит по-разному: END-affinity — бар на верхнем ряду, START — блок на
нижнем. BLOCK-каретка при этом рисуется клеткой и за концом строки (`:1375`), т.е. рендер
умеет блок в паде. Оценка: как UX — дефект (пропадает индикатор режима; VS Code держит блок и
на EOL); правка потребует политики для правого края окна (сейчас блок за краем скрывается
через `caret_x_on`) и переписывания теста. Код не менялся, `bred4.exe` не запускался.
## 2026-10-29 — overwrite-каретка: блок и за концом строки/ряда

**Симптом.** В overwrite каретка на EOL и на конце подстроки рисовалась тонким 2px-баром, как
в insert: `caret_geom` отдаёт ширину кластера, а за концом строки/ряда `brd_grid_col_step`
возвращает тот же col → `cwd = 0`, и `compute_fills` ставил блок только при
`overwrite && cwd > 0`. На брейке одна и та же позиция выглядела по-разному: END — бар,
START — блок; другого индикатора overwrite в UI нет.

**Фикс (`win_edit_renderer_d2d.c`).** Блок теперь `sel_mode == BLOCK || overwrite`, ширина
`cwd > 0 ? cwd : cell_w` — за концом строки/ряда ровно клетка (в wrap END-сторона даёт клетку
в правом паде верхнего ряда, START — блок над первым кластером нижнего). Insert и BLOCK не
менялись; кисть блока та же (alpha 0.45), поэтому EOL-стрелки под кареткой просвечивают.
Клип справа не менялся.

**Тесты.** `render.caret_past_eol_shape` (insert — бар, overwrite — блок на EOL, h_scroll,
BLOCK как был) и `render.wrap_overwrite_caret_at_row_ends` (END/START/h_scroll/insert).
test_render_win32 37/37, test_edit_win32 105/105, ctest 29/29. Доки: ARCHITECTURE §10,
handoff §3. `bred4.exe` не запускался, SVN не трогался.
## 2026-10-29 — чек-лист wrap: формулировка и аудит покрытия

**Правки.** В `docs/notes/checklist_m7_wrap_visual.md` переписан пункт про split/merge: вместо
«каретка нулевой ширины» — «каретка в позиции без кластера (конец строки/пустая строка)
рисуется баром (insert) или клеткой (overwrite), видна и на правильном визуальном ряду».
`Edit.WrapArrowsAtRowEnds` зависел от ширины панели, оставленной предыдущими тестами (в
фильтрованном прогоне `total > 6` падал): тест теперь сам сужает панель до ~48 клеток и
восстанавливает 1184x361.

**Аудит покрытия.** 24 wrap-теста `test_edit_win32`, 6 render-wrap, 23 core — зелёные;
ctest 29/29. Покрыто автотестами: пол 16/narrow/wide/expand, тоггл STREAM/BLOCK, пробелы в
мега-строке, табы в раскладке, Delete CJK на конце ряда, x продолжений рядов. Частично
(геометрия/ядро да, отрисовка глазами): выделение через стык, Enter/Backspace без скачка,
undo/redo, зум/DPI/сплит, DOC_APPLY, производительность. Не покрыто и требует глаз:
Shift+выделение через переносы, клик/двойной клик на продолжении, автоскролл в wrap,
selection под h_scroll, invisible-режим, fit==15, preview/MRU/recovery, статусбар, EOL/EOF в
wrap, плавность. M7-крючки поиска/скобок не реализованы. Код приложения не менялся;
`bred4.exe` не запускался, SVN не трогался.
## 2026-10-29 — headless-тесты для непокрытых пунктов чек-листа

**Добавлено (только tests/).** `render.wrap_selection_fills_h_scrolled` — заливки выделения
при h_scroll: ширины сохраняются, x уезжает на −h_scroll·cw; `render.wrap_eol_zone_only_on_last_row`
— CRLF-зона (+2 клетки) добавляется только к последнему визуальному ряду строки, у продолжений
и следующей строки её нет (предикат `end_byte == line_len`; сами стрелки рисуются
нерекордящим путём, визуальная проверка остаётся); `Edit.WrapFloorFitFifteen` — helper
`resize_to_fit` (проба client/outer дельты скроллбара + подгонка): при fit 15 wrap width 16,
visible_cells 16, SB_HORZ disabled (nMax 0/nPage 1), End в паде без h_scroll; при fit 14
nMax>0, nPage 15, End даёт h_scroll>0; `Edit.WrapDocSwitchSameLineCount` — A 3×100 при W≈40
даёт total 9, после открытия B 3×10 (те же 3 строки) total 3, line_rows 1, окно [0,10)
(без сброса по doc_id остались бы старые брейки); `Edit.WrapShiftSelectionAcrossBreak` —
Shift+Right на брейке сначала только флипает affinity/коллапсит выделение, следующий шаг
даёт [20,21), далее инволюция до [19,20).

**Прогон.** test_edit_win32 108/108 (wrap-filter 27/27), test_render_win32 39/39,
test_brd_wrap 23/23, ctest 29/29. Счётчики и «что гонять» обновлены в handoff §5.
Код приложения не менялся; `bred4.exe` не запускался, SVN не трогался.

## 2026-10-29 — TaskDialog-промпты и вопрос о перечитывании на активации

**Поведение.** На `WM_ACTIVATE` внешнее изменение файла (размер/mtime) при чистом буфере теперь даёт TaskDialog `Reload` / `Not Now` (Reload перечитывает с сохранением каретки/скролла, Not Now/Esc/крестик — прежний тост); при `g_meta.dirty` — только тост, как раньше. `notified_changed` по-прежнему один раз на состояние и выставляется до показа диалога (TaskDialog прокачивает сообщения и может прислать повторный `WM_ACTIVATE`), плюс `g_dlg_depth` блокирует проверку, пока открыт любой наш модальный диалог; `write_and_commit_meta()` сбрасывает `notified_changed`, поэтому после Save новое внешнее изменение снова замечается. Опция `WinOptions.prompt_reload_on_activate` — константа в `win_main.c`, default on, не персистится; пометка о выносе в диалог настроек — в PLAN backlog.

**Диалоги.** Все четыре модальных промпта переведены с `MessageBoxW` на `TaskDialogIndirect` через общий `dlg_buttons()` (заголовок `Bred4`, `TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW`, обычные custom-кнопки): Save-конфликт (`Reload from Disk` / `Save Over` / `Cancel`, default Cancel), активация (`Reload` / `Not Now`), recovery-конфликт (`Restore Buffer` / `Open from Disk` / `Cancel`, default Cancel), dirty-промпт (`Save` / `Don't Save` / `Cancel`, default Save). При `FAILED(TaskDialogIndirect)` — ERROR в лог и возврат cancel-id (безопасный no-op). Новых файлов и библиотек нет: comctl32 уже линкуется, манифест просит v6.0.0.0.

**Побочный фикс.** Reload из Save-конфликта больше не сбрасывает каретку/скролл в 0:0: `disk_changed_reload()` и `reload_as_flow()` используют общий `doc_reload_preserve_view()` (снимок обеих панелей, `brd_grid_cell_of_col`, восстановление, пинг `BRED4WM_CARET`).

**Проверка.** Debug `/W4` чисто (сборка без предупреждений), полный ctest 29/29. GUI-приёмка (внешняя правка + возврат в окно, Ctrl+S-конфликт, WM_CLOSE с dirty, stale recovery) — manual и ждёт разрешения автора на запуск `bred4.exe`; пункты добавлены в живой `docs/notes/checklist_m7_wrap_visual.md`, `acceptance_m5.md` закрыт и не тронут.

**Backlog.** Идея на будущее (записана в PLAN): при dirty-документе и внешнем изменении делать reload с применением текущего буфера как diff/3-way merge поверх новой версии файла вместо выбора «потерять правки» или «перезаписать чужое».

## 2026-10-29 — View → Show Invisibles (window-wide) и точный учёт клеток на стыке кластеров

**Меню.** В `win_main.c` добавлен `IDM_VIEW_INVIS` (501) и пункт `Show Invisibles` (Ctrl+8) после Word Wrap. Флаг стал window-wide, как wrap: команда панели `BRED4CMD_TOGGLE_INVISIBLES` больше не флипает локально, а шлёт `BRED4WM_SET_INVIS` родителю; `win_main` применяет состояние обеим панелям (`win_edit_set_invisibles`) и обновляет галочку. Новые `win_edit_get_invisibles`/`win_edit_set_invisibles` (preview — no-op, как wrap). `view_menu_update_state` обновляет оба пункта; добавлена ветка `g_view_menu` в `WM_INITMENUPOPUP`, иначе галочка не освежалась при открытии меню. Тестовые parent-proc (`test_edit_win32`, `test_edit_matrix_win32`) обрабатывают `BRED4WM_SET_INVIS`; добавлен `Edit.InvisiblesSetterGetter`.

**Учёт клеток.** `cells_after_edit` больше не доверяет байтовой дельте у стыка кластеров: если вставляемый/удаляемый текст начинается/заканчивается joinable-кодпоинтом (extend/ZWJ/RI) или такой кодпоинт стоит сразу за правкой, строка помечается `BRD_LF_CELLS_STALE` и пересчитывается целиком (`brd_grid_line_cells`), дельта = total − cells_before. В `brd_cluster.h/.c` открыты `brd_cluster_cp_is_extend` и консервативный `brd_cluster_cp_joins_left` (extend, ZWJ, RI); `brd_word.c` переведён на общий предикат, локальный дубликат удалён. Воспроизведение: строка `U+200C abc`, вставка пробела в начало — было 17 клеток, стало 15; теперь кэш сразу 15, как после reload. Обычные правки остаются на инкрементальной дельте; полный пересчёт — только на редком стыке.

**Тесты.** `test_brd_doc`: `CellsAfterExtendJunction`, `CellsAfterCombiningInsert`, `CellsAfterCombiningDelete`; в `IncrementalCellsStayExact` добавлены U+200C и U+0301 (800 шагов). `test_brd_cluster`: `joins_left_predicate`. `test_edit_win32`: новый тест сеттера/геттера и команды; `BlockAutoscrollLeftCaretStaysInside` сделан детерминированным — pre-click забирает фокус до скролла, иначе `WM_SETFOCUS` сбрасывал `h_scroll` (тест падал в изоляции и мог падать в full run).

**Проверка.** Debug `/W4`: новых предупреждений нет (прежние C4996/C4100 в тестах и C4457 в renderer остались). ctest 29/29. GUI-приёмка (меню, галочка при сплите, скролл после вставки у стыка) — manual, ждёт разрешения на запуск `bred4.exe`.

**Отложено (PLAN backlog).** Маркер невидимки внутри кластера (ZWNJ/ZWJ/VS не маркируются, U+200C после вставки пробела теряет маркер, данные целы) и точное удаление такой невидимки; архитектурный вопрос «невидимки как постоянные клетки сетки» (Default_Ignorable ~4 100–4 200 кодпоинтов, дыры в тексте и view-dependent сетка).

## 2026-10-29 — Закрытие из taskbar неактивного dirty-окна

**Симптом.** Крестик на preview в taskbar посылает `WM_CLOSE` неактивному окну; `prompt_save_changes` показывал TaskDialog с неактивным/свёрнутым владельцем — диалог создавался вне видимости (слышен только звук), окно не всплывало.

**bred3.** В `E:\cpp\bred3_r1` `WM_CLOSE`/`on_wmclose` закомментированы (`main.h:108`, `main.cpp:636-642`), `test_Modify()` всегда `true`, промпт сохранения закомментирован — bred3 закрытие не обрабатывает, прецедента нет. Единственный foreground-код — повторный запуск (`main.cpp:1972-1990`): `ShowWindowAsync(SW_RESTORE)` + `SetForegroundWindow`, без `FlashWindowEx`.

**Фикс.** В `win_main.c` добавлен `main_bring_to_front(HWND)` (`IsIconic` → `ShowWindowAsync(SW_RESTORE)`, затем `SetForegroundWindow`); `activate_matching` переведён на него (её `FlashWindowEx`-фолбэк сохранён). В `WM_CLOSE`: `!IsWindowEnabled(wnd)` → игнор (модальный диалог уже открыт); при `g_meta.dirty` — `main_bring_to_front(wnd)` без проверки результата, затем синхронный `prompt_save_changes`. Clean-документ закрывается сразу, без всплытия. Отложенного закрытия, флагов и `AttachThreadInput` нет — по решению автора отказ foreground принимается как есть.

**Проверка.** Debug `/W4` без новых предупреждений; ctest 29/29. Ручная GUI-приёмка (taskbar-preview dirty/clean, свёрнутое окно, Cancel, закрытие при открытом диалоге) — manual, ждёт разрешения на запуск `bred4.exe`; пункты в `checklist_m7_wrap_visual.md`.

## 2026-10-30 — WM_CLOSE: вариант с GetLastActivePopup и fallback flash

**Что изменено.** Принят вариант «от гугла» для закрытия из taskbar. В `WM_CLOSE`: при `!IsWindowEnabled(wnd)` (открыт модальный диалог) окно не закрывается, а поднимается последний активный попап — `GetLastActivePopup`, при необходимости `SW_RESTORE`, затем `SetForegroundWindow(popup)`. Для dirty-документа: `IsIconic` → `ShowWindow(SW_RESTORE)`, затем `SetForegroundWindow(wnd)`; при отказе foreground — `SetWindowPos(wnd, HWND_TOP, SWP_NOMOVE|SWP_NOSIZE)` и `FlashWindowEx(FLASHW_TRAY | FLASHW_TIMERNOFG, uCount=3)`. После этого синхронный `prompt_save_changes()`; Cancel/неудачное сохранение оставляют окно, Don't Save/успешное сохранение — `DestroyWindow`.

**Отличия от предыдущей версии.** Модальная ветка больше не «игнорирует» закрытие — она поднимает открытый диалог. Отказ foreground теперь проверяется и имеет fallback (z-order + мигание кнопки), а не «нет и нет». `main_bring_to_front` остаётся для `activate_matching` (второй запуск, `ShowWindowAsync` + flash-фолбэк), комментарий у хелпера поправлен.

**FLASHWINFO.** Инициализация через `memset` + присваивания, `cbSize = (UINT)sizeof(fi)`, чтобы не ловить /W4 conversion warning на aggregate-инициализаторе.

**Проверка.** Debug `/W4` без новых предупреждений; ctest 29/29. GUI-приёмка (dirty/clean из taskbar, свёрнутое окно, отказ foreground, открытый диалог, Cancel) — manual, ждёт разрешения на запуск `bred4.exe`; пункты в `checklist_m7_wrap_visual.md`.

## 2026-10-30 — WM_CLOSE: SetWindowPos(HWND_TOP) убран

**Наблюдение.** `SetWindowPos(wnd, HWND_TOP, SWP_NOMOVE|SWP_NOSIZE)` на практике не поднимает окно — z-order без активации ничего не даёт. Убрано из fallback в `WM_CLOSE`.

**Осталось.** Dirty-ветка: `IsIconic` → `ShowWindow(SW_RESTORE)`, `SetForegroundWindow`; при отказе — `FlashWindowEx(FLASHW_TRAY | FLASHW_TIMERNOFG, uCount=3)`; модальная ветка с `GetLastActivePopup`; затем синхронный `prompt_save_changes`. `main_bring_to_front` для `activate_matching` не менялся.

**Проверка.** Debug `/W4` без новых предупреждений, ctest 29/29. GUI-приёмка (taskbar-preview, отказ foreground с миганием, открытый диалог) — manual.

## 2026-10-29 — Статус-бар: код всего кластера

**Изменение.** `win_edit_get_char_at_caret` теперь отдаёт весь графемный кластер (база + extend/ZWJ-компоненты) в пределах `out_cap`, а не один кодпоинт; контракт в `win_edit.h` обновлён. `statusbar_from_pane` показывает до двух кодпоинтов через `+` (`U+0065+U+0301`); escape-байт по-прежнему `byte 0xXX`, одиночный символ выглядит как раньше. Каретка стоит на границе кластера: сразу после вставки комбинирующего знака она справа от кластера, поэтому акцент появится в статусе после Left (шаг по кластерам ставит каретку в начало кластера).

**Тесты/сборка.** Добавлен `CharAtCaretReturnsWholeCluster` в `test_edit_win32` (`a` + U+0301 + `b` → `a`, U+0301; одиночный `x` без изменений). ctest 29/29; Debug собран. Перелинковка `bred4.exe` сначала не прошла из-за двух запущенных экземпляров, автор закрыл их сам — повторная сборка зелёная.

## 2026-10-29 — Статус-бар: ширина секции кода

**Правка.** Секция кода расширена: base edges `{150, 330, 480, 550, 620}` вместо `{150, 260, 410, 500, 600}` (секция 110 → 180 px при 96 dpi). Для узких окон (<620 px) — взвешенный fallback 20/28/22/15/15 вместо равных пятых, чтобы `U+XXXX+U+YYYY` не обрезался. Причина: второй кодпоинт упирался в границу секции (было видно `U+0`). Debug собран, ctest 29/29.

## 2026-10-29 — MRU-восстановление под wrap и ширина Ln:Col

**Баг (Open Recent + wrap).** `win_edit_restore_view` сбрасывал `v_scroll` в 0 и полагался на `ensure_caret_visible`, но `brd_wrap` оценивает неразмеренные строки как 1 ряд: визуальный ряд каретки занижался, reveal либо не скроллил, либо после измерения вьюпорта уезжал, и каретка оставалась за кадром. Фикс: под wrap верхом вьюпорта ставится ряд каретки (`brd_wrap_line_first_row` + `brd_wrap_row_of_cell`), затем `wrap_measure_viewport`, `clamp_scroll` и `wrap_anchor_reseat` — anchor удерживает эту строку на месте, пока фоновый скан уточняет оценки. Тест `WrapRestoreViewRevealsCaret`: 40 строк по 5000 «a», wrap, restore на строку 30 — каретка в вьюпорте (`v_scroll == cv`).

**Статус-бар.** Секция Ln:Col расширена: base edges `{170, 350, 500, 570, 640}` вместо `{150, 330, 480, 550, 620}` — часть 0 150→170 px, остальные ширины сохранены (код по-прежнему 180 px). Fallback для узких окон не менялся (20/28/22/15/15).

**Проверка.** Debug `/W4` без новых предупреждений; ctest 29/29.

## 2026-10-30 — tools/sim_session_end.ps1

**Инструмент.** PowerShell-скрипт сохраняет recovery-снимок без реального logoff: находит top-level окно класса `Bred4MainWnd`, проверяет `*` в заголовке, шлёт `WM_QUERYENDSESSION` (lParam `ENDSESSION_LOGOFF`), `WM_ENDSESSION(TRUE)` и `WM_DESTROY`. `WM_CLOSE` не используется: он показывает промпт, а после `Don't Save` удаляет recovery через `recovery_forget()`. `WM_DESTROY` даёт `PostQuitMessage` → `app_shutdown` без удаления снимка. Флаги: `-List` (только список окон), `-TargetPid` (выбор экземпляра); запускать с той же целостностью, что и bred4 (UIPI). Файл — `tools/sim_session_end.ps1` (шапка с usage).

**Приёмка.** Скриптом создан снимок `temp\bred4_mtime_test.txt` (лог 14:38:28 `recovery: wrote`), затем в `bred4_dbg.log` проверены все три ветки stale-Open: Cancel (14:39:16, recovery остался — следующий claim успешен), Restore Buffer (14:39:55 `restored` + `tracking`), Open from Disk (14:40:04 `loaded` + recovery dropped). Выход штатный: `flo exit: 0 live blocks, 0 bytes`; WARN/ERROR/OOM/LEAK нет.

## 2026-10-30 — Приёмка TaskDialog-промптов, статус-бара и recovery (закрыто)

**Итог.** Ручная приёмка 30.10 закрыта: в `docs/notes/checklist_m7_wrap_visual.md` отмечены TaskDialog-ветки на активации (`Reload`/`Not Now`, Esc/крестик, one-per-state), Save-конфликт, WM_CLOSE, stale recovery (все три ветки, подтверждено логом), повторное внешнее изменение после Save, View → Show Invisibles (window-wide), статус-бар (`U+XXXX+U+YYYY`, ширина секций), Open Recent под wrap. Отложено: `prompt_reload_on_activate` — до диалога опций; маркер/правка невидимок внутри кластера — backlog (данные целы, учёт клеток покрыт unit-тестами).

**Состояние.** Debug собран, ctest 29/29, `flo exit: 0 live blocks, 0 bytes`; инструмент приёмки session end — `tools/sim_session_end.ps1`. Правки лежат в рабочей копии SVN; `svn add tools/sim_session_end.ps1` и commit — за автором.
