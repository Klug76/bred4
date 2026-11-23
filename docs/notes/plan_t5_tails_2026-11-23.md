# План T5.5: закрытие tty-хвостов — 23.11.2026

База: аудит `audit_t5_1_2026-11-23.md`, реестр §3.1
(`plan_tty_2026-11-20.md`), план T5 (`plan_t5_2026-11-23.md`).
Сделано: EOL-метки `↓`/`←` (`565a02d`), UTF-8 в минибуфере (`93680da`).
Ритм среза: build → `ctest -R tty` → полный ctest перед коммитом;
каждый срез — запись в `memo/log-macos.md`. Тесты hermetic: fake ops,
виртуальные часы (`f.now`), свой `XDG_CONFIG_HOME`.

## Порядок

| # | Срез | Размер | Зависит от |
|---|------|--------|------------|
| 1 | Курсор в минибуфере | S | — |
| 2 | keys.md drift: привязки и поведение | S-M | — (кроме Alt+Enter) |
| 3 | Клики по гуттеру | S-M | — |
| 4 | Double/triple-click | M | — |
| 5 | Open Recent подменю | M-L | — |
| 6 | Settings-диалог (tty) | M-L | #2 (Alt+Enter) |
| 7 | Live-подсветка find | M | — |

Срезы 1-4 не трогают архитектуру меню/сессии и дают быстрый видимый
выигрыш. 5-6 — новые механизмы (динамические пункты, мода + writer).
7 — перф-чувствительный, поэтому последним.

## Аудит плана (23.11, по коду)

- **Новая находка: split-паритет.** `TTY_ACT_SPLIT` только флагует
  `a->split` (`tty_keys.c:272-275`): при включении вторая панель не
  получает вид активной и фокус (docs/keys.md:97 обещает обратное), при
  выключении с активной панелью 1 `a->pane` остаётся 1 — каретка/ввод
  уходят в невидимую панель (CUP под текстовой областью). Входит в
  срез 2 (2b): общий split-action с копией вида и передачей фокуса.
- **F3/Ctrl+F**: `TTY_ACT_FIND_NEXT` при пустом `find_len` печатает
  «no search pattern» (`tty_prompt.c:343-346`); Ctrl+F открывает пустой
  (`tty_keys.c:256-258`). Internal→external хелпера нет — префилл
  выделением/словом только при `brd_sesc_audit().escapes == 0`, иначе
  последний запрос.
- **Shift+Del/Ctrl+Ins**: точная привязка сработает до shift-blind
  (`bind_match` сначала точные mods, `tty_keys.c:496-501`); иначе
  Shift+Del уходит в Delete-forward.
- **F6**: `TTY_ACT_FOCUS` без сплита ничего не делает
  (`tty_keys.c:276-279`) — включение через общий split-action.
- **Debug-invisibles**: `WrapToggleAndInvisibles` (`test_tty_app.c:887`)
  ожидает off по умолчанию; при включении debug-дефолта тест правится.
  **Уточнение при реализации**: app-объекты тестов всегда компилируются
  с `FLO_DEBUG_MODE=2`, поэтому дефолт в `tty_app_init` включил бы
  невидимые во всех рендер-тестах; дефолт реализован в `tty_main.c`
  (реальный exe, CMake-дефинишн на `bred4_tty`), settings.ini сильнее.
- **Новая находка: настройки терялись при открытии файла.**
  `tty_app_install` пересоздаёт оба `BrdEditState`, а loader
  `settings.ini` применял wrap/invisibles одноразово к активной панели —
  после Ctrl+O/argv настройки сбрасывались. Исправлено в срезе 2:
  значения хранятся в `BrdTtyApp` (`settings_*`) и применяются в
  `tty_app_install` через `tty_settings_apply`.
- **Гуттер/double-click**: RELEASE декодируется, но приложение его
  игнорирует (`tty_keys.c:392-439`) — понадобится обработка release для
  drag-состояний; окно клика — `ops.now_us` (`f.now` в тестах).
- **Win/mac гуттер-кликов не имеют** (только диагностика-hover) —
  tty-лид подтверждён.
- **Open Recent**: `k_file[]` и подменю статические (`sub_items`);
  MRU-путь открывается существующим `tty_session_open_file` с restore
  из `a->mru` (`tty_session.c:172-181`) — провайдер подменю реализуем;
  состояние меню — `TtyMenuState`.
- **Settings**: `settings.ini` общий с GUI (mac пишет `[settings]`);
  writer — `brd_ini_w_*` (прецедент `win_prefs.c`), нужна замена только
  блока `[tty]`; env `BR4_TTY_*` уже поверх.
