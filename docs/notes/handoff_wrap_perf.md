# Handoff: производительность wrap на мега-строках (каретка/мышь/ввод/тоггл/скан)

Дата: 2026-11-02. Журнал: `memo.md` (записи 2026-11-01/02), архитектура wrap:
`docs/notes/handoff_m6_wrap.md`, `docs/ARCHITECTURE.md` §8. Тестовый сценарий —
`assets/sample_minified.js` (одна строка 2 354 056 байт ≈ 2,35 млн клеток, 22–27 тыс.
визуальных рядов в зависимости от ширины панели), wrap включён, каретка у конца файла.

Статус: каретка, мышь, ввод/undo и кадры оптимизированы и приняты живьём; тоггл wrap
сокращён вдвое; фоновый скан чанкирован. Остатки — в §6.
Продолжение (2026-11-03): `docs/notes/handoff_wrap_checkpoint.md` — чекпойнт
`(byte, cell)`, медианные бюджеты кадров, фиксы приёмки и план следующего раунда.

## 1. Измерения (Debug)

| Операция у конца мега-строки | До | После |
|---|---|---|
| Клик мышью | 644 мс | 0,3–0,5 мс |
| Стрелки Up/Down/Left/Right | 613–1040 мс | 0,5–0,6 мс |
| Кадр в покое/после операции | 400–435 мс | 0,5–2,8 мс; в протяжке мышью 16,2 мс = 60 Гц (vsync) |
| Ввод символа | 213 мс (первый), `after_edit` 655 | `insert` 0,2–0,3 мс, `type_cp` 1,1–3,0 мс, `after_edit` 0,4–0,6 мс |
| Undo символа | 216 мс | 2,3 мс |
| Тоггл wrap (Alt+Z, первый) | 480,7 мс, 2 полных `wrap_walk` | 250,8 мс, 1 проход (скрытая панель не меряется) |
| Раскрытие сплита (Ctrl+F6) | 482 мс (215 из них — landmark-проход в `copy_view`) | порядок исправлен, ожидание ~255–280 мс (живьём не перепроверялось) |
| Закрытие сплита | — | 4,2 мс |
| Фоновый скан | мега-строка в одном 15-мс тике | `prof: scan step` медленных нет |

Headless-ориентиры (`Edit.MegaWrapCaretCost`, Debug): стрелки 0,03–0,09 мс/нажатие,
клики 0,02–0,14 мс, ввод 5 символов 3,6–4,6 мс; `cellofcol`/`linecells` за операцию 0.

## 2. Что изменено (архитектура)

**byte↔cell через точки wrap-раскладки (`brd_wrap.{h,c}`).** Новые
`brd_wrap_byte_cell(w,doc,line,byte,&cell)` и `brd_wrap_cell_col(w,doc,line,cell,&byte)`:
`point_of_byte`/`point_of_cell` (бинарный поиск по `WrapBreaks.pts`) находят ряд, дальше
проход кластеров только внутри ряда — O(log R + ширина ряда). Контракты зеркалят
`brd_grid_cell_of_col`/`brd_grid_col_of_cell` (внутри кластера — начало клетки; cell→byte
— правило середины; за концом строки — line cells / line_len). `false` = нет точной
раскладки (EST, однорядная строка) → вызывающий падает на grid-путь.

**Маршрутизация.** Платформа (`win_edit_view.c`): `edit_cell_of_col` (wrap-aware, иначе
`brd_grid_cell_of_col`) используется в `wrap_caret_cell`, `goal_of_caret`, `match_cells`,
`wrap_note_edit_apply`; `col_of_cell` → `brd_wrap_cell_col`. Рендер
(`render/win_edit_renderer_d2d.c`): диспетчер `view_cell_of_col` в `caret_cell_of`,
фолбэке `row_col_x`, `d2d_col_step`, `d2d_col_to_x`. No-wrap пути не тронуты.

**Правки в doc-ядре (`brd_doc.c`).** `cells_after_edit` принимает байт-колонку и
разрешает абсолютную клетку правил **только** при наличии таба (в изменяемых текстах или
в суффиксе при `shift % 4 != 0`); таб-free текст имеет фазово-независимую дельту. Шесть
точек (insert/overwrite/delete×2/undo/redo) больше не зовут `brd_grid_cell_of_col`
заранее. `activate_line` больше не сбрасывает известное `line->cells`/CELLS_STALE —
копия raw→gap контент не меняет.

