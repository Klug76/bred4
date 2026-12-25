# Подсветка всех совпадений поиска в Win32: план (2026-12-25, v3)

Цель — паритет с mac и TTY: при открытом поиске подсвечивать все совпадения,
текущее отличать заливкой и контуром. Ядро уже умеет нужное
(`brd_edit_find_collect` с капом, total и кэшем счётчика). Этап затрагивает
только Win32. Подсветка вхождений текущего выделения без поиска (backlog) —
другая задача.

Аудит плана — `docs/notes/audit_plan_win_find_highlight_2026-12-25.md`
(2 P1, 11 P2, 3 P3); v3 учитывает все пункты.

## Статус

План v3 после аудита. Реализовано 25.12 (S1–S4): темы/рендерер, швы панели,
виджет и тесты; отклонений от решений нет. Приёмка — `test.bat fast`,
`gate.bat`; ручной HC-вид — за автором.

## Что есть сейчас

| Таргет | Все совпадения | Текущее | Где |
|---|---|---|---|
| TTY | да, `find_hl` (кап 20000) | индекс `find_hl_current` | `tty_prompt.c`, `tty_render.c` |
| mac | да, `FindController.matches` (кап 20000) | отдельный `current` | `FindController.swift`, `EditView.findHighlights`, `RowPainter` |
| Win32 | нет | selection (хит выделяется) | `win_find.c`, `win_edit_edit.c`, рендерер |

Ядро: `brd_edit_find_collect(re, q, cap, &matches, &count, &total)` — документный
порядок, `total` не зависит от капа, попутно сеет кэш счётчика;
`brd_edit_find_total` при свежем хите ставит `find_total_valid` (O(1) после
коллекта); `brd_edit_find_hit` возвращает свежий хит или NULL.
`win_edit_find_collect` (без капа) остаётся для Replace All.

## Решения (грилл 25.12)

1. **Объём.** Только Win32; роли `find` / `find_current` / `selection` — целевая
   модель в документации; mac/TTY — отдельный срез позже.
2. **Форма текущего.** Остальные — заливка без контура. Текущий — заливка +
   замкнутый контур 1 DIP **поверх selection**; каждый видимый фрагмент
   обводится отдельно (в отличие от mac, который обводит только первый
   видимый). Стаба для `\n` нет: первая строка заполняется до конца. Нулевая
   ширина не поддерживается, RTL вне области.
3. **Палитра.** Семья совпадений отделяется от `sel` каждой темы; selection не
   меняем. Светлая — teal (сдвиг из голубой после замера: `#DCEBFF` давал
   1.11:1 к `bracket #CCE0FA`): `find` `#D6F5F0`, `find_current` `#9FE3D0`,
   `find_edge` `#0F5A4C`; `find_other_edge` прозрачен. Тёмная — янтарная:
   `#4A421F`, `#6B4A00`, `#FFB84D`; `find_other_edge` прозрачен.
4. **Ритм.** После правки текущий контур снимается сразу (core инвалидирует
   хит по версии), остальные совпадения возвращаются авто-пересбором через
   200 мс; если последний поиск шёл с Find in Selection, байтовый диапазон
   после правки недействителен — оверлей очищается, снимок сбрасывается,
   авто-пересбора нет. Порог 8 МиБ по `brd_doc_text_bytes`: выше — авто-
   пересбора нет, явный поиск собирает один раз. Очистка: пустой запрос,
   закрытие панели, смена документа, смена панели (старая), уничтожение,
   расхождение текста в поле с последним поиском (Live off). Фокус на
   подсветку не влияет. Панель виджета — единственная с подсветкой; preview не
   участвует; In Selection — снимком запроса.
5. **Семантика.** Текущий матч — из `find_hit` (шов `win_edit_find_current`):
   контур и цель Replace — один диапазон. При `rank > cap` текущий всё равно
   рисуется. Find next после клика ищет от каретки (как сейчас).
6. **Контраст.** Жёстко: обычный текст ≥ 4.5:1 на обеих заливках; комментарий
   (`syntax[0]`) ≥ 3:1 на заливке остальных; контур ≥ 3:1 **к заливке** (он
   рисуется внутри неё), к фону — в лог. В лог также: dim на текущей,
   остальные токены, заливка/страница, заливка/selection, заливка/bracket.
   Замеры v2: светлый `#DCEBFF` к bracket 1.11:1, к selection 1.03:1; тёмный
   комментарий на текущей 2.42:1, dim 2.04:1 — поэтому светлая семья в teal,
   а эти пары остаются в логе.