- **Live-find**: `BRD_FIND_PREF_LIVE` (bit 3) существует и включён по
  умолчанию (`brd_find_prefs_init`); mac-образец —
  `FindController.highlightCap = 20000` + `setFindHighlights`, win —
  `win_edit_find_live`. Гейт подсветки — этот бит.
- **Порядок**: без изменений; 2b (split) входит в срез 2, т.к. F6-
  включение и так меняет split-action.

## 1. Курсор в минибуфере (S) — **сделано 23.11**

**Проблема.** `tty_minibuf_caret_col()` — мёртвая: в `TTY_MODE_PROMPT`
кадр всё равно ставит CUP на каретку редактора, и терминальный курсор
не следует за вводом.

**Решение.** В `tty_render_paint` после эмита кадра: при
`a->mode == TTY_MODE_PROMPT` ставить `caret_row = rows - 1`,
`caret_col = min(tty_minibuf_caret_col(a), cols - 1)`; иначе — прежний
`caret_screen`. Фаза REPLACE (`rbuf`/`rcur`) уже учтена в функции.
Тест `MinibufferCursorFollowsInput`.

**Файлы.** `tty_render.c` (paint, финальный CUP), `tty_prompt.c/h`.

**Тесты.** Ctrl+F → курсор на последней строке в колонке `label+cells`;
после «При»/«你» колонка пересчитывается; Home/End/Backspace/клик —
туда же; за правым краем — клампится к `cols-1`.

**Риски.** Курсор на REVERSE-строке — проверить в Terminal.app/iTerm;
горизонтального скролла минибуфера нет (вне среза) — длинный ввод
упирается в край.

## 2. keys.md drift + split-паритет (S-M) — **сделано 23.11**

**Сделано:** Ctrl+Ins copy / Shift+Del cut (точные привязки до
shift-blind), Ctrl+G goto, F3 без запроса открывает минибуфер,
Ctrl+F/Ctrl+R — префилл (выделение → слово → последний запрос, только
escape-free текст), Alt+O — wrap в find, Shift+Enter — предыдущее
совпадение, F6 при выключенном сплите включает его, Debug-дефолт
invisibles в `tty_main.c` (settings.ini сильнее). Split-паритет:
`split_toggle` копирует вид активной панели (`pane_view_copy`:
wrap/флаги/каретка/скролл/выделение) и передаёт фокус; при выключении
вид нижней панели переходит в оставшуюся. Попутно исправлено:
настройки wrap/invisibles больше не теряются при открытии файла
(`settings_*` + `tty_settings_apply` в install). Тесты:
`FindPrefillSelectionAndWord`, `FindShiftEnterPrevious`,
`FindAltOTogglesWrap`, `ClipboardAliasesAndGoto`,
`F6EnablesSplitAndFocuses`, `SettingsSurviveFileOpen`, обновлённый
`SplitToggleFocusAndFanOut`.
- Ctrl+Ins = copy, Shift+Del = cut — точные привязки ДО shift-blind
  прохода (иначе Shift+Del станет Delete-forward); если терминал не
  доставляет `CSI 3;2~`/`CSI 2;2~` — задокументировать ограничение.
- Ctrl+G = Go to Line (тот же action, что у пункта меню).
- F3 без запроса — открыть find-промпт (сейчас «no search pattern»);
  Ctrl+F — префилл выделением/словом под кареткой/последним запросом.
- F6 при выключенном сплите — включить сплит (сейчас только фокус).
- DEBUG-сборка: `invisibles=on` по умолчанию (как GUI-дебаг).
- Alt+O в find — тумблер wrap-поиска; Shift+Enter — предыдущее
  совпадение (сейчас ENTER игнорирует модификаторы).

**Задокументировать как ограничение терминала:** Ctrl+9 crosshair,
Ctrl+wheel zoom (шрифт терминала), Shift+wheel (горизонтальный скролл —
кандидат в бэклог), контекстное меню ПКМ/Shift+F10, Alt+Enter →
Settings (переезжает в срез 6).

**Дописать:** Ctrl+Q, F8/Shift+F8 (привязаны, но не описаны).

**Файлы.** `tty_keys.c`, `tty_prompt.c`, `docs/keys.md` (CRLF — только
Edit-инструментом).

**Тесты.** По кейсу на каждую привязку/поведение; отдельно — что
Shift+Del не деградирует в Delete-forward.

## 3. Клики по гуттеру (S-M) — **сделано 23.11**