**Чанкированный фоновый скан (`brd_wrap.{h,c}`, `win_edit_input.c`).**
`brd_wrap_scan_step(w, doc, lines_cap, clusters_cap, done)`: одна строка измеряется
резюмируемо (состояние `scan_*` в `BrdWrap`, точки — в общем `scratch`, квант
`WRAP_SCAN_CLUSTER_CAP = 8192`). Правило разрыва ряда вынесено в общие
`wrap_row_break`/`wrap_break_opportunity` (их используют `wrap_walk` и скан). Пока строка
не доизмерена — она EST; `brd_wrap_ensure_line` её отменяет и меряет целиком. Отмена
pending: любой `wrap_walk`, `reset`/`set_width`, `lines_inserted/removed`, смена
`content_version`.

**Тоггл и сплит (`win_main.c`).** `BRED4WM_SET_WRAP` идёт только видимым панелям
(pane 0 всегда, pane 1 при `g_split_on`); `split_reveal_pane` при включённом wrap
применяет состояние **до** `win_edit_copy_view` (копия резолвит goal через раскладку),
при выключенном — после.

**Память.** Новых аллокаций и полей в `BrdDoc`/`BrdLine`/`BrdWrap*` нет; `EditProf` в
`EditState` ~168 Б на панель, core-счётчики ~80 Б статики на процесс.

## 3. Щупы и тесты (как пользоваться)

`BRED4_PROFILE=1` → строки `prof:` в `bred4_dbg.log` (рядом с exe):

- `prof: key|click|drag <ms> [cell xN, goal, col, visual, reveal, measure] walks: cellofcol
  <cl> (<cold>), rebuild <cl>, linecells <cl>, snap <cl> / <calls>; wrap <cl> / walks /
  measures` — операции каретки/мыши; `drag` логируется только при >2 мс.
- `prof: insert|wrap_note|after_edit|type_cp <ms>` — путь правки.
- `prof: wrap viewport <ms>` / `prof: scan step <ms>` — standalone-события (>5 мс).
- `prof: frame <ms>, rows +N in <ms>` — отрисовка (рендерер).
- Счётчики: `brd_grid_debug_walk_stats` (cell_of_col calls/clusters/cold, rebuild,
  linecells, snap calls/clusters) и `brd_wrap_debug_walk_stats` (walks/clusters/ensure
  measures) — всегда включены, дельты.

Тесты: `tests/test_brd_wrap.c` — `byte_cell_matches_grid`, `byte_cell_after_edits`,
`wrap_snap_matches_grid`, `scan_step_respects_cluster_budget`,
`estimates_converge_with_scan`; `test_brd_grid.c` — `CheckpointSurvivesUnrelatedEdit`,
`CheckpointTranslatesTabEdit`, `CheckpointStructuralInvalidation`,
`NoteEditDropsStaleMarkBeforeStable`; `test_brd_doc.c` —
`TabFreeEditSkipsCellResolution`, `TabEditUsesCheckpoint`, `SnapColUsesCheckpoint`;
`test_edit_win32.c` — `Edit.MegaWrapCaretCost` (клики, стрелки, клики за правый край,
ввод 5 символов; печать, бюджетов нет); `test_render_win32.c` —
`render.sample_minified_wrap_frames` (+ фаза кадров с кареткой в конце ряда). Debug-ориентир:
все 33 цели ctest зелёные (~48 s), DebugAsan 33/33 (~68 s).

## 4. Контракты, которые нельзя ломать

- `brd_wrap_byte_cell/cell_col` — только точная раскладка; семантика внутри кластера и
  за концом строки должна оставаться эквивалентной grid-функциям (это сторожат
  unit-тесты с эталоном).
- Чекпойнт `(ck_byte, ck_cell)` в `BrdDeriv` — row-local, **не** привязан к `version`
  карты: `brd_grid_note_edit` транслирует его до early-return по версии, а
  `brd_grid_cell_of_col` читает даже при stale-карте. Seed — только границы кластеров
  (`brd_grid_note_cell` из `note_cell_at`/`cell_of_col`/`snap_col`); структурные
  операции (`split/merge/range/indent/replace-series`) обязаны его сбрасывать, иначе
  следующий запрос получит неверную клетку. `line_cells` заполняет чекпойнт только
  если он ещё не задан — иначе терялись бы mid-line seed'ы.
- EST-строка считается одним рядом; чанкированный скан не имеет права ставить брейки
  до конца строки. Всё, что использует `w->scratch`, обязано отменять pending-скан
  (это делает `wrap_walk`; новые места — добавлять `scan_cancel`).
- `cells_after_edit`: абсолютная клетка нужна только фазе таба; быстрый путь обязан
  оставаться точным (сдвиг клеток и `stable_byte`), таб-содержащий случай — идти старым
  кодом.
