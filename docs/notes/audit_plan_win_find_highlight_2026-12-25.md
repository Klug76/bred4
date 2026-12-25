# Аудит плана подсветки поиска в Win32 (2026-12-25)

Аудит `docs/notes/plan_win_find_highlight_2026-12-25.md` (v2) по коду.
Итог: **revise-first** — 2 P1, 11 P2, 3 P3; ниже находки и как они учтены в v3.

## P1

| # | Находка | Исправление в v3 |
|---|---|---|
| 1 | F3 при закрытой панели: `win_find_repeat` зовёт `do_search` без открытия виджета (`win_find.c:1537,1545`), план планирует подсветку после любого поиска, `highlight_now` проверяет только пустой снимок → подсветка появится, а закрытие её не очистит | `highlight_now` требует `F.open`; `win_find_close` очищает оверлей и снимок; тест F3-closed |
| 2 | Кап фрагментов: 1024 не покрывает плотный экран (240×67 клеток ≈ 16k), оффскрин-матчи не отсекаются до капа, переполнение не репортится, в тексте остался «256» | Сегменты только по видимым визуальным строкам; кап 2048 фрагментов с отдельным счётчиком `find_fragments_dropped` и однократным WARN; буфер +2×2048+2; find-заливки в конец `compute_fills` |

## P2

| # | Находка | Исправление в v3 |
|---|---|---|
| 3 | `brd_find_collect_capped` не сеет кэш счётчика; `win_edit_find_state` останется без `total` | Шов через `brd_edit_find_collect` (сеет кэш + total), затем `win_edit_find_total` (O(1)) при свежем хите |
| 4 | Счётчик замирает после правки: хит stale, а total не обновляется | Всегда применять собранный total; при stale — новый формат «M matches»/«No results», rank только при свежем хите |
| 5 | Live-off: текст в поле разошёлся с поиском, оверлей остаётся | `CBN_EDITCHANGE` при расхождении очищает оверлей и снимок (как уже чистит хит/счётчик) |
| 6 | Снимок не инвалидируется на смене документа/панели; `F.pane` в снимке не используется | Снимок `{valid, pane, doc_id, pat, len, flags, range}`; `highlight_now` требует совпадения pane+doc_id; `set_doc` чистит оверлей; смена панели чистит и сбрасывает снимок |
| 7 | `win_theme_init(SYSTEM)` не обнуляет структуру; новое `find_edge_inset` — стековый мусор | `memset` в начале `win_theme_init`; кламп inset в рендерере |
| 8 | PNG-путь: `compute_fills` выдаст find-заливки, а кисти PNG-таргета их не имеют (кисти привязаны к таргету) | При `window_target == false` find-заливки не собираются (PNG — документ без подсветки) |
| 9 | Wrap: `brd_wrap_line_rows` до измерения даёт 1, перебор от логических строк разъезжается | Как selection: перебор видимых визуальных строк (`v → wr → сегменты wr.line`), клип по `start_byte/end_byte` |
| 10 | Replace оставляет пустой оверлей вопреки решению 4 | Replace чистит в начале; после `F.replacing--` пересбор (One и All), как mac |
| 11 | HC: «сильнее selection» смесью несовместимо с читаемостью (50% — 5.43:1 на HC Black, 75% — 2.63:1), и «без смешивания» противоречит смеси | Текущая заливка — та же смесь, что у selection; отличие только контуром `HIGHLIGHTTEXT`; текст и контур гейтятся отдельно; HC-вид — ручная приёмка |
| 12 | Три пути назначения панели (`set_pane`, `open`, `repeat`) не чистят старую | Один helper очистки старой панели |
| 13 | Двойной дебаунс LIVE (150 + 200 мс), старый оверлей висит | `highlight_now` вызывается прямо из `live_search_now`/`do_search`; таймер 200 мс — только для пачки правок |

## P3