**Сделано:** `mouse_row_line` (row→line, wrap-aware), `mouse_select_lines`
(line-wise stream, направление задаёт фиксированный конец),
`gutter_drag`/`gutter_line` в app; press в гуттере выделяет строку,
drag — построчно, RELEASE завершает. Тесты: `GutterClickSelectsLine`,
`GutterDragSelectsLines`, `GutterClickWrappedSelectsLogicalLine`.

**Аудит.** RELEASE декодируется (`mouse_act = BRD_TTY_MOUSE_RELEASE`),
но приложение его игнорировало — добавлена обработка. Все кнопки идут
через `mouse_point`; новые фичи гейтятся по `mouse_btn == 0` (левая).
`now_us` обновляется перед диспетчеризацией (`tty_app.c:296`), так что
тесты управляют временем через `f.now`. Ширина гуттера — минимум 3
клетки (`tty_render_gutter_width`), текст начинается с `x0 = width`.
Wrap-строка мапится на логическую через `brd_wrap_visual_to_row`.

**Семантика.** Пресс по номеру строки выбирает всю логическую строку
(stream `[line,0]..[line,len]`); drag по гуттеру расширяет построчно;
в wrap-режиме выбирается вся логическая строка, даже если нажата
continuation-визуальная строка (номер на ней не рисуется, колонка — та
же). Пустая зона ниже последней строки — клампится или игнорируется.

**Решение.** В `mouse_point` ветка `colv < 0` (гуттер включён; сейчас
ранний `return`): row → line через `brd_wrap_visual_to_row`/`v_scroll`;
выделение line-wise; якорь — граница строки; флаг `gutter_drag` в
`BrdTtyApp` (сбрасывается на RELEASE — событие сейчас игнорируется,
его надо обработать). Клик без гуттера не меняется.

**Файлы.** `tty_keys.c`, `tty_app.h`.

**Тесты.** Клик по номеру → строка выделена; drag на 2 строки →
диапазон; wrap-строка → вся логическая; `gutter=off` → прежнее
поведение; клик ниже последней строки не падает.

**Риски.** Win/mac гуттер-кликов не имеют (только диагностика-hover) —
это tty-лид; при желании позже портируется в GUI.

## 4. Double/triple-click (M) — **сделано 23.11**

**Сделано:** цепочка кликов в `BrdTtyApp` (`click_us/row/col/count`,
окно 400 мс, допуск ±1 клетка, только левая кнопка без модификаторов);
double → `mouse_select_word` (`brd_word_expand`), triple → строка,
после triple счётчик сбрасывается; drag сбрасывает цепочку. Тесты:
`DoubleClickSelectsWord`, `DoubleClickTimeoutResets`,
`TripleClickSelectsLine`.

**Аудит.** Декодер даёт только PRESS/RELEASE/DRAG, клик-каунта нет —
счётчик и окно 400 мс живут в `BrdTtyApp` на `now_us`. Границы слова —
`brd_word_expand` по байтам строки; каретка после `mouse_point` уже
привязана к границе кластера. Смена направления line-drag меняет
фиксированный конец: вниз — anchor `(press,0)`, вверх — anchor
`(press,len)` (иначе последняя строка не входит в выделение).

**Семантика GUI.** Double-click — слово (`brd_word_expand`), triple —
строка (`[0,len]`). Окно 400 мс, допуск ≤ 1 клетка; серия
сбрасывается движением/таймаутом/drag.

**Решение.** Состояние в `BrdTtyApp`: `last_press_us`,
`last_press_row/col`, `click_count`. В press-пути до `mouse_point`:
та же клетка и Δt ≤ 400 мс → `click_count++` (2 → слово, 3 → строка),
иначе 1. Слово: каретка по клику, затем `brd_word_expand` по байтам
строки → `brd_view_set_stream`; строка — `[0,len]`; `finish_caret`.
Drag начинает обычное выделение и сбрасывает серию.

**Файлы.** `tty_keys.c`, `tty_app.h`.

**Тесты.** Виртуальные часы: два пресса в окне → слово; Δt > 400 мс →
обычный клик; третий пресс → строка; drag сбрасывает серию; клик на
пунктуации/пробеле — границы класса по `brd_word_expand`.

**Риски.** Декодер не различает клик-каунт — только пресс; тайминг
только через `ops.now_us`.

## 5. Open Recent подменю (M-L) — **сделано 23.11**

