# Подсветка всех совпадений поиска в Win32: план (2026-12-25, v2)

Цель — паритет с mac и TTY: при открытом поиске подсвечивать все совпадения,
текущее отличать заливкой и контуром. Ядро уже умеет нужное
(`brd_find_collect_capped` с капом и полным `total`), этап затрагивает только
Win32. Подсветка вхождений текущего выделения без поиска (пункт backlog) —
другая задача, сюда не входит.

Аудит плана: `docs/notes/audit_plan_win_find_highlight_2026-12-25.md`
(после проверки по коду).

## Статус

План v2 после грилла. Реализация не начата.

## Что есть сейчас

| Таргет | Все совпадения | Текущее | Где |
|---|---|---|---|
| TTY | да, `find_hl` (кап 20000) | индекс `find_hl_current` | `tty_prompt.c`, `tty_render.c` |
| mac | да, `FindController.matches` (кап 20000) | отдельный `current` | `FindController.swift`, `EditView.findHighlights`, `RowPainter` |
| Win32 | нет | selection (хит выделяется) | `win_find.c`, `win_edit_edit.c`, рендерер |

Ядро: `brd_find_collect_capped(doc, q, cap, &matches, &count, &total)` —
документный порядок, `total` не зависит от капа; им уже пользуются TTY и mac.
`brd_edit_find_hit` возвращает свежий хит или NULL; `win_edit_find_collect`
(без капа) остаётся для Replace All.

## Решения (грилл 25.12)

1. **Объём.** Только Win32; роли `find` / `find_current` / `selection`
   фиксируются в документации как целевая модель. mac (контур) и TTY (стиль
   текущего) — отдельный срез позже.
2. **Форма текущего.** Остальные — заливка без контура. Текущий — заливка +
   замкнутый контур 1 DIP; контур рисуется **поверх selection**. Многострочный
   матч режется на визуальные фрагменты, каждый обводится отдельно. Стаба для
   совпавшего `\n` нет — первая строка заполняется до конца, как на mac.
   Нулевая ширина не поддерживается, RTL вне области.
3. **Палитра.** Правило: семья совпадений отделяется от `sel` каждой темы,
   selection не меняем. Светлая — холодная: `find` `#DCEBFF`, `find_current`
   `#A8C8FF`, `find_edge` `#1F4E79`; `find_other_edge` прозрачен. Тёмная —
   янтарная: `#4A421F`, `#6B4A00`, `#FFB84D`; `find_other_edge` прозрачен.
   HC — только системные цвета, без смешивания: `find` alpha 0 (заливки нет),
   `find_other_edge` `COLOR_WINDOWTEXT`, `find_current` — непрозрачная смесь
   `COLOR_HIGHLIGHT` с фоном (сильнее, чем у selection), `find_edge`
   `COLOR_HIGHLIGHTTEXT`. Отличие от обзора: полная заливка `COLOR_HIGHLIGHT`
   с текстом `COLOR_HIGHLIGHTTEXT` потребовала бы перекраски глифов внутри
   диапазона (в рендерере цвет глифа задаётся токеном/темой) — вне этапа;
   непрозрачная смесь сохраняет читаемость `WINDOWTEXT` и отличается от
   selection контуром и насыщенностью.
4. **Ритм.** После правки текущий контур снимается сразу (core инвалидирует
   хит по версии), остальные совпадения возвращаются авто-пересбором через
   200 мс. Если последний поиск шёл с Find in Selection, байтовый диапазон
   после правки недействителен: оверлей очищается, диапазон из снимка
   сбрасывается, авто-пересбора нет — следующий поиск идёт уже без диапазона
   (как `sel_range_clear`). Порог 8 МиБ по `brd_doc_text_bytes`
   (`TTY_FIND_LIVE_MAX`): выше порога авто-пересбора нет, явный поиск собирает
   список один раз. Очистка: пустой запрос, закрытие панели, смена документа,
   смена панели (старая), уничтожение. Фокус на подсветку не влияет. Панель
   виджета — единственная с подсветкой; preview не участвует; In Selection
   учитывается снимком запроса.
