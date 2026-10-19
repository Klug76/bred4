# bred4 — технический журнал

## 2026-10-17 (6) — Drag-автоскролл по горизонтали; хвосты M3

- Автоскролл при drag-селекции за край окна работает по ОБЕИМ осям (была только вертикаль).
  win_edit.c: у оси X своё состояние (`autoscroll_dir_x/frac_x/last_x/since_x`),
  `autoscroll_arm(st, x, y)` — горизонтальный триггер за границами текстовой области
  (`x < pl`, `x > rc.right − pr`), `autoscroll_drive` — два независимых блока с общей рампой
  (общий хелпер `autoscroll_frac_step`; константы `AUTOSCROLL_*_ROWS` →
  `AUTOSCROLL_RATE_BASE/MAX` — ед/с, строки или клетки), `drag_update` один раз на тик при
  сдвиге хоть одной оси; таймер общий, гасится, когда обе оси неактивны. Подтягивание
  каретки при вводе/стрелках и так работало (`ensure_caret_visible`) — не тронуто.
- Тест `AutoscrollHorizontalRampsAndStopsInside` (test_edit_win32): строка 2000 клеток,
  drag за правый край — разгон/лимит как в вертикальном тесте + возврат курсора в зону
  гасит ось (дальнейшие тики — нули).
- Решения автора: EOF-фантом закрыт КАК РУДИМЕНТ («строка-фантом» убрана за ненужностью
  в одной из прошлых задач; визуально EOF в норме) — §2 в docs/notes/handoff_m3_polish.md
  устарел; приёмка M3 на Win7-VM — за автором позже. Из незакрытого в M3 остаётся только
  плавность ввода в очень длинные строки (Backlog, «не ранее M6»).
- Проверки: build.bat Debug зелёный; test_edit/monkey/render — код 0. Живой drag за края
  в свежей сборке — за автором.

## 2026-10-17 (5) — Раздельные каталоги сборки: Debug → build\, остальные → build\<Конфиг>

- Раньше `build.bat` клал ОБА конфига в один `build\`: Ninja одноконфигурационный, переключение
  Debug↔Release перенастраивало каталог и затирало артефакты другого конфига.
- Теперь (решение автора): Debug собирается в `build\` КАК РАНЬШЕ (латать clangd/Serena не нужно:
  `compile_commands.json` остаётся в `build\`, путь не изменился, никакое копирование не требуется),
  а все прочие конфиги (`build.bat Release` и т.д., в т.ч. вызов без аргумента — дефолт Release) —
  в собственный `build\<Конфиг>`. Реализация: `set BUILDDIR` + `if /I not %CFG%==Debug`.
- Попытка писать базу прямо в `build\` через `CMAKE_EXPORT_COMPILE_COMMANDS_PREFIX`
  (CMake 4.3.1) НЕ сработала — переменная проигнорирована, строка из CMakeLists убрана
  (CMakeLists вернулся к версии репозитория). Идея «переправить путь в Serena» тоже мимо:
  Serena читает compile_commands.json только из корня проекта (захардкожено), настройке
  поддаётся лишь каталог её трансформированной копии; аргументы clangd не пробрасываются.
- Промежуточный вариант с copy compile_commands.json → корень в build.bat отозван автором.
- Проверки: `build.bat Debug` зелёный (переиспользовал build\ без перекомпиляции),
  build\compile_commands.json обновлён на месте; test_edit_win32/test_monkey_win32 из build\ —
  код 0; лишний build\Debug удалён; svn: M build.bat, build — в ignore.

## 2026-10-17 (4) — Serena (bred4): веб-дашборд выключен полностью

`.zcode/config.json`: у инстанса serena `--open-web-dashboard false` заменён на
`--enable-web-dashboard false` (как у serena-bred3): раньше не открывалась только вкладка
браузера, но HTTP-сервер дашборда поднимался и писал логи. Дашборд — наблюдательский UI,
на MCP-инструменты не влияет; исчезает лишь инструмент `open_dashboard` (не используется).
Вступает в силу со следующей сессии. Если serena_config.yml (`web_dashboard: true`) когда-нибудь
заставит другие проекты поднимать дашборд — выключить там же глобально.

## 2026-10-17 (3) — Serena (bred3_r1): разрешён dry-replace поиск

`E:\cpp\bred3_r1\.serena\project.yml`: `read_only: true` → `false` (режим «только dry-replace»
у Serena отсутствует — read_only отключает и `replace_in_files`), при этом в `excluded_tools`
явно выключены все остальные редактирующие инструменты (replace_content, replace_symbol_body,
insert_after/before_symbol, rename_symbol, safe_delete_symbol, write/edit/delete/rename_memory).
Проект остаётся фактически read-only: единственный активный пишущий инструмент —
`replace_in_files`, для поиска в bred3 используется строго с `dry_run: true`. Вступает в силу
со следующей сессии ZCode (конфиг читается при старте MCP-сервера).

## 2026-10-17 (2) — Фикс: при Alt+Tab фокус не возвращался в edit (до клика)

- Диагностика: временные DBG-логи в пути фокуса — `main activate/activateapp`, `focus: main
  set`, `focus: edit set/kill, other=%p (класс)`. Живой Alt+Tab автора показал точную картину:
  на КАЖДОЙ реактивации окна приходит `focus: main set` и на этом всё — до edit фокус не
  доходит (каретки и клавиши нет до клика). Встроенной реставрации дочернего фокуса нет —
  некому её подхватить: main_wnd_proc не обрабатывал WM_SETFOCUS.
- Референс bred3 (по просьбе автора): `KMainWindow::on_WM_SETFOCUS` → `hEditWnd.SetFocus()`
  (E:\cpp\bred3\main.cpp:1264-1268) — тот же паттерн «фрейм пересылает фокус в редактор».
- Фикс: `main_wnd_proc` получил `case WM_SETFOCUS: if (g_edit) SetFocus(g_edit); return 0;`.
  Побочно закрывает и клик по заголовку/таскбару (WA_CLICKACTIVE идёт тем же путём) —
  фокус всегда возвращается в текст.
- Диагностические логи фокуса ОСТАВЛЕНЫ на DEBUG (3-5 строк на переключение окон —
  человеческий масштаб; в тесты не попадают: headless-гейт + отдельный тестовый лог).
- Проверки: PowerShell-проба (%TEMP%, GetGUIThreadInfo→hwndFocus, SW_MINIMIZE/SW_RESTORE —
  тот же путь реактивации, что Alt+Tab): до фикса после restore фокус у Bred4MainWnd,
  после фикса — Bred4EditCtrl; в логе реактивация теперь `focus: main set` →
  `focus: edit set, other=…(Bred4MainWnd)`. build.bat Debug зелёный. Финальная приёмка
  живым Alt+Tab — за автором.

## 2026-10-17 — Debug-лог перепрофилирован: журнал действий пользователя вместо спама рендера

Мотивация (автор): `DBG alloc: pos=… comp=… sole=… …` — отлаженный класс, строки спамили
сотнями на кадр; лог должен рассказывать, ЧТО делал пользователь: какой файл открыт, какие
комбинации клавиш, что копируется/вставляется.

- **Спам рендера убран с DEBUG на TRACE** (на уровне по умолчанию Debug-сборки — DBG —
  больше не пишется; поднимается `win_log_set_level(WIN_LOG_TRACE)` при необходимости):
  wrap (`win_d2d_wrap.cpp`) — `piece:`, `alloc:`, `recorded draw:`; render
  (`win_edit_renderer_d2d.c`) — `wide clusters coerced`, `record row … segs=…`, `caret draw:`
  (писался на каждый блинк курсора). На DEBUG оставлены ТОЛЬКО записи о реальных аномалиях:
  `DrawGlyphRun rejected`, `grid: cluster sum != width`, `utf16 clusters != map`,
  `layout exceeds slice`, `no cache/no layout`, краевой `p2c`.
- **Журнал действий пользователя** (`win_edit.c`, уровень INFO, гейт `!st->headless` —
  в headless-тестах не пишется): `key: Ctrl+Shift+Z` — срабатывание хоткея в `exec_hotkey`
  (имя VK — новый `hotkey_name`, таблица хоткеев компактна: буквы/цифры + 14 именованных VK);
  `key: Enter` и `key: Tab/Shift+Tab` — в WM_CHAR; `clipboard: copy|cut|paste N chars: "…"`
  — превью текста UTF-16 → UTF-8 (новый `clip_preview`: эскейпы \r\n\t, контрол-символы →
  `?`, суррогатные пары собираются, потолок ~190 байт + `...`). Открытие файла уже логировалось
  (`load_path`: `open failed` / `loaded путь: байт, строк, max_cells, X мс`) — не тронуто.
- **Тестам — отдельный лог** (предложение автора): тесты `test_render_win32`/`test_edit_win32`/
  `test_monkey_win32` компилируют `win_log.c` с `WIN_LOG_TEST` (CMakeLists) → файл
  `bred4_test_dbg.log` рядом с exe, ОТКРЫВАЕТСЯ «wb» (очищается при первой записи каждого
  запуска) и БЕЗ ротации (`rotate_file` и её вызовы под `#ifndef WIN_LOG_TEST`). Приложение —
  как прежде `bred4_dbg.log` с append и ротацией на 10 МБ. test_render, включающий себе TRACE,
  больше не микшует свой спам в лог приложения.
- **Попутный фикс `win_log_shutdown`**: запись `=== bred4 exit ===` шла на INFO ПОСЛЕ
  сброса уровня в ERROR — фильтровалась и НЕ писалась никогда (противоречило контракту
  шапки «shutdown is always logged»). Теперь пишется на ERROR (мимо гейта, в т.ч. Release).
- Процесс: ошибка в синтаксисе бэкрекеренса replace_content (форма с восклицательным
  знаком) вставила литерал и съела строки `add_test(...)` (cmake parse error) — блоки
  восстановлены, CMakeLists сверён.

Проверки: `build.bat Debug` зелёный (test_core), test_edit/monkey/render — код 0; в
`bred4_test_dbg.log` ноль строк `key:`/`clipboard:` несмотря на copy/paste-шторм monkey-теста
(гейт headless работает); тесты не создают `bred4_dbg.log`. Смоук bred4.exe (12 с, открытие
1.hx, закрытие через WM_CLOSE): 9 строк — start/pid/fonts/cell/ascent/`loaded … 1.hx … 0.1 ms`/
`ERR === bred4 exit ===`, ноль спама. Смотровая приёмка хоткеев/clipboard в живом приложении —
за автором.

Изменённые файлы (svn-коммиты за пользователем): `CMakeLists.txt`,
`src/wrap/win_d2d_wrap.cpp`, `src/render/win_edit_renderer_d2d.c`,
`src/platform/win32/win_edit.c`, `src/platform/win32/win_log.{c,h}`, `memo.md`.

## 2026-10-14 (21:00) — Полировка: заливки SEL/EOL, мидлайн, EOF-модель VS Code (фантом) — ПРОДОЛЖЕНИЕ в docs/notes/handoff_m3_polish.md

- Сделано и зелёное: фикс «WWW на разных высотах» (per-run базлайн + гейт
  cluster_font_slot) + тест; crosshair alpha 0.5 (предложение автора);
  унификация заливки SEL «строка + EOL» (VS Code style), EOF-квадрат в заливку
  не входит; мидлайн за срезом — core `brd_grid_cell_of_col` + far-ветка
  RowCache. Детали — запись (15:30) ниже + `docs/notes/handoff_m3_polish.md`.
- НО НЕ ЗАВЕРШЕНО: EOF-модель VS Code (фантомная каретка (line_count, 0)) врезана
  в core/platform/render/тесты — поодиночке все 26 тестов test_edit_win32
  зелёные, ПОЛНЫЙ прогон бинарника — SEGFAULT (зависимость от порядка).
  Отлаживать с `docs/notes/handoff_m3_polish.md` §2 (план + гипотезы).
- ctest на середину хода был 16/16; после врезки фантома — 15/16
  (test_edit_win32 SEGFAULT). НЕ коммитить до починки.

## 2026-10-14 (15:30) — WWW на разной высоте (bug.txt); crosshair поверх селекции; мидлайн за срезом; тормоза ввода в длинную строку

### Баг «слово WWW дважды в строке на разных Y» (assets/bug.txt: `WWW 🎉 WWW✅`)

Репро: PNG-дамп 36pt + пиксельный замер ink-границ — второй WWW ink 23..53 против
15..45 у первого (сдвиг ~8px = Δascent Consolas/Segoe UI Symbol на 36pt), ✅-бокс
11..59 (огромный).

**Корень — два слоя:**
1. `cluster_font_slot` (win_edit_renderer_d2d.c): гейт `cp >= 0x2E80u` делал ветку
   2600–27BF недостижимой — U+2705 (✅), как и ❤/☀/⌨/⚠ (BMP, < 0x2E80), уходил в
   FONT_BASE → сегмент `[· WWW ✅]` шейпился одним Consolas-layout'ом.
2. **Фолбэк поднимал line-baseline всего сегмента**: DWrite строит line-metrics
   layout'а по МАКСИМАЛЬНОМУ ascent среди ранов; Consolas-фолбэк под ✅ поднимал
   baseline до ascent Segoe UI Symbol (44.16 → 51.8 на 36pt) и ВСЕ глифы сегмента,
   включая Consolas-хвост `[WWW]`, рисовались на 7.6px ниже — гейт-баг открыл этот
   класс, который до того прятался (в BASE-сегментах фолбэки почти не встречались:
   кейкап-подложка E20E — та же модель, цифра 1 на кейкап-рядах тоже села на ~8px
   ниже, не бросаясь в глаза).

**Фиксы:**
- `cluster_font_slot`: проверка `1F000–1FAFF ∨ 2600–27BF → FONT_SYMBOL` вынесена
  ПРЕД гейтом 2E80 (BMP-символы снова в своём слоте, как задумано в M2).
- **Унификация якоря Y (per-run)**: `brd_dw_draw_grid_text` — 4-й аргумент теперь
  не originY layout'а, а АБСОЛЮТНЫЙ базлайн строки; все саб-раны рисуются
  `Point2F(x, ctx.base_baseline)`, входящий DWrite baseline игнорируется при
  рисовании (Draw вызывается с originY=0). Компенсация `seg_top = top + (a_base −
  a[slot])` в draw_row удалена (per-run точнее per-segment); EOL-маркеры, гуттер и
  EOF-квадрат передают `top_y + ascent[FONT_BASE]` (компенсация EOF убрана).