**Сделано:** динамическая подмена через `sub_items_of` (маркер —
`TTY_ACT_OPEN_RECENT` + пустой `sub_items`; таблица `g_dyn`, cap 16);
пункты-пути без hotkey-подсветки, ширина панели урезана
(`TTY_MENU_PATH_CELLS`), label — суффикс по клеткам; пустой MRU →
disabled «No recent files»; `TTY_ACT_OPEN_RECENT` (стабильная копия
пути), dirty → `TTY_CONFIRM_OPEN_RECENT` + `pending_mru`; открытие —
`tty_session_open_file` (touch + restore вида). Тесты:
`OpenRecentMenuOpensFile`, `OpenRecentEmptyDisabled`,
`OpenRecentDirtyConfirm`; `SaveAsWritesPath` поправлен (Open Recent
больше не серый).

**Аудит.** Подменю жёстко зашиты в `TtyMenuItem.sub_items/sub_count`, и
их читают четыре места: `cur_items`, `render_dropdown`, `tty_menu_click`,
`panel_width`. Динамике нужен единый аксессор подменю + провайдер
(таблица `TtyMenuItem`, cap 16, статический буфер — приложение одно).
Пункты путей: `path`-флаг (без hotkey-подсветки и буквенного прыжка),
ширина панели урезается, label рисуется суффиксом
`tty_render_utf8_suffix` (кириллица/длинные пути). MRU: `brd_mru_touch`
сохраняет view существующей записи (`view_copy` с NULL — no-op), а
`tty_session_open_file` сам делает touch + restore по пути. Dirty:
новый `TTY_CONFIRM_OPEN_RECENT` + pending-индекс, `confirm_done`
открывает файл; сохранение — прежний путь.

**Механизм.** Динамическое подменю File → Open Recent.
- `TtyMenuItem` получает провайдер
  `int (*dyn)(BrdTtyApp*, TtyMenuItem *out, int cap)`; построенные
  пункты хранятся в `TtyMenuState` (cap 16) и перестраиваются при
  открытии меню. Статические `sub_items/sub_count` остаются для
  Convert Indentation.
- Источник — `a->mru.items` (до 10): label = путь, усечённый по
  клеткам `tty_render_utf8_suffix`; act `TTY_ACT_OPEN_RECENT`,
  arg = индекс; пустой MRU → один disabled «No recent files».
- Буквенные хоткеи для динамических пунктов не работают (пути
  бессмысленны); цифры 1-9 — опционально.
- Открытие: dirty → `TTY_CONFIRM_OPEN_RECENT` + `pending_mru` в app;
  после y/n — `tty_session_open_recent(a, idx)` по restore-механике
  T4.9; ошибка — `a->msg`; успешный open поднимает путь в MRU.

**Файлы.** `tty_menu.c/h`, `tty_app.h`, `tty_keys.c`, `tty_session.c/h`.

**Тесты.** MRU из 2 файлов → подменю; Enter открывает с восстановлением
view; dirty → confirm-цепочка; пустой MRU; битый путь → msg; MRU bump;
усечение длинного/кириллического пути по клеткам.

**Риски.** Render/click/hotkey сейчас предполагают статические
массивы; путь должен жить, пока меню открыто (указатели в `BrdMru`).

## 6. Settings-диалог tty (M-L) — **сделано 23.11**

**Сделано:** `tty_settings.c/h` + `TTY_MODE_SETTINGS`: оверлей 40×7,
пункты Wrap/Invisibles/Line Numbers/Color/Ambiwidth; ↑/↓, Enter/
Space/клик — переключить, Esc/клик вне — закрыть; wrap/invis
применяются к обеим панелям, gutter → resize, color → full repaint
(`prev` сброшен), ambiwidth — только persisted (пометка «on restart»).
`tty_session_commit_settings` заменяет только блок `[tty]` (прочие
секции сохраняются, header `version=1` при необходимости). Вход —
Tools→Settings и Alt+Enter (legacy ESC CR и CSI-u). Тесты:
`SettingsDialogTogglesAndPersists`, `SettingsClickToggles`,
`SettingsMenuEntry`.

**Аудит.** Loader уже читает `color/invisibles/wrap/gutter/ambiwidth`,
но wrap/invis применяет одноразово — после среза 2 значения хранятся в
`settings_*` и применяются в install. `settings.ini` общий с GUI (mac
пишет `[settings]`), поэтому commit заменяет только блок `[tty]`.
Смена цвета меняет только SGR, но не клетки — diff не перерисует, нужен
полный кадр (`tty_screen_close(&a->prev)` → full path). Смена ambiwidth
на лету требует инвалидации всех deriv/wrap (ключи — content_version+
tab_size), поэтому persisted-значение пишется и применяется со
следующего старта (в диалоге — пометка). Gutter → `tty_app_on_resize`.
Новая мода `TTY_MODE_SETTINGS`, оверлей клетками, вход — Tools→Settings
и Alt+Enter.