7. **High contrast.** Остальные — сплошной 1 DIP контур `COLOR_WINDOWTEXT` без
   заливки. Текущий — заливка той же непрозрачной смесью highlight/фон, что у
   selection (не «сильнее»: 75% дают 2.63:1 для `WINDOWTEXT` на HC Black),
   отличие — вставной 2 DIP контур `COLOR_HIGHLIGHTTEXT`. Наша HC-палитра не
   смешивает light/dark-цвета; смесь — уже существующий системный приём
   selection. Пунктир не используем. HC-вид — ручная приёмка (hermetic запрещает
   `SystemParametersInfo` в тестах).

## Архитектура

### Рендерер (`win_edit_renderer.h`, `win_edit_renderer_d2d.c`)

- Новые виды: `BRD_FILL_FIND_MATCH`, `BRD_FILL_FIND_CURRENT`,
  `BRD_FILL_FIND_OTHER_EDGE`, `BRD_FILL_FIND_CURRENT_EDGE`.
- Vtable-сеттер
  `set_find_matches(r, BrdFindMatch *matches, int32_t count, const BrdFindMatch *current)`:
  владение массивом переходит рендереру (старый free, новый store; защита от
  `matches == r->find_matches`), `current` копируется, `NULL`/0 очищает,
  `InvalidateRect`.
- Поля: `find_matches`, `find_count`, `find_current`, `find_current_valid`,
  `find_fragments_dropped`, `find_dropped_warned`.
- `compute_fills` собирает сегменты только по **видимым** визуальным строкам,
  как selection:
  1) границы видимого: `first_v`, `last_v` (кламп как сейчас), `first_line`/
     `last_line` через `brd_wrap_visual_to_row` или равны first/last без wrap;
  2) проход по списку (≤20000) и по `current` (он может быть вне списка):
     матч берётся, если `row <= last_line && end_row >= first_line`; матч,
     равный `current`, пропускается в общем проходе; для каждой логической
     строки в `[max(row,first_line), min(end_row,last_line)]` считается
     `s = row == m->row ? m->col : 0`,
     `e = row == m->end_row ? m->end_col : c->line_len` — сегменты складываются
     в массив, упорядоченный по строке (список документный, строки растут);
  3) проход по видимым `v`: `wr = brd_wrap_visual_to_row(v)`, для всех сегментов
     `wr.line` — клип `max(s, wr.start_byte)…min(e, wr.end_byte)` (без wrap
     `wr` = строка, клип не нужен), координаты `row_col_x`/`origin_x`, y по `v`.
  Текущий даёт пару (fill, edge), остальные — fill (и edge только если
  `find_other_edge.a > 0`, т.е. HC). Фрагменты капятся 2048; лишние считаются в
  `find_fragments_dropped`, один WARN на рендерер; буфер
  `frame_fills_need += 2*2048 + 2`. Find-заливки добавляются в конец
  `compute_fills`, чтобы короткий диагностический буфер отбрасывал их первыми;
  прозрачные роли не рисуются.
- Порядок: `FIND_MATCH` → `FIND_CURRENT` → `SEL` → `XHAIR` →
  `BRACKET`/`BRACKET_ERR` → `FIND_OTHER_EDGE` → `FIND_CURRENT_EDGE` → глифы →
  каретка → scan. Контур — новый
  `brd_d2d_target_stroke_rect(rt, x, y, w, h, width, brush)` (обёртка
  `DrawRectangle`, guard); rect вставляется на `theme.find_edge_inset`
  (0.5 DIP light/dark, 2 DIP system), толщина 1 DIP, 1 DIP = 1 px.
- PNG: `d2d_paint_rows(r, v, window_target=false)` не собирает find-заливки
  (кисти PNG-таргета их не имеют). `record_frame_fills` — собирает (тесты).
- Тема: `BrdTheme` получает `find`, `find_current`, `find_edge`,
  `find_other_edge`, `float find_edge_inset`; `win_theme_init` начинается с
  `memset`; `k_light`/`k_dark`/`init_system_colors` заполняют все поля;
  `set_theme` создаёт кисти (прозрачные можно не создавать и пропускать);
  `win_theme_system_stamp` добавляет `COLOR_HIGHLIGHTTEXT`; inset клампится в
  рендерере.