5. **Семантика.** Текущий матч берётся из `find_hit` (шов
   `win_edit_find_current`), а не выводится из `rank`: контур и цель Replace —
   один диапазон. При `rank > cap` текущий всё равно рисуется (как на mac).
   Find next после клика ищет от каретки (существующее поведение).
6. **Контраст.** Гейт: обычный текст ≥ 4.5:1 на обеих заливках; комментарий
   (`syntax[0]`) ≥ 3:1 на заливке остальных; контур ≥ 3:1 к фону. `dim` на
   текущей заливке и остальные синтаксические токены — только в лог
   (`UTEST_PRINTF` минимального отношения). Светлый `#DCEBFF` близок к цвету
   скобок `#CCE0FA` — глазная проверка на живом тексте, при плохом чтении
   сдвиг семьи в teal.
7. **High contrast.** Остальные — сплошной 1 DIP контур `COLOR_WINDOWTEXT`
   без заливки; текущий — смесь highlight/фон + вставной 2 DIP контур
   `COLOR_HIGHLIGHTTEXT`; пунктир не используем. Совпадение внутри selection:
   контур остальных остаётся `WINDOWTEXT` (наша HC-selection — смесь, не полный
   `HIGHLIGHT`), текущий контур виден поверх selection.

## Архитектура

### Рендерер (`win_edit_renderer.h`, `win_edit_renderer_d2d.c`)

- Новый вид `BRD_FILL_FIND_MATCH` (остальные), `BRD_FILL_FIND_CURRENT`,
  `BRD_FILL_FIND_OTHER_EDGE`, `BRD_FILL_FIND_CURRENT_EDGE`.
- Vtable-сеттер:
  `void (*set_find_matches)(EditRenderer*, BrdFindMatch *matches, int32_t count, const BrdFindMatch *current)`.
  Владение переходит рендереру: старый массив освобождается, новый хранится до
  очистки/`destroy`; `current` копируется (указатель может указывать в
  массив). `NULL`/0 очищает. Сеттер инвалидирует окно.
- `EditRenderer`: `BrdFindMatch *find_matches; int32_t find_count;
  BrdFindMatch find_current; bool find_current_valid;`.
- `compute_fills`: обход списка (кап 20000, порядок документный), пропуск
  матча, равного `current`; разбиение по логическим строкам
  (`s = row == m->row ? m->col : 0`,
  `e = row == m->end_row ? m->end_col : c->line_len`); не-wrap — визуальная
  строка = логическая; wrap — `brd_wrap_line_first_row`/`brd_wrap_line_rows`,
  клип по `wr.start_byte`/`wr.end_byte`, координаты через `row_col_x`.
  Текущий рисуется отдельно тем же разбиением, даже если его нет в списке
  (ранг за капом). Кап фрагментов — 1024 (≤ 2048 fill-записей), остаток —
  штатный `dropped`: 256 срезал бы обычный поиск одной буквы на плотном
  экране, 1024 покрывает экран и ограничивает кадр. Find-заливки добавляются
  в конец `compute_fills`, чтобы при коротком диагностическом буфере
  отбрасывались первыми (фон), а selection/каретка — последними.
- Порядок отрисовки: `FIND_MATCH` → `FIND_CURRENT` → `SEL` → `XHAIR` →
  `BRACKET`/`BRACKET_ERR` → `FIND_OTHER_EDGE` → `FIND_CURRENT_EDGE` → глифы →
  каретка → scan. Контур рисуется через новый
  `brd_d2d_target_stroke_rect(rt, x, y, w, h, width, brush)` (обёртка
  `DrawRectangle`, guard `!rt || !brush || w <= 0 || h <= 0`); прямоугольник
  контура вставляется на 0.5 DIP (light/dark) или 2 DIP (system/HC), толщина
  1 DIP; 1 DIP = 1 px (рендер в физических пикселях).
- `frame_fills_need` учитывает 2048 записей совпадений; `record_frame_fills`
  видит их через тот же `compute_fills` (тесты).
