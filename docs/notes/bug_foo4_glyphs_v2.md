# Задача: баг «й е́» (foo4) — найти и починить; после фикса вернуться к foo3

Срез: 2026-10-12, ~22:10. Продолжение `docs/notes/bug_foo4_glyphs.md` (v1) — история и уже
исправленные баги там, НЕ переоткрывать. Инструменты с тех пор обновлены (этот файл —
актуальный срез; где противоречит v1 — верить этому).

## Что изменилось с среза v1 (инструменты)

- **PNG-дампы по умолчанию рисуются 36pt** (`BRED4_PNG_PT`, диапазон 6–72; вокруг
  `render_png` тест делает `set_zoom(±delta)`, слоты после дампа печатаются на 12pt).
- Высота PNG = `PAD_TOP + rows*line_h + 2` и всегда накрывает все строки: в
  `d2d_render_png` на время покраски `r->height` подменяется высотой канвы (v1-ловушка
  «viewport режет по окну» устранена). Метрики 36pt: cell 26.333, line 56.203,
  гуттер 184.33 (7 клеток), origin_x 188.33; DWrite-Draw для row 0 получает y=46.0.
- `tools/probes/crop_render.py` параметризован env: `SRC OUT`(префикс)` LH X0 X1 SCALE ROWS`.
- Сборка: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` — слэш-флаг ОДИНОЧНЫЙ (правило
  переписано в AGENTS.md; `//c` вместе с MSYS_NO_PATHCONV молча не запускает bat).

## Артефакты (смотреть глазами, всё на 36pt)

- `temp/render_foo4.png` (1184×60, row 0 = «й е́»), кроп `temp/foo4_row0.png` (×2).
- `temp/render_foo3.png` (1184×1015, 18 строк), кропы `temp/foo3_row11.png`,
  `temp/foo3_row12.png` (combining-строка «combining: й й е́ ё» и соседняя).

Что видно на кропах (проверить попиксельно — это часть задачи): в клетке ПРОБЕЛА нарисована
буква «е»-подобная с видимым акутом над ней, точки `·` нет; клетка е+0301 (третья) ПУСТА;
перед EOL-стрелками пустой хвост. На foo3 row 11 то же: «…·й·й[е́] ё» — е слипся с
предыдущим й, его клетка пуста. Баг НЕ зависит от кегля: на 12pt структура ранов та же.

## Свежий TRC-срез (36pt, рисование foo4 row 0; log 21:54:04.483, строки ~6010+)

```
row 0 built: spans 3 clusters 3 segs 1 len 9 first_left 0.0 last_right 79.0
row 0 span[0]: off=0  cells=1 left=0.0  w=26.3      <- й (и+0306), байты 0..3
row 0 span[1]: off=4  cells=1 left=26.3 w=26.3      <- пробел, байт 4
row 0 span[2]: off=5  cells=1 left=52.7 w=26.3      <- е+0301, байты 5..8
grid text enter: count=3
DGR enter: y=46.0 glyphs=4 base=0
DGR cmap: base=0 gm=4 cmap=0,0,1,2,
alloc: pos=0 comp=0/1 sole=0 width=26.33 extent=3 nat=79.17
alloc: pos=2 comp=0/1 sole=1 width=26.33 extent=1 nat=0.00
DrawGlyphRun base=0 glyphs=3 origin=188.3 y=46.0
  glyph[0] tp=0 x=188.33 adv=8.78 off=0.00
  glyph[1] tp=0 x=188.33 adv=8.78 off=0.00
  glyph[2] tp=1 x=188.33 adv=8.78 off=0.00
DrawGlyphRun base=0 glyphs=1 origin=214.7 y=46.0
  glyph[3] tp=2 x=214.67 adv=26.33 off=0.00
grid text draw: glyphs=4 hr=0x00000000
```