### Швы панели (`win_edit.h`, `win_edit_edit.c`, `win_edit_ctl.c`)

- `win_edit_find_collect_capped(HWND, pattern, len, flags,
  const BrdFindRange *range, int32_t cap, BrdFindMatch **out, int32_t *out_count,
  int32_t *out_total)` — `find_pattern`/sanitize как у существующих обёрток,
  `q.range = range ? *range : (BrdFindRange){0}` (NULL = весь документ,
  документировано), вызов `brd_edit_find_collect` (сеет кэш).
- `bool win_edit_find_current(HWND, BrdFindMatch *out)` — копия
  `brd_edit_find_hit` (NULL при stale).
- `void win_edit_set_find_matches(HWND, BrdFindMatch *matches, int32_t count,
  const BrdFindMatch *current)` — владение рендереру; без рендерера free;
  зеркало `count/current/has_current` в `EditState` для debug-шва;
  `win_edit_set_doc` очищает оверлей и зеркало.
- `uint32_t win_edit_doc_id(HWND)`, `size_t win_edit_doc_text_bytes(HWND)`.
- `win_edit_debug_find_overlay(HWND, int32_t *count, BrdFindMatch *current,
  bool *has_current)` — из зеркала `EditState` (тесты non-diagnostics).

### Виджет (`win_find.c`)

- `FIND_COUNT_TIMER` → `FIND_HL_TIMER` (200 мс) — только пачка правок; поиск и
  live вызывают `highlight_now` синхронно (без двойного дебаунса).
- Снимок последнего поиска:
  `{bool valid; HWND pane; uint32_t doc_id; char pat[FIND_TEXT_MAX*4];
  uint32_t len, flags; BrdFindRange range;}`. Заполняется в `do_search`,
  `live_search_now`, `do_replace_one/all` (байты — те же, что ушли в поиск;
  `find_pattern` применяется в шве сбора повторно). Сбрасывается в
  `win_find_close`, при смене панели, на `set_doc`/смене doc_id, при
  расхождении текста (Live off) и при правке с активным In Selection.
- `highlight_now(bool allow_large)`:
  1) `if (!F.open || !F.pane) { очистить оверлей; return; }` (F3 при закрытой
     панели ничего не рисует);
  2) снимок невалиден или `pane`/`doc_id` не совпали → очистить оверлей;
  3) `!allow_large` и `win_edit_doc_text_bytes > 8 МиБ` → очистить;
  4) `win_edit_find_collect_capped(..., snapshot, 20000, &all, &count, &total)`;
     отказ/OOM → очистить;
  5) текущий: `win_edit_find_current`; при свежем — `win_edit_find_total`
     (O(1), ставит `find_total`) и `win_edit_find_state` → `set_counter_match
     (rank,total)`; при stale — `set_counter_total(total)` («No results» /
     «M matches»), rank не показывать;
  6) `win_edit_set_find_matches(pane, all, count, cur)`; `F.hl_count = count`.
- Вызовы: `do_search` → снимок + `highlight_now(true)`; `live_search_now` →
  снимок + `highlight_now(false)`; `win_find_on_doc_changed` → очистить, при
  активном In Selection сбросить снимок, иначе `schedule_highlight(false)`
  (200 мс); replace: очистить в начале, после `F.replacing--` — снимок +
  `highlight_now(true)`.
- `CBN_EDITCHANGE`: если текст ≠ снимок — очистить оверлей и снимок (как уже
  чистится хит/счётчик); при Live — `schedule_live_search`.
- Один helper `set_pane(pane)` (очистка старой панели + сброс снимка при смене)
  для `win_find_set_pane`, `win_find_open`, `win_find_repeat`.
- `win_find_close`: cancel таймеров, очистить оверлей, сбросить снимок,
  `sel_range_clear` (как сейчас).
- Debug-швы: `win_find_debug_highlight_count()`,
  `win_find_debug_set_highlight_cap(int32_t)`,
  `win_find_debug_set_highlight_max_bytes(size_t)`.
- Счётчик: добавить `set_counter_total(total)`; `counter_from_pane` остаётся
  для open/pane switch.

## Этапы и тесты