- Тема: `BrdTheme` получает `find`, `find_current`, `find_edge`,
  `find_other_edge` и `float find_edge_inset`; `k_light`/`k_dark`/
  `init_system_colors` заполняют их; `set_theme` создаёт четыре кисти.
  В `win_theme_system_stamp` добавляется `COLOR_HIGHLIGHTTEXT` (контур
  текущего), иначе смена HC-схемы с прежними `WINDOW/WINDOWTEXT/HIGHLIGHT`
  не перерисует контур.

### Швы панели (`win_edit.h`, `win_edit_edit.c`, `win_edit_ctl.c`)

- `win_edit_find_collect_capped(HWND, pattern, len, flags,
  const BrdFindRange *range, int32_t cap, BrdFindMatch **out, int32_t *out_count,
  int32_t *out_total)` — явный диапазон (NULL = весь документ), обёртка
  `brd_find_collect_capped`. Нужен, чтобы оверлей соответствовал **последнему
  поиску**, даже если тумблеры/In Selection уже поменялись.
- `bool win_edit_find_current(HWND, BrdFindMatch *out)` — копия
  `brd_edit_find_hit` (NULL, если хит устарел после правки).
- `void win_edit_set_find_matches(HWND, BrdFindMatch *matches, int32_t count,
  const BrdFindMatch *current)` — передаёт владение рендереру; при отсутствии
  рендерера освобождает массив; `win_edit_set_doc` всегда очищает оверлей.
- `size_t win_edit_doc_text_bytes(HWND)` — для порога 8 МиБ (0 без документа).
- `win_edit_set_find_matches` инвалидирует панель.

### Виджет (`win_find.c`)

- `FIND_COUNT_TIMER` → `FIND_HL_TIMER` (200 мс), `count_now` → `highlight_now`,
  `schedule_count` → `schedule_highlight(bool allow_large)`; в headless
  таймер выполняется сразу (как сейчас).
- Снимок последнего поиска: `char searched_pat[FIND_TEXT_MAX*4]`,
  `uint32_t searched_len`, `searched_flags`, `BrdFindRange searched_range`,
  `F.pane` на момент поиска. Обновляется в `do_search`, `live_search_now`,
  `do_replace_one`, `do_replace_all` (вместе с `remember_find`).
- `highlight_now(allow_large)`:
  1. очистить оверлей (`win_edit_set_find_matches(pane, NULL, 0, NULL)`);
  2. пустой снимок → выход; если `!allow_large` и
     `win_edit_doc_text_bytes(pane) > 8 МиБ` → выход;
  3. `win_edit_find_collect_capped(..., &searched_range, 20000, &all,
     &count, &total)`; ошибка/OOM → оверлей остаётся пустым;
  4. `win_edit_find_current`; если свежий хит — передать его как `current` и
     обновить счётчик `set_counter_match(rank, total)`; иначе `current = NULL`
     и счётчик не трогать;
  5. `win_edit_set_find_matches(pane, all, count, current)` (владение
     передаётся; `count == 0` → free + NULL).
  `F.hl_count` хранится для debug-шва.
- Вызовы `schedule_highlight`: после любого поиска (`do_search` —
  `allow_large = true`, `live_search_now` — false), в `win_find_on_doc_changed`
  (очистить сразу + `schedule_highlight(false)`), на открытии при Live
  (`live_search_now` сам), после replace (пересбор — следующий поиск; оверлей
  очищается в начале replace).
- Очистка: `win_find_close`, `win_find_destroy`, пустой шаблон, смена
  документа, смена панели (старая), начало replace. `win_find_set_pane`: старая
  панель очищается, новая — без оверлея до следующего поиска (счётчик из её
  состояния, как сейчас); это ограничение фиксируется.
- Debug-швы для тестов: `win_find_debug_highlight_count()`,
  `win_find_debug_set_highlight_cap(int32_t)`,
  `win_find_debug_set_highlight_max_bytes(size_t)`.
- Счётчик: `counter_from_pane`/`win_edit_find_total` остаются; `highlight_now`
  использует `total` из сбора только при свежем хите.

## Этапы и тесты