| # | Находка | Исправление в v3 |
|---|---|---|
| 14 | Контрастный гейт: контур рисуется внутри заливки, гейт к фону — неверная ссылка; пропущены пары find/bracket 1.11:1, find/selection 1.03/1.56, comment-on-current 2.42, dim-on-current 2.04 | Контур ≥3:1 к заливке (жёстко), к фону — в лог; добавить строки; светлая семья сдвинута в teal (`#D6F5F0`/`#9FE3D0`/`#0F5A4C`) из-за коллизии с `bracket #CCE0FA` |
| 15 | Дыры швов: sanitize паттерна и семантика `searched_pat`; NULL-диапазон; `frame_fills_need` для текущего вне списка; self-assignment в `set_find_matches`; пропуск прозрачных кистей | Всё описано в v3 |
| 16 | Документы: аудит-файл отсутствовал; «как на mac» для контура неверно (mac обводит только первый видимый фрагмент, `EditView.swift:651,665`); `memo/log-windows.md` 63.9 КБ > 40 КБ (архивировать в S4); `PLAN.md:1677` уже занимает `BRD_FILL_FIND_MATCH` под selection-фичу — переформулировать; чек-лист дополнить (Replace All, undo/redo, split, F3, >8 МиБ, прокрученный плотный список) | Учтено: см. S4 и приёмку |

## Проверено и верно

- `brd_find_collect_capped` — документный порядок, `total` независим от капа;
  `BrdFindMatch{row,col,len,end_row,end_col}`, `end_col` исключающий;
  `brd_edit_find_hit` NULL при stale; `brd_edit_find_collect` сеет кэш;
  `brd_edit_find_total` при свежем хите ставит `find_total_valid`.
- Vtable реализует только D2D-рендерер; `BrdFindMatch` виден в
  `win_edit_renderer.h` через `core/brd_view.h`.
- `compute_fills`/`frame_fills_need`/`record_frame_fills`, порядок проходов,
  `row_col_x`/`origin_x`, wrap-клип selection — та же схема пригодна для
  матчей.
- `BrdTheme`/`win_theme_init`/`init_system_colors`; `COLOR_HIGHLIGHTTEXT`
  отсутствует в `win_theme_system_stamp`.
- `stroke_rect` в обёртке нет — функция новая; таргет identity-96 DPI.
- `win_edit_set_doc` оверлей не чистит; core-хит при swap инвалидируется.
- Таймеры/состояние виджета, headless-синхронность, `F.replacing`,
  `win_edit_set_find_range` очищает хит.
- `TTY_FIND_LIVE_MAX` 8 МиБ, `TTY_FIND_HL_CAP` 20000; mac-кап и current вне
  капа.
- Тестовые швы `win_find_debug_*`; `record_frame_fills` только под
  `BRED4_RENDER_DIAGNOSTICS`; hermetic запрещает `SystemParametersInfo`/`Sleep`.

## Пробелы тестов (учтены в v3)

- Наблюдаемость оверлея из виджет-тестов: `test_find_win32`/`test_edit_win32`
  линкуют non-diagnostics рендерер → добавить
  `win_edit_debug_find_overlay(HWND, count, current, has_current)` с зеркалом в
  `EditState`.
- `test_render_win32`: матч, начавшийся до вьюпорта и кончающийся внутри;
  прокрученный плотный список (кап после отсечения оффскрина);
  короткий буфер (selection/каретка выживают, find отбрасывается); PNG с
  матчами; SYSTEM-тема (`find.a == 0`, роли, конечный inset); контраст только
  на константах `k_light`/`k_dark`, никогда на живых `GetSysColor`.
- `test_edit_win32`: capped collect/range/NULL-семантика; doc bytes/id;
  `find_current` до/после правки; set-twice/clear/destroy; `_CRTDBG_LEAK_CHECK_DF`
  или pointer-identity.
- `test_find_win32`: count после поиска/правки/закрытия/пустого шаблона/смены
  панели/replace; кап и порог 8 МиБ через debug-швы; In Selection Live on/off;
  F3-closed без оверлея; Live-off набор чистит; `set_doc` сбрасывает снимок.
- Два дебаунса и HC-вид — только ручная приёмка (headless синхронен, `Sleep`
  запрещён).

## Вердикт

revise-first. Архитектура реализуема, но v2 в трёх местах давала бы видимые
регрессии. v3 закрывает все P1/P2 и учитывает P3; после него — реализация.
