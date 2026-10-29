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

**Статус вех**: M0 (каркас CMake/build.bat/окно), M1 (ядро текста: WTF-8, гэпы, история; undo/redo возвращает выделение и каретку), M2 (рендер-ядро «сетка» + гуттер/статус-бар/Ctrl+wheel zoom/невидимые; закрыт программно и по чек-листам) и M3 (окно редактора: ввод/селекция/скролл; drag-автоскролл по обеим осям) — выполнены. M4 (split) выполнена 22.10: синхронизация `brd_view_apply_edit`, перенос вида VSCode-паритетом (принят автором); приёмка — Win7 DebugStatic пройден автором, разные-DPI закрыты программным тестом `SetDpi*` (живой drag между мониторами не проверен — нет стенда, решение автора); eat-undo каретки при undo — норма (VSCode/bred3-паритет); перетаскиваемый разделитель — Backlog. Хвосты: плавность ввода в очень длинных строках закрыта в M6 (инкрементальные клетки, flatten-кэш, seeded-карты, landmarks). **M6** (word wrap + ввод-оптимизация) сделан 28.10 — см. LOG; wrap не персистится (M7), блок-селекция при wrap недоступна, live-resize с видимой мега-строкой — known issue. Приёмка M3 на Win7 закрыта 21.10 — пройдена на VM и на реальной машине. Клавиатура по образцу bred3 перенесена: word-del, скролл без каретки, экран-jumps, CUA-алиасы; bred3-специфика (Ctrl+K-префикс, вертикальное выделение) — см. архив/скрипты. Доки vspace-фич Т12–Т15 — docs/notes/. **M5** (файлы и кодировки) функционально закрыт (Ф1–Ф6, приёмка R1–R9, аудит-план Ф1–Ф4); приёмка Ф7 закрыта 27.10 по чек-листу `docs/notes/acceptance_m5.md` — все пункты `[x]`, единственный `[-]` — авторская пометка о падении, не провал; автодетект UTF-16-без-BOM для кириллицы добавлен (26.10), Win7-VM отложен до M8. **M5.5** (MRU последних файлов, `%LOCALAPPDATA%\Bred4\settings.ini`) сделан 27.10: ctest 25/25, Debug `/W4` чисто; ручная GUI-приёмка ждёт разрешения автора. **M5.6** (инвариант «не будить диск» в остальном коде) сделан 28.10: канонический путь кэшируется, recovery-скан и `activate_existing` сравнивают строки, `fs_policy`; ctest 26/26; GUI-приёмка (Process Monitor) ждёт разрешения.

**Закрытые значимые баги**: «й е́» (foo4, ориентация clusterMap), Shift+wheel sample_lang_jp.hx (конвенции byte_off при h_scroll>0), NULL-write в brd_doc_delete_eol (охрана out-параметров), Ctrl+Backspace вставлял невидимый DEL (WM_CHAR 0x7F), Alt+Tab-фокус (см. LOG 17.10), каретка по Y «мимо строки», регрессия foo3 (якорь маркеров на нарисованных спанах; 14.10 (02:36); продолжение — docs/notes/handoff_m3_polish.md), каретка/выделение в gutter при h-скролле влево + вертикальный drag оставлял каретку за кадром (19.10), **AV read 0x8 при undo после copy+paste×N+Ctrl+A+Del — use-after-move массива строк в split_line_at/activate_line (20.10, см. LOG)**, **OOM при вставке построчного клипа в документ с гигантской строкой (sample_minified.js): каждый split мега-строки реплицировал весь хвост в новый гап-блок, а голова не сжималась (~2.35 МБ/строку клипа, ~1.2 ГБ на одну вставку; + побайтовый brd_gap_extract); фикс — brd_gap_shrink после удалений + bulk-вставка brd_doc_insert_block/INSERT_RANGE (20.10, LOG (9))**, **каретка после paste уходила в конец строки за вытесненным хвостом, а после redo вставала на позицию до вставки (регрессии bulk-рефактора; 20.10, LOG (10))**, **каретка не видна после вставки мега-строки в НЕ-argmax строку (paste 1·млн-клипа sample_mega.json в 1.hx): cells_bump для >64К ставил max_cells = ячейки куска (без префикса строки) и не запускал скан → max_scroll_h урезан → reveal паркует h_scroll за ~40 клеток до каретки; Left на конце строки >8К прыгал на край окна карты (−45), далее качание ±1 без скролла (21.10, см. LOG)**, **undo-восстановление >64K-строки (Ctrl+Z после удаления диапазона; piece-строки insert_range_content без honest added) не росило max_cells и не армило скан → max занижен навсегда → max_scroll_h≈0, каретка/шаги кластеров вне клипа в любой панели; всплыло на приёмке split-фичи 22.10, см. LOG**, **каретка фокусной панели уезжала за фолд при смене DPI (win_edit_set_dpi делал только clamp; reveal был только на смене фокуса/клавише, а смена DPI фокус не меняет); найдена программным DPI-тестом, закрыта ensure_caret_visible в set_dpi по контракту SCAN_PUBLISHED (22.10, см. LOG)**, **каретка исчезала после Home в wrap: float-сокращение `(pl − start·cw) + start·cw` давало x на 1.5e-5 левее pl и строгий `caret_x_on` не создавал CARET-fill, а LINE_START ставил affinity START до поиска ряда и на точке переноса уходил в нижний ряд; фикс — кламп x каретки в границы ряда + допуск 0.5 px в caret_x_on + порядок affinity (29.10, см. LOG)**.

**Инструменты**: PNG-дамп рендера (test_render_win32; env `BRED4_PNG_PT`, дефолт 36, 6–72; на время дампа рендерер возвращается на 12pt), кроп `temp/crop_render.py` (env SRC/OUT/LH/X0/X1/SCALE/ROWS); headless monkey-тест test_monkey_win32; бенчмарк Enter — temp/bench_enter; QPC-щупы старта/кадров `BRED4_PROFILE=1` (строки `prof:` в bred4_dbg.log; временные, снимутся после разбора холодного старта VM, запись 19.10 (4)); **cdbX64** (`%LOCALAPPDATA%\Microsoft\WindowsApps\cdbX64.exe`, поставлен автором 20.10): `MSYS_NO_PATHCONV=1 cdbX64 -g -G -y "<dir с pdb>" -c "g; r; k; q" <exe> [args-после-exe-не-начинающиеся-с-дефиса — опции cdb съедает `--filter`!]` — живой стек с регистрами. Тестовый шов тостов — `WIN_TOAST_TEST` (счётчик, последний текст, `path_off`, `BRED4_TOAST_MS`) в тестовых целях с `win_toast.c`; тосты `win_main.c` (load/save/recovery) — manual.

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