- `win_edit_set_doc(hwnd, NULL)` **выключает** wrap у панели (так работает
  `wrap_ensure_layout`) — не использовать NULL для «отвязки дока» без нужды (в тестах
  это ловилось как регресс `WrapDocSwitchSameLineCount`).
- Порядок в `split_reveal_pane`: wrap до `copy_view`, если он включается, — иначе копия
  резолвит goal старым landmark-проходом (O(offset)).

## 5. Как проверить вживую

1. `build.bat Debug` из корня; `ctest` из `build\` (полный гейт — ручной).
2. Очистить `build\bred4_dbg.log`; запустить `build\bred4.exe` с `BRED4_PROFILE=1`
   (запуск exe — только с разрешения автора).
3. Сценарий: `assets/sample_minified.js` → Alt+Z → Ctrl+End → клики, стрелки, ввод 5–10
   символов, Ctrl+Z, Alt+Z (тоггл), Ctrl+F6 (сплит открыть/закрыть).
4. Ожидания: клики/стрелки <1 мс; `insert`/`type_cp`/`vkZ` — единицы мс; кадры <3 мс;
   тоггл ~250 мс (один `wrap_walk`); раскрытие сплита ~255–280 мс; закрытие — единицы мс;
   `flo exit: 0 live blocks`.

## 6. Известные остатки / бэклог

1. **Первый тоггл и раскрытие сплита ~250 мс на панель** — синхронный полный
   `wrap_walk` (2,3 млн кластеров) на видимой панели. Полное устранение требует
   **частичной раскладки строки** (измеренный префикс + оценка хвоста) — это же снимет
   known issue live-resize с видимой мега-строкой. Большая архитектурная тема, отдельный
   раунд.
2. ~~**Правки в таб-содержащих мега-строках** O(offset)~~ **Закрыто 2026-11-02**:
   `BrdDeriv` несёт чекпойнт `(byte, cell)`; платформа сеет его у каретки/selection
   (`note_cell_at`) перед правками под wrap, `cell_of_col`/`snap_col` обновляют его
   после walk, `note_edit` транслирует через insert/delete/undo/redo. Первый
   tab-edit у каретки — 0–1 кластер вместо O(offset). Попутно исправлен latent-баг
   marks: сравнивать надо `nb` (новые координаты) с `stable_byte`, а не старый `b`.
3. ~~**`brd_doc_snap_col` — O(col)**~~ **Закрыто 2026-11-02**: снап сидится
   чекпойнтом и обновляет его; повторный снап и конец строки — O(1). Restore-view
   под wrap использует `brd_wrap_snap_byte` (Debug placement 463 → 0,1 мс в
   `Edit.MegaWrapCaretCost`), Reload As — `brd_wrap_cell_col` + `ensure_line`;
   `banchor_cell` в restore-view переведён на wrap-aware `edit_cell_of_col`.
   На свежем документе без чекпойнта первый глубокий снап остаётся O(col).
4. ~~**Известный ASan-флейк** `render.sample_minified_h_scroll_frames`~~ **Закрыто 2026-11-02**:
   бюджет стоял на worst из 12 полных отрисовок (порог 100 мс); под ASan в полных
   прогонах спорадически подскакивали один-два кадра (109–117 мс при изолированных
   93–95). Оба worst-бюджета полных отрисовок (`sample_minified_h_scroll_frames` и прыжки
   `sample_minified_wrap_frames`) переведены на медиану (`frames_median`, порог 100 сохранён,
   worst остался в печати): одиночный выброс не роняет тест, устойчивая деградация
   ловится.
5. **No-wrap мега-строка**: `wrap_cell_of_col`-путь не используется, cell_of_col живёт на
   landmark'ах; при h-скролле окна карт seeded, но плотность marks низкая. **Частично
   закрыто 2026-11-02**: чекпойнт обновляется `cell_of_col`/`snap_col`/`line_cells` и
   сеет `rebuild_map`; первый глубокий запрос на свежем документе по-прежнему O(col).

## 7. Тестовые тонкости

- `test_edit_win32.c`: панели живут дольше документов; mega-тесты (`MegaLineArrowExecCost`,
  `MegaWrapCaretCost`) выставляют документ **обеим** панелям (`g_edit2`), иначе
  DOC_APPLY-рассылка правит освобождённый док (ASan поймал use-after-free; это был
  дефект фикстуры, не продукта).
- `edit.MegaWrapCaretCost` печатает ширину панели из текущей геометрии — она зависит от
  предыдущих тестов (resize), поэтому число рядов в выводе плавает (22–65 тыс.), это не
  ошибка.
- Бюджеты-ассерты в диагностических тестах не ставились (решение автора); при фиксации
  регрессии их можно добавить в `Edit.MegaWrapCaretCost`/`render.sample_minified_wrap_frames`.
