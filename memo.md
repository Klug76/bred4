# memo.md — технический журнал (bred4)

Полная история до 2026-10-19: `archive/memo-full-2026-10-19.md` (записи 2026-10-10…10-17: M0–M3, рендер-ядро, глик-фиксы, крэш-инструменты), 2026-10-19…10-21 (пул 512 МБ, bulk-вставка, каретки-фиксы, M4 split, фейк-клипборд): `archive/memo-full-2026-10-21.md`; 2026-10-24…10-25 (M5 R1–R9, аудит исходников, фазы Ф1–Ф4 плана по аудиту): `archive/memo-full-2026-10-25.md`; 2026-10-26 (Tab/Shift+Tab, anchor, тосты, детект UTF-16 без BOM, приёмка M5, escape при Save As и маркер ⊗): `archive/memo-full-2026-10-26.md`; 2026-10-27 до записи о recovery: `archive/memo-full-2026-10-27.md`; 2026-10-28 (дневной журнал до P3.6a/P3.7): `archive/memo-full-2026-10-28b.md`; 2026-10-29 (фиксы wrap-каретки и производительности, M6): `archive/memo-full-2026-10-29.md`; поиск по тексту.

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

## 2026-10-29 — handoff по M6

Создан `docs/notes/handoff_m6_wrap.md`: карта кода M6, контракты (v_scroll/goal/affinity,
brd_wrap API, проводка правок, MRU-границы, RowCache и время жизни layout/nat-кэшей,
fast-path условия, инкрементальные клетки, flatten-кэш), подозрительные зоны для поиска
багов, команды и бюджетные тесты, числа, backlog. `memo.md` ротирован в
`archive/memo-full-2026-10-29.md` (19.4 КБ в рабочем файле). Код не менялся, `bred4.exe`
не запускался, SVN не трогался.

## 2026-10-29 — wrap: пробел в мега-строке добавлял под-строку

**Симптом.** Ввод пробела в длинную однострочную строку при включённом wrap добавлял по
визуальному ряду на каждый пробел (25 → 26 → 27 …) вместо того, чтобы раскладывать текст
как заново измеренная строка.

**Причина.** `brd_wrap_line_edited` начинал ресинк с ряда, содержащего `edit_cell`
(`point_of_cell`). Но ряд выбирает разрыв среди тех, что влезают в его ширину, поэтому
правка двигает разрыв и у рядов ВЫШЕ ряда правки: пробел в клетке 12 при окне первого ряда
0..40 становится новым (более поздним) кандидатом на разрыв ряда 0. Ресинк оставлял старый
разрыв (после первого пробела), новый ряд начинался с него и получал 2 клетки — каждый
следующий пробел добавлял такой фантомный ряд. Смещение начала: при вставке `edit_cell`
совпадает со старой клеткой позиции вставки, поэтому сравнение с клетками старых точек
корректно.

**Фикс** (`src/core/brd_wrap.c`): перед ресинком откатываем `k` назад, пока
`pts[k-1].cell + width >= edit_cell` — стартуем с первого ряда, чьё окно ширины ещё достаёт
до клетки правки. Стоимость — число рядов в последних `width` клетках (на практике 1–2,
ряды почти всегда полные; короткий ряд требует длинного неразрывного слова), затем
прежний forward-walk с ресинком по `{cell,byte}`. Контракт в `brd_wrap.h` и
`docs/ARCHITECTURE.md` §8, подозрительная зона 2 в `docs/notes/handoff_m6_wrap.md`
обновлены.

**Тесты** (все три падают без фикса, проверено откатом условия): ядро `test_brd_wrap` —
`typing_spaces_in_mega_line` (5 пробелов подряд в мега-строку) и
`random_line_edits_keep_layout` (200 случайных insert/delete букв, пробелов и табов, после
каждого шага раскладка сверяется со свежим замером); UI `test_edit_win32` —
`WrapTypingSpacesInMegaLineKeepsLayout` (5 пробелов через WM_CHAR, итоговое число рядов
сравнивается со свежим замером того же текста — без привязки к ширине панели).

**Гейт.** Debug: test_brd_wrap 21/21, test_edit_win32 94/94, ctest 29/29 (46 с); Release
собирается, ctest 27 с, 29/29. `bred4.exe` не запускался, SVN не трогался.

## 2026-10-29 — wrap: пиксельный дребезг ряда после правки таба

**Симптом.** В мега-строке после вставки таба (раскладка верная, под-строка появилась)
добавление/удаление таба слегка меняло вид под-строки ниже и выше: часть символов
съезжала на 1 px.