**S1. Рендерер и тема.** Виды, сеттер, сегменты по видимым строкам, текущий вне
списка, кап/счётчик, контур через `stroke_rect`, порядок, PNG-skip, тема
(`memset`, stamp, inset, роли), кисти.
`test_render_win32`: `FindMatchesPaint` (видимые/вне экрана/текущий, без
двойной заливки), `FindMatchesMultiLine`, `FindMatchesWrap`, `FindMatchesStart
BeforeViewport`, `FindMatchesDenseScroll` (кап после отсечения оффскрина,
`dropped`), `FindMatchesShortBuffer` (selection/каретка выживают),
`FindMatchesPNG` (без find-заливок), `FindMatchesHC` (только контур у
остальных), `FindMatchesClear`, `ThemeFindContrast` (4.5/3/3 к заливке + лог
пар), `ThemeSystemRoles` (alpha/inset, без живой схемы), `NullOutParams`
дополняется `stroke_rect(NULL, ...)`.

**S2. Швы панели.** `win_edit_find_collect_capped` (sanitize, явный диапазон,
cap/total, сеет кэш), `win_edit_find_current`, `win_edit_set_find_matches`
(владение, self-assignment, зеркало, очистка в `set_doc`), `doc_id`,
`doc_text_bytes`, debug-оверлей.
`test_edit_win32`: capped count/total/range/NULL; `find_current` до/после
правки; set-twice/clear/destroy (+ `_CRTDBG_LEAK_CHECK_DF` или pointer-
identity); оверлей исчезает после `set_doc`; `doc_id` меняется.

**S3. Виджет.** Снимок, `highlight_now`/`schedule_highlight`, F.open-гейт,
Live-off очистка, pane helper, replace, debug-швы, счётчик total.
`test_find_win32`: count после поиска/правки/закрытия/пустого/смены
панели/replace; F3 при закрытой панели — оверлея нет; Live-off набор чистит;
`set_doc` сбрасывает; In Selection Live on/off; кап через debug; 8 МиБ через
debug; total-only счётчик после правки.

**S4. Документы и гейт.** `ARCHITECTURE.md` (fills, поиск), `REQUIREMENTS.md`
T11 (паритет), `PLAN.md` (переформулировать backlog-пункт: enum
`BRD_FILL_FIND_MATCH` теперь занят поисковой подсветкой; selection-фича —
отдельный слой), memo (сначала `archive/memo-log-windows-<дата>.md` — лог
63.9 КБ > 40 КБ). `gate.bat`; DebugAsan — по указанию.

## Приёмка

1. Поиск → клик в сторону: текущий и selection безошибочно различаются.
2. Ctrl+A: текущий узнаваем (контур поверх selection).
3. Replace после переноса каретки меняет ровно обведённый матч; Replace All и
   undo/redo не ломают оверлей (он пересобирается).
4. Смена панели в split: старая очищена, новая — после поиска.
5. F3 при закрытой панели не оставляет подсветки.
6. Документ > 8 МиБ: авто-пересбора нет, явный поиск собирает один раз.
7. Light, dark, HC; второй экран — подсветка не гаснет.
8. Соседние матчи, wrap, многострочный, emoji/combining; прокрученный плотный
   список (видимые матчи подсвечены, кап репортится).

## Не входит

Selection-подсветка без поиска, перекраска глифов в HC-матче, изменения
core-поиска, mac/TTY, авто-прокрутка, настройки цвета, стаб `\n`, RTL.

## Риски

- **Кадр.** Список до 20000 обходится на кадр (как mac); сегменты только по
  видимым строкам; кап 2048 с отчётом. Плотный поиск одной буквы может
  подсветить не всё — счётчик показывает total, WARN пишется один раз.
- **Владение.** Один владелец — рендерер; self-assignment guard; тесты
  set-twice/clear/destroy; DebugAsan вне гейта.
- **Wrap.** Перебор от видимых визуальных строк, как selection; тест матча
  через границу.
- **Снимок.** Оверлей всегда соответствует последнему поиску; pane/doc_id
  проверяются, Live-off расхождение чистит; In Selection после правки
  сбрасывается.
- **HC.** Отличие текущего — только контуром (смесь та же, что selection);
  полная заливка с перекраской текста — отдельный этап, если приёмка покажет
  слабое отличие.
- **Светлый teal.** Отделён от bracket/selection по hue; глазная проверка на
  живом тексте.