**S1. Рендерер и тема.** Виды заливок, сеттер, хранение/владение, разбиение
non-wrap/wrap/многострочных, текущий вне капа, кап фрагментов, контур через
`stroke_rect`, порядок проходов, кисти, тема light/dark/system.
`test_render_win32`: `FindMatchesPaint` (видимые/вне экрана, текущий,
отсутствие двойной заливки), `FindMatchesMultiLine`, `FindMatchesWrap`,
`FindMatchesCap` (фрагменты и `dropped`), `FindMatchesHC` (только контур у
остальных, заливка+контур у текущего), `FindMatchesClear`, `ThemeFindContrast`
(4.5/3/3 + печать минимума токенов), `NullOutParams` дополняется
`stroke_rect(NULL, ...)`.

**S2. Швы панели.** `win_edit_find_collect_capped` (явный диапазон, cap/total),
`win_edit_find_current`, `win_edit_set_find_matches` (владение, NULL,
очистка в `set_doc`), `win_edit_doc_text_bytes`.
`test_edit_win32`/`test_find_win32`: capped count/total и диапазон; оверлей
исчезает после подмены документа; `out == NULL`/NULL-массив.

**S3. Виджет.** Снимок поиска, `highlight_now`/`schedule_highlight`, ритм,
очистки, смена панели, replace, debug-швы.
`test_find_win32`: счётчик оверлея после поиска; правка снимает текущий и
пересобирает остальные; закрытие/пустой шаблон очищают; смена панели чистит
старую; In Selection ограничивает (Live on — сразу, Live off — после Enter);
кап через debug-кап; порог 8 МиБ через debug-max-bytes; замена очищает
оверлей и следующий поиск его восстанавливает.

**S4. Документы и гейт.** `ARCHITECTURE.md` (fills и раздел поиска),
`REQUIREMENTS.md` T11 (паритет), `PLAN.md` (backlog-пункт про выделение
остаётся отдельным), memo. `gate.bat`, DebugAsan — по указанию.

## Приёмка (чек-лист из обзора)

1. Поиск → клик в сторону: текущий и selection безошибочно различаются.
2. Ctrl+A: текущий всё ещё узнаваем (контур поверх selection).
3. Replace после переноса каретки меняет ровно обведённый матч.
4. Light, dark, Windows high contrast; второй экран — подсветка не гаснет.
5. Соседние матчи, wrap, многострочный, emoji/combining.
6. Второе окно: подсветка первого не меняется (Win32 — один процесс, проверка
   макросом «фокус не влияет»).

## Не входит

Подсветка вхождений текущего выделения без поиска (backlog), перекраска глифов
внутри HC-матча, изменения core-поиска, mac/TTY, авто-прокрутка к первому
совпадению, настройки цвета в Settings, стаб для `\n`, RTL.

## Риски

- **Стоимость кадра.** Список до 20000 обходится на кадр (как mac); фрагменты
  капятся 256. Полный проход сбора — на дебаунсе, не на клавишу (заменяет
  текущий проход счётчика); выше 8 МиБ авто-пересбора нет.
- **Владение массивом.** Один владелец — рендерер; шов документирован и
  покрыт тестами на подмену/очистку; ASan-прогон ловит утечки.
- **Wrap.** Разбиение повторяет stream-selection (`brd_wrap_line_first_row`/
  `line_rows`), тест на матч через границу визуальной строки.
- **Снимок поиска.** Оверлей всегда соответствует последнему поиску
  (pattern/flags/range), а не текущим контролам; это защищает от расхождения
  с `find_hit` и Replace.
- **HC-отклонение.** Смесь highlight/фон вместо полной заливки с
  перекраской текста: полная заливка требует менять цвет глифов под
  диапазоном, чего рендерер не умеет; смесь сохраняет читаемость и отличается
  контуром. Если приёмка покажет слабое отличие от selection — вернуться к
  перекраске глифов отдельным этапом.
- **Светлый оттенок и скобки.** `#DCEBFF` близок к `#CCE0FA`; глазная
  проверка, при необходимости teal.
