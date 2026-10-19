# memo.md — технический журнал (bred4)

Полная история до 2026-10-19: `archive/memo-full-2026-10-19.md` (записи 2026-10-10…10-17: M0–M3, рендер-ядро, глик-фиксы, крэш-инструменты), поиск по тексту.

## Дежурное

**Проект**: текстовый редактор на C (Win32, Win7-база `_WIN32_WINNT=0x0601`; единственный C++ TU — шов d2d). Правила — AGENTS.md корня (комментарии в коде только при необходимости, на английском; SVN-репозиторий модифицирует только пользователь; cmake/ninja из VS 18: `C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe`, в PATH нет).

**Сборка**: `build.bat [Debug|Release]` (в работе ТОЛЬКО Debug): vcvars64 + Ninja; Debug → `build\` (там же `compile_commands.json` для clangd), прочие конфиги → `build\<Конфиг>` (решение автора 17.10; идея CMAKE_EXPORT_COMPILE_COMMANDS_PREFIX урезана — CMake 4.3.1 игнорирует). Тесты запускаются bat'ом после сборки (smoke-дисциплина). Из Git Bash: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` (с `//c` НЕ совмещать). VS-вариант: `cmake -S . -B build/vs -G "Visual Studio 18 2026"`. /W4 зелёно; тесты: test_core, test_edit_win32, test_render_win32, test_monkey_win32 (ctest 16).

**Логи**: приложение — `bred4_dbg.log` (append, ротация 10 МБ): DEBUG — только аномалии рендера (`DrawGlyphRun rejected`, `grid: cluster sum != width`, `utf16 clusters != map`, `layout exceeds slice`, `no cache/no layout`, краевой p2c) + INFO-журнал действий пользователя (`key: <хотkey>`, `clipboard: copy|cut|paste N chars: "…"`, открытие файла — `load_path`); спам рендера — на TRACE (`win_log_set_level(WIN_LOG_TRACE)`). Тесты — отдельный `bred4_test_dbg.log` (`WIN_LOG_TEST`, truncate, без ротации; headless-гейт не пишет key/clipboard). DEBUG-краш: стек через StackWalk64 в `win_log.c` (символы bred4.pdb рядом с exe; для 0xC0000005 строка «AV: read/write/execute at …»), финальная запись `=== bred4 exit ===` — на ERROR.

