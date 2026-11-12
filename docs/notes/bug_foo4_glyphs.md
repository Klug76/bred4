# Bug: глифы «й е́» (foo4) не отрисовываются / слепятся — handoff для новой задачи

Дата среза: 2026-10-12 21:10. Контекст основной задачи раздулся, тут всё, что нужно чтобы продолжить с нуля.

## Состояние проекта (что уже работает)

- **PNG-рендер заработал**: `g_vt->render_png(g_ren, &view, 0, doc->line_count, path)` (vt-метод `d2d_render_png`) рисует весь документ в PNG. Два бага, которые мешали, уже исправлены (см. ниже).
- **Тесты 12/12 PASSED**, включая `render.glyph_slots_foo3_rows` (позиции глифов внутри клеток).
- build: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` — **только из корня E:\cpp\work\bred4** (иначе cmd не найдёт build.bat и билд молча не случится; сверять время build/*.exe).
- Лог: `build/bred4_dbg.log` (**grep обязательно с `-a`**, иначе с UTF-8-содержимым файл считается бинарным и grep молчит!). Пишется в Debug.

## Инструменты отладки (env-ключи теста test_render_win32.exe)

| env | что делает |
|---|---|
| `BRED4_PNG=<путь.png>` | тест `render.png_dump_when_requested` рисует документ в PNG |
| `BRED4_PNG_ASSET=<файл>` | какой файл рисовать (по умолчанию foo3.txt; для данного бага — foo4.txt) |
| `BRED4_SLOTS_LOG=1` | печать каждого глифа: text_pos, x, adv, слот (в stdout) |

Запуск:
```
BRED4_PNG_ASSET=foo4.txt BRED4_PNG=E:/cpp/work/bred4/temp/render_foo4.png BRED4_SLOTS_LOG=1 MSYS_NO_PATHCONV=1 ./build/test_render_win32.exe
```
Кроп/зум PNG: скрипты `tools/probes/crop_render.py` (x2 целые строки), `tools/probes/crop_big.py` (x6 rows 4/10/11), запуск `python -c "import sys; exec(open(r'E:/cpp/work/bred4/tools/probes/crop_big.py').read())"`.

## Уже исправленные баги этой главы (не повторять поиск)

1. **WIC-таргет и текст**: `ID2D1RenderTarget` поверх WIC-битмапа **молча не рисует глифы**: дефолтный AA-режим — ClearType, а на нон-ГДИ-совместимых таргетах он тихо пропускается, плюс дефолтные text rendering params остаются ClearType. Фикс в `brd_png_canvas_create` (src/wrap/win_d2d_wrap.cpp): `SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE)` + `SetTextRenderingParams(NULL)`. Симптом был: PNG пустой (35 КБ→2.5 КБ), только фон/гуттер/каретка.
2. **ctx.record не инициализирован** в `brd_dw_draw_grid_text` (win_d2d_wrap.cpp): поле оставалось мусорным; в тестовом процессе мусор ≠ NULL → ВСЕ отрисовки уходили в record-ветку (ничего не рисуется, но hr=0). Фикс: `ctx.record = NULL; ctx.record_cap = 0; ctx.record_len = 0; ctx.drawn = 0;`. Симптом-детектор: TRC `grid text draw: glyphs=0` при живых спанах.
3. **Обнуление glyphOffsets**: в allocated-ветке рерайта advance делали `new_offsets[k] = k_zero_offset` — DWrite хранит в оффсетах позиционирование марков (бревис/ударение/дакутен), обнуление сдвигало акценты на клетку вправо. Сейчас оффсеты НЕ трогаются (сохранён комментарий в коде).
4. (ранее, из основной задачи) `IWICImagingFactory::CreateBitmap` с `WICBitmapNoCache` падал E_INVALIDARG → `WICBitmapCacheOnDemand`.

## Открытый баг (текущая работа)

**Кластер Е+0301 не рисуется в «й е́» (foo4.txt, 1 строка, row 0) и в строке 12 foo3.txt («combining: й й е́ ё»).**

foo4.txt = `й е́` (UTF-16: tp0=и 0438, tp1=0306, tp2=пробел, tp3=е 0435, tp4=0301; 5 юнитов, 9 байт UTF-8; кластеры: [и+306]=кл0, [пробел]=кл1, [е+301]=кл2; слоты 0–8.67–17.33–26.00 px).

Запись глифов (record, 21:07 прогон):
```
record row 0: 4 glyphs
  g00 tp=0 x=0.00    adv=2.89 slot=[0, 8.67]
  g01 tp=0 x=2.89    adv=2.89 slot=[0, 8.67]
  g02 tp=1 x=5.78    adv=2.89 slot=[0, 8.67]
  g03 tp=2 x=8.67    adv=8.67 slot=[8.67, 17.33]