- `BrdGlyphPos` += `y` — входящий DWrite-baseline саб-рана (record-ветка = lm.
  baseline layout'а при origin 0): неравные y между сегментами в записи = фалбэк
  инфлайнил лайн; печать слотов в тестах дополнена y.
- Регресс-тест `render.bug_www_one_baseline` (test_render_win32): 10 глифов,
  оба WWW на одном y (15.00 в записной ветке; до фикса W#2 = 17.00), слоты по
  сетке (…, 🎉 4..6, `' '` 6, WWW 7..10, ✅ 10..12 ровно 2 клетки).

**Проверки**: пиксель — второй WWW 15..45 == первый, ✅ 8..48 на базовой; кейкап
foo3 row 8 — label/цифра/подложка/точка все на базовой 495.8 (2 + 8·56.2 + 44.16);
ctest 16/16, рендер-бинарник 23/23, /W4 чисто.

**Косметика, осознанная в ходе фикса**: bare ⚠/❤ (без VS16) теперь замеряются в
Segoe UI Symbol (узкие текст-глифы, 1 клетка) вместо Consolas-фолбэка на
моноширокий эмодзи; ✅ рисуется узким «✓ в рамке» вместо огромного бокса
(Segoe UI Symbol текстовая презентация) — соответствуют mono-пути до M8.

### Selection — два слоя: crosshair поверх селекции + неровная заливка рядов

- Селекция рисуется; её в ряду каретки маскировала НЕПРОЗРАЧНАЯ полоса crosshair
  (#EFEFEF, на всю строку — решение 01:08). По предложению автора
  **COL_XHAIR alpha 1.0 → 0.5**: над селекцией = (206,226,247), синий читается
  сквозь полосу; на белом полоса = (247,247,247). Порядок проходов (SEL ниже,
  XHAIR выше) не менялся.
- **Заливка SEL-рядов унифицирована «строка + EOL» (VS Code style, решение
  автора)**: каждыд выделенный ряд — от начала покрытой части до конца его
  контента (+ EOL-зона только когда EOL ряда ВХОДИТ в выделение), а НЕ до края
  вьюпорта. Условие входа EOL: диапазон продолжается на следующую строку
  (row < sel_row1) ИЛИ заканчивается на самом конце документа (row == doc-last
  && sel_col1 == line_len — финальный EOL лежит перед EOF). Репро автора на
  полировке: «строка выделена до своего конца на промежуточном ряду — заливка
  показывала EOL зацепленным» — поправлено. EOF-квадрат заливкой не покрывается
  (решение автора: он и не требуется).
- Регресс-тесты: `render.selection_empty_last_line_eol_zone` (doc "ab\r\n\r\n",
  select-all: ряд 0 = 2 клетки + 2 маркера, ряд 1 = 2 маркера от origin, EOF не
  в заливке), `render.selection_stream_fills` обновлён (промежуточный ряд до
  x(len), конец ряда до x(c1); невидимки OFF — расширений нет),
  `Edit.SelectAllCoversEmptyEolLastLine` в test_edit_win32 (Ctrl+A на 1.hx-форме
  "\r\n\r\n": sel (0,0)–(1,0) STREAM).
- **Живые оконные симуляции (PostMessage-репро) больше не используются** (просьба
  автора: три копии окна на экране мешали работе): замещены headless-тестом
  test_edit_win32 + record_frame_fills-геометрией; скрипты sel_sim/triple_sim/
  drag2_sim удалены из temp.

### «Мидлайн за срезом» — реализовано (решение автора: делаем)

`row_col_x`: col==0 → 0 (фикс 22:10), col ≥ line_len → line_end_x (02:36);
колонки ВНЕ байтового среза (span_count > 0; строка длиннее окна вьюпорта)
теперь считаются ТОЧНО в core: `brd_grid_cell_of_col(doc, row, col)` — ходьба
кластеров от ближайшего ориентира ≤ col (марка по бинарному поиску в
BrdDeriv.mark_cell/mark_byte; ходьба ≤ шага ориентиров, для строк без ориентиров
— от начала); попутно записываются пройденные ориентиры (mark_record, шаг
32k клеток); колонка ВНУТРИ кластера → старт кластера (тот же контракт, что у
внутри-срезового col_to_x). Рендер: RowCache.far_col/far_x (один слот,
инвалидация при перестройке кэша), ветка в row_col_x; затронуты caret_geom,
клики (d2d_col_to_x), STREAM-заливка (xa/xb за срезом теперь точные — залитые
прямоугольники за вьюпортом клипует D2D). Тест `GridFixture.cell_of_col_beyond_map_window`
(30k строка: таб в 100 + 世 в 20000, клетки до/после таба/世; те же ответы ПОСЛЕ
создания оконной карты 28000). Кэш строк: line_cells/скан не тронуты (тормоза
ввода — backlog, см. ниже). Попутно починен латентный UB давнего
GridFixture.long_line_window_reuse (memset съедал NUL — strlen ходил за массив).

### Тормоза ввода в 2.3-МБ строку: причина найдена, оптимизация отложена

Каждая правка строки ставит `BRD_LF_CELLS_STALE`, а `ensure_row_cache` при
каждом кадре зовёт `brd_grid_line_cells` → **полный обход кластеров строки
(2.3 млн) на каждый введённый символ** (в Debug десятки мс). Правки doc для
строк > 64 КБ ходят bound-only (не в счёт), argmax-скан бюджетирован (2 мс/тик).
Согласовано с автором: оптимизация — в Backlog (PLAN.md), не раньше M6 — wrap-кэш
пересматривает учёт клеток; кандидат — инкрементальный пересчёт района правки.

### SVN (за пользователем)

Изменённые (уже в репо): `src/wrap/win_d2d_wrap.h`, `src/wrap/win_d2d_wrap.cpp`,
`src/render/win_edit_renderer_d2d.c`, `src/core/brd_grid.h`, `src/core/brd_grid.c`,
`tests/test_render_win32.c`, `tests/test_brd_grid.c`, `tests/test_edit_win32.c`.
Временные щупы/скрипты в temp/ (не добавлять): bug_y.py, row_y.py,
sel_colors{,2,3}.py, bug.png, bugcrop/f3crop png. Оконные симуляции
(sel_sim/triple_sim/drag2_sim) удалены — не воспроизводить.

## 2026-10-14 — Ротация debug-лога (~10 МБ)

- win_log.c: bred4_dbg.log ротируется при превышении WIN_LOG_MAX_BYTES (10 МБ,
  `#ifndef WIN_LOG_MAX_BYTES` — переопределяется через /D на сборке). Схема
  минимальная, файлов 2: текущий + один бэкап bred4_dbg.old — при ротации old
  удаляется (_wremove), лог переименовывается в old (_wrename), новый открывается "wb".
- Точки срабатывания: в win_log после каждой записи (g_size += strlen строки); и на
  старте — ensure_file измеряет файл fseek/ftell, оставшийся от прошлого запуска
  лог ротируется до первой записи.
- Если внешняя программа держит лог открытым и _wrename падает, файл не теряем:
  продолжаем append, следующая попытка — после ещё WIN_LOG_MAX_BYTES.
- ensure_file разложен на log_paths (общая постройка путей для лога и бэкапа) +
  открытие; добавлены <string.h> (strlen) и <wchar.h> (_wrename, иначе C4013).
- Проверка: тестовая прога в %TEMP%\logrot включает win_log.c целиком с лимитом 64КБ
  (/DWIN_LOG_MAX_BYTES=65536), 1500 строк ~105 байт → cur=30888, old=65556,
  ROTATION OK. Сборка Debug без warnings, полный ctest 16/16 passed.
- Git Bash нюанс: пути с бэкслэшами для `cmd /c` брать в одинарные кавычки —
  неэкранированный `C:\Users\...` bash обрабатывает как эскейпы и cmd получает
  `C:Users...` (одиночная попытка так и упала: "'C:Usersadmin...run.bat' is not
  recognized").

## 2026-10-14 — Headless monkey-тест test_monkey_win32

- Новый `tests/test_monkey_win32.c`: «обезьяна за клавиатурой» над реальным Bred4EditCtrl
  (hidden parent + headless, каркас как в test_edit_win32). Зарегистрирован в CMakeLists
  рядом с test_edit_win32 (+ `BRED4_TEST_ASSETS_DIR` — абсолютный путь к assets для чтения файла).
- Открывает `assets/sample_lang_jp.hx` с диска: fread → malloc+2 NUL-pad → `brd_file_from_mem`,
  `brd_grid_recompute_max_cells` при открытии (как live-приложение). Файл валидный UTF-8
  (проверено iconv), поэтому internal-байты (WTF-8) совпадают с raw — побайтовое сравнение корректно.
- 2 фазы × 2500 операций; детерминированный xorshift32, seed 0x5EEDBEEF, оверрайд через
  `BRED4_MONKEY_SEED` (для воспроизведения падения на другом сиде). Микс: набор 1–3 символов
  (ASCII/хирагана/катакана/CJK/астральные через суррогатные пары WM_CHAR), Enter/Tab,
  Backspace/Delete/DeleteLine, перемещения (команды с extend + raw WM_KEYDOWN стрелок/Home/End/PgUp/PgDn),
  клики мышью (в т.ч. за пределами документа — row_from_cursor клампит), колесо верт./гориз. (Shift)/
  зум (Ctrl, знак чередуется), SelectAll/ClearSel, undo/redo, overwrite (Insert), outdent,
  блочные Alt-стрелки, copy/cut/paste (clipboard заполняется один раз; если занят — paste
  заменяется raw-клавишами Backspace/Delete/Insert). Каждые 40 оп — прокачка TIMER_SCAN
  (до конца shrink-прохода, шапка 200 итераций) + TIMER_BLINK.
- Проверки: каждые 250 оп — `line_count >= 1` и каретка в границах документа; после фазы 1
  контрольная точка: seal → снапшот (get_text_range, join \r\n) → undo до дна → doc обязан
  побайтно совпасть с нетронутым `raw_buf` (строки+EOL каждого ряда, минус BOM; bad_row в printf)
  → redo до верха → совпасть со снапшотом. В конце — undo до дна → 1:1 с файлом; затем
  самопроверка компаратора: одна вставка обязана сломать совпадение (защита от вакуумного green).
- Факты, на которые опирался: undo-история без cap (brd_history растёт удвоением, вытеснения нет);
  группы распаковываются внутри win_edit `undo_redo` (while more), поэтому undo_all/redo_all —
  тупой цикл по `hist.pos` с guard от зацикливания; `cmd_paste` безопасен на пустом clipboard;
  hotkey-таблица держит безмодификаторные VK_BACK/VK_DELETE/стрелки — raw-путь клавиатуры живой.
- Время: ~2.5 с в Debug (ctest 2.46 с). Сиды 1/deadbeef/7fffffff/12345678/a5a5a5a5/20261014 —
  все зелёные; полный ctest 16/16 passed.

## 2026-10-10 — Разведка наследия и оживление d2d_two_lines2

### Разведка (суб-агенты, English-отчёты сохранены в чате сессии)

**bred4_deprecated_prototype** (~9.7k LOC, C17 + один C++ wrapper, CMake, 96 utest-тестов):
- Причина провала: доверие дробным advance'ам DirectWrite для моноширинной сетки + полный
  `IDWriteTextLayout` всей строки на каждый видимый ряд на каждый кадр (убивает minified-файлы).
- Спасаемое: `flo_pool` (pool с двойными указателями: клиент держит `void**`, пул сам
  переписывает слот при перемещении блока; guard-страницы, ленивый commit/decommit,
  FLO_DEBUG_MODE=2 самотест при каждой дефрагментации; 9 тестов + бенч) — переносим как есть.
- Спасаемое: DESIGN.md (`E:\cpp\work\1\docs\DESIGN.md`, 1903 строки, журнал решений);
  bred4memo.txt (CP866, идея: сырые байты на строку + ленивый lenient-декод, на сохранение
  нетронутые строки пишутся как raw, WTF-8 сохраняет непарные суррогаты).
- Спасаемое: схема «принудительных ширин ячеек» (DESIGN.md:1837-1903): классификация кластеров
  по ИЗМЕРЕННОЙ ширине (`cells = max(1, round(w/cell_w))`), `span.width = cells*cell_w`,
  сегментный рендер с центрированием широких кластеров — проект игры, никогда не кодился.
- Спасаемое: fast/slow path (порог 0x1100), кластерный кэш на ряд с `content_version`,
  `GetClusterMetrics` (НЕ HitTestTextRange), ручное слияние RI-пар (флаги), каретка по
  trailing edge, vtable-шов рендерера, identity-96-DPI + ручное масштабирование в пикселях,
  undo без текста для ENTER/MERGE, коалесцирование DELETE_BACK назад, группы с range-аннотацией
  и ОДНИМ уведомлением на группу (профилированная O(n²) ловушка), рост max_line_width
  синхронно / усадка фоновым сканом с QPC-бюджетом, h_scroll в пикселях, goal_cell как доля ячейки.
- НЕ повторять: кастомный DrawGlyphRun-перехват advances при использовании DrawTextLayout
  для хит-теста (перекрытия); полный layout строки; N уведомлений на многострочную правку;
  strict UTF-8 → U+FFFD как единственный путь (теряем байты при сохранении).

**Сравнение d2d_two_lines (0) / 1 / 2:**
- (0) — демонстрация проблемы: один TextLayout на весь текст, дробные advance.
- (1) — успех: нарезка видимого окна (+запас), сетка `ClusterInfo{textPos,len,cols,gridX}`
  вне DirectWrite, кастомный `IDWriteTextRenderer` переписывает `glyphAdvances`/
  `glyphOffsets` (`newAdvances[first] = cols*cellW − Σ хвостовых advance`), кластерная карта
  рантайн-относительная (+textPosition!), cellW = 12×'M'/12 со снапом 1/3 px, NO_WRAP +
  SetIncrementalTabStop(0), EAW-таблица (частичная), лог 9.5 МБ доказывает 18→20 (CJK),
  24.71→20 (emoji). Минус: HwndRenderTarget → bitmap-emoji монохромные; SetDrawingEffect
  на кластер режет на 1-глифовые руны (16k рун) — в bred4 вешать на спаны.
- (2) — то же ядро + D3D11+DXGI flip+`ID2D1DeviceContext4`+`IDWriteFactory4` для цветных
  bitmap-emoji (`DrawColorBitmapGlyphRun`), COLR-слои, WARP-фолбэк, обработка потери
  устройства. Никогда не компилировался (см. ниже) — оживлён сегодня.

### Оживление d2d_two_lines2 (VS 18 2026, SDK 10.0.26100.0)

Сборка: cmake из `C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin`,
out-of-source в `d2d_two_lines2/build`. Правки (все минимальные, идея эксперимента не тронута):

1. `CMakeLists.txt`: `target_link_libraries` + `d3d11 dxgi dxguid` (было скопировано из
   варианта 1 без D3D — потому линковка и не дошла).
2. `CMakeLists.txt`: `target_compile_definitions` + `_WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006`
   — иначе SDK-хедеры прячут DWrite3/D2D1.3 типы за `#if NTDDI_VERSION >= ...` (дефолт TH1).
3. `d2d_wrap.cpp`: SDK-guard `_NTDDI_WIN10_RS2` → принимает и `NTDDI_WIN10_RS2`
   (подчёркнутые макросы удалены из новых SDK; это константа, достаточно defined-проверки).
4. `d2d_wrap.cpp`: guard dwrite_3.h → + `DWRITE_3_H_INCLUDED` (новое имя гарда в SDK 26100).
5. `d2d_wrap.cpp`: static_assert `D2D1_COLOR_BITMAP_GLYPH_SNAP_HINT` → `..._SNAP_OPTION`.
6. `d2d_wrap.cpp`: `DWRITE_GLYPH_IMAGE_FORMATS_BITMAP` (удалён из SDK) →
   `PNG|JPEG|TIFF|PREMULTIPLIED_B8G8R8A8`.
7. `d2d_wrap.cpp`: `TranslateColorGlyphRun` 9-арг (x,y отдельно) → новая 8-арг сигнатура
   с `D2D1_POINT_2F` origin; out-параметр напрямую `Enumerator1**` без reinterpret_cast.
8. `d2d_wrap.cpp`: `GetCurrentRun1` (метода больше нет) → `GetCurrentRun` (перегрузка
   Enumerator1 по типу аргумента).
9. `d2d_wrap.cpp`: COLR-ветка: несуществующий `DrawColorGlyphRun(origin,run,mode,brush,opts)`
   → стандартный паттерн: обычный `DrawGlyphRun` на слой с цветом слоя/paletteIndex.

Результат: `build/Release/d2d_two_lines.exe` собран, запущен, визуально оценён автором
(«отрисовка отличается незначительно» от варианта 1 — ожидаемо: цветные bitmap-emoji).
Вывод: эксперимент 2 в своё время бросили именно на этих ошибках API (main.obj был,
d2d_wrap.obj отсутствовал) — теперь это референс D3D-стека.

### Вопрос выбора стека (открыт, критерии автора)

- CPU: оба стека GPU; текстовый конвейер одинаков. Разница — путь Present: HwndRT = blt-модель
  (лишняя копия кадра в поверхность DWM), D3D11+flip = буфер напрямую композитору. Для
  событийно-перерисовывающегося редактора выигрыш скромный (заметен при непрерывном скролле).
- Подсветка: от стека НЕ зависит (кисти/DrawGlyphRun одинаковы). Решает батчинг спанов,
  не RenderTarget. Единственный цветовой бонус D3D-стека — bitmap/COLR-глифы (emoji).
- Требования: HwndRT — Win7+; DeviceContext — Win8+; полный цветной путь
  (DeviceContext4/Factory4/DrawColorBitmapGlyphRun) — Win10 1703+; SVG-глифы — 20H1
  (у нас фолбэк монохромом). При таргете «Windows 10» — беспроблемно.

## 2026-10-10 (2) — Решение по стеку и план-документы

**Решение автора:** база v1 — HwndRenderTarget, минимальная платформа снижена до
**Windows 7+**; D3D11/DXGI/DeviceContext4 — позже (этап M8), за vtable-швом рендерера,
включается по возможностям системы (цветные emoji).

Следствие для Win7: в `IDWriteTextLayout` нет автоматического fallback шрифтов (появился в
Win8.1) — свой выбор шрифта по диапазонам codepoint на уровне сегментации слайса (нам и так
нужна сегментация). Цветные bitmap-emoji в v1 недоступны принципиально (нужен
ID2D1DeviceContext4) — монохром через fallback-шрифт. PerMonitorV2-манифест на Win7
деградирует в системный DPI.

**Созданы план-документы (код не пишем, как договорились):**
- `docs/REQUIREMENTS.md` — структурированные требования из потока идей (v1/позже/нет).
- `docs/ARCHITECTURE.md` — слои, flo_pool, модель документа, сетка (coerced widths),
  рендер (HwndRT, identity 96 DPI), undo, скролл, split/DPI, тесты; открытые вопросы
  D1–D4 (бережное сохранение кривых байтов; UTF-32 vs UTF-16; simdutf; draggable split).
- `docs/PLAN.md` — дорожная карта M0–M8 с критериями приёмки + риски + стратегия тестов.
- `docs/research/prototype_salvage.md` — что спасать из прототипа / что не повторять.
- `docs/research/d2d_comparison.md` — сравнение трёх d2d-экспериментов.
- `docs/legacy/DESIGN_prototype.md` — копия журнала решений прототипа (1903 строки).
- `docs/legacy/bred4memo_utf8.md` — памятка автора, конвертирована из CP1251
  (первая попытка CP866 дала мошибкод; верная кодировка — CP1251).

Следующий шаг: M0 (каркас сборки и пустое окно) по `docs/PLAN.md`.

## 2026-10-10 (4) — Разведка bred3 («Literal»), перенос идей в план

Обзор E:\cpp\bred3 выполнен суб-агентом (~40 файлов в корне + `Old\` — исходники 2008 года,
`Colorer\Colorer-take5.beta2`). Приложение: Win32 без MFC/ATL, свой оконный фреймворк на
thunk'ах (`misc2.h`); SDI — одно окно + custom edit-контрол «LiteralW», split-вью того же
документа, тулбар (в rebar, large/small, настраиваемый набор кнопок) и статусбар из 4 частей;
меню строится рантаймом через `LoadMenuIndirect` из локализованного шаблона; фрейм↔эдитор —
WM_USER-протокол (EM_STREAMIN/OUT с callback, CM_SET_CHARSET, CM_SETCOLORERHRD).

Ключевые находки:
- **MRU** — класс `KMRUList` (`mrulist.cpp/h`) поверх реестра: `HKCU\Software\Gladiators\Bred3\Recent`;
  порядок — строка букв `'a'..'z'` в значении `szMRUList`, каждая буква — значение с именем файла
  (MAX_PATH), `<буква>EX` — бинарный payload `{row,col}` для восстановления каретки. Максимум 26
  записей. Тем же классом обслуживаются истории поиска/замены (`\Search`, `\Replace`).
- **Поиск** — Бойер–Мур (`bmsearch.cpp`): вверх/вниз, регистр, целое слово, в выделении,
  replace-all с подтверждением каждого вхождения и прерыванием по прогрессу.
- **Кодировки**: ACP, OEM, KOI8-R, UTF-16 LE/BE, UTF-8 + автодетект, BOM; свой диалог открытия
  с preview-панелью, комбобоксом кодировки и BOM-кнопкой.
- **Уроки/идеи**: сохранение через `TRUNCATE_EXISTING`, а не `CREATE_ALWAYS` (сохраняет NTFS-ADS
  и хардлинки — из приложенной NTFS-статьи в «Бредовых предложениях.txt»); WM_MENUCHAR-фикс —
  мнемоники меню, работающие на всех установленных раскладках; бэкапы `Backup`/`BackupLimit`;
  пер-расширение предпочитаемые кодировки (`bat=dos`, `htm=win,koi,dos`); smart HOME; номера строк.
- **tools24.bmp**: 528×24, 8bpp → 22 иконки 24px в ряд (в bred3 — `IDB_BITMAP24`, ID 501).

Перенесено в bred4:
- `res/tools24.bmp`, `res/ico1.ico` (значок приложения, 3638 байт) — копии побайтово
  (`cmp` — identical). Для SVN: `svn add res` — за пользователем.
- `docs/REQUIREMENTS.md`: **О10** MRU с восстановлением каретки (v1); **Т11** поиск/замена +
  истории + переход на строку (v1 — в bred3 было, в требованиях отсутствовало); **Ф5** кодировки
  по расширениям (позже).
- `docs/ARCHITECTURE.md`: §2 — `res/tools24.bmp`; открытый вопрос **D5** — хранилище настроек
  и MRU (реестр / INI / JSON; референс — схема bred3). Решить в M7.
- `docs/PLAN.md`: M5 — сохранение через `TRUNCATE_EXISTING`; M7 — поиск/замена, истории,
  переход на строку, MRU, иконки tools24.bmp + расширенная приёмка; Backlog — бэкапы, номера
  строк, smart HOME, ссылки, выбор кодировки в диалоге открытия, локализация (lng),
  WM_MENUCHAR-фикс, настраиваемый тулбар.

## 2026-10-10 (3) — Правила рабочей области

Создан `AGENTS.md` (корень bred4): проект — текстовый редактор; комментарии в коде только
на английском, по умолчанию их нет (должны доказать право на существование, лучшая
спецификация — код); SVN — репозиторий модифицирует только пользователь (при потере данных
просить revert); CMake брать из VS 18 Community
(`C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe`), в PATH его нет.

## 2026-10-10 (5) — Подключение Serena (индексатор C, MCP)

Подключён MCP-сервер Serena (v1.7.0, `C:\Users\admin\.local\bin\serena.exe` via uv tool) как
символьный индекс будущего C-кода; в VS ничего не доустанавливали — в VS LLVM есть только
clang-format/clang-tidy, и не нужно: Serena сама скачала clangd 19.1.2
(`~/.serena/language_servers/static/ClangdLanguageServer`), LSP поднят с `--background-index`.

- `.zcode/config.json` (workspace scope, автоподключение при старте сессии) — шаблон из
  sampleproj1: `start-mcp-server --context claude-code --project E:\cpp\work\bred4
  --open-web-dashboard false` (дашборд не открывает окно, вручную
  http://localhost:24282/dashboard/, порт может быть выше). Контекст `ide-assistant` deprecated →
  `claude-code` (переименован в Serena).
- `.serena/project.yml`: `language_servers: [cpp]` (официальная рекомендация для C — cpp),
  `encoding: utf-8`, `ignored_paths: [build, out]`; Serena дополнила файл дефолтами сама.
  Экспонируется ~22 инструмента (find_symbol, get_symbols_overview, find_referencing_symbols,
  rename_symbol, …).
- Инструменты появятся в НОВОЙ сессии ZCode (MCP-серверы подключаются при старте сессии).
- SVN: включать ли `.zcode/` и `.serena/` в репозиторий — решает пользователь (`svn add` — за
  пользователем).
- На будущее (M0): без compile_commands.json clangd ограничен однофайловым анализом; когда
  появится CMake-сборка — генерировать compile_commands.json (Ninja-генератор — VS-генератор его
  не экспортирует), Serena сама переписывает относительные пути в абсолютные.

## 2026-10-10 (6) — M0: каркас сборки и пустое окно

Файлы: `CMakeLists.txt`, `build.bat`, `res/app.manifest`, `src/platform/win32/win_main.c`
(класс `Bred4MainWnd`, тулбар/статусбар-заглушки, InitCommonControlsEx, wWinMain),
`src/wrap/win_d2d_wrap.{h,cpp}` (единственный C++ TU: extern "C"-функция над d2d1/dwrite —
шов компилируется, C-линковка), `tests/test_core.c` + `tests/utest.h` (sheredom, 1 smoke-тест).
Defines: `_WIN32_WINNT=0x0601 WINVER=0x0601 NTDDI_VERSION=0x06010000 UNICODE _UNICODE`
(Win7-база), флаги `/W4 /utf-8` обоим языкам.

**Как собирать (критерий приёмки M0):**
- Консоль: `build.bat` [Release|Debug] (по умолчанию Release) — vcvars64 + cmake Ninja в
  `build\`, после сборки сам запускает тест-раннер (smoke-дисциплина). CMake и ninja — из VS
  (`...\Common7\IDE\CommonExtensions\Microsoft\CMake\`), в PATH их нет, bat добавляет сам.
- VS: `cmake -S . -B build/vs -G "Visual Studio 18 2026"` (cmake тот же) → открыть
  `build\vs\bred4.sln`, либо `cmake --build build\vs --config Release`.
  Оба генератора зелёные с /W4 (MSVC 19.51, SDK 10.0.26100.0).

Манифест: `res/app.manifest` подключён как source таргета — встраивается автоматически
(Ninja — через `cmake -E vs_link_exe --manifests` + mt.exe, проверено: PerMonitorV2 в exe;
VS — MSBuild нативно). Содержимое: PerMonitorV2 (Win7 → system DPI), common-controls v6,
supportedOS 7/8/8.1/10, asInvoker.

clangd/serena: Ninja-конфигурация пишет `build/compile_commands.json` — clangd находит сам
(каталог build/ в ignored_paths проекта серены); до CMake-таргетов с .c-файлами clangd
фактически простаивает, с M1 станет полезен.

Проверено на Win10 (22631): обе сборки зелёные, utest 1/1 PASSED, bred4.exe запущен на 3 с
(цикл сообщений жив, ~10.6 МБ) и снят taskkill'ом. Визуальная проверка окна + Win7-VM — за
автором. Не перенесено: `res/ico1.ico` из bred3 (иконка — заглушка IDI_APPLICATION);
`assets/` — с M2.

## 2026-10-10 (7) — Бенчмарк стоимости Enter (temp/bench_enter) + разведка чужих редакторов

Мотивация: перед утверждением плана M1 (хранение строк + render-данные) измерить цену
«Enter в начале файла» для непрерывного `BrdLine[]` против массива хендлов, на РЕАЛЬНОМ
`flo_pool.c` прототипа. Бенч: `temp/bench_enter/` (bench_enter.c + build.bat, MSVC /O2 x64,
QPC, медиана 15 прогонов; строки-заглушки 32/40/8 байт; 1M/2.5M/5M строк; страницы пула
прогреты memset'ом — стедди-стейт). В SVN temp/ не добавлять.

### Результаты (Win10 22631, мс, медиана)

| Операция (вставка строки в row 0, если не сказано иное) | 1.0M | 2.5M | 5.0M |
|---|---|---|---|
| shift BrdLine[] 32B | 4.4 | 11.0 | 21.3 |
| shift BrdLine[] 40B (прототип) | 4.9 | 14.5 | 28.6 |
| shift void*[] 8B (хендлы) | 0.30 | 1.6 | 4.8 |
| shift 32B при вставке в N/2 | 0.68 | 5.8 | 10.3 |
| flo_realloc +1 row in-place (headroom) | ~0 | ~0 | ~0 |
| полный Enter@0 32B (realloc+shift) | 3.9 | 11.9 | 23.6 |
| Enter@0 хендлы (realloc+shift+tiny alloc) | 0.29 | 2.8 | 6.6 |
| tiny flo_alloc 32B (per-line gap) | ~0 | ~0 | ~0 |
| bulk rebuild (replace-all: новый блок+memcpy+free) | 10.8 | 28.7 | 59.2 |

Скорость сдвига стабильно ~7.5 ГБ/s. Вывод по вопросу «1 или 2»: хендлы дают 3–5× на
сдвиге, но решают проблему только вдвое-втрое по памяти и упираются в потолок слотов
(5M строк = 5M живых аллокаций; даже после поднятия cap до ~2М — не хватает, +время
открытия). Непрерывный массив остаётся выбором v1: Enter@0 на 1M строк ≈ 4 мс
(незаметно), 2.5M ≈ 12 мс (на грани), 5M ≈ 24 мс (заметный единичный подлаг).
Типовой ввод (конец/вторая половина файла) — от 0 до ~11 мс. Осознанный лимит v1,
чанкованный массив — бэклог. «Replace all» — только bulk-примитивом (один проход,
59 мс на 5M), обязательство в M7.

### Открытые свойства flo_pool (выяснены бенчмарком, задокументировать в ARCHITECTURE §3)

- Семантика `reserved` в flo_alloc/flo_realloc — **ПОЛНЫЙ размер блока** (запас =
  `reserved - size`; `reserved <= size` молча не даёт резерва).
- **Последний блок цепочки всегда растёт in-place бесплатно**: `block_size` нового блока
  = весь свободный хвост; обрезается до used+reserve только при следующей аллокации.
  Следствие: после любого перемещения блок становится последним и дальнейшие +1 realloc'ы
  бесплатны, пока кто-то не аллоцирует за ним. В редакторе per-line gap-аллокации ложатся
  ЗА массив строк → массив обычно не последний → **массиву строк нужен headroom-политика**:
  `flo_realloc(..., size + max(64, rows/8)*sizeof(BrdLine))` — перемещение амортизируется.
- `flo_free` — по указателю НА ДАННЫЕ (`*handle`), не по хендлу (моя ошибка №1 в бенче,
  segfault); доступ к данным — только перечитывая `*handle` после любого вызова пула.
- Потолок слотов: 1 static-страница (512 слотов) на бенче; cap 128 страниц = 65 536 живых
  аллокаций — решение о повышении до 16 384 страниц (~2М слотов, 64 МБ VA, commit
  постранично) принято в плане M1.
- `_Static_assert` в flo_pool.c требует `/std:c11`+ (MSVC 19.51 без флага не берёт).

### Память (верхняя оценка для массива 32B/строку)

256 МБ файл, все строки правлены: гэпы WTF-8 ≈ 260–300 МБ + массив строк (зависит от
средней длины строки: 50 байт/строка → 5.2М строк → 166 МБ; 4 байта/строка → 67М строк →
2.1 ГБ — патологический случай НЕ влезает; задокументировать как границу применимости v1,
типичные тексты ≥ 30 байт/строку безопасны). UTF-32-вариант не влезал бы уже на 256 МБ
(≥ 1 ГБ только гэпы) — D2 окончательно закрыт в пользу WTF-8.

### Разведка чужих решений (суб-агенты, английские отчёты в чате сессии)

- **neovim 0.13-dev**: строки — упакованные байты в leaf-блоках B-дерева (branch 128),
  невалидные байты хранятся как есть (рендер `<xx>`, 4 ячейки) — round-trip по построению;
  аннотации (extmarks/decor) — внешние позиционные структуры (marktree), в строке только
  байты; wrap-кэш per-window `w_lines[]` (высоты строк, инвалидация диапазоном правки);
  nowrap — перескан префикса строки каждый кадр (стоимость = O(leftcol+width), не O(строка)).
- **VS Code**: piece tree (RB-дерево кусков с префиксными суммами size_left/lf_left,
  per-piece lineFeedCnt); СТАРАЯ модель «структура на строку» стоила ~20× файла
  (600 МБ на 35 МБ/13.7М строк) — аргумент против массива хендлов; причина перехода —
  файлы 100M+ строк и снапшоты; getLineContent — самая горячая операция.
- **Sublime**: мутабельный «rope-like» лес из токенов (bschaaf, форум 2025); EOL
  НОРМАЛИЗУЕТСЯ в \n при загрузке (нарушение byte-exact round-trip — наш per-line EOL
  обоснован); jps публично структуру буфера не раскрывал.
- **WTF-8/PEP-383/Emacs**: индустриальные прецеденты lossless-представления невалидных
  байтов (Rust OS strings, Python filenames, Emacs raw bytes #x3FFF00+) — поддержка
  выбора WTF-8+surrogateescape как внутреннего представления (D2).

## 2026-10-10 (8) — M1 выполнен: ядро текста (WTF-8, гэпы, история, doc)

Решения (утверждены): D2 закрыт — внутреннее представление **UTF-8 + escape'ы
U+DC00–U+DCFF** (полный диапазон: escape = исходный байт; настоящих суррогатов внутри нет —
всё сломанное декодируется побайтово в escape'и; коллизий нет — суррогатные кодпоинты не
буквы). Массив строк — непрерывный `BrdLine[]` (32B, один блок пула, headroom-политика
роста `reserved = size + max(64, rows/8)·32B`). Кэши двухуровневые: шрифтонезависимые в
doc (`cells`, `BrdDeriv`: cmap M2 + спаны подсветки + lex_end), шрифтозависимые per-view.
flo_pool: FLO_MAX_STATIC_CAP 128 → 16384 (2M живых аллокаций).

Файлы core: `flo_pool.c/h` (перенос + cap + доки reserved=ПОЛНЫЙ размер), `brd_file.c/h`
(сканер кодировко-осознанный: UTF-8/8бит по байтам, UTF-16 по юнитам; BOM; binary-детект
без UTF-16; EOL в конце файла не даёт пустой строки), `brd_wtf8.c/h` (decode/encode/
walk/put_cp; ветки UTF8+UTF16LE/BE; 1251/866 — M5, fail cleanly), `brd_gap.c/h` (байтовый),
`brd_history.c/h` (байтовые payload, col = байтовое смещение; коалесцирование/группы/range
как в прототипе), `brd_doc.c/h` (активация raw→внутренний формат через кодек; split/merge;
`brd_doc_line_bytes` с flatten в doc-owned scratch когда гэп не в конце; `insert_cp`/
`insert_bytes`/`overwrite_cp`; content_version на каждую мутацию включая undo/redo; флаги
CELLS_STALE/DERIV_STALE + cells=UNKNOWN; колонки везде байтовые).

Отличия от прототипа (не копия):
- UTF-16 wchar_t → внутренние байты; убран wide-кэш на строку (слайсинг видимого окна его
  не требует; UTF-16 для DWrite будет собираться только для видимых слайсов в M2).
- `brd_doc_line_bytes` — единственный API чтения (прототип отдавал wchar* с rebuild wide).
- merge_lines_at копирует байты соседней строки НАРУЖУ перед вставкой (в прототипе
  указатель на raw/гэп жил через pool-вызов — латентный use-after-move; у нас контракт
  «src не в пуле» + flatten).
- Головной блок истории и doc: content_version в doc (был в view) — единая истина для
  split-панелей; max_cells (ячейки) вместо max_line_width (DIP).

Исправленные в процессе баги (все ловятся тестами):
- `brd_doc_line_bytes` возвращал сырой указатель на блок гэпа — при гэпе в середине это не
  логические байты (flatten в scratch; прямой указатель только когда гэп в конце).
- UTF-16-сканер пушал лишнюю пустую строку при EOL в конце файла (не согласован с 8-битным).
- cells чистой строки был 0 вместо BRD_CELLS_UNKNOWN.
- Мой бенч (temp/) misuse: flo_free по хендлу вместо *handle (segfault); reserved трактован
  как «доп. байты» (семантика — ПОЛНЫЙ размер; задокументировано в flo_pool.h).
- Комментарий «brd_doc_*/flo_pool» в brd_doc.h закрывал блочный комментарий (ловил
  core_pure-чек); «without windows.h» в доке — тоже (чек честный, срабатывает на себя).

Тесты (utest, FLO_DEBUG_MODE=2): test_flo_pool (11: порт 9 + reserved-semantics +
стресс 2M live allocs: alloc→squeeze→проверка handle→mass free→recycle), test_brd_file
(11: смешанные EOL, BOM UTF-8/16LE/16BE, UTF-16-скан юнитов, odd-tail, stray-байты,
binary), test_brd_wtf8 (22: round-trip побайтово на кривых байтах/WTF-8/непарных
суррогатах/нечётных хвостах, случайный корпус 200×(UTF-8, UTF-16 LE/BE), walk'и, put_cp,
CP-заглушки), test_brd_gap (16, байтовый порт + UTF-8-пейсты), test_brd_history (21, порт +
мультибайт-коалесцирование), test_brd_doc (49: порт прототипа + escape-round-trip через
doc + content_version монотонен + cells-флаги + байтовые колонки). Итого ~130 тест-кейсов,
8/8 ctest зелёные, Ninja (build.bat) и VS-генератор, /W4 без предупреждений.
core_pure — ctest-скрипт: grep windows.h по src/core.

Приёмка M1: всё зелёное. Бенч bred4_bench: числа в норме прототипа; ubench ругается на
доверительный интервал на операциях ~30нс (шум таймера, не регрессия). compile_commands.json
(Ninja) пишется для clangd/serena. SVN: `svn add src/core tests/*.c tests/*.h tests/*.cmake
temp` (temp — по желанию) — за пользователем. Не перенесено осознанно: posix-тестовый
vmem оставлен (tests/posix_vmem.c — для будущего линукс-прогона), бенч-порты widen не
потребовались.

Следующий шаг: M2 — рендер-ядро «сетка» (EAW-таблица, кластеризация, слайсинг, coerced
widths; escape-кластер с hex-боксом — новый открытый вопрос D6).

## 2026-10-10 (9) — M2 выполнен: рендер-ядро «сетка»

Решения (в рамках утверждённого плана):
- **D6 закрыт:** escape-кластер (U+DC00–DCFF) — **1 ячейка**, заменяющий глиф U+FFFD;
  escape — всегда самостоятельный кластер (не склеивается, не принимает combining).
  В коэрсинге ширина escape берётся ИЗ СЕТКИ (как у TAB), не из замера: выяснилось,
  что Consolas не содержит U+FFFD и DWrite молча подставляет fallback-шрифт — замер
  давал ~1.5 ячейки → коэрсинг уводил в 2. Сетка — истина и здесь.
- **RI-пары:** в Unicode 16 EAW региональных индикаторов = N (не Wide!) — паре вручную
  присвоена оценка 2 ячейки (рендерится одним широким глифом флага), коэрсинг замером
  подтверждает (автотест). Одиночный RI — 1 ячейка.
- **Таблицы Unicode 16.0.0:** официальные данные скачаны в `temp/ucd/` (в SVN не
  добавлять), `tools/gen_tables.py` генерирует `src/core/brd_unicode_tables.{h,c}`:
  EAW W|F (122 диапазона), Grapheme_Extend (375), Extended_Pictographic (78).
  Перегенерация: `python tools/gen_tables.py [data_dir]`.

Файлы по слоям:
- **core** (без windows.h, core_pure зелёный): `brd_unicode_tables` (ген.), `brd_eaw`
  (клетки по EAW: W/F→2, остальное→1, ambiguous→1), `brd_cluster` (walk-кластеризация:
  Grapheme_Extend, GB11 ZWJ-цепочки по Extended_Pictographic, RI-пары чётно, escape
  изолирован, TAB до кратного), `brd_grid` (карта кластеров в `BrdDeriv`: оконная для
  длинных строк — поля 1024 клеток назад / 256 вперёд, walk переиспользует старую карту
  (бинарный поиск entry, ходьба вперёд); слайсер с краями по кластерам и margin;
  `slice_to_utf16` — escape→U+FFFD, невидимые: пробел→U+00B7, TAB→U+2192;
  `pixel_to_col`/`col_to_x`/`col_step` — чистые функции по спанам), `brd_view.h`
  (BrdView: doc, скроллы в ячейках/строках, каретка байтовая, флаг невидимых).
  `brd_doc.c`: `free_deriv` теперь вызывает `brd_deriv_destroy` (место было с M1).
- **wrap** `win_d2d_wrap.{h,cpp}`: уровень Win7 (DWrite 1.0 — без TranslateColorGlyphRun
  и fallback-API); фабрики, ClearType Natural (системные gamma/contrast + RGB),
  HwndRenderTarget identity-96-DPI, форматы с NO_WRAP + IncrementalTabStop(0),
  измерение клетки 12×'M' со снапом 1/3 px (+line_h/ascent по «Mg»), метрики кластеров
  одним GetClusterMetrics, кастомный `IDWriteTextRenderer` (порт d2d_two_lines1):
  переписывание advance'ов (`newAdvances[first] = cols*cell_w − Σ хвостовых`, хвостовые
  естественные — сохранён шейпинг комбинирующих), offsets→0, origin раны = origin +
  left кластера со снапом 1/3, `clusterMap` run-относительный + `textPosition`,
  дебаг-проверка «сумма advance кластера == cols*cell_w» через win_log; brushes/fill;
  D2DERR_RECREATE_TARGET.
- **render** `src/render/win_edit_renderer.h` (vtable: create/destroy/resize/set_dpi/
  draw/get_geometry/pixel_to_col/col_step/col_to_x) + `win_edit_renderer_d2d.c`:
  кадр Clear → [заливки гуттера/рядов/колонок/селекции — заглушки, фазы зарезервированы]
  → глифы по видимым рядам → EOL-знаки → каретка. Span-кэш 128 слотов, ключ
  (row, doc-ptr, h_scroll, viewport, content_version, font_version, invisibles).
  `all_simple` ряды (все кластеры NORMAL по 1 клетке, cp < 0x1100) — ноль DWrite-метрик,
  один сегмент Consolas. Сложные ряды: сегментация по шрифтам (Consolas / Meiryo=CJK /
  Segoe UI Symbol=emoji+2600-27BF), layout+метрики на сегмент, ширины DW-кластеров
  суммируются в бакеты НАШИХ кластеров (RI/ZWJ-сшивки DW решаются автоматически),
  coerced `cells = max(1, round(w/cell_w))`; TAB/escape — из сетки. Якорь коэрсинга:
  первый span слайса ставится на EAW-оценку, дальше копятся коэрсированные ширины
  (расхождение с глобальной позицией возможно только при VS16-подобных расхождениях
  вне экрана — осознанный v1-компромисс). Дебаг-счётчики приёмки через win_log:
  «layout длиннее слайса», коэрсинг широких кластеров по рядам.
- **platform** `win_log.{h,c}`: уровни OFF/ERR/WRN/INF/DBG/TRC, runtime `debug_level`;
  в _DEBUG включён (DBG) и пишет файл `bred4_dbg.log` **рядом с exe**
  (GetModuleFileNameW; не в рабочем каталоге), UTF-8 append + дубль в
  OutputDebugStringW (конверсия CP_UTF8); Release — выключен (уровень runtime
  поднимается win_log_set_level). При старте: PID + конфигурация сборки.
  `win_edit.c` (класс `Bred4EditCtrl`, GWLP_USERDATA/WM_NCCREATE/WM_NCDESTROY):
  WM_PAINT→draw, WM_SIZE→resize+клампы скроллов (h в ячейках по max_cells, v по
  line_count), клик→каретка (leading edge кластера), колесо: верт 3 строки, Shift —
  3 клетки, Ctrl+Shift+8 — переключение невидимых, каретка статичная (blink — M3).
  `win_main.c`: win_log_init; **меню «Debug»** перечисляет `assets/` через
  FindFirstFileW (путь через CMake-дефайн `BRED4_ASSETS_DIR`, exe в build/); выбор
  пункта или `argv[1]` → QPC вокруг (чтение + brd_file_from_mem + brd_doc_from_file +
  recompute_max_cells) → лог «путь: байт, строк, max_cells, X.X мс»; WM_DPICHANGED →
  win_edit_set_dpi (пересборка шрифтов, font_version++); layout тулбар/статус/панель.
- Поля: pad_left 4 px, pad_top 2 px, **pad_right = 2 клетки** (гарантия необрезания
  EOL-знаков), gutter_w = 0. Шрифт 12 pt.

Невидимые: пробел `·`, TAB `→` в первой ячейке спана (ширина спана не меняется —
выравнивание ASCII-таблиц живо), `\r` `←`, `\n` `↓` (CRLF: `←↓`) — рисуются ПОСЛЕ
контента ряда, в cells не считаются; инвариант «сетка не зависит от режима» (юнит).

Тесты (12/12 ctest, Ninja + VS-генератор, /W4 без предупреждений, core_pure зелёный):
- test_brd_eaw (контрольные точки: ambiguous→1, W→2, halfwidth→1; свип всей плоскости),
  test_brd_cluster (combining, GB11 ZWJ-цепь 18 байт = 1 кластер, ZWJ не-пикто не
  склеивает, RI-пары, VS16, escape-изоляция, TAB-стопы, покрытие строки, случайный
  корпус 200×64 байта через wtf8-decode), test_brd_grid (карта wide+tab, слайсер,
  оконные карты + переиспользование без перестройки при малом сдвиге, sample_minified.js
  2.3 МБ: окна/слайсы в пределах, cells==len для ASCII; pixel↔col симметрия, col_step,
  подстановки utf16), test_render_win32 (реальный DWrite через шов: CJK 2, astral
  emoji 2, escape 1; foo.txt: ряд «你 🚀» = 5 клеток, флаг-пара = 1 кластер 2 клетки;
  frames.txt: box-глифы по 1 клетке).
- Смоук bred4.exe (Debug, 6 c): лог pid/cell 8.667 (кратно 1/3)/автозагрузка первого
  ассета 1.hx за 0.2 мс/коэрсинг рядов; окно живо, снят taskkill. Визуальная приёмка
  (горизонтальный скролл 2.3-МБ строки, ASCII-таблицы/арт, клики-каретка, ←↓ при
  смешанных EOL) — за автором через меню «Debug».

Баги, пойманные в процессе (все покрыты):
- escape→U+FFFD измерялся широким (тихий fallback DWrite) → ширина из сетки (D6).
- `clusterMap` без `+textPosition` — все руны в левом поле (ловушка эксперимента,
  учтена при порте; проверена бинарным FindCluster по абсолютной позиции).
- `D2D1CreateFactory(..., void**)` в C++ резолвит ШАБЛОННУЮ перегрузку
  (Factory=void) → C2786 `__uuidof(void)`; вызов типизированным `&factory`.
- `win_log.h` без `extern "C"` → неразрешённые символы из cpp-шва.
- `utest.h` объявляет свой QueryPerformanceCounter, если windows.h включён ПОСЛЕ него
  → C4028 (в test_render_win32 порядок include изменён: windows.h первым).
- RI: EAW=N, а не W — тест честно поймал, оценка исправлена в brd_cluster.

Не вошло (осознанно): ввод/селекция/скроллбары/зум/blink — M3; содержимое гуттера —
решить позже (структура готова: origin_x = gutter_w + pad_left, фазы кадра); стрелки
продолжения ряда — Backlog.

SVN: `svn add assets tools src/core/brd_unicode_tables.h src/core/brd_unicode_tables.c
src/core/brd_eaw.h src/core/brd_eaw.c src/core/brd_cluster.h src/core/brd_cluster.c
src/core/brd_grid.h src/core/brd_grid.c src/core/brd_view.h src/render
src/platform/win32/win_edit.h src/platform/win32/win_edit.c
src/platform/win32/win_log.h src/platform/win32/win_log.c
tests/test_brd_eaw.c tests/test_brd_cluster.c tests/test_brd_grid.c
tests/test_render_win32.c` — за пользователем.

## 2026-10-11 (11) — Багфиксы каретки: шрифты, коэрсинг, якоря сегментов

Симптомы автора: клик не ставил курсор правее て в sample_lang_jp.hx; курсор смещён; неверно
и в 1.hx; вылет при клике выше первой строки.

Расследование (headless-тест test_render_win32 с точной строкой + дампы спанов через
win_log TRACE + PowerShell-симуляция кликов PostMessage'ем — temp/click_sim.ps1,
temp/probe.ps1, temp/enum.ps1, temp/shot.ps1 — в SVN не добавлять):

1. **Корень №1: Meiryo НЕ УСТАНОВЛЕН** (Win10 без японского языкового пакета).
   CreateTextFormat с несуществующим семейством проходит, DWrite молча подставляет
   пропорциональный фолбэк: ширины て/に/ш = 11–13 px (дробные!) против 16 px у кандзи →
   коэрсинг честно давал 1 клетку, сетка рассыпалась, клики маппились мимо.
   Фикс: `brd_dw_pick_font_family` — проверка наличия семейства в системной коллекции
   (FindFamilyName), выбор из кандидатов: база Consolas→Cascadia→Courier New, CJK
   Meiryo→Yu Gothic→MS Gothic→Segoe UI, символы Segoe UI Symbol→Segoe UI. Здесь
   выбран Yu Gothic (кандзи/каны ровно 16 px).
2. **Корень №2: сегменты ре-заякоривались на EAW** (`ents[i].first_cell`) — при любом
   расхождении коэрсинга с EAW между сегментами возникала дыра/перехлёст, и клик в дыру
   уводился на предыдущий кластер. Фикс: якорится ТОЛЬКО первый сегмент (EAW-оценка),
   дальше кумулятивная цепочка left = prev.right (draw и клик читают одни спаны —
   самосогласованы по построению).
3. **Корень №3: RI-пары.** Segoe UI Symbol отдаёт паре 8.8 px (узкие буквенные глифы) →
   коэрсинг сжимал флаг до 1 клетки. Правило коэрсинга переформулировано: **оценка ≥2
   клеток — истина сетки, замер не трогает; оценка 1 — замер уточняет с потолком 2**
   (рост VS16-эмодзи разрешён, мусор фолбэк-шрифтов отсечён). TAB/escape — из сетки (D6).
4. Клик-маппинг теста упирался в узкое окно 600 px (viewport 65 клеток < 70-клеточная
   строка → слайс законно не покрывает хвост, симметрия за пределами покрытия ломается
   по построению). Тестовое окно расширено до 1200 px (в реальном окне 1000 px строка
   sample_lang_jp помещается целиком).

Дополнительно (запрос автора): **лог выхода и краша** — `win_log_shutdown` пишет
`=== bred4 exit ===`; `SetUnhandledExceptionFilter` пишет `=== CRASH: code 0x.. at .. ===`
всегда (мимо level-gate, работает и в Release). Диагностика каретки в логе (DEBUG):
клик (y,x→row,col), отрисовка каретки (row,col,x,y), коэрсинг по рядам; TRACE — дамп
спанов ряда. Вылет при клике выше первой строки симуляцией одиночного клика НЕ
воспроизвёлся (ALIVE) — с новыми фиксами требует перепроверки автором вручную; при
повторении краш-фильтр оставит запись в bred4_dbg.log.

Все 12/12 ctest зелёные (Debug).

## 2026-10-10 (10) — Фикс направления колесa + сборочная дисциплина

- `WM_MOUSEWHEEL`: направление инвертировано (позитивный поворот «от себя» = вверх/
  влево, как во всех редакторах): верт. скролл `-steps * WHEEL_LINES`, Shift+колесо
  `-steps * WHEEL_CELLS`.
- **Дисциплина сборки (решение автора):** в работе собирается ТОЛЬКО Debug
  (`build.bat Debug`); Release и VS-генератор проверяются в конце M8, чтобы не терять
  время. (На момент M2 оба были зелёными с /W4 — точка отсчёта зафиксирована выше.)

## 2026-10-11 (11) — Каретка по Y «мимо строки»: двойной ascent

Автор: клик ставит каретку не в строку — «мимо, даже не на целую строку».

Корень: `brd_dw_draw_grid_text` звал `IDWriteTextLayout::Draw(..., origin_y)` с
`top + ascent`. Контракт Draw — originY это **левый-верхний угол раскладки**: DWrite сам
прибавляет baseline строки, прежде чем звать `IDWriteTextRenderer::DrawGlyphRun` (в нём
приходит baselineOriginY = originY + line.baseline). Мы прибавили ascent второй раз — весь
текст рисовался на ~ascent (Consolas 12 pt ≈ 16 px, почти строка) ниже сетки, каретка же
осталась на верхе строки: клик по глифам попадал в чужую зону сетки, визуально каретка
висела «между строк». Прототип d2d_two_lines1 делал то же (`topMargin + ascent +
idx*lineHeight` в Draw), но там не было каретки и кликов — сдвиг никто бы не заметил;
проверенной в нём была только X-механика (перезапись advances).

Фикс: в `d2d_draw` считается `top_y = PAD_TOP + (row - v_scroll) * line_h` (без ascent),
передаётся в `draw_row`/`draw_eol_markers` и далее в wrap (параметр переименован
`baseline_y` → `origin_y`, в шапке задокументирован контракт origin). Каретка уже рисовалась
в боксе строки — теперь текст сидит в том же боксе. `ascent` из measure_cell больше не
участвует в позиции (остаётся в логе «cell: …»).

## 2026-10-11 (12) — Гуттер с номерами строк, статус-бар, Ctrl+wheel zoom, невидимые ON

Запрос автора (визуальная отладка render): невидимые символы в Debug-сборке включены по
умолчанию (`_DEBUG` → `show_invisibles = true` при WM_NCCREATE; режим переживает смену
документа — из `win_edit_set_doc` сброс убран); номера строк слева на зарезервированном
месте; позиция каретки в статус-баре; wheel zoom подтянут из M3.

- **Гуттер** (`win_edit_renderer_d2d.c`): ширина `(max(2, цифр в line_count) + 2) * cell_w`
  (по клетке паддинга с обеих сторон). Кадр: текст → EOL-знаки → заливка гуттера
  (COL_GUTTER 0.94, перекрывает влезающие при скролле глифы) → номера (1-based, right-align,
  Consolas, brush_dim) → каретка. `get_geometry` теперь принимает `const BrdDoc *` и
  отдаёт `pad_left = gutter + PAD_LEFT` (origin текстовой области) — `clamp_scroll` в
  win_edit стал гуттер-осведомлённым бесплатно.
- **Невидимая ловушка float (симметрия col↔x):** с гуттером origin стал дробным
  (34.67 + 4), и round-trip `col_to_x(col)` → `pixel_to_col` перестал быть точным:
  `(origin + left) − origin` после округлений даёт x на ulp левее границы → бисект
  возвращает предыдущий кластер (тест lang_jp: col 2 → x 108.00 → col 0). Раньше origin
  был ровно 4.0 и вычитание было точным. Фикс в core: `BRD_HIT_EPS 0.01` в
  `brd_grid_pixel_to_col` — попадание в пределах допуска от границы (включая правый край
  строки) разрешается в саму границу.
- **Статус-бар:** `BRED4WM_CARET (WM_APP+1)` — win_edit шлёт родителю после клика и в
  `win_edit_set_doc`; win_main отвечает `Ln %d, Col %d` (SB_SETTEXTW). «Col» — в
  **символах**, не байтах: новый `brd_grid_char_col(deriv, byte_col)` (нижняя граница
  бисектом по whole-карте; для строк длиннее BRD_GRID_LINE_LIMIT остаётся байтовая
  колонка, чтобы не строить окно целиком).
- **Ctrl+wheel zoom** (из прототипа grid_renderer `D2DZoomFont`): vtable-метод
  `set_zoom(delta_pt)` — ±1 pt за щелчок, клэмп 6–72 pt, пересоздание TextFormat,
  перемер ячейки, `font_version++` (кэши рядов сбрасываются), лог «zoom: N pt, cell …».
  `font_pt` живёт в рендерере; set_dpi умножает текущий pt, а не константу.
- Тесты: `zoom_rescales_cell` (рост/возврат/оба клэмпа/возврат к 12 pt, идёт последним —
  рендерер в тесте глобальный); `char_col_counts_clusters` (байтовые границы 0,1,2,5,6 →
  кластеры 0..4, конец строки и за концом → count); ожидания lang_jp переведены в
  координаты текстовой области (минус origin).

Смоук: bred4.exe с 1.hx — загрузка 0.1 мс, каретка нарисована на x=38.7 (= гуттер 34.7 +
pad 4), y=3.0 (верх строки). Все 12/12 ctest зелёные (в test_render_win32 теперь 6
кейсов, в test_brd_grid +1 — char_col).

## 2026-10-12 (13) — Клик правой половиной символа: каретка справа (nearest edge)

Автор: клик на правую часть символа ставил каретку слева от него; ожидалось справа.

Причина: `brd_grid_pixel_to_col` резолвил ЛЮБОЙ клик внутри кластера в его leading edge
(начало). Контракт M2-плана предполагал trailing edge, реализация дала всегда-leading.

Как было в прототипе (bred4_deprecated_prototype, `win_edit_renderer_d2d.c`):
DirectWrite hit-test + snap к ближайшему краю слитого кластера — `px < mid ? leading :
trailing`, где `mid = left + width*0.5`. Точная середина считалась trailing. Тот же
принципnearest-edge у DirectWrite — это его `isTrailingHit`.

Фикс: тот же nearest-edge в core: после бисекта по спанам `x >= left + width*0.5` →
`byte_off + byte_len` (trailing), иначе `byte_off`. С EPS-логикой стыкуется: клик на
границе (±допуск) попадает в следующий спан и даёт его leading edge — та же точка, что и
trailing предыдущего. TAB: правая половина таб-спана → каретка после таба. Контракт в
brd_grid.h обновлён; тест `pixel_to_col_boundaries` → `pixel_to_col_nearest_edge`
(ожидания 5.0→1, 15.0→4, 35.0→7 — правые половины).

Для сравнения автору собран Debug старого прототипа:
`E:\cpp\work\bred4_deprecated_prototype\build\Bred4.exe` (Ninja Debug, новее только
vendored ubench warnings в bench-таргете). Все 12/12 ctest зелёные, 0 предупреждений.

## 2026-10-12 (14) — Серые невидимые `·`/`→`, квадрат конца документа, табы

- **Серые невидимые символы (запрос автора):** пробел `·` и таб `→` рисовались чёрным
  (EOL-стрелки уже были серыми). Механика: `BrdSliceCluster.pad` → `marker` (1 = пробел,
  2 = таб; ставит `brd_grid_slice_to_utf16` при show_invisibles), `BrdGlyphCluster`
  получил флаг `dim`, рендерер передаёт `brush_dim` вторым параметром. В wrap
  `GridGlyphRenderer::DrawGlyphRun` режет ран на максимальные подранки по dim-ности —
  по одному `DrawGlyphRun` на подранок со своей кистью; сетка (advances/lefts) не
  тронута. Побайтового перекраса глифов через SetDrawingEffect нет (ловушка из плана —
  режет руны шейпинга). EOL-стрелки и номера строк — `dim_brush = NULL` (всё одной
  кистью). Подстановка глифов в u16 не изменилась (тесты 0xB7/0x2192 зелёные).
- **Квадрат конца документа (выбор автора из вариантов):** закрашенный серый квадрат
  1/3 клетки (по центру трети), в конце ПОСЛЕДНЕЙ строки сразу за её EOL-стрелками
  (стиль VS Code), рисуется ТОЛЬКО в режиме невидимых символов; декоративный — клетки,
  колонки и клики не учитывает. Скроллится с рядом, за краем окна не рисуется.
- **Табы (вопрос автора):** ширина уже 4 клетки по умолчанию — `BRD_TAB_SIZE = 4`
  (brd_grid.h), «до следующего кратного 4», консистентно во всех местах (карта,
  line_cells, slice_to_utf16). Опция будет позже: поле `tab_size` в `BrdDeriv` уже
  есть, останется подавать значение из настроек (M3/M7).

Все 12/12 ctest зелёные, 0 предупреждений; смоук bred4.exe с foo.txt — ок.

## 2026-10-12 (15) — 你 низко (baseline слотов), 👩‍💻 джем (сумма EAW)

Два бага рендера на foo.txt (скриншот автора).

- **你 сидел ниже строки.** Каждый шрифтовой сегмент ряда рисовался от одной и той же
  верхней точки, но DWrite прибавляет СВОЙ baseline формата: ascent Consolas 14.72,
  Yu Gothic 20.80, Segoe UI Symbol 17.27 → CJK-сегменты уезжали на ~6 px вниз
  (🚀 в том же ряду рисовался Segoe UI Symbol — выше). Фикс: wrap-функция
  `brd_dw_measure_ascent` (baseline «Mg»-layout формата), в рендерере
  `font_ascent[FONT_COUNT]`, сегмент слота s рисуется от `top + ascent[BASE] −
  ascent[s]` — все шрифты садятся на базовую линию базового шрифта. INFO-лог
  «ascent: a/b/c» при пересоздании шрифтов.
- **👩‍💻 рисовался «в одной ячейке».** ZWJ-цепочка (GB11) склеивалась в ОДИН кластер, но
  cells оставался = EAW первого эмодзи (2) → компоненты 👩 и 💻 (legacy-путь без цветовых
  лигатур рисует их ПОРОЗНЬ) джемовались в 2 клетки. Фикс: cells цепочки = СУММА EAW
  компонентов (ZWJ = 0): 👩‍💻 = 4, семья 👩‍👩‍👧 = 6. Правило коэрсинга «map ≥ 2 —
  истина сетки» гарантирует ровно 4 клетки. Предложенный автором вариант «3» даст
  переполнение двух широких глифов в 3 клетки; 4 = по клетке на эмодзи. Тесты:
  zwj_pict_chain_glues 2 → 6; foo-тест: step 11 байт, ширина 4·cw.

Все 12/12 ctest зелёные, 0 предупреждений.

## 2026-10-12 (16) — Гуттер: ширина под 5 цифр; «срез» и верхнее поле — ложная тревога

- **Ширина гуттера (запрос автора):** `GUTTER_MIN_DIGITS` 2 → 5 (4-значные номера + 1
  запас), т.е. `(5 + 2) * cell_w` = 7 клеток ≈ 61 px при 12 pt; при 6-значных line_count
  гуттер растёт сам. Проверено скриншотом.
- **«Гуттер срезан верхним полем» / «верхнее поле слишком большое»:** снято автором
  после скриншота — серая полоса и так рисуется от Y=0 области редактирования
  (fill_rect 0,0,gw,height), а над ней видна СТРОКА МЕНЮ «Debug» (тулбар пустой).
  PAD_TOP_PX = 2 оставлен без изменений.

## 2026-10-12 (17) — Статус-бар: U+XXXX символа у курсора; EOF-маркер □

- **Вторая ячейка статус-бара (запрос автора):** hex-код символа СПРАВА от курсора
  (первый codepoint кластера на байтовой колонке каретки), формат `U+XXXX` (астральные —
  U+1F469, из UTF-16 суррогатной пары); конца строки/файла — пустая строка. Части
  статус-бара: SB_SETPARTS [0..150][150..w] в layout_children (переживает resize);
  текст — в обработчике BRED4WM_CARET рядом с Ln/Col. Новое API
  `win_edit_get_char_at_caret` (win_edit.c): brd_doc_line_bytes → первый codepoint через
  brd_wtf8_cp_at (view умирает после вызовов doc — декод сразу), внутренние escape-
  суррогаты показываются как U+FFFD.
- **EOF-маркер (выбор автора «попробуем □»):** вместо закрашенной трети клетки — глиф
  □ U+25A1 WHITE SQUARE, серый (brush_dim), шрифт FONT_SYMBOL (Segoe UI Symbol),
  рисуется отдельным 1-глифным layout через draw_grid_text на базовой линии строки
  (поправка ascent слота), позиция прежняя: за контентом и EOL-стрелками последней
  строки. Декоративный: клетки/клик/слайс не затрагивает. Смена символа — константа
  k_eof_cp в d2d_draw.

Сборка Debug чистая, 12/12 ctest зелёные; скриншот: «Ln 1, Col 1 | U+0031», строка 7
«abcde□».

## 2026-10-12 (18) — U+000D в пустой строке 1.hx: off-by-one в scan_lines_8bit

Автор: в 1.hx строка 4 показывает U+000D, хотя файл (по байтам) кончается `\r\n\r\n` —
строка 4 должна быть ПУСТОЙ с CRLF.

Корень: в `scan_lines_8bit` (brd_file.c) после EOL делалось `i += skip` в теле ПЛЮС `i++`
заголовка цикла → следующий байт разбирался с `i + skip + 1`, а байт `i + skip`
ПРОПУСКАЛСЯ. На обычном контенте невидимо (не-EOL-байты и так дают `continue`), но если
сразу за EOL стоит ещё EOL (пустая строка, соседние терминаторы — ровно mixed-EOL
случаи), второй терминатор не начинал новую строку, а проглатывался в контент следующей:
1.hx → строка 4 = контент `\r` + EOL LF (статус U+000D, маркер только ↓) вместо пустой
CRLF. Тест-кейс `MixedEolUtf8` соседних EOL не имел — дыра не покрывалась.

Сверка с прототипом (по запросу автора): цикл там ИДЕНТИЧНЫЙ — та же ошибка, прототип в
этом месте не эталон (на 1.hx показал бы то же). UTF-16-сканер нашего brd_file чист
(явный `i += skip`, без `++` заголовка) и содержит правило «файл кончается EOL — без
фантомной последней строки», которого 8-битному теперь хватает: guard `else if (i == ls)
break` в sentinel-итерации + `if (skip) i += skip - 1`.

Политика mixed EOL / fair save не тронута: пер-строчный `eol` теперь записывается
ПРАВИЛЬНО (это вход «бережного сохранения» M5: нетронутые строки — raw passthrough,
изменённые — в своём EOL; is_mixed_eol/paste_eol считаются из raw_lines).

Регресс-тесты: `AdjacentCrlfEolsKeepEmptyLines` ("\r\na\r\n\r\nb" → 4 строки, пустая
CRLF в середине), `AdjacentLfEolsKeepEmptyLines` ("x\n\ny"). Смоук 1.hx: строка 4
`↓←□`, статус-бар без U+000D. Все 12/12 ctest зелёные, 0 предупреждений.

Следующий шаг: M3 — окно редактора: ввод, селекция, скролл (sticky goal_cell, скроллбары,
зум, пиксельный скролл, grow-sync/shrink max_cells).

## 2026-10-12 (19) — Дозакрытие M2 тестами по чек-листам docs/notes/render_tests*.md

Инвентаризация показала: EAW/кластеризация/коэрсинг/клики/стресс уже покрыты; EOL
(cr+lf/lf/mixed) покрыт на уровне file-сканера (включая соседние терминаторы — регресс из
п.18) и doc (paste_eol, enter/merge/undo). Добавлено недостающее.

**Багфикс 1: модификаторы тона кожи.** U+1F3FB–1F3FF — Emoji_Modifier (UAX#29 GB9 Extend),
но в таблице Grapheme_Extend их не было → `👍🏽` = 2 кластера / 4 клетки. Фикс в
`tools/gen_tables.py` (объединение с emoji-data.txt Emoji_Modifier, merge-код вынесен в
helpers), регенерация: grapheme_extend 375 → 376 диапазонов, eaw/ext_pict не тронуты.
Кластер-тест был красным до фикса, теперь зелёный; extends клеток не добавляют → 2 клетки.

**Багфикс 2 (пойман новыми render-тестами): коллизия кэша спанов.** Ключ RowCache включал
УКАЗАТЕЛЬ doc + (row, content_version, …): malloc переиспользует адрес закрытого doc, и
новый документ с той же версией получал ЧУЖИЕ спаны (в полном прогоне тестов ловилось
стабильно; в приложении — сценарий «закрыл файл, открыл другой» при совпавших версиях).
Фикс: `doc_id` (глобальный счётчик в brd_doc.c, поля в BrdDoc) в ключе кэша рендерера.

**Решение автора про невидимые:** «редактор, а не view — 0 клеток неприемлемо». Одиночные
ZWNJ/ZWJ/FEFF/VS (без базы) — свой кластер, 1 клетка; в режиме невидимых
`brd_grid_slice_to_utf16` подставляет U+FFFD + marker=3 (серый, рендер уже димит любой
marker != 0), без режима — байты проходят как есть. При базе не трогаются (шейпинг
персидского/хинди, эмодзи-цепочки). Нюанс, всплывший в тестах: extends ВСЕГДА клеятся к
базе — одиночка возможна только в начале строки/среза или после TAB/escape (поэтому ZWNJ в
тестовой строке первый, VS-одиночки покрыты кластер-тестом). Файл-стартовый BOM, как и
прежде, отрезается сканером; U+FEFF внутри текста — контент.

Тесты (+16 кейсов, всё в существующих бинарниках; build.bat по-прежнему гоняет только
test_core — итерации не замедляются, полный ctest по запросу):
- test_brd_cluster (+7): skin_tone (red→green), VS15, keycap '1'+VS16+20E3, zwnj_joins_base,
  standalone_invisibles (1 клетка каждый), halfwidth ｶﾞ, и+краткое (0438+0306).
- test_brd_eaw: точки NBSP→1, 𠮷/憂/鬱/カ/ひ/、→2.
- test_brd_grid (+5): sandwich «А🇯🇵Б猫В🔥Г» (клетки 1-2-1-2-1-2-1, line_cells=10),
  «А日本語Б日本語В» (А/Б/В на клетках 0/7/14), «Привет👋日本語»=14, слайс-инвариант
  невидимых (byte_off/u16_off равны в обоих режимах), подстановка одиночек U+FFFD+marker=3
  / pass-through.
- test_brd_doc (+1): MixedEolDocKeepsPerLineEol («a\r\nb\nc\rd» → per-line CRLF/LF/CR/NONE,
  is_mixed_eol, строки без EOL) — вход «бережного сохранения» M5.
- test_render_win32 (+3): emoji_sandwich_row (шаги 2/8/2/3/2/4/2 байт, широкие ровно
  2·cell_w), skin_tone_row, invisible_clusters_hold_cells (клетки невидимых = cell_w,
  round-trip границ).

Итого 12/12 ctest зелёные (core_pure включительно), /W4 без предупреждений. Правки только в
существующих файлах (tools/gen_tables.py, src/core/brd_unicode_tables.{h,c} регенерат,
src/core/brd_doc.{h,c}, src/core/brd_grid.{c,h}, src/render/win_edit_renderer_d2d.c, 5
тестовых файлов) — svn add не нужен.

Визуальный ассет `assets/foo3.txt` (18 строк, генератор `temp/gen_foo3.py` — EOL под
контролем): сэндвич, чередование А日本語Б日本語В, Привет👋日本語, ＡＢＣ、。, halfwidth ｶﾞ,
カタカナ/ひらがな/憂鬱/𠮷, skin-цепочки 👍🏻👍🏽👍🏿👩🏻‍💻, семьи/ZWJ 🐈‍⬛🏳️‍🌈, keycap 1️⃣,
VS15/VS16 пары ⚠/⚠️❤/❤️©/©️, флаги, й/й/е́/ё, NBSP, строка, НАЧИНАЮЩАЯСЯ с ZWNJ с FEFF и
одиночным ZWJ в середине (в режиме невидимых — три серых U+FFFD, без — «invis: abc»), табы;
EOL смешанные: CRLF ×12, LF ×5, lone CR ×1 (только ←), две соседние пустые CRLF (регресс
п.18), файл кончается CRLF (EOF-квадрат после ←↓). foo3.txt и gen_foo3.py — svn add за
пользователем (temp/ в SVN не добавлять).

## 2026-10-12 (20) — Визуальная приёмка foo3: один корень на три симптома; покомпонентная перезапись advance

Разбор скриншота автора (foo3.txt, Debug, невидимые ON): EOL-маркеры, строка невидимых
(серые U+FFFD на ZWNJ/FEFF/ZWJ-одиночках), skin-пары по 2 клетки, «потолок 2» на ⚠️/❤️,
NBSP-без-точки — всё подтверждено. Три жалобы:

1. **Строка 5**: ｸﾞ нарисован СПРАВА от маркеров ←↓ (контент вылез за якорь стрелок).
2. **Строка 12**: зазор перед ←↓ и «съеденные» точки-пробелы (акут/бревис рисуются в чужой
   клетке).
3. **Строка 8**: каретка «внутри» 👨‍👩‍👧‍👦.

**Один корень**: перезапись advance в `GridGlyphRenderer::DrawGlyphRun` назначала
`cols*cell_w` КАЖДОЙ DW-группе глифов (группа = один cluster_map), попавшей в наш кластер.
На legacy-пути (монохромный фолбэк, без цветных лигатур) DWrite шейпит ｶ+ﾞ, и+̆ и ZWJ-цепочки
НЕСКОЛЬКИМИ группами → каждая получала полную ширину кластера: ｶﾞ = 4 клетки вместо 2
(перелив за стрелки), акцент уезжал на клетку пробела (перекрыл точку, хвост строки пустел),
цепочки дышали произвольно. Плюс фолбэк-шрифт делит цепочку на НЕСКОЛЬКО glyph run'ов —
второй run якорился на лево ВСЕГО кластера.

**Фикс — покомпонентная модель рисования:**
- `brd_cluster.{h,c}`: BrdCluster получил разбиение кластера на КОМПОНЕНТЫ
  (`comp_cells/comp_u16/comp_count`, cap 16): база+марки — одна компонента, каждый
  пиктоглиф GB11-цепочки — следующий (ZWJ ведёт свою компоненту: 0 клеток, 1 юнит);
  RI-пара — одна. Σcomp_cells = cells, Σcomp_u16 = длина кластера в UTF-16. Таб/эскейп —
  comp_count=0.
- `brd_grid.{h,c}`: BrdSliceCluster переносит компоненты в рендер.
- `win_d2d_wrap.cpp`: ширина кластера делится ПО КОМПОНЕНТАМ (масштаб cols/Σоценок — цепочки
  не коэрсируются, масштаб 1; одиночные компоненты получают коэрсированные cols); хвост
  вычитается до КОНЦА компоненты в ране (не до конца группы); якорь run'а, начинающегося
  в середине кластера (фолбэк-сплит), = лево кластера + Σ клеток предыдущих компонент.
  Итог: содержимое кластера ровно заполняет свои клетки при ЛЮБОМ разбиении на глифы/раны.
- Диагностика (DBG): `draw seg/draw run/alloc` — сегменты, раны, аллокации по компонентам.

Проверено по логам: полубайтная строка — 6 клеток ровно (было 3+перелив), combining —
9/9, семьи — компоненты по своим слотам (женщина 2 клетки, ZWJ+девочка 2). Headless:
`pixel_to_col` по всей ширине строки семьи возвращает ТОЛЬКО границы кластеров (каретка
«внутрь» не ставится — ощущение было от слипшихся у правого края компонент).

Тесты +3: `cluster.component_split` (й/ｶﾞ/семья/skin/keycap/RI-пара/таб-эскейп),
`render.combining_not_widened` (combining-парны ровно 1 клетка через реальный DWrite),
`render.foo3_asset_rows` (каретка по границам + реальный draw строк 4/7/11 для логов).
12/12 ctest зелёные, /W4 чисто.

Принятые legacy-косметики (автор согласен, уйдут с цветным путём M8): RI рисуются
буквами (J P R U D E) при честных 2 клетках на пару; модификатор кожи — тофу-бокс внутри
своей цепочки; монохромные эмодзи-компоненты прижаты к правому краю своей компоненты на
некоторых фолбэках. Отрисовано ВСЕГДА в пределах спана — за маркеры EOL ничего не выходит.

Регрессия от компонентного фикса (замечена автором на foo.txt стр. 4, 👩‍💻): DWrite иногда
шейпит ВСЮ ZWJ-цепочку в ОДНУ группу (maps 0,0,0) — покомпонентное правило выделяло такой
группе только ширину первой компоненты (2 из 4 клеток), эмодзи слипались слева. Правило
уточнено: если это ЕДИНСТВЕННАЯ группа кластера в ране (sole), первый глиф получает ВСЮ
оставшуюся ширину кластера минус натуральный хвост (дореволюционное поведение — база в
своём слоте, хвостовые глифы в следующих); при нескольких группах — покомпонентно. Лог
после фикса: sole=1 width=34.67 (ровно 4 клетки, 👩 и 💻 раздельно). Урок процесса: сборка
дважды «прошла» на старых бинарниках — cwd был в build/, cmd не находил build.bat, grep
по warning/error молчал. Правило в AGENTS.md (Сборка): build.bat — только из корня,
сомнение — сверять время exe с временем исходников.

Вне объёма (осознанно, из чек-листов): переносы/kinsoku — v1 NO_WRAP (бэклог); bidi — вне
v1 (смешивание EN/RU/JP уже покрыто lang_jp + sandwich); backspace по кластеру целиком и
прыжки каретки — M3 (кластеризация атомарна, спец-код не нужен); «zero-width = 0 клеток» —
отклонено автором; рендер-презентация ⚠️/❤️ с VS16 на legacy-пути — оценка EAW + замер с
потолком 2 (уже зафиксировано тестом VS16). Визуальная приёмка (серые одиночки в режиме
невидимых, маркеры EOL на mixed-EOL файле) — за автором.

## 2026-10-12 (21) — PNG-дамп рендера и позиционные глиф-слоты; баг «й е́» передан в отдельную задачу

Диагностический арсенал (по предложению автора): позиционный тест глифов и PNG-дамп.

- Записывающий режим грид-рендера: `brd_dw_draw_grid_text_recorded` (wrap) — layout рендерится
  с контекстом record вместо кистей, каждый глиф отдаёт x/adv/text_pos и слот
  (`BrdGlyphPos{valid_left,valid_right}`); рендер-метод `d2d_record_row_glyphs` (vtable).
  Тест `render.glyph_slots_foo3_rows` (foo3 rows 1/4/7/11, инвариант «глиф ±0.65px в слоте»).
- PNG-канвас: WIC-битмап + `CreateWicBitmapRenderTarget`, PNG-энкодер
  (`brd_png_canvas_create/save/release`), линковка windowscodecs+ole32; рендер-метод
  `d2d_render_png` (подмена rt/кистей, paint, сохранение). Тест `render.png_dump_when_requested`
  (env `BRED4_PNG` = путь, `BRED4_PNG_ASSET` = файл для рисования — по умолчанию foo3.txt).
- d2d_draw разбит: `d2d_paint_rows` (весь кадр) переиспользуется окном и PNG-дампом.

Три бага, найденных на пути:
1. IWICFactory::CreateBitmap с WICBitmapNoCache → E_INVALIDARG; WICBitmapCacheOnDemand — ок.
2. WIC-таргет молча не рисует глифы: дефолтный AA — ClearType (на нон-GDI-совместимом таргете
   тихо пропускается) + дефолтные text rendering params остаются ClearType. Фикс: GRAYSCALE AA
   + SetTextRenderingParams(NULL). Симптом: PNG 2.5 КБ пустой.
3. ГЛАВНЫЙ: `brd_dw_draw_grid_text` не инициализировал ctx.record — мусор на стеке в тесте
   оказался != NULL, все отрисовки уходили в record-ветку (ничего не рисуется, hr=0).
   Рефлекс процесса: «рисуется-не-рисуется» различалось между прогонами — искать неинициализ.
   поле контекста. Там же добавлен счётчик ctx.drawn (диагностика).

Рерайт advance: оригинальные glyphOffsets глифов больше НЕ обнуляются (DWrite хранит в них
позиционирование марков; обнуление уезжало акценты на клетку вправо).

Открытый дефект — кластер е+0301 не рисуется ни в записи, ни в PNG («й е́» foo4.txt:
4 глифа [и][и?][0306][пробел], хвост (е+301) отсутствует в рана DWrite целиком; в foo3
строке 12 аналогично: запись до tp17, е-база/dim-сп/ё отсутствуют). Не решено,
не установлено даже, line_len/spans-off — UTF-8 байты или UTF-16 юниты (foo4 line_len=9
= 9 байт = 5 юнитов). Полный срез фактов и чек-лист продолжения: `docs/notes/bug_foo4_glyphs.md`.
Запись СЛОТОВ при этом верифицирована тестом (клетки и слоты сходятся), ломается именно
рисованная часть/ран-лист DWrite.

foo4.txt добавлен в assets (минимальный кейс «й е́», предложен автором вместо раздувания
контекста на foo3).

## 2026-10-12 (22) — PNG-дампы крупным шрифтом (36pt); правило сборки в AGENTS.md

Запрос автора: на 12pt в PNG плохо виден глюк «й е́» — рисовать дампы крупным шрифтом по
умолчанию, высота png (считается из line_h) вырастет сама.

- `tests/test_render_win32.c` (`png_dump_when_requested`): env `BRED4_PNG_PT` — шрифт дампа,
  дефолт 36, диапазон 6–72 (тот же клэмп, что в `d2d_set_zoom`, чтобы возврат `-delta` не
  залип на клэмпе). Вокруг `render_png` — `set_zoom(+delta)` / `set_zoom(-delta)`: рендерер
  возвращается на 12pt (g_ren глобальный — печать слотов после дампа идёт на 12pt и
  сравнима с прежними логами).
- `win_edit_renderer_d2d.c` (`d2d_render_png`): на время покраски `r->height` подменяется
  высотой png-канвы (save/restore, как rt/кисти). Без этого `viewport_rows` в
  `d2d_paint_rows` считает строки от ВЫСОТЫ ОКНА (361 px → при 36pt рисуются ~7 строк,
  хвост png пустой).
- `temp/crop_render.py` параметризован env: `SRC`/`OUT`(префикс)/`LH`/`X0`/`X1`/`SCALE`
  (дефолт 1, NEAREST)/`ROWS` (через запятую). Прежние захардкоженные LH=18.734/x=55/×3
  были верны только для 12pt.
- `AGENTS.md`: правило сборки переписано — `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`
  (слэш-флаг одиночный). Совмещение `MSYS_NO_PATHCONV=1` с `//c` молча не запускает bat
  (cmd печатает баннер, `//c` не понимает) — на этом прогоне поймано, сборка сверена по
  времени build/*.exe.

Метрики 36pt (лог zoom): cell 26.333 px, line 56.203 px. PNG: foo4 1184×60 (1 строка),
foo3 1184×1015 (18 строк; в плане ошибочно прикидывал 12 — высота всегда считается от
doc->line_count). 12/12 ctest зелёные.

Кропы для осмотра (LH=56.203, X0=180 — гуттер при 36pt ≈184 px): `temp/foo4_row0.png`
(row 0 «й е́», ×2), `temp/foo3_row11.png`, `temp/foo3_row12.png`. Уже на кропах видно:
«е» с акцентом слиплись с «й» (клетка пропущена), хвост клетки перед EOL-стрелками пуст —
материал готов для визуального разбора Vision-моделью (сам баг в этом запуске не чинился,
чек-лист — `docs/notes/bug_foo4_glyphs.md`).

Дополнение (тем же вечером): TRC-срез рисования foo4 на 36pt (log 21:54:04.483) дал
главную зацепку — в DWrite ушло 4 записи cmap `0,0,1,2` на 5 юнитов текста, е-глиф
нарисован в клетке пробела (x=214.67), клетка е+0301 (left 52.7) пуста, `alloc pos=2
nat=0.00`. Задача «найти баг на foo4, после фикса вернуться к foo3» оформлена в
`docs/notes/bug_foo4_glyphs_v2.md` (шаг 1 — дамп u16-среза и полного clusterMap с
mapLength; гипотезы H1 обрезка среза / H2 walk-маппинг / H3 DWrite-ран).

## 2026-10-12 (22:35) — Фикс бага «й е́» (foo4): ориентация clusterMap и сохранение офсетов

Запрос автора: `docs/notes/bug_foo4_glyphs_v2.md`. Баг найден и закрыт, foo3 переобследован,
12/12 ctest.

- **Развилка шага 1** — щупы: дамп u16-среза в `make_seg_layout` + `DGR cmap`-расширенный
  (desc->stringLength и ВСЕ записи clusterMap, а не glyphCount). Ответ однозначный: **H2**.
  Срез полный (`0438 0306 00b7 0435 0301`, 5 юнитов), DWrite вернул `strlen=5 gm=4
  cmap=0,0,1,2,2` — карта проиндексирована ПО СИМВОЛАМ (clusterMap[c] = первый глиф
  кластера символа c, ступенчатая). H1 исключена (при 4 юнитах cmap был бы 0,1,2,3 или
  gm=3), H3 не при делах (пробник `temp/wic_probe2.cpp` дал идентичный cmap и глифы).
- **Причина (2 слоя)** в `GridGlyphRenderer::DrawGlyphRun` (`src/wrap/win_d2d_wrap.cpp`):
  1) walk читал `cluster_map[i]` по индексу ГЛИФА как позицию текста — на
     identity-шейпинге (1 символ = 1 глиф) совпадение случайное, а на составных кластерах
     все позиции съезжают. Для foo4 (cmap 0,0,1,2,2): глиф «·» получил позицию 0 (кластер
     й — слипся с ним), глиф «е» — позицию 1 (бреве, та же клетка й), acute — позицию 2
     (кластер пробела, натуральная ширина 0 — рисован в клетке пробела). В foo3 row 11
     (cmap 0,1,2,2,3,4,4,6,7) «е» уехал в клетку й, acute/«·» — в клетку пробела. Это
     ровно все три симптома из v1/v2 («alloc pos=2 nat=0.00» — спан пробела получил глиф).
  2) `new_offsets` обнулялся (default-init вектора) для найденных кластеров — офсеты
     DWrite терялись; пробник показал, что combining acute идёт с `adv=0,
     off=(-24.047, 0.68)` при 48px — позиция марка над базой живёт В ОФСЕТЕ. Коммент в
     коде («keep glyph offsets») обещал то, что код не делал. Акут съезжал на клетку
     вправо (перо = е_right) и терялся под EOL-стрелкой.
- **Фикс**: инверсия clusterMap при входе в DrawGlyphRun — per-glyph относительная позиция
  кластера: равные соседние записи делят диапазон глифов `[clusterMap[c], clusterMap[c2]`
  или `glyphCount`); глифы вне карты — fallback per-glyph identity. Плюс копирование
  `new_offsets[k] = glyph_run->glyphOffsets[k]` в точке инициализации. Оба места —
  `src/wrap/win_d2d_wrap.cpp` (~215-252).
- **Проверка foo4 36pt**: record row 0 — g00 tp=0 slot[0,8.67], g01 tp=2 slot[8.67,17.33],
  g02 tp=3 slot[17.33,26], g03 tp=3 adv=0 slot[17.33,26] (acute приклеен, x=26 у правой
  границы — в допуске 0.65). Кроп `temp/foo4_row0.png` ×2: «й · é ↓←□». foo3 row 11 ×2
  (`temp/foo3_row11.png`): «combining: ·й·й·é·ё↓←» — полный; row 12: nbsp (00A0) рисуется
  как есть по дизайну (только 0x20 даёт dim-точку) — не баг. `glyph_slots_foo3_rows` и
  полный ctest 12/12 зелёные (после снятия щупов — перепроверены).
- **Щупы сняты** (по v1-списку + новые): `pixel snapping cb`, `DGR enter`, `DGR cmap`,
  `record sub`, `grid text enter`, печать глифов в draw-ветке, дамп u16-среза. Остались
  TRACE «row %d built»/span[] и DEBUG «alloc»/«cluster sum» — не числились щупами.
- **Артефакты**: `temp/wic_probe2.cpp` + `build_probe2.bat` (дамп cmap/офсетов,
  натуральный рендер «й е́» → `temp/wic_probe2.png`), кропы перегенерированы
  `crop_render.py`. SVN — за пользователем.

Уточнение на будущее: «mapLength» — отдельного поля нет, размер clusterMap = desc->stringLength
(1 запись на символ), значения = индексы глифов (первый глиф кластера). v2-заметка писала
об этом поле по ошибке, что и сместило разбор в сторону H1.

## 2026-10-13 (00:40) — Вопрос по foo4: кейкап «1️⃣» и 🧑 ZWJ 🏾 ZWJ 💻 (разбор, без фикса)

Автор обновил `assets/foo4.txt` (строки: `    1+FE0F+20E3`, `    1F9D1 200D 1F3FE 200D 1F4BB` —
модификатор кожи ПОСЛЕ ZWJ, неканонический порядок) и спросил, нормально ли: (1) подложка
кейкапа слеплена с предыдущим пробелом; (2) «🧑🏾‍💻» рендерится с двумя fallback, один слеплен
с заштрихованным квадратом. Вопрос-разбор, код не менялся.

Модель: кейкаповый кластер = 1 клетка (brd_cluster: база 0x31 (eaw 1) + FE0F/20E3 как
Extend, VS16 НЕ поднимает ширину до эмодзи-презентации). DWrite шейпит кластер ДВУМЯ
ранами (фоллбек: «1 FE0F» и «20E3» отдельно — как в е́; цифра nat=1 клетка, подложка
nat=0.00, ink от Segoe UI Symbol ~1.6 клетки). Walk пере-якорит КАЖДУЮ callback-группу
кластера на левый край слота + intra; intra для comp_count=1 всегда 0, а sole-эвристика
сбрасывается на границе ранов (prev_ci=NULL) → обе группы получают весь слот и один якорь.
Итог: цифра и подложка в одной клетке, ink подложки наезжает влево на ~0.6 клетки пробела.
В «натуральном» DWrite (temp/wic_probe3.cpp, 48px Consolas) подложка уезжает ВПРАВО от
цифры, тоже влезая в соседнюю клетку — т.е. в 1 клетку глиф физически не помещается.
Не регрессия фикса clusterMap (слоты/text_pos корректны); корень — модель ширин не делает
эмодзи-презентацию (VS16/keycap → 2 клетки).

Эмодзи-строка: кластеры [🧑][ZWJ+🏾][ZWJ][💻] (ZWJ-склейка только от pict-базы к pict,
BrCluster), каждый по 2 клетки ( coerced: измер. 65.91→2, 110.44→2, 44.53→2, 48→2).
Срез на показе невидимых заменяет СТОЯЩИЙ СОЛО/в-начале-кластера ZWJ на U+FFFD
(cp_is_invis_base включает 200D — НАМЕРЕННО) → «⍰» и есть замещающий глиф (⍰-алмаз и
заштрихованный квадрат — два ДРУГИХ fallback-фонта: FFFD из одного, 🏡-пара из другого
(моно-дизайн модификатора «страничка», glyph 3640, nat 2.5 клетки)). Пробник
(temp/wic_probe4.cpp: срез точно как в app — [SP 🧑 FFFD 🏡 FFFD 💻]) рисует ПОДРЯД
[🧑][⍰][страничка][⍰][💻] — DWrite даёт каждому куску свой натуральный advance, наложения
нет. У нас наложения/слепленность — дефект walk-а (тот же класс, что кейкап): группы
одного кластера из разных ранов каждый раз sole → весь слот, якорь один.

Вывод для ответа: слепленность (кейкап и ⍰+модификатор) — дефект walk (мульти-рановые
кластеры пере-якорятся, перо не накапливается и между ранаами); квадраты сами по себе —
норма (показ невидимых), их «влезание не в свою клетку» — следствие тех же групп/модели
ширин; канонический порядок 🧑+ Steele+ZWJ+💻 собирается в компонентный кластер и
рендерится правильно (покрыто tests skin_tone_row / emoji_sandwich_row). Возможные фиксы:
(а) walk: перо кластера накапливается между ранаами, не sole/не пере-якорить;
(б) модель ширин: VS16 (+ enclosing keycap) → 2 клетки;
(в) в ассете вернуть канонический порядок для контроля.
Пробники: temp/wic_probe3.cpp (натуральные A/B/C), temp/wic_probe4.cpp (срез с FFFD),
картинки temp/dwrite_natural.png, temp/dwrite_natural2.png; кропы temp/foo4_key0.png,
temp/foo4_emo1.png.

## 2026-10-13 (02:10) — Фиксы кейкапа и расщеплённых кластеров; ассеты канонизированы; стресс-тест

Запрос автора: сделать все предложенные фиксы (walk-перо между ранами, модель ширин VS16,
канонизация foo3) — неканоничный стресс-кейс перенести в тесты, визуальную проверку не
использовать.

- **(b) Модель ширин** (`src/core/brd_cluster.c`): при join Extend'а VS16 (U+FE0F) к базе с
  эмодзи-презентацией (Extended_Pictographic или база кейкап-семейств: цифры/#/*) кластер
  становится 2 клетки (`cp_is_keycap_base`), comp_cells[0] согласован (=2). Спеки
  `tests/test_brd_cluster.c` обновлены под новую модель: `variation_selector_extends`
  (❤+VS16 → 2), `keycap_sequence` (→ 2), ключ `component_split` (comp_cells[0] → 2).
  VS15 (text presentation) не расширяет — остаётся 1 клетка.
- **(a) Walk** (`src/wrap/win_d2d_wrap.cpp`): DWrite расщепляет кластер на несколько
  ранов при смене fallback-шрифта; прежний walk пере-якорил каждый ран на левый край
  слота (стопка глифов) или растягивал один кусок на весь слот. Теперь: в GridContext —
  prefix-таблица натуральных ширин сегмента (`fill_nat_metrics`/`ClusterNat`/`nat_x_at`
  через GetClusterMetrics; буфер 512 на стеке, fail-closed — при переполнении
  piece-ветка отключается); для рана, покрывающего ЧАСТЬ кластера, куски якорятся и
  делят слот ПРОПОРЦИОНАЛЬНО натуральным ширинам, и сумма кусков всегда = слоту (иначе
  перо подранка уплывает влево в соседний кластер — поймано на halfwidth row 4: глиф
  на 1.3px левее своего слота, тест словил). Подранки рисуются разрезанными ещё и по
  границе кластера (s-loop: `cj != ci` — разрыв), anchor гляфа = его piece_anchor.
  Полные раны (е́, comps-кластеры) идут прежним путём без изменений.
- **Супрессор CRT-диалогов** (`tests/test_render_win32.c`, остаётся навсегда — не щуп):
  `ensure_renderer` первым делом вызывает `crt_reports_to_stderr()`
  (_CrtSetReportMode/ReportFile для WARN|ERROR|ASSERT → stderr). Debug-проверки
  печатаются в консоль вместо модального диалога Abort/Retry/Ignore, который раньше
  убивал прогоны молча и требовал ручной Abort (потрачено два аборта пользователя).
- **Канонизация ассетов**: `assets/foo3.txt` row 7 (skin): `👩 ZWJ 🏆 ZWJ 💻` →
  `👩🏻 ZWJ 💻`, `🧑 ZWJ 🏆 ZWJ 💻` → `🧑🏾 ZWJ 💻`; `assets/foo4.txt` row 2 так же. Неканоничные
  формы остались ТОЛЬКО в тесте.
- **Новый стресс-тест** `render.stress_noncanonical_sequences` (mem-doc, показ невидимых):
  строка 0 = «4×space + 1+VS16+20E3» (кейкап), строка 1 = «4×space + 🧑 ZWJ 🏆 ZWJ 💻».
  Ассерты: все глифы внутри своих слотов (±0.65), x не убывает; кейкап: слот = 2 клетки,
  подложка ≥0.9*cell правее цифры (НЕ слеплена с preceding-ом); техника: оба
  fallback-куска кластера {ZWJ+mod} в одном слоте, второй кусок смещён ≥0.1*cell (нет
  стопки — раньше рисовались друг на друге). Куски: [🧑][⍰][mod][⍰][💻].
- **Охота на «молчащий» диалог**: SEH-фильтр в логе чист (не AV); CRT-репорты → stderr
  тут же дали точку: free статического буфера самим тестом — `brd_file_from_mem`
  ЗАБИРАЕТ владение буфером и делает free при close; стресс-тест передавал
  `static const` массив → `free` по .rdata → _CrtIsValidHeapPointer. Исправлено
  heap-копией. Вторая причина зелёности — «fit-натурал» в первой ревизии piece-ветки
  ломал перо смежных кластеров (см. выше). Вывод: молчащий Debug-диалог — сначала
  супресс CRT-репортов, потом искать AV.
- **Результаты**: ctest 12/12 (render-бинарник: 13/13). PNG: foo4 row 0 = «· · · · 1 ▢
  ↓←» — подложка в своей 2-клетке, пробел чистый; row 1 (каноничный технолог) рисуется
  единым композитным глифом (реальный ZWJ доходил до DWrite). foo3: skin — тинты на
  👍🏻/👍🏽/👍🏿, 👩🏻+💻 по comps, 🧑🏾‍💻 композитом; family по comps-клеткам; combining
  «·й·й·é·ё» цел — вчерашний фикс жив.
- **Нюанс (не баг)**: каноничный 🧑🏾‍💻 — кластер 4 клетки (comps [🧑+ Steele][💻]), DWrite
  рисует его одним композитом (~2.5 клетки) у левого края слота, хвост 2 клеток пуст до
  EOL. Модель резервирует клеточный прогон на каждую пиктограмму; композит лишь не
  использует всё. Для 👩🏻‍💻 композиции нет — comps рисуются раздельно, выглядит
  так же правильно.
- Инструменты остаются: `temp/wic_probe3/4.cpp` + их bat-файлы,
  `temp/dwrite_natural*.png`, `temp/bred4_canon.py` (%TEMP%). SVN — за пользователем.

## 2026-10-13 (02:50) — Подложка кейкапа не слепится с сосседями: кламп пера по чернилам

Фидбек автора: foo4 row 0 — подложка 1️⃣ наезжает на EOL-стрелку; foo3 строка keycap
(0-based row 8) — крайняя правая (*️⃣) так же. Желаемая раскладка: блок из 2 клеток =
цифра в первой, квадрат-подложка во второй, EOL чистый.

- **Причина**: кусок-подложка (0 advance, отдельный fallback-ран) получает перо
  = пропорциональный off = КОНЕЦ слота (its nat=0 → вся доля уехала к цифре), а чернила
  глифа (design extents, ~1.7 клетки) висят вокруг пера (ink_l ≈ −0.5 клетки,
  ink_r ≈ +0.35) → правый край штрихов доезжает в зону EOL.
- **Фикс** (`src/wrap/win_d2d_wrap.cpp`, piece-ветка): для одно-глифового куска берём
  дизайн-метрики глифа через `IdWriteFontFace::GetDesignGlyphMetrics` (масштаб
  fontEmSize/designUnitsPerEm); перо зажимаем так, чтобы чернила целиком лежали в
  [0..slot] (левый or правый край в зависимости от того, куда вылезло). Кламп
  применяется ТОЛЬКО если результат остаётся валидным для контракта записи
  (pen ≥ 0 и pen+dolya ≤ slot) — иначе (модификатор кожи: чернила = весь слот, перо
  ушло бы за левый край кластера) оставляем натуральный перо: как у е́, марка
  нависает на свой кусок, укол в соседний принимается.
- **Байты по пути**: сентинел «не кусок» для `piece_anchor` теперь
  `std::numeric_limits<float>::quiet_NaN()` (вместо −1: кламп законно даёт
  отрицательные пера — коллизия), проверка в s-loop = `!std::isnan(...)`; условие
  «>= 0» ловило ЛЮБЫЕ отрицательные якоря — поймано sloop-трассой (anchor=−1.53,
  intra=0) и дампов кусков в тесте. Прямое присвоение `piece_anchor[k] = off` в
  advance-цикле было удалено кламповой редакцией — возвращено.
- **Результаты**: ctest 12/12 (render-бинарник 13/13). Кропы: foo4 row 0 = «· 1 ▢ ↓←» —
  между краем подложки и EOL-стрелкой чисто; foo3 keycap: «3▢ · #▢ · *▢ ↓» — крайняя
  подложка не касается стрелок. Стресс-тест остался зелёным: куски {ZWJ+mod} =
  [52..59][59..69.3] последовательно в слоте (кламп им не мешает).
- Временные щупы (sloop-трасса, дамп кусков в стресс-тесте) сняты.

## 2026-10-13 (16:59) — Доки: vspace-фичи (Т12–Т15) + уточнение приёмки скролла M2

Автор заметил, что при составлении PLAN/ARCHITECTURE/REQUIREMENTS пропущены фичи из
`docs/notes/vspace.md` (колоночная селекция/мультикурсор VS, virtual space Delphi,
crosshair Vim). Решения согласованы и внесены (правка только доков, код не тронут):

- **Колоночная (блочная) селекция, классика — в v1** (Т12): крючки модели в M3
  (`selection_mode` STREAM/BLOCK, прямоугольник в клеточных координатах, каретка
  «клетка+байт»), реализация блочных операций — M7. **Virtual space (Т13)** и
  **мультикурсор (Т14)** — backlog после v1. **Crosshair (Т15) — в M3**: заливки
  рендера есть из M2, подсветка каретки — инструмент визуальной отладки ввода/скролла.
- **Т13 дополнен по ходу обсуждения**: в virtual space стрелки шагают по клеткам внутри
  CJK/emoji (как внутри таба; coerced widths дают целые клетки — внутрикластерные
  позиции строго определены), правки изнутри кластера — по ближайшей границе, глиф
  не разрезается никогда (таб — исключение, Delphi-семантика: режется на пробелы).
- **Приёмка M2 «горизонтальный скролл 2.3-МБ строки» переформулирована в программный
  прогон**: серия позиций `BrdView.h_scroll` → кадры в тест-харнессе, счётчик
  «layout длиннее слайса» = 0, бюджет кадра. Скроллбаров в M2 нет и не нужно:
  рендерер уже читает `view->h_scroll` (win_edit_renderer_d2d.c:349), но сегодня все
  13 render-тестов идут с h_scroll=0 на мелких ассетах — прогон на sample_minified.js и
  сам счётчик остаются работой по завершению M2. Интерактивная проверка (скроллбар +
  Shift-колесо на той же строке) добавлена в приёмку M3.

Правки по файлам: REQUIREMENTS — Т12–Т15; ARCHITECTURE — новый §10 «Каретка и селекция»
(двойные координаты, кластерная карта — единственный конвертор байт↔клетка,
внутрикластерные позиции, STREAM/BLOCK, блочные операции, crosshair, заделы Т13/Т14),
Тесты перенумерованы в §11 (ссылок на §10 не было), §6 — crosshair-заливки в порядке
проходов, открытый вопрос D7 (поиск/замена «в выделении» при блоке — решить в M7);
PLAN — M3 (крючки модели + crosshair, приёмка), M2 (программная формулировка), M7
(колоночная селекция + приёмка), backlog (Т13/Т14 развёрнуты, колоночная селекция
ушла из backlog в v1/M7). Попутно в M3 исправлен устаревший «пиксельный h_scroll_x» →
`h_scroll` в клетках (противоречил §8 ARCHITECTURE и BrdView.h_scroll). SVN —
за пользователем.

## 2026-10-13 (17:33) — M2 закрыт программно: счётчик слайса + прогон h_scroll по sample_minified.js (+ фикс «whole»-карты)

- **Счётчик «layout длиннее слайса» стал настоящим счётчиком** (был только DEBUG-лог в
`ensure_row_cache`): поле `slice_overflows` в `EditRenderer`, инкремент на прежнем условии
`slice_cells > span + 2*SLICE_MARGIN_CELLS + 8`; доступ тестам — новая пара в секции
diagnostics втухи: `debug_slice_overflows()` / `debug_slice_overflows_reset()`
(win_edit_renderer.h, заполнены в d2d-втухе).
- **Тест `render.sample_minified_h_scroll_frames`** (tests/test_render_win32.c): sample_minified.js из
памяти → 1 строка (2 350 175 клеток); warm-up кадр при h_scroll=0 (без тайминга) + 12
позиций: 123457; 250k…2000k шагом 250k; правый край: cells−300, cells−100, cells−1.
На каждый кадр: QPC-время, ассерт «счётчик == 0», бюджет < 100 мс/кадр (Debug).
`win_log` на время свипа поднят до DEBUG — дебаг-проверка суммы advance'ов кластера
(критерий «newAdvance кратны cell_w», win_d2d_wrap.cpp) в прогоне активна.
- **Результаты прогона**: счётчик 0 на всех кадрах; кадры 16.1–33.6 мс (худший 33.64 при
бюджете 100; пол ~16.7 мс — похоже на квантование present'а скрытого окна). ~33 мс на
прыжках +250k клеток — инкрементальный доскан карты ряда (rebuild_map сканирует от
покрытого окна до нового): колесо/малые дельты это не видят, но перетаскивание бегунка
скроллбара в конец 2.3-МБ строки — кандидат на оптимизацию в M3. В bred4_dbg.log нет ни
одной строки «cluster sum != width» и «exceeds slice» (за весь лог, включая прогон) —
кратность advance'ов чиста. Лог прогона: `temp/render_sweep_log.txt`.
- **Попутно найден и починен баг M2-слоя в brd_grid**: `rebuild_map` ставил `d->whole = true`,
когда скан досканил до конца строки, — даже если карта построена окном с середины (префикс
скипан skip-циклом, или скан засееван с прошлой карты). `map_covers` при `whole` «покрывает»
любое окно: после посещения конца длинной (>8000 байт) строки возврат к началу давал пустой
слайс → ряд рисовался бы пустым (манифестация — M3: скролл к концу и обратно). Фикс: whole
только у карты, начинающейся с клетки 0 (`off >= lb.len && d->count > 0 &&
d->clusters[0].first_cell == 0`). Регресс-тест `GridFixture.end_window_keeps_map_windowed`
(9000 'a'): окно [8800..8900] не поднимает whole; возврат к [0..100] пересобирает карту
(`clusters[0].first_cell == 0`) и слайсит реальные байты. Тест проверен на отказ: на старом
коде падает ровно на `ASSERT_FALSE(d->whole)`.
- **Итоги**: ctest 12/12; рендер-бинарник 14/14; grid-бинарник 19/19. Программная часть
приёмки M2 выполнена полностью (счётчик = 0, кадры в бюджете, кратность чиста).
- **Осталось закрыть M2 (за автором)**: визуальная приёмка (серые одиночки в режиме
невидимых, маркеры EOL на mixed-EOL — PNG-дампы готовы); SVN: коммит правок доков от
(16:59) + этой записи, `svn add assets/foo4.txt`.

## 2026-10-13 (18:18) — Стек-трейс в DEBUG-краш (win_log.c)

- Фидбек автора: Shift+wheel прокрутка `assets/sample_lang_jp.hx` — краш (0xC0000005, лог 18:10:01;
запись фильтра была безадресно-символьная: только code+address). Контекст сессии: sample_lang_jp.hx
= 26 387 байт, 522 строки, max_cells=243 — все строки короче BRD_GRID_LINE_LIMIT, windowed-карты
не задействованы (фикс `whole`-карты от 17:33 не при делах); последнее в логе перед крашем —
мелкие глиф-раны кадра (хвост `d2d_paint_rows`).
- **Добавлено** (`win_log.c`, только `_DEBUG`): `log_crash_stack` — StackWalk64 (x64) от
контекста исключения, dbghelp резолвится динамически (LoadLibrary/GetProcAddress — нет
импорта в здоровых прогонах, CMake не тронут); до 64 кадров в формате
`#NN адрес модуль+0xoff символ+0xoff файл:строка` (bred4.pdb лежит рядом с exe). Кадр #0 =
Rip (адрес сбоя). Для 0xC0000005 добавлена строка «AV: read/write/execute at адрес»
(ExceptionInformation[0]/[1]). Release-краш — прежняя одна строка.
- `SYMOPT_DEFERRED` недоступен при NTDDI=0x0601 (Win7-таргет) — убран, символы грузятся
eager при SymInitialize(GetCurrentProcess, NULL, TRUE).
- ctest 12/12 после правки. Дальше автор воспроизводит краш — стек в `build/bred4_dbg.log`.

## 2026-10-13 (18:39) — Фикс краша Shift+wheel (sample_lang_jp.hx): конвенции byte_off при h_scroll > 0

Стек из записи (18:18) указал точно: AV read в `brd_wtf8_seq_len` ← `brd_wtf8_cp_at` ←
`cluster_font_slot` ← `ensure_row_cache` (win_edit_renderer_d2d.c:431, сегментная ветка).
Все render-тесты шли с h_scroll=0 — ветка `off > 0` не покрывалась вовсе (sample_minified —
all_simple, там `cluster_font_slot` не вызывается).

- **Корень — перепутанные конвенции byte_off при h_scroll>0** (при off=0 различий нет,
  потому всё было зелёное):
  1. `slice_cl.byte_off` — относительный к срезу (`brd_grid_slice_to_utf16` получает
     указатель на срез и не знает `off`), а `cluster_font_slot(lb.ptr + off, len,
     byte_off - off)` вычитал `off` ещё раз → uint32 underflow → чтение по wild-указателю.
     **Краш.** Фикс: убрать `- off` в обоих вызовах сегментной ветки.
  2. `spans.byte_off` писался из `slice_cl` (срезовый), а потребители
     (`brd_grid_pixel_to_col`/`col_to_x`/`col_step`, каретка) работают с line-абсолютными
     колонками и `line_len` всей строки → хит-тесты врали при скролле. Фикс: byte_off из
     карты (`ents[...].byte_off`, абсолют) в обеих ветках — all_simple и coerce_segment
     (byte_len и так брался из ents).
  3. `d2d_col_to_x` лишний раз вычитал `h_scroll*cell_w` (origin_x уже содержит его;
     каретка в `d2d_draw` и EOL-маркеры вычитают один раз) → vtable-каретка уезжала влево
     при скролле. Фикс: член убран.
- **Регресс-покрытие** (класс выжил именно из-за h_scroll=0 everywhere):
  - `render.h_scroll_cjk_click_mapping` — CJK-ряд (24×漢a, 76 клеток) при h_scroll=9: кадр
    по сегментному пути (до фикса — краш на первом же кадре), клик-свип: каретка в пределах
    ±2 клеток от клика и монотонна; симметрия col→x→col по всем границам кластеров.
  - `sample_minified_h_scroll_frames` — на каждой позиции свипа добавлен round-trip
    `pixel_to_col(col_to_x(c))` (ловил бы срезовые byte_off в all_simple-ветке).
- **Результаты**: рендер-бинарник 15/15, ctest 12/12. Кэш ряда при скролле собран верно
  (first_left = клетке начала слайса, last_right = концу строки, byte_off абсолютные).
- Попутно: первая ревизия CJK-теста врёнила сравнение anchored `back_x` с клиентским `x`
  (моя ошибка, не рендерера; лог-трейс показал корректный кэш) — исправлено по образцу
  lang_jp-теста: сравнение с `(x - origin)`.

## 2026-10-13 — M3 выполнен: окно редактора (ввод, селекция, скролл)

План утверждён (план-режим); по ходу согласованы: буфер обмена Ctrl+C/X/V — в M3; навигация
Ctrl+Left/Right по словам — в M3; **Ctrl+Y — удаление текущей строки** (при STREAM-селекции —
охваченные строки; контент удаляется снизу вверх, затем EOL-сливы; последняя строка файла
только очищается — её EOL нечему слить) с redo на **Ctrl+Shift+Z** и алиасы bred3
Alt+Backspace=undo / Alt+Shift+Backspace=redo; **WM_UNICHAR не обрабатываем** (система не
генерирует его из клавиатуры — это interop Rich Edit 3.0+; астральные приходят парой WM_CHAR);
Tab — литеральный 0x09, Shift+Tab — outdent строки каретки (таб целиком / до tab_size
пробелов; многострочный indent/outdent и блочный Tab — M7/Т12).

### Ядро (core)
- `brd_view.{h,c}`: BrdView получил `sel_mode` (NONE/STREAM/BLOCK), has_selection +
  нормализованные диапазоны — STREAM в байтах, BLOCK прямоугольник в КЛЕТКАХ,
  `caret_cell` — крючок Т13 «клетка+байт» (в BLOCK каретка = активный угол);
  флаги `caret_visible`/`overwrite`/`show_crosshair`; хелперы нормализации.
- **max_cells**: рост синхронно — каждая мутация (включая undo/redo) передерирует cells
  правимой строки точно; строки > 64 КБ — только bound от вставленных байтов; правка
  argmax-строки взводит фоновый проход `brd_doc_max_cells_scan_step` (чистая функция, часы
  остались в платформе; QPC-бюджет 2 мс на тик 15 мс). Проход публикует ТОЛЬКО полный;
  правки под проходом держат щедрый max (по content_version) — зафиксировано тестом.
- `brd_word.{h,c}`: границы слов = Alphabetic | Nd | '_' (+ приклейка grapheme-extends, é —
  одно слово), два класса (word / всё остальное), один класс-ран на нажатие; тот же ран
  выбирает double-click. Таблица — gen_tables.py из DerivedCoreProperties.txt (Alphabetic) и
  **ucd/extracted/DerivedGeneralCategory.txt** (Nd; на unicode.org файл лежит только в
  extracted/, прямой путь отдаёт 404).
- `brd_grid`: `brd_grid_cell_to_byte` (проекция BLOCK-каретки на байт) и **посевные
  ориентиры длинной строки** (mark_cell/mark_byte в BrdDeriv, шаг 64k клеток): окно карты
  при скачке сеется ближайшей отметкой, чистятся при правке строки. Перетаскивание бегунка
  по sample_minified больше не ресканит префикс.

### Рендер
- `compute_fills` — единая геометрия кадра (paint и `record_frame_fills` рисуют ОДНО и ТО
  ЖЕ): селекция STREAM кластеро-осознанная по кэшу ряда (first-ряд до правого края,
  last до x(c1), без клэмпа — клипует D2D), BLOCK в клетках (за EOL коротких строк),
  crosshair Т15 (полоса ряда + колонки шириной кластера под кареткой, ниже всех заливок),
  каретка — бар 2px / блок overwrite (45% alpha) / BLOCK по caret_cell; `caret_visible`
  глотается блинком. Кисти COL_SEL #ADD6FF, COL_XHAIR #EFEFEF.
- **Факт о Win32**: wParam WM_LBUTTONDOWN НЕ переносит Alt — `0x20` это MK_XBUTTON1.
  Alt для mouse-селекции читается через GetKeyState(VK_MENU) (в реале ок); в headless
  блок собирается клавиатурными командами.

### Платформа (win_edit.c — рерайт, win_main.c, win_edit.h)
- **Раскладка в одном месте**: `k_hotkeys[]` (vk, mods, cmd) + enum WinEditCmd +
  `win_edit_exec_command` (M7 переиспользует для меню). Shift — НЕ в таблице: единый
  extend-флаг, двухпроходный поиск (точный — для Alt+Shift+Backspace=redo, затем без Shift
  с extend). Alt-клавиши приходят как WM_SYSKEYDOWN (+ бит KF_ALTDOWN в lParam — тест им и
  работает); WM_SYSCHAR глотается, кроме Alt+Space.
- Скроллбары: WS_VSCROLL|WS_HSCROLL, SIF_DISABLENOSCROLL (бары всегда видимы, сереют —
  конвенция прототипа), THUMBTRACK через GetScrollInfo(SIF_TRACKPOS) — тест на 70000 строк
  (16-бит HIWORD не участвует); ЕДИНЫЕ хелперы max_scroll_v/h для клэмпa и nMax; запасы
  «за концом» 3 ряда / 4 клетки только когда уже скроллится.
- Колесо: три раздельных аккумулятора дробных засечек (зум/верт/гориз); вертикаль —
  SPI_GETWHEELSCROLLLINES / WHEEL_PAGESCROLL; модификаторы из wParam (MK_CONTROL/MK_SHIFT —
  wheel их переносит, в отличие от key state).
- Таймеры: blink (GetCaretBlinkTime; 0/(UINT)-1 — постоянная каретка), undo-seal 1.5 с,
  max-cells-скан 15 мс (QPC-бюджет в обработчике), автоскролл протяжки 50 мс (по mousemove
  нельзя — курсор за краем неподвижен, события прекращаются).
- Мышь: протяжка SetCapture/ReleaseCapture, знаковые координаты; **WM_CAPTURECHANGED —
  единая точка аборта потери захвата** (Alt+Tab и т.п.): драг гасится, селекция
  сохраняется; LBUTTONUP сбрасывает dragging ДО ReleaseCapture (обработчик captureChanged
  молчит на добровольном отпускании). Double-click — слово (brd_word), драг после —
  пословный; тройной клик — строка (два dblclk в GetDoubleClickTime, метка GetMessageTime);
  Alt+drag — BLOCK в клетках, Shift+Alt+стрелки — расширение; любая правка сбрасывает
  BLOCK→STREAM (§10).
- delete_selection: порт прототипа (снимок merged_c1 ДО сливов — ловушка №8;
  begin_group_range → N сливы → финальный delete_fwd → end_group → одно уведомление,
  шов M4 готов). Ввод при селекции — та же группа (delete+insert = один Ctrl+Z).
- Клипборд: CF_UNICODETEXT; copy — escape→U+FFFD; paste — UTF-16→WTF-8 (lone surrogates→
  U+FFFD), разбиение по CR LF/CR/LF на сегменты + brd_doc_enter (EOL = paste_eol), всё
  одной range-группой is_insert=true — один Ctrl+Z откатывает целиком.
- sticky **goal_cell — в клетках (float)**, переживает зум и кластеры; вертикальные клавиши
  goal не перезаписывают, кроме boundary_jump (ловушка №6 прототипа); undo/redo — по
  `while(more)` с кареткой на пивоте range-группы (ловушки №1, №9).
- win_main пересылает WM_ACTIVATEAPP / WM_SETTINGCHANGE в панель (blink по ним).

### Тесты — 15/15 ctest (core_pure включительно), /W4 без предупреждений
- core: test_brd_view (4: нормализация stream/block, сброс), test_brd_word (8: ASCII/CJK/
  цифры/underscore/é-приклейка/escape/tab/emoji/пустые края), test_brd_doc +5 max_cells
  (рост sync + undo через скан, Enter по широчайшей, частичный проход не публикуется,
  правки под проходом не уменьшают, long-line: argmax взводит скан, публикация точная),
  test_brd_grid +1 (landmarks: marks ≥ 2, корректность слайсов после прыжков).
- **test_edit_win32 (новый)** — реальный Bred4EditCtrl, скрытое окно, всё через SendMessage:
  набор + коалесцирование undo, кластерный backspace (你好 целиком), Alt+Backspace через
  таблицу хоткеев, Enter на mixed-EOL (paste_eol = первый EOL файла — CR), Tab/outdent
  (+нет отступа — no-op), overwrite одной группой, Ctrl+Y (строка / охваченные селекцией /
  undo round-trip), sticky goal (длинная → короткая → назад), Shift-стрелки + коллапс
  (collapse IS the move для LEFT — каретка на sel_col0), протяжка + потеря capture +
  добровольный порядок LBUTTONUP, double-click слово, блок клавиатурными командами +
  сброс при правке, THUMBTRACK 60000 (>65535 не участвует... >16 бит не участвует в
  HIWORD), колесо (полузасечки = одна засечка; MK_SHIFT — горизонталь), blink-таймер,
  зум сохраняет скроллы и каретку, max_cells-скан по WM_TIMER (правки под проходом держат
  щедрый max, после чистого прохода публикуется точный), Ctrl+A/copy (CF_UNICODETEXT
  читается обратно), paste-splitting + undo.
  Уроки headless: **keybd_event не доходит до фонового треда** (GetKeyState треда не видит
  инъекции) — модификаторы переносятся сообщениями (MK_*/KF_ALTDOWN), Ctrl-сочетания —
  через публичный exec_command; окно невидимо, но рендерер создаётся как в test_render.
- Стрессы (test_render_win32): `big_file_vscroll_frames` — 10.8 МБ / 900k строк, свип
  v_scroll из памяти: 10 кадров CPU, worst 6.7 мс; `sample_minified_thumb_jump_cpu_cost` — CPU-кадры
  (record_row_glyphs, без present): монотонная протяжка бегунка ±200k клеток — worst
  17.6 мс/кадр (было 33 мс на прыжках M2), обратный прыжок через ориентиры 2.25 мс,
  холодный прыжок 0→1M — 59 мс ОДИН раз (< бюджет приёмки 100 мс), счётчик «layout длиннее
  слайса» = 0 всюду. Ориентиры-оптимизация (посев по mark_cell) применена по условию плана
  «>16 мс стабильно — оптимизировать».

### Не вошло / дальше
Блочные ОПЕРАЦИИ (копирование посегментно, Tab-shift блока), многострочный indent/outdent —
M7; приёмка ввода на Win7-VM — за автором; Release/VS-генератор — точка M8.

### SVN (за пользователем)
```
svn add src/core/brd_view.c src/core/brd_word.c src/core/brd_word.h
         tests/test_brd_view.c tests/test_brd_word.c tests/test_edit_win32.c
```
Изменённые (уже в SVN): src/core/brd_view.h brd_doc.h brd_doc.c brd_grid.h brd_grid.c
brd_unicode_tables.h brd_unicode_tables.c; tools/gen_tables.py; src/render/
win_edit_renderer.h win_edit_renderer_d2d.c; src/platform/win32/win_edit.h win_edit.c
win_main.c; tests/test_brd_doc.c test_brd_grid.c test_render_win32.c; CMakeLists.txt.
temp/ucd/DerivedGeneralCategory.txt — temp в SVN не добавлять.

## 2026-10-13 (21:53) — M3, баг №1: End на узком окне не скроллит по x

Репро: окно уже строки → End → каретка за правым краем, h_scroll не отрабатывает ensure.
Головной тест Edit.EndKeepsCaretVisibleHorizontally (test_edit_win32): 300 'a', ресайз
контрола до ~8.3 и ~7.8 видимых клеток, инвариант — бар каретки (2px) внутри текстовой
зоны. Приёмка M3.

**Причина**: кэш ряда рендера — срез окна вьюпорта (h_scroll + viewport + 4 клетки),
спаны обрываются на срезе, а `brd_grid_col_to_x(col>=line_len)` по контракту отдаёт правый
край ПОСЛЕДНЕГО спана — то есть конец СРЕЗА вместо конца строки. `cell_of_col` в ensure
вычислял ~14 клеток вместо 300 → ensure клэмпом уводил каретку в «конец среза» (в тесте
h=6 при строке в 300). Длинные строки (2.3МБ) в срез не влезают — End/DOC_END/выбор до EOL
на них все неверно позиционировали x.

**Фикс** (только рендер): в RowCache добавлен `line_cells` (дешёвый скаляр строки
через `brd_grid_line_cells`, stale-флаг от правок строки; кэш и так keyed на content_version),
хелпер `row_col_x(r, c, col)`: col >= line_len → `line_cells * cell_w` (клетки коэрсингом
приводятся к cell_w — конец строки = ширина клеток), иначе прежняя проекция. Сайты:
`d2d_col_to_x` (математика ensure/goal/кликов), `caret_geom` (бар-каретка), STREAM-выборка
в compute_fills (sel_col1 == len — хайлайт до конца строки), EOL-стрелки и квадрат EOF
(там x был бы на краю среза до фикса).

Тесты: 15/15 ctest; перф-кейс sample_minified_thumb_jump_cpu_cost при параллельном прогоне
шумит (33.7 мс против 15.6–17.6 в изоляции, бюджет проходит изолированно) — следить.

## 2026-10-13 (22:10) — M3, баг №2: Home после End — каретка в гуттере

Репро: 1.hx, окно чуть уже строки → End (скролл ок) → Home → каретка залезла в гуттер.

**Причина** — та же среза-проблема, зеркальная сторона: `col_to_x` для col ЛЕВЕЕ среза
(Home при h_scroll≈292: срез [288..303], col 0 вне среза) — `span_le` не находит спана с
byte_off <= col → i=0 → возвращается left ПЕРВОГО срезового кластера (~клетка 288).
ensure вычислял cell≈288 → h_scroll уезжал 292→288, каретка col 0 рисовалась
`(pl − h·cw + 288·cw)` = pl − 4 клетки — внутри гуттера. При повторах End/Home — рачетка
по SLICE_MARGIN клеткам за нажатие.

**Фикс**: в `row_col_x` добавлена граница col == 0 → 0.0 (клетка начала строки;
line_len-граница уже была). Тест `Edit.EndThenHomeScrollsBackToStart`: End → h>0, Home →
h=0 и col=0, три полных цикла End/Home без дрейфа. Оба кейса (End/End+Home) в общем
хелпере open_narrow_long_line.

Тесты: 15/15 ctest, /W4 чисто.

**Остаточная граница** (осознанно не трогаем): col 0 < col < line_len ВНЕ среза (мидлайн-далёкий
прыжок на длинной строке — напр. undo-пивот) — проекция по срезу всё ещё неточна, каретку
могло бы увезти. Обычные пути туда не попадают (goal за срезом → pixel_to_col → line_len —
консервативно; клики за срезом → line_len). Всплынет — отдельный фикс на level карты.

## 2026-10-13 (22:04) — M3 полировка: crosshair-колонка в 1 клетку; фокус при запуске

- **Crosshair (Т15)**: вертикальная полоса-колонка была шириной кластера каретки
  (`caret_geom` w: таб = 4 клетки, CJK = 2, каретка на EOL = 0 — полосы нет вообще).
  Теперь всегда ровно `cell_w` (одна клетка) при x каретки, независимо от режима
  (STREAM/BLOCK, overwrite): полоса на левом крае кареточного кластера, на EOL — клетка
  EOL-маркера. Блок-каретка в overwrite остаётся шириной кластера — это каретка, не
  crosshair. Рендер-тест `crosshair_and_block_caret` обновлён под 1 клетку (полоса XHAIR_COL
  w = cw, x = pl+2·cw на 字 — не менялся).
- **Фокус при запуске**: `SetFocus(g_edit)` после `ShowWindow`/`UpdateWindow` в wWinMain —
  edit-контрол получает фокус и мигающую каретку сразу на старте (WM_SETFOCUS ставит
  has_focus + restart_blink, править не пришлось). Список команд клавиатуры работает
  сразу.

Тесты: 15/15 ctest, /W4 чисто.

## 2026-10-14 (00:25) — M3 полировка: автоскролл протяжки — рампа с лимитом; без захвата мыши в headless

Уточнения пользователя: (1) автоскролл протяжки (1 ряд / 50 мс — 20 рядов/с) «очень
медленный, плохо на большом файле» → плавное ускорение с лимитом; (2) движение мышью за
краем окна приостанавливало скролл; (3) **тесты не имеют права звать SetCapture** —
пользователь работает параллельно.

- **Причина медленности**: `TIMER_AUTOSCROLL` тикал по 50 мс и скроллил РОВНО 1 ряд
  → 20 рядов/с навсегда: на 900k строк держать протяжку у края бесполезно.
- **Причина паузы при движении мыши**: Win32-очередь — WM_TIMER порождается только при
  пустой очереди ВЫШЕПРИОРИТЕТНЫХ сообщений; поток WM_MOUSEMOVE (SetCapture, 125–1000 Гц
  репортов мыши) держит очередь непустой, таймер голодает → тиков нет → скролл стоит;
  мышь остановилась — очередь опустела — поехало.
- **Решение — elapsed-драйв**: прогресс автоскролла считается по QPC от последнего
  применения, скорость — рампа `20 → 160 рядов/с` за 0.8 с (BASE/MAX/RAMP константы),
  дробный остаток копится в `autoscroll_frac`. Один и тот же `autoscroll_drive(st)` зовут
  И тик таймера (50 мс — fallback), И WM_MOUSEMOVE при драге (порядок в обработчике:
  last_cursor → arm → drag_update → drive); двойного счёта нет (elapsed от общего `last`,
  дробь спекается скачками ≥ 1 ряда), пауза под наводнением mousemove невозможна,
  реверс направления пересбрасывает рампу и аккумулятор.
- **Headless-контрол**: тесты не звали SetCapture напрямую, но его звал ОБРАБОТЧИК
  КЛИКА контрола (LB → drag → SetCapture) — скрытое окно теста перехватывало
  системную мышь на время драга. Теперь `win_edit_set_headless(HWND, bool)`
  (win_edit.h/c): SetCapture и ReleaseCapture в LB/LBUTTONUP гуляются флагом; логика
  драга чисто message-driven, симуляция потери захвата (SendMessage WM_CAPTURECHANGED)
  продолжает работать. Попутный наход: симуляция потери захвата оставляла РЕАЛЬНЫЙ
  захват у окна навсегда (его никто не отбирает), и следующий LB-драг внутри
  SetCapture получал собственный WM_CAPTURECHANGED → абортил свежий драг — от этого
  падал тест автоскролла в полном прогоне (с headless захватов нет вовсе).
- Тест `Edit.AutoscrollRampsWithLimitAndSurvivesMouseFlood`: рампа (early ≥ 2 рядов,
  late > 3× early), «наводнение» WM_MOUSEMOVE без единого WM_TIMER скроллит. Кейс на
  реальном Sleep (~2 с), т.к. рампа — реальное время.
- Тесты: 15/15 ctest (23 кейса в test_edit_win32), /W4 чисто.

## 2026-10-14 (01:08) — M3 полировка: crosshair читается поверх селекции

Полоса-колонка Т15 закрашивалась селекцией: порядок заливок был «crosshair ниже всех»
(решение M2/M3), STREAM-селекция поверх глотала обе полосы в выделенных рядах. Теперь в
`d2d_paint_rows` два прохода: SEL ниже, XHAIR_ROW/XHAIR_COL над селекцией (#EFEFEF на
#ADD6FF читается), каретка по-прежнему поверх всего. Порядок СБОРА заливок в
`compute_fills` не менялся — `record_frame_fills` и paint остались одним и тем же кадром.
Тесты: 15/15 ctest, /W4 чисто.

## 2026-10-14 (02:36) — Регрессия foo3 (ｸﾞ за EOL-стрелкой): якорь маркеров снова на doc-оценке вместо нарисованных спанов

Автор: ｸﾞ (и некоторые другие) снова рисуется после EOL — баг, закрытый на шаге M2.

**Воспроизведение** headless: `render.png_dump_when_requested` с env
`BRED4_PNG=<путь> BRED4_PNG_ASSET=foo3.txt BRED4_PNG_PT=36` (`build/test_render_win32.exe
--filter=render.png_dump_when_requested`). temp/foo3_repro.png: в строке `halfwidth:` стрелка
↓ стоит ВНУТРИ контента (между キﾞ и クﾞ), クﾞ правее её; в строке невидимых ↓ наезжает на
последний U+FFFD-бокс. Замер по логам: якорь = `line_cells*cell_w` = клетка 20, а нарисованный
контент заканчивается клеткой 23 (слоты корректны с M2: каждая пара ｶﾞ/ｷﾞ/ｸﾞ = 2 клетки).

**Корень** — два слоя:
- модель: `brd_cluster_next` считает полуш-дакутен (U+FF9E/FF9F, Grapheme_Extend по UCD)
  частью кластера с нулевой добавкой клеток (`cluster.halfwidth_kana_voicing`: ｸﾞ = 1 клетка,
  doc-модель), а моно-шрифт даёт ﾞ собственный advance → замер в `coerce_segment`
  («оценка 1 — замер уточняет с потолком 2», правило M2) растягивает пару до 2 клеток —
  нарисованные спаны заканчиваются на 3 клетки позже doc-оценки (строка невидимых — на 1);
- **регрессия** — ветка «за концом строки» `row_col_x` (рефакторинг конвенций byte_off
  при h_scroll, M3/фикс Shift+wheel): правый край строки там резолвится из
  `brd_grid_line_cells` (doc-проход, шрифтонезависимый), а не из нарисованных спанов.
  EOL-стрелки и EOF-квадрат снова поплыли внутрь контента, ровно как до покомпонентного
  фикса M2 — «замер уточняет» для стрелок при M2 не применялся к line_cells.

**Фикс** (`win_edit_renderer_d2d.c`): в RowCache поле `covers_end` (слайс включает последний
кластер строки: `off + len == lb.len`); новый `line_end_x()`: если слайс покрывает конец
строки — правый край ПОСЛЕДНЕГО нарисованного спана (истина рендера; коэрсинг только
растягивает, так что маркер не может въехать в контент), иначе (хвост строки за окном
слайса — маркер всё равно за вьюпортом) фолбэк на `line_cells*cell_w`. Ветка «за концом»
`row_col_x` идёт через `line_end_x` — маркеры EOL, EOF-квадрат и каретка/селекция за концом
строки наследуют фикс в одной точке.

**Регресс-тест** `render.eol_marker_follows_content`: для строк foo3 1/4/7/11/12/14
`col_to_x(line_len)` (линейный x минус origin) == правому краю слотов `record_row_glyphs`
(±0.65) при h_scroll 0 и 3 (срез середины строки, origin учитывает сдвиг). Ловит doc-оценку
(173.33) против нарисованного конца (199.33) на строке 4.

Результаты: 22/22 в test_render_win32, 16/16 ctest (в т.ч. test_monkey_win32, core_pure),
/W4 чисто; temp/foo3_fixed.png — стрелки после контента на всех строках (строка 5:
`…キﾞクﾞ ↓`). SVN: оба файла уже в репо — коммит за пользователем
(src/render/win_edit_renderer_d2d.c, tests/test_render_win32.c); temp/ в SVN не добавлять.

## 2026-10-14 (21:30) — SEGFAULT в test_edit_win32: NULL-write в brd_doc_delete_eol

Передача «handoff_m3_polish» предполагала падение только полным прогоном, по одиночке —
зелёные. Фактически падало и в одиночке (`--filter=Edit.ShiftDownStepsThroughFinalEols`,
AV write at 0 в `brd_doc_delete_eol`): сведения handoff устарели к моменту фикса. После
первого Shift+Down на фантом каретка стоит на фантоме С селекцией (0,2)–(2,0) → Backspace
уходит в `delete_selection` (селекция с фантом-концом), первым шагом — `brd_doc_delete_eol`
(win_edit.c:352-354, употребить финальный EOL перед конвейером слива).

**Корень** (`brd_doc.c`): контракт `brd_doc_delete_eol` — все out-параметры опциональны
(в начале `if (new_row) *new_row = 0;`, ei через local), но в середине `*new_row = row;`
и `*new_col = len;` писались без охраны; вызов из `delete_selection_ops` передаёт
`NULL, NULL` → безусловный краш этой ветки. Остальные doc-функции разыменовывают
`new_row/new_col` безусловно — таких, как здесь, больше нет.

**Фикс**: охрана `if (new_row) / if (new_col)` в середине `brd_doc_delete_eol`.

**Тест** (`ShiftDownStepsThroughFinalEols`): семантика «Backspace на фантоме = удалить
только финальный EOL, каретка (line_count−1, 0)» (§3 handoff, подтверждено автором) —
это путь ГОЛОГО фантомного Backspace. Селекция, оставшаяся от Shift+Down, вела Backspace
в delete_selection (по §3 так и должно: селекция с фантом-концом съедает весь выделенный
текст, финальный EOL — первым шагом). Перед Backspace добавлен `DOC_END` (extend=false):
коллапс селекции к её концу = голая фантом-каретка. STEP-щупы сняты.

**Диагностика осталась в тесте** (по плану handoff): `crt_reports_to_stderr()`,
`win_log_init()` (unhandled-фильтр пишет стек с символами в bred4_dbg.log рядом с exe)
и небуферизованный stdout — `[ RUN ]`-маркер utest переживает SEGV и сам называет
падающий тест.

Результаты: 26/26 test_edit_win32 (и полным бинарником, и через ctest), 16/16 ctest,
/W4 чисто, stderr прогона пуст (нет CRT-репортов). SVN: src/core/brd_doc.c и
tests/test_edit_win32.c уже в репо — коммит за пользователем.

Открытые вопросы автору: (1) пустая NONE-хвостовая строка после Ctrl+Z от Backspace на
фантоме — принято как есть; (2) Ctrl+Y на фантоме = no-op; (3) Backspace при селекции с
фантом-концом = delete_selection (весь выделенный текст, не только EOL) — если нужен
VS Code-вариант «только EOL», это отдельное решение.

## 2026-10-15 (00:01) — Serena-bred3: индекс старого проекта e:\cpp\bred3

Создан `E:\cpp\bred3\.serena\project.yml`: `language_servers: [cpp]`, `read_only: true`
(все инструменты правки у этого сервера отключены), `ignored_paths`: .svn, .vs, Backup,
DebugW, Colorer (сторонний код Colorer-take5), Old (старые версии исходников — дублировали
бы символы).

В `C:\Users\admin\.serena\serena_config.yml` bred3 добавлен в `projects` (регистрация =
доверенный проект, без запроса при активации).

В `E:\cpp\work\bred4\.zcode\config.json` добавлен второй MCP-сервер `serena-bred3`
(serena.exe start-mcp-server --context claude-code --project E:\cpp\bred3
--enable-web-dashboard false; дашборд выключен, чтобы не конфликтовать по порту с
основным `serena`). Инструменты будут доступны как `mcp__serena-bred3__*` после
перезапуска сессии.

## 2026-10-15 (00:20) — Материализация хвостовой пустой строки: фантом как концепция удалён

Решения автора по открытым вопросам handoff: (1) Ctrl+Y на последней АБСОЛЮТНО пустой
строке = no-op — WordStar-традиция (Turbo Pascal/BC++/Far/MultiEdit), так же в bred3;
(2) Backspace с селекцией — сначала селекция (Non-persistent, CUA), как в bred3 —
в bred4 уже так; (3) **при загрузке файла, чьи байты кончаются EOL, сканер создаёт
реальную пустую строку после него (len 0, EOL=NONE)** — инвариант «последняя строка
всегда NONE», фантом (кареточная позиция row == line_count) исчезает как концепция.
Терминология: фантом ≠ EOF-квадрат □ — фантом был кареточной ПОЗИЦИЕЙ (VS Code-модель
«пустой строки после финального EOL», не материализуемой в байтах), □ — элемент рендера.

**Почему сканер, а не doc-слой**: `ActivatedBrokenLinesRoundTripByteExact` ходит по
`doc->line_count` в `f->raw_lines[i]` — индексы doc/файла обязаны остаться выровнены.
Диапазон скролла численно совпадает со старым (terminated: N+1 рядов, unterminated: N —
в обеих моделях).

**Ядро** — brd_file.c: оба сканера вместо ветки «файл кончается EOL → break» пушат
финальную `{base+ls, 0, BRD_EOL_NONE}` (scan_lines_8bit / scan_lines_utf16); комментарии
brd_file.h обновлены. Инвариант замкнут: merge берёт EOL нижней, split оставляет хвосту
исходный, load материализует, doc-from-file копирует дословно.
- удалено: `brd_doc_delete_eol` целиком (+ декларация) — «удалить финальный EOL» теперь
  = обычный merge пустой хвостовой строки; фантом-ветка `brd_doc_insert_bytes`
  (вставка строкой ниже), валидация ужесточена до `row < 0 || row >= line_count`.
- **Ctrl+Z теперь структурно точен**: undo merge'а = split → head получает прежний EOL,
  хвост NONE — ровно исходное состояние (вопрос «лишней NONE-строки» снят, EOL-флип
  не понадобился).

**win_edit.c** — удалены: `phantom_exists`, фантом-ветки delete_selection_ops (поедание
финального EOL первым шагом), type_enter (ремап на последнюю строку), backspace,
LINE_DOWN/PAGE_DOWN-шаги; упрощены: max_scroll_v (без +1), goal_of_caret, set_caret
(клэмп до line_count−1), DOC_END, SELECT_ALL (до (last, len)), pixel_to_point (клик ниже
документа → хвостовая строка). Рендер — удалены `row_is_phantom` + короткий путь
`caret_geom`; EOF-квадрат: `last = line_count−1` всегда (пустая хвостовая → x = origin =
место старого фантома); `d2d_col_to_x` — защитный гард, комментарий переписан.
Осознанные мелочи: каретка на хвостовой строке — тонкий бар (как на любой пустой строке,
в т.ч. в overwrite); гуттер нумерует хвостовую строку (как VS Code).

**Тесты**: test_brd_file — `FileEndingWithEolGetsTrailingEmptyLine` (инверсия),
`Utf8BomSkipped` 2→3, `Utf16LeBomAndScan` 2→3 (хвостовая raw_lines[2]={12,0,NONE});
test_brd_doc — счётчики +1 у terminated-входов (UndoBackspaceMerge 2/3,
MergeIntoActive 2, EditingClean 3, ActivatedBroken 4 + undo-цикл по line_count),
`CleanLineIsRawBufferView` толерантен к ptr NULL при len 0;
test_edit_win32 — `SelectAllCoversTrailingEmptyLine` (3 строки, числа те же),
`ShiftDownStepsThroughFinalEols` переписан под merge-семантику + **новый ассерт:
Ctrl+Z восстанавливает точно (3 строки, CRLF/CRLF/NONE)**,
`UnterminatedFileHasNoTrailingLine` (переименован, + line_count==1);
test_render — `selection_empty_last_line_eol_zone` 3 строки + set_stream(line_count−1),
`big_file_vscroll_frames` 900001; test_monkey — инвариант `caret_row < line_count`
+ ассерт концевой NONE-строки (каждые 250 опов).

Результаты: 26/26 test_edit_win32, **16/16 ctest**, /W4 чисто; temp/foo3_materialized.png —
□ на хвостовой строке 19 у origin, маркеры и контент не сдвинулись. SVN (за пользователем):
src/core/brd_file.{h,c} brd_doc.{h,c}; src/platform/win32/win_edit.c;
src/render/win_edit_renderer_d2d.c; tests/test_brd_file.c test_brd_doc.c
test_edit_win32.c test_render_win32.c test_monkey_win32.c.

## 2026-10-15 (01:00) — bred3_r1: экспорт rev 1, индекс туда; сравнение клавиатуры bred3/bred4

Уточнение истории bred3: E:\cpp\bred3 = rev 1 (импорт 2015, единственная ревизия) +
незакоммиченная полузаброшенная переделка (KLiteral-стаб с пустым on_WM_KEYDOWN,
win_objects.h в дереве вообще нет). Последнее рабочее дерево получено экспортом
`svn export -r BASE E:\cpp\bred3 E:\cpp\bred3_r1` (43 файла, без .svn/.vs/DebugW;
svn+ssh из сессии недоступен — экспорт из локальных pristine). Настоящий движок bred3 —
Old/renderer.cpp: translate_accels (bCtrlK → hEdKAccel, однобуквенный префикс Ctrl+K),
таблицы IDR_ED_ACCEL/IDR_ED_K_ACCEL из Literal.rc, загрузка в Old/util.cpp.
E:\cpp\bred3\.serena удалён; serena-bred3 теперь --project E:\cpp\bred3_r1
(.serena/project.yml: cpp, read_only; Old индексируется — там движок). Перезапуск сессии.

Клавиатура (bred3: Literal.rc + Old/renderer.cpp; bred4: win_edit.c k_hotkeys,
exec_hotkey shift-blind pass, WM_char). Совпадает: стрелки/Home/End/PgUp/PgDn (+выделение
Shift), Ctrl+Home/End, Ctrl+←/→, BS, Del, Ctrl+C/X/V, Ctrl+A, Ctrl+Y, Ctrl+Z и Alt+BS
(undo), Shift+Alt+BS и Ctrl+Shift+Z (redo), Insert, Tab, Enter.

Различия. Только у bred3: Ctrl+Backspace/Ctrl+Del (delete word); Ctrl+K-префикс →
C/V/Y/H (copy/move блок, delete selection, unselect; и с Ctrl); скролл без каретки
Ctrl+↑↓, Alt+←→, Alt+PgUp/PgDn; Ctrl+PgUp/PgDn (верх/низ экрана + Shift-выделение);
Ctrl+Tab (след. окно), Ctrl+Divide (сплит), Ctrl+Num5 (select all); VK_F16→BS
(легаси); alias'ы CUA-эпохи Shift+Del/Ctrl+Ins/Shift+Ins; вертикальное выделение =
Shift+Alt-матрица (стрелки/H/E/PgUp/PgDn + Ctrl-варианты); Tab = символ (Shift+Tab тоже);
прикладной слой IDR_MAIN_ACCEL: Ctrl+N/O/S/P, Ctrl+F/H, F3/Shift+F3, Ctrl+W,
Ctrl+Alt+V, F5, Alt+Enter, Ctrl+NumpadSub/Add (шрифт), F9, F4. Только у bred4:
Esc = снять выделение; Shift+Tab = outdent; Ctrl+8/Ctrl+9 (invisibles/crosshair);
блок = Alt+стрелки (угол блока, без Shift); прикладного слоя нет (M7 в планах).

## 2026-10-15 (01:25) — Перенос bred3-клавиш: word-del, скролл без каретки, экран-jumps, CUA-alias'ы

Список различий сохранён: docs/notes/keys_bred3_vs_bred4.md. Перенесено (запрос автора):
Ctrl+Backspace/Ctrl+Del; Ctrl+↑/↓, Alt+←/→, Alt+PgUp/PgDn (скролл без каретки);
Ctrl+PgUp/PgDn (каретка к верху/низу экрана, +Shift = выделение); Shift+Del (cut),
Ctrl+Ins (copy), Shift+Ins (paste).

**win_edit.h**: новые команды DELETE_WORD_BACK/FWD, SCREEN_TOP/BOTTOM,
SCROLL_LINE_* / SCROLL_CHAR_* / SCROLL_PAGE_*.

**win_edit.c**:
- delete_word(): граница слова = то, что пересекает ОДИН ход Ctrl+←/→ (классовый
  прогон brd_word — в bred4 движение по словам класс-прогонами, в bred3 смешанное
  «слово+пробелы»; для самосогласованности взята семантика bred4). Вперёд —
  brd_doc_delete_fwd, назад — brd_doc_backspace (push DELETE_BACK — иначе history
  не слепляет серию и Ctrl+Z откатывает по одному прогону); selection > слово;
  на границе строки = merge (как bs/del).
- exec_move: SCREEN_TOP/BOTTOM (row = v_scroll / v_scroll+rows−1, колонка по
  goal_cell; SCREEN_TOP в collapse-списке to_start).
- edit_exec: скролл-команды — scroll_to_rows/cells (каретка не трогается,
  выделение не трогается).
- k_hotkeys: VK_DELETE+SHIFT→CUT, VK_INSERT+CTRL→COPY, VK_INSERT+SHIFT→PASTE,
  VK_BACK+CTRL→DELETE_WORD_BACK, VK_DELETE+CTRL→DELETE_WORD_FWD, VK_↑↓+CTRL→скролл,
  Alt+PgUp/PgDn→скролл-страница, Ctrl+PgUp/PgDn→SCREEN.
  ЗАМЕНА: Alt+←/→ теперь скролл (было BLOCK_CHAR_LEFT/RIGHT — перемещение угла
  блока по горизонтали потеряло hotkey; команды в enum остались (M7), блок
  Alt+drag-мышью и Alt+↑/↓ не тронуты).
- ИСПРАВЛЕН баг: win_edit_set_doc не сбрасывал EditState.goal_cell — sticky-столбец
  перетекал из старого документа и при первом ↓/SCREEN прыжке каретку уводило по
  чужой колонке (поймано тестом ScreenTopBottom как межтестовый flake).

Тесты (test_edit_win32.c +4): CtrlBackspaceDeletesOneWordRun (три прогона,
no-op в (0,0), один undo), CtrlDeleteDeletesWordAndMerges (fwd-прогоны, merge на
EOL и Ctrl+BS-merge), ScreenTopBottomJumpsToViewportEdges (по v_scroll=50, +Shift
= extend), ScrollKeysLeaveTheCaretAlone (+Alt+Left через WM_SYSKEYDOWN — таблица).

Результаты: 30/30 test_edit_win32, 16/16 ctest, без warnings. SVN за пользователем:
src/platform/win32/win_edit.{h,c}; docs/notes/keys_bred3_vs_bred4.md (новый);
tests/test_edit_win32.c.

Дополнение (01:37): новые команды включены и в monkey (test_monkey_win32.c):
word-deletes — в бандл удалений (roll 36–39; DELETE_BACK сжался 39→36),
скролл/экранные прыжки — новый бандл roll 94–98 (k_view_keys: SCROLL_* +
SCREEN_*), plain-keys остался 98–99; шапка-комментарий обновлена. Прогон:
monkey OK (undo-all byte-exact), ctest 16/16. Флейка: render.sample_minified_thumb_
jump_cpu_cost падал дважды (worst 25.6/21.1 мс против порога 20) под фоновой
нагрузкой (параллельные сеансы + два clangd), изолировано — 16.0/15.4 мс OK;
к правкам клавиатуры отношения не имеет.

## 2026-10-15 (13:58) — Handoff: undo вернёт выделение (bred3-вариант); заметка для split

Решения автора по итогам анализа (см. docs/notes/keys_bred3_vs_bred4.md → вопросы
undo/выделение): undo/redo делаем по bred3 — каждая запись истории хранит sel+caret
до правки и восстанавливает их (VS Code-range и «просто снять» отклонены). Задача
зарафлена в docs/notes/handoff_undo_bred3_parity_and_split.md (эталон cedit.cpp
real_make_undo 643 / undo_redo_step 683 / real_do_undo_redo 724; план по brd_history:
sel-поля в BrdUndoOp, возврат из undo/redo, восстановление в win_edit.c, тесты).

Туда же — обязательная заметка для шагов split (M7): правка в активном view обязана
уточнять caret/selection/scroll НЕактивных view (подрезка/сдвиг выделения по дельте;
«съедена часть — флаг жив» запрещён из-за AV; scroll не прыгает), + двухпанельный тест.

## 2026-10-15 (14:51) — Undo/redo возвращает выделение и каретку (снимки «до»/«после»)

Реализован zaraffe-handoff (docs/notes/handoff_undo_bred3_parity_and_split.md) в упрощённом
виде — не буквальный порт bred3, а два value-снимка на группу правок; история остаётся
write-only в момент правки (в bred3 sel/pos перецеплялись при обходе для экономии памяти).
- brd_history.h/.c: `BrdOpSelSnap` (has_sel/is_block/span/blk/каретка+caret_cell); в
  `BrdUndoOp` — `pre_sel` (снимок «до», живёт на group_start; undo его возвращает) и
  `post_sel` (снимок «после» — команда, оставляющая выделение, сообщает его
  `brd_doc_group_post_sel` после end_group; redo возвращает); pending_pre по образцу
  pending_range, потребление на первой записи группы, коалесценция не перетирает.
  Подпись `brd_history_push` не менялась — снимок заходит через begin_group_range
  (все правки с выделением уже идут через него, 5 сайтов win_edit.c).
- brd_doc.h/.c: begin_group_range += `const BrdOpSelSnap *pre`; brd_doc_undo/redo +=
  выходной `BrdOpSelSnap *` (pre с completing-group_start / post с последней записи).
- win_edit.c: `sel_snap_of` (снимок до любых clear/delete), `restore_sel_state`
  (span/блок + каретка + платформенные anchor/banchor = диагонально противоположный
  угол); undo_redo: есть снимок → восстановить (каретка из снимка, не pivot), нет →
  как раньше. delete_line: begin_group_range поднят выше clear_selection (иначе снимок
  пуст). Обнаружено по ходу: на redo pivot никогда и не применялся (fill_range_out
  перетирает has_range на последнем redo-шаге — range живёт только на group_start,
  а redo достаёт его первым) — поведение сохранено, комментарий в undo_redo исправлен.
- Тесты: test_brd_history +6 (снимок только на group_start, коалесценция, post_sel,
  NULL-pre, пустая группа); test_edit_win32 +4 (undo возвращает выделение/каретку
  прямое и обратное, Ctrl+Y-строки, fallback-печать); 26 вызовов brd_doc_undo/redo и
  4 begin_group_range в тестах дополнены NULL. Прогон: history 35/35, doc 55/55,
  view 4/4, edit_win32 34/34, render 24/24, monkey OK, остальные наборы OK.

## 2026-10-15 (19:16) — Bugfix: Ctrl+Backspace вставлял невидимый DEL (WM_CHAR 0x7F)

Симптомы автора: «первый раз удаляет несколько символов, затем залипает на месте» +
«странный стек undo». Headless-проба показала: само слово-удаление работает (по одному
рану за нажатие, стек coalesced в одну запись). Отличие реального ввода: Windows после
KEYDOWN VK_BACK c Ctrl шлёт WM_CHAR 0x7F; фильтр `ch < 0x20` его пропускал → `type_cp`
вставлял невидимый байт DEL. Каждый Ctrl+BS = [DELETE_BACK слово][INSERT 0x7F]: каретка
визуально «залипала» в конце строки (символ нулевой ширины), undo при первом Ctrl+Z
убирал только невидимый символ (выглядит как «ничего не произошло»).
Fix: в WM_CHAR игнорировать 0x7F (win_edit.c, одна строка). Регресс-тест
`CtrlBackspaceDoesNotLeakControlChar` (KEYDOWN-команда + WM_CHAR 0x7F → текст и
hist.count не меняются). Прогон: edit_win32 35/35, monkey OK, doc 55/55, history
35/35, view 4/4, render 24/24, core OK.