**Serena**: инстанс `serena` — `--project E:\cpp\work\bred4`, language_servers [cpp] (clangd 19.1.2 --background-index, скачан Serena сам), encoding utf-8, ignored_paths [build, out]; compile_commands.json из `build\`. Инстанс `serena-bred3` — `--project E:\cpp\bred3_r1` (экспорт `svn export -r BASE E:\cpp\bred3`, движок в Old/renderer.cpp) с `read_only: true` + excluded_tools: единственный активный пишущий инструмент `replace_in_files`, в bred3 — только с `dry_run: true`. История bred3: единственная ревизия 2015 + полузаброшенная переделка. Оба инстанса (и все 4 проекта) — `--context claude-code` + `--enable-web-dashboard false` (унифицировано 2026-10-19; в AviaForm/TFlex тогда заменён ide-assistant и --open-web-dashboard).

**Статус вех**: M0 (каркас CMake/build.bat/окно), M1 (ядро текста: WTF-8, гэпы, история; undo/redo возвращает выделение и каретку), M2 (рендер-ядро «сетка» + гуттер/статус-бар/Ctrl+wheel zoom/невидимые; закрыт программно и по чек-листам) и M3 (окно редактора: ввод/селекция/скролл; drag-автоскролл по обеим осям) — выполнены. Хвосты: плавность ввода в очень длинных строках (Backlog, «не ранее M6»), приёмка M3 на Win7-VM — за автором. Клавиатура по образцу bred3 перенесена: word-del, скролл без каретки, экран-jumps, CUA-алиасы; bred3-специфика (Ctrl+K-префикс, вертикальное выделение) — см. архив/скрипты. Доки vspace-фич Т12–Т15 — docs/notes/.

**Закрытые значимые баги**: «й е́» (foo4, ориентация clusterMap), Shift+wheel sample_lang_jp.hx (конвенции byte_off при h_scroll>0), NULL-write в brd_doc_delete_eol (охрана out-параметров), Ctrl+Backspace вставлял невидимый DEL (WM_CHAR 0x7F), Alt+Tab-фокус (см. LOG 17.10), каретка по Y «мимо строки», регрессия foo3 (якорь маркеров на нарисованных спанах; 14.10 (02:36); продолжение — docs/notes/handoff_m3_polish.md), каретка/выделение в gutter при h-скролле влево + вертикальный drag оставлял каретку за кадром (19.10).

**Инструменты**: PNG-дамп рендера (test_render_win32; env `BRED4_PNG_PT`, дефолт 36, 6–72; на время дампа рендерер возвращается на 12pt), кроп `temp/crop_render.py` (env SRC/OUT/LH/X0/X1/SCALE/ROWS); headless monkey-тест test_monkey_win32; бенчмарк Enter — temp/bench_enter.

<!-- LOG -->

## 2026-10-17 — Debug-лог перепрофилирован: журнал действий вместо спама рендера

Спам рендера убран на TRACE (wrap: `piece:/alloc:/recorded draw`; render: `wide clusters coerced`, `record row…`, `caret draw:`), на DEBUG остались только аномалии; журнал действий пользователя на INFO (`exec_hotkey` → `key:`, WM_CHAR → `key: Enter/Tab`, `clipboard: …` с превью ~190 байт, `clip_preview`, гейт `!st->headless`). Тестам — отдельный лог (`WIN_LOG_TEST` → `bred4_test_dbg.log`, truncate, без ротации). Попутно: `=== bred4 exit ===` теперь пишется на ERROR (обязательно). Изменённые файлы (коммит за пользователем): CMakeLists.txt, win_d2d_wrap.cpp, win_edit_renderer_d2d.c, win_edit.c, win_log.{c,h}.

## 2026-10-17 (2) — Фикс: при Alt+Tab фокус не возвращался в edit (до клика)

На реактивацию окна приходил только `focus: main set`; реставрации дочернего фокуса некому подхватить. Фикс: `main_wnd_proc` получил `case WM_SETFOCUS: if (g_edit) SetFocus(g_edit);` (референс bred3 KMainWindow.on_WM_SETFOCUS). Побочно закрывается клик по заголовку/таскбару. Логи фокуса — на DEBUG; проверено PowerShell-пробой (GetGUIThreadInfo), приёмка живым Alt+Tab — за автором.

## 2026-10-17 (3) — Serena (bred3_r1): разрешён dry-replace поиск

`E:\cpp\bred3_r1\.serena\project.yml`: read_only→false (режима «только dry-replace» нет — он отключал replace_in_files), в excluded_tools явно выключены прочие редактирующие инструменты; поиск строго с `dry_run: true`. Вступило со следующей сессии ZCode.

## 2026-10-17 (4) — Serena: веб-дашборд отключён полностью

`--open-web-dashboard false` → `--enable-web-dashboard false` (раньше поднимался HTTP-сервер дашборда; это наблюдательский UI, на инструменты не влияет, пропадает лишь невостребованный `open_dashboard`. Вступает в силу со следующей сессии.

## 2026-10-17 (5) — Раздельные каталоги сборки: Debug → build\, остальные → build\<Конфиг>

Раньше оба конфига затирали один `build\` (Ninja одноконфигурационный). Теперь Debug держит `build\` как раньше (clangd/serena compile_commands не сдвигаются), Release и пр. — свой `build\<Конфиг>` (`set BUILDDIR` + if). Изменён только build.bat (M — за пользователем; build в ignore).

## 2026-10-17 (6) — Drag-автоскролл по горизонтали; хвосты M3

Автоскролл при drag-селекции работает по обеим осям (win_edit.c: своя state-ось X, `autoscroll_arm` — триггер за границами текстовой области, `autoscroll_drive` — два блока с общей рампой, константы AUTOSCROLL_RATE_*; таймер общий, гасится, когда обе оси неактивны). Тест AutoscrollHorizontalRampsAndStopsInside. EOF-фантом закрыт как рудимент («строка-фантом» убрана ранее; §2 handoff_m3_polish.md устарел). Из незакрытого в M3 — только плавность ввода в длинных строках (M6+). Живой drag — за автором.

## 2026-10-19 — Унификация Serena по 4 проектам;memo под ротацию

В конфиге bred4 ничего не менялось (уже `claude-code` + `--enable-web-dashboard false` у serena и serena-bred3); конфиги AviaForm/TFlex приведены к тому же виду. memo сокращён до дежурного блока + хвоста LOG (с 202 КБ); полная история — `archive/memo-full-2026-10-19.md`.
## 2026-10-19 (2) — Фикс: каретка в gutter при h-автоскролле влево; маппинг мыши зажат к вьюпорту

**Корень**: мышевые мапперы `pixel_to_point`/`cell_of_client_x` (win_edit.c) не зажимали `client_x` к текстовой области; при `h_scroll>0` `origin_x` уходит влево за gutter, курсор над gutter маппился в колонки «под gutter», и каретка (рисуется последней, поверх gutter) ложилась в gutter — заметно при drag-автоскролле влево. **Фикс маппинга**: `text_area_x()` зажимает x к `[pl, rc.right−pr]` в обоих мапперах (`col_of_cell` не тронут — goal-колонка вправе выходить за вьюпорт). **Фикс рендера**: в `compute_fills` гвард `caret_x_on = cx ≥ gw + PAD_LEFT_PX` — `BRD_FILL_CARET` и `XHAIR_COL` не рисуются при полном выезде каретки за левый край (горизонтальный аналог `caret_on` по строкам); `XHAIR_ROW` остался по `caret_on`; чистый скролл без каретки теперь прячет каретку симметрично обеим осям. Первый вариант гварда (`cx ≥ origin_x`) был всегда истинен — поймал тест `caret_scrolled_out_left_is_not_drawn`. **Вертикаль** (согласовано с автором): `pixel_to_point` зажимает row к `[v_scroll, v_scroll+visible_rows−1]` — вертикальный drag-автоскролл больше не оставляет каретку за кадром (`drag_end` не вызывал `ensure_caret_visible` — квирк закрыт), клик в верхний пад попадает в первую видимую строку; политика частичной видимости не менялась (рисование с перебором `viewport_rows=floor+1`, логическая видимость по `visible_rows=floor`). **Тесты**: `AutoscrollLeftCaretStaysInsideTextArea`, `BlockAutoscrollLeftCaretStaysInside` (Alt через `SetKeyboardState` — `GetKeyState` того же потока), `AutoscrollVerticalCaretStaysInside` (test_edit_win32); `caret_scrolled_out_left_is_not_drawn` (test_render_win32, через `record_frame_fills`); ctest 16/16. Живая приёмка drag'а по обеим осям пройдена автором (19.10). Файлы: win_edit.c, win_edit_renderer_d2d.c, test_edit_win32.c, test_render_win32.c (SVN — за пользователем).