```
КЛ0 (и+306) — 3 глифа по 2.89 (сумма = клетка, ок). КЛ1 (пробел) — ок. **НО: кластер е+301 (кл2) НЕ ЗАПИСАН И НЕ РИСОВАН.**

DWrite-раны foo4 (TRC в log, блок после `record row 0: segs=1 spans=3 line_len=9`):
```
DGR enter: y=15.0 glyphs=4 base=0
DGR cmap: base=0 gm=4 cmap=0,0,1,2,
alloc: pos=0 comp=0/1 sole=0 width=8.67 extent=3 nat=26.39
alloc: pos=2 comp=0/1 sole=1 width=8.67 extent=1 nat=0.00
record sub: base=0 glyphs=3 origin=64.7
record sub: base=0 glyphs=1 origin=73.3
recorded draw: hr=0x00000000 glyphs=4
```
Т.е. DWrite в лайауте выдал 4 глифа: cm=0,0 (tp0×2 ?!), cm=1 (0306), cm=2 (пробел) — и **НИ ОДНОГО глифа на tp3 (е) и tp4 (́)**. Ни в draw-режиме (PNG пуст на кл2), ни в record.

Странности вокруг:
- `nat=0.00` у пробела (cm=2) при width=8.67 — пробел рисуется adv=8.67 «из ничего».
- В «combining: й й е́ ё» (foo3 row 11) та же картина: раны `[base=0 gm=11 cmap=0..10]` + `[base=11 gm=8 cmap=0,1,2,2,3,4,4,6]` → глифы покрывают tp 0..10 и 11,12,13,13,14,15,15,17 — **tp16 (е-база) и хвост tp18 (пробел), tp19 (ё) отсутствуют**; при этом визуально в PNG «е»-глиф как будто рисуется... (см. temp/png_row11_big.png), а dim-пробелы в хвосте строки не видны.
- В лог встречались раны `base=16 gm=1 nat=8.80` (1 глиф, 1 клетка) и `base=17 gm=6` — но из блоков **других строк** (проверить принадлежность перед использованием).
- Печать спанов: `row 11 built: spans 18 clusters 18 segs 1 len 26` — line_len=26; строка имеет 20 юнитов UTF-16 / 26 байт UTF-8. **Не установлено: line_len и span-off — в байтах или UTF-16-юнитах?** (для foo4 line_len=9 = 9 байт UTF-8; если юниты, должно быть 5). Из-за этого не проверено, что u16-слайс сегмента корректен.

## Главный вопрос, на котором всё стоит

**Ужимает ли make_seg_layout/слоу-лайаут сегмента ВЕСЬ текст до конца строки?** 
- Спанов 3 (включая е+301), сегментов 1;
- DWrite выдал глифы только до tp2 (пробел);
- Е-кластер в спанах ЕСТЬ (span[2]).

Следующий проверяемый шаг (по порядку):
1. Добавить в TRC `grid text enter: count=%u u16len=%u` печать `seg->u16_len`/`u16_off` (в make_seg_layout или fill_draw_cl) и убедиться, что лайаут строится на ВСЕХ 5 юнитах «й е́», а не до tp2.
2. Если лайаут полный — вопрос в DWrite-ренах: проверить, не режется ли рун-лист из-за измерения (GetClusterMetrics на 22 кластера — лимит массива?) — сравнить с `brd_dw_text_layout_cluster_metrics` (там max по вектору).
3. Если раны DWrite правда без Е+301 — проверить шейпинг напрямую минимальным кейсом (как tools/probes/wic_probe.cpp: CreateTextLayout(L"й е́") → Draw с простым рендерером, печать glyphCount/cm). Пробник в tools/probes/wic_probe.cpp работает (Consolas рисует текст на WIC) — можно дописать печать cmap/adv и сравнить с нашим рендерером.
4. Помнить: запись СЛОТОВ уже верифицирована тестом (PASS) — проверять именно РИСОВАНИЕ (draw-ветку) и лайаут, не спановую часть.

## Утилиты/правила сборки (из AGENTS.md, действуют постоянно)

- Сборка только из корня: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` (после сборки гоняется только test_core; полные тесты — `ctest --output-on-failure` в build/).
- grep лога всегда `grep -a` (лог содержит UTF-8-кириллицу → считается бинарным).
- Перед каждым терминальным вызовом — эхо команды в чат (короткое).
- Комментарии в коде только на англ., принцип «доказанного».
- SVN изменяет только пользователь.

## Где что лежит

- Рерайт advance/offset: `src/wrap/win_d2d_wrap.cpp` — `GridGlyphRenderer::DrawGlyphRun` (первый цикл по кластерам ~стр. 207-330, s-loop рисования ~335-390).
- Лайаут сегмента: `src/render/win_edit_renderer_d2d.c` — `make_seg_layout`, `fill_draw_cl`, `draw_row` (~480-570), `d2d_paint_rows` (~608), `d2d_render_png` (~711).
- Запись глифов: `d2d_record_row_glyphs` (~765) + `brd_dw_draw_grid_text_recorded` (wrap ~674).
- WIC canvas: wrap `brd_png_canvas_create/save/release` (~700+).
- Кроп-скрипты: `tools/probes/crop_render.py`, `tools/probes/crop_big.py`; пробник `tools/probes/wic_probe.cpp` + `tools/probes/build_probe.bat`.
- Печать СЛОТОВ: `tests/test_render_win32.c`, тесты `glyph_slots_foo3_rows` (env BRED4_SLOTS_LOG) и `png_dump_when_requested` (env BRED4_PNG/BRED4_PNG_ASSET; печатает СЛОТЫ всех строк всегда).
- Щупы на TRACE (навязчивые, УДАЛИТЬ после разбора): `pixel snapping cb`, `DGR enter`, `DGR cmap`, `record sub`, `grid text enter`, покомпонентная печать глифов в draw-ветке s-loop.

## Параметры рендера

cell_w=8.667px, line_h=18.734px, ascent базовый=14.719, PAD_TOP≈15, gutter ширина≈63px, cell начало текста x0≈64.7 (origin_x = gutter + pad).

## Что осталось достичь к закрытию

- Ответить, почему Е+301 нет в ренах/записи; чинить рендер (клиентская часть или разбор ранов).
- Проверить по PNG строки foo3: 5 (ｶﾞｷﾞｸﾞ не вылезает — на текущем PNG уже ок), 8 (family ок), 11 (флаги J/P — по клеткам, но «некрасиво» — вопрос вкуса, доложить пользователю), 12 (combining — пока сломан).
- Убрать щупы, полный ctest 12/12, запись в memo.md.