(далее вспомогательные раны: EOL-стрелки count=2 origin=267.3, цифра гуттера origin=131.7,
EOF-квадрат origin=320.0 — к багу не относятся). Сразу после: возврат на 12pt и record-блок
— идентичен срезу v1: 4 глифа `cmap=0,0,1,2`, `alloc pos=0 extent=3 nat=26.39`,
`alloc pos=2 extent=1 nat=0.00`, `record sub glyphs=3 origin=64.7` + `glyphs=1 origin=73.3`.

## Устойчивые факты

1. Спаны/кластеры ПРАВИЛЬНЫЕ: 3 кластера, байтовые off 0/4/5, len=9 байт; u16-позиции
   должны быть 0 (й, 2 юнита), 2 (пробел), 3 (е+0301, 2 юнита). Слоты верифицированы
   тестом — ломается DRAW/ран-лист, не спановая часть.
2. DWrite-ран: 4 глифа; печать cmap даёт 4 записи `0,0,1,2` — на 5 юнитов «й е́» их должно
   быть 5 (если это кластерная карта послойно). Либо u16-срез ушёл в DWrite УЖЕ обрезанным
   (4 юнита), либо TRC печатает не то/не все записи. Это главная развилка — см. шаг 1.
3. Е-глиф нарисован в КЛЕТКЕ ПРОБЕЛА: x=214.67 = origin+1 клетка (в record: g03 tp=2
   adv=8.67 slot=[8.67,17.33]); клетка е+0301 (left 52.7 line-rel / 241 abs) не получила
   ни одного глифа.
4. `alloc pos=2 ... nat=0.00` — спан пробела получил глиф «из ничего» (натуральная ширина 0).
5. extent=3 у спана «й» (2 юнита) — сумма extent 3+1=4 == числу записей cmap: walk
   распределял юниты рана по спанам уже несогласованно с таблицей кластеров.
6. ВRecord/PNG картина одинакова на 12pt и 36pt — кегль на баг не влияет (отладить можно на
   любом, показывать — на 36pt).

## Шаг 1 (главная развилка): дамп среза и полного clusterMap

В `brd_dw_draw_grid_text` (wrap, ~671) и/или `DGR enter`-щупе печатать:
- `u16_len` и ВСЕ кодпоинты среза: `u16=[%04x %04x ...]` — что реально ушло в DWrite;
- в `DGR enter`: glyphCount И mapLength РАЗДЕЛЬНО (это разные поля DWRITE_GLYPH_RUN!) и
  полный clusterMap — mapLength записей, а не glyphCount.

Это разом различит гипотезы:
- **H1 (похоже на неё): срез 4 юнита — при сборке u16 потерян 0301** (или пробел).
  Проверить `brd_grid_slice_to_utf16` + компонентный расклад (база+марки = ОДНА компонента;
  не съедается ли маркерная часть кластера е+0301). Ожидаемый срез при H1:
  `0438 0306 0020 0435`. Тогда cmap 0,0,1,2 — это валидные ПОСЛЕДОВАТЕЛЬНЫЕ индексы
  кластеров (3 кластера), и баг дальше — в walk/alloc, назначившем е-глиф спану пробела.
- **H2: срез 5 юнитов**, TRC печатал clusterMap укороченно (glyphCount вместо mapLength) —
  тогда ран, возможно, полный, и баг целиком в отображении «кластер рана → наш спан»
  (extent/натуральные ширины/якоря подранков).
- **H3: DWrite вернул вырожденный ран** — проверить минимальным пробником
  `tools/probes/wic_probe.cpp` (рабочий: CreateTextLayout(L"й е́") → Draw простым рендерером);
  дописать дамп mapLength/clusterMap/advances и сравнить с нашим рендерером.

## Шаг 2+ (после развилки)

- Дешёвый эксперимент: invisibles. В png-тесте вшито `BrdView view = {..., show_invisibles=true}`
  (tests/test_render_win32.c, ~434). Временно выключить (или завести env) — меняет ли
  замену пробела→`·` картину (подозрение на маркерный путь сборки среза).