**UI.** Новая мода `TTY_MODE_SETTINGS` + клеточный оверлей (по образцу
меню): Wrap, Invisibles, Gutter, Color (256/truecolor), Ambiwidth
(default/narrow), Split. Навигация стрелками/пробелом/Enter/Esc и
мышью; пункт Tools→Settings включается, Alt+Enter открывает.
Применение — сразу (wrap — обе панели; invisibles/gutter — глобально),
запись — по Enter/Esc.

**Persist.** `tty_session_commit_settings`: `brd_ini_w_*` + атомарная
запись (`tty_file_write_atomic`). `settings.ini` общий с GUI, поэтому
**сохранять чужие секции/ключи**: читать файл, заменить только блок
`[tty]`, писать целиком (либо core-хелпер `brd_ini_rewrite_section`).
Загрузчик дополняется сохранением прочитанных значений в app, чтобы
диалог показывал текущее; env `BR4_TTY_COLOR`/`BR4_TTY_AMBIWIDTH`
применяются поверх и помечаются в диалоге.

**Файлы.** Новый `tty_settings.c/h`, `tty_menu.c`, `tty_keys.c`,
`tty_app.c/h`, `tty_session.c/h`, `docs/keys.md`.

**Тесты.** Открытие/навигация/мышь; toggle применяется к обеим панелям;
commit пишет `[tty]` и не трогает чужую секцию; повторный load
применяет; env win; Esc без изменений не пишет.

**Риски.** Клоббер общего settings.ini; порядок load/apply; env vs
persist (что показывать как «текущее»).

## 7. Live-подсветка find (M) — **сделано 23.11**

**Сделано:** `tty_find_live_tick` (дебаунс 80 мс по `now_us`,
FNV-сигнатура query+flags+content_version): `brd_sesc_sanitize_external`
→ новый `brd_find_collect_capped` (кэп 20000, total считается, core-тест
`CollectCapped`); кэш в app, текущее — первое совпадение ≥ каретки
(при wrap — с начала); порог документа 8 МБ и гейт `BRD_FIND_PREF_LIVE`;
рендер в `fill_row` до diagnostics: все — UNDERLINE, текущее
BOLD+UNDERLINE. Тик вызывается и после flush ESC (иначе кадр рисовал
старые highlights). Тесты: `LiveFindHighlights`, `LiveFindCurrentMatch`,
`LiveFindFollowsFlags`, `LiveFindPrefDisabled`.

**Поведение.** Пока открыт FIND/REPLACE и запрос непуст — подсвечивать
совпадения в видимых строках; текущее (куда прыгнет Enter) — отдельным
стилем. При закрытии/Esc — чистить.

**Сбор.** Запрос санитизируется `brd_sesc_sanitize_external`; совпадения
— `brd_find_collect` с кэпом подсветки 20k (как mac `highlightCap`)
или новый `brd_find_collect_capped` в core. Кэш (query, flags,
`content_version`), дебаунс ~80 мс по `ops.now_us`, сброс на правку
документа. Порог: документ > ~8 МБ — live-подсветка выключается,
остаётся execute-поиск (+ сообщение в статусе).

**Рендер.** Отсортированные matches + бинарный поиск по строке в
`fill_row`; флаги: все совпадения UNDERLINE, текущее BOLD+UNDERLINE
(явные цвета не использовать — инвариант контраста); ставить до
diagnostics/bracket, чтобы ошибки перекрывали.

**Файлы.** `tty_prompt.c`, `tty_render.c`, `tty_app.h`, `tty_scan.c`
(дебаунс), при capped-collect — `brd_search.c/h`.

**Тесты.** Ввод запроса → совпадения на видимых строках; текущее
отличается; Esc/закрытие чистит; дебаунс по виртуальным часам;
кэп 20k; большой документ → live off; case/whole-word меняют набор.

**Риски.** Стоимость collect на каждый ввод (дебаунс+порог);
byte→cell проекция совпадений; пересечение с selection/diag.

## Приёмка

- Каждый срез: build + `ctest -R tty` + полный ctest перед коммитом.
- Мышь/F-клавиши вживую — за автором (CUA-ограничения T4:
  Terminal.app не доставляет F-клавиши в автоматизации); pty-харнесс
  `/tmp/br4_pty.py` — по желанию.
- Реестр §3.1 после закрытия всех срезов: снять пометки «не в T4/не
  сделано» и отметить T5.5.