**Причина.** Рендер держал все x ряда абсолютными к началу строки в float32:
`spans.left = first_cell·cell_w`, `origin = pad − slice_first·cell_w`, а origin раны
считался как `snap_to_third(origin + left)`. Глубоко в мега-строке это миллионы px, где
шаг float32 — 0.5–2 px (на sample_minified ~20 млн px ⇒ 2 px). Ряд с табом рисуется не fast-path, а
по кластеру (свой snapped origin на кластер), поэтому каждый кластер округлялся
независимо — и картинка менялась всякий раз, когда сдвигались начала рядов, т.е. на
любой правке, перекладывающей переносы (таб — готовый кандидат: он ещё и точка переноса).

**Фикс** (`src/render/win_edit_renderer_d2d.c` + `brd_grid.h`/`win_d2d_wrap.h`): все x ряда
теперь относительны **начала окна** и считаются в double —
`spans.left = (first_cell − slice_first)·cell_w`; `origin_x` = `gutter + pad` (h_scroll в
origin больше НЕ входит, он сидит в left); фолбэк `line_end_x` и `far_x`
пересчитываются так же; BLOCK-каретка/селекция переводят content-клетку через
`cell − h_scroll`. Убрана полупиксельная терпимость у `caret_x_on` (round-trip стал
точным). Рекордер глифов отдаёт x тоже window-relative — доки и три теста поправлены.

**Тесты.** Новый `render.wrap_row_positions_exact_far_into_line`: строка 1 млн клеток,
ряд со start_cell 800000; `col_to_x` и записанные глифы обязаны лечь в сетку с
точностью 0.05/0.02 px (до фикса ошибка 0.1667 px уже на первой клетке ряда и растёт с
позицией). Плюс утверждения в `caret_past_eol_is_thin_bar` и
`caret_scrolled_out_left_is_not_drawn`, что h_scroll живёт в спанах, а не в origin.

**Гейт.** Debug и Release 29/29 (test_render_win32 35). `bred4.exe` не запускался, SVN не
трогался; GUI-проверка пользователя остаётся.

## 2026-10-29 — wrap: Enter в мега-строке невидимая каретка и рывок вида

**Симптом.** Enter в мега-строке (wrap): каретка исчезает, текст «дёргается» дважды.

**Причина.** Split инвалидировал обе половины в EST, а EST считается за один ряд:
мега-строка на 100 тыс. клеток «схлопывалась» до 2 рядов. Reveal каретки брал
`first_row(новая строка)` = 1 (строка 0 ещё EST) и парковал вид на vrow 1 вместо ~950;
после замера (кадр/фоновый скан) строка 1 уезжала на настоящий ряд, а повторного reveal нет
— каретка оставалась за экраном, вид прыгал (два перерисовывания: до и после замера).

**Фикс (архитектурный, `src/core/brd_wrap.c`).** Новые `brd_wrap_line_split(w, doc, line,
split_byte)` и `brd_wrap_line_merge(w, doc, line, join_byte)` держат раскладку EXACT вместо
сброса в EST. Обе перемеряются от **первого ряда, до которого достаёт правка**
(`start_cell + width >= клетка правки`): обрезка/добавление убирает или приносит
переполнение, которым кончались последние ряды, поэтому рядов «выше правки» может
измениться несколько; дальше walk ресинкается в сдвинутые старые брейки (split — брейки
второй половины, merge — брейки поглощённой строки). Сдвиг клеток меряется в точке
совпадения (табы абсолютны к логической строке), список из одного ряда источником ресинка
не считается (у него нет полезных брейков; на нём ловились фантомные пустые ряды). Стоимость
Enter в мега-строке — O(рядов) копии точек вместо O(строки) перезамера: тест на 100 тыс.
клеток подешевел с 51 до 23 мс. Попутно в `wrap_walk` закрыт дубль конечной точки: walk без
контента больше не ресинкается (иначе копия старого хвоста повторяла стартовую точку).
В `wrap_note_edit` split/merge теперь идут этими функциями; EST-фолбэк — прежний
консервативный путь.

**Тесты.** Ядро: `split_mega_line_stays_exact` (обе половины EXACT, total = было + 1,
полное совпадение со свежим замером) и `random_split_merge_keep_layout_exact` (120
случайных split/merge по 4 строкам с табами; после каждого шага весь layout сверяется со
свежим замером всех строк — ловит и подсчёт рядов, и точки). UI: `Edit.
WrapEnterInMegaLineKeepsCaretVisible` — DOC_END, Enter, прогон `TIMER_SCAN`, каретка обязана
быть в окне; затем Backspace (merge) — тот же инвариант. Оба теста падают на старом
(инвалидирующем) пути — проверено откатом.

**Гейт (Debug, Release по просьбе не собирал).** test_brd_wrap 23/23, test_edit_win32 95/95,
ctest 29/29. `bred4.exe` не запускался, SVN не трогался.