- Сверить конверсию байт→u16 для спанов (0→0, 4→2, 5→3) в make_seg_layout/fill_draw_cl
  (src/render/win_edit_renderer_d2d.c ~480-570; номера после правки d2d_render_png ~+2).
- Вопрос из v1 «line_len в байтах или юнитах?» закрыт: off/len в СПАНАХ — байтовые
  (len=9 для foo4), внутри draw путь конвертит в u16 — именно это место проверить.
- Если H1/H2 подтвердится — чинить в client-walk (wrap, GridGlyphRenderer::DrawGlyphRun /
  alloc, ~178-390) или в сборке среза (core brd_grid), по месту.

## Критерии закрытия

1. foo4 на 36pt-кропе: «й» в клетке 0, точка `·` (пробел) в клетке 1, «е́» в клетке 2,
   стрелки/квадрат после; в record — глифы в своих слотах (test BRED4_SLOTS_LOG).
2. Вернуться к foo3: перегенерить кропы rows 11/12 — combining-строка полная, «е́» в своей
   клетке, dim-пробелы хвоста видны; прогнать `render.glyph_slots_foo3_rows` (строки
   1/4/7/11 безoutside-slot-нарушений).
3. Полный ctest 12/12; при желании усилить png-тест инвариантом «каждый кластер строки
   получил ≥1 глиф» (ловит именно этот класс багов) — решить по ходу.
4. Убрать щупы TRC (список в v1 «Где что лежит»; новые дампы из шага 1 — тоже), memo.md,
   SVN-команды — за пользователем.

## Инструменты (действующие команды)

```
cd /e/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug                      # только из корня!
BRED4_PNG_ASSET=foo4.txt BRED4_PNG=E:/cpp/work/bred4/temp/render_foo4.png \
  ./build/test_render_win32.exe                                # 36pt по умолчанию
BRED4_PNG_PT=12 ...                                            # прежний мелкий кегль
grep -a "zoom:" build/bred4_dbg.log                            # фактические cell/line_h
SRC=... OUT=... LH=56.203 X0=180 X1=420 ROWS=0 SCALE=2 python tools/probes/crop_render.py
```

- Лог: `build/bred4_dbg.log`, grep только с `-a` (UTF-8-кириллица → «бинарный»).
- Метрики 36pt: cell 26.333, line 56.203; кропы строк: `y = row*56.203`, текст от x≈188.
- Перед каждым терминальным вызовом — эхо команды в чат; комментарии в коде — англ.,
  «комментарий должен доказать право на существование»; SVN — только пользователь.

## Где что лежит (обновлено)

- `src/render/win_edit_renderer_d2d.c`: make_seg_layout / fill_draw_cl / draw_row (~480-575),
  d2d_paint_rows (~610), **d2d_render_png (~711, изменён: подмена r->height)**,
  d2d_record_row_glyphs (~767).
- `src/wrap/win_d2d_wrap.cpp`: GridGlyphRenderer::DrawGlyphRun (~178-390, alloc-ветка и
  s-loop рисования), brd_dw_draw_grid_text (~671), brd_dw_draw_grid_text_recorded (~700+),
  WIC-канвас (~750+).
- core: `brd_grid.c` — brd_grid_slice_to_utf16 (подстановки невидимых, компоненты),
  `brd_cluster.c` — компонентный расклад кластера.
- Тест: `tests/test_render_win32.c` — png_dump_when_requested (~417; env BRED4_PNG /
  BRED4_PNG_ASSET / BRED4_PNG_PT), glyph_slots_foo3_rows.
- Пробник: `tools/probes/wic_probe.cpp` + `tools/probes/build_probe.bat`.
- История/уже исправленные баги: `docs/notes/bug_foo4_glyphs.md` (v1, факты валидны).
