# Аудит плана M8.5 срез 2 (painter A5)

Дата: 2026-12-01. Аудит `plan_m8_5_print_painter_2026-12-01.md` — проверка
каждого предположения против кода/проб. Формат: пункт плана → находка →
правка плана.

## §10 п.1 — wrap-ряды кластерно выровнены

`wrap_walk` (`brd_wrap.c:415`): break-точка пишется в `scratch_push` из
`wrap_row_break` — `out->cell/byte` = либо `opp_cell/opp_byte` (позиция
ПОСЛЕ whitespace-кластера — граница), либо `off/cell` текущего кластера
(его начало — граница). Никаких внутрь-кластерных байтов.
`brd_wrap_visual_to_row` (`brd_wrap.c:566+`): `end_byte = br->pts[local+1].byte`
(следующая граница; последняя точка = конец строки → `end_byte == len`);
однорядная линия (`br->count < 2`) — `end_byte = brd_doc_line_len`.
**GO** — срез `[start_byte, end_byte)` кластерный, срез-1 ловушка
(«start_byte ВНУТРИ строки») не нарушает painter'а: байты — line-относительные,
accessor их и отдаёт.

## §10 п.2 — all_simple зеркало

`brd_grid.c:88` (`push_entry`): `c->kind != BRD_CLUSTER_NORMAL || c->cells != 1
|| base_cp >= 0x1100` → все не-simple. Зеркало по display-кластерам:
`kind == NORMAL && cells == 1 && u16[0] < 0x1100 && comp_count == 0`.
`u16[0] = cp` для cp < 0x1100 (1 unit, `put_u16`), для cp ≥ 0x1100 —
cp ≥ 0x1100 ⟺ u16[0] ≥ 0x1100 (BMP; astral попадает в high surrogate
0xD800 ≥ 0x1100 — тоже ловится). comp_count==0 для 1-cell нормального
кластера проверен по brd_cluster (компонентная развёртка возникает на
многоклеточных/эскейпных — т.е. уже отсечено kind/cells). **GO**.

## §10 п.3 — контракт draw_grid_text

`fill_draw_cl` (`win_edit_renderer_d2d.c:997`): `text_pos = slice_cl[i].u16_off
− seg.u16_off` — сегмент-относительное. Painter: сегмент = вся строка
(offset 0) → `text_pos = cluster.u16_off`. `left` — окно-относительные px
(окно = столбец 0 строки бумаги → `left = first_cell * cell_w`,
`origin_x = img_l`). `clip_top/clip_h` — только для color-слоёв
(`win_d2d_wrap.cpp:382`) — в печати no-op, передаём границы строки для
симметрии. `find_cluster` — бинарный поиск по `text_pos`, отсортирован
(u16_off растёт). **GO** — правило спанов painter'а согласовано.

## §10 п.4 — щётки: mono через NULL syntax

`cluster_brush` (`win_d2d_wrap.cpp`): `dim && dim_brush → dim_brush`;
`style ≥ 2 && g->syntax && slot < syntax_count` → syntax[slot];
иначе `brush`. NULL syntax → все style падают в ink — монохром без
массива-заглушки. Правка плана: mono = NULL/syntax_count 0 (было
«массив ink-указателей»). **GO**.

## §10 п.5 — ёмкости build_row

u16 ≤ байт на кластер по всем веткам build: escape — 1 u16 + ≤1 u16
продолжение на байт (≤ byte_len); обычный cp — 1 (≤0xFFFF) или 2 u16 на
4-байтный cp; invis → FFFD 1 u16. Итого `u16_cap = slice_len + 16` — с
запасом; клиенты ≤ slice_len (кластер ≥ 1 байт). Build возвращает 0 при
несоответствии — тест №2 ловит расхождение. **GO**.

## §10 п.6 — BrdDisplayCluster +2 поля

Аддитивно: `first_cell`/`cells` перед `u16_len`. Потребители:
`RowCache.slice_cl` (копии), `test_render_glyphs` (assert'ы только
u16_off/kind/dim — не ломаются), вин-рендер читает comp_* — поля
не читает и не мешают. Размер ~70→78 байт. **GO**; правка: поля кладём
перед `u16_len` (паддинг 2 байта перед comp_cells сохраняется).

## §10 п.7 — порядок AddPage/Close (probe)

`record_page`: `SetTarget(cl) → BeginDraw → draw → EndDraw → cl->Close() →
dc->SetTarget(nullptr)`; `AddPage(cl, SizeF(w,h), nullptr)` — tag1 NULL,
tag2 C++-дефолт. План обновлён (порядок в §5.5). **GO**.

## §10 п.8 — fake target: GUID запросы print control

РЕЗОЛЮЦИЯ (реализация 01.12): print control запрашивает
`ID_DOCUMENTPACKAGETARGET_MSXPS` + riid `IXpsDocumentPackageTarget`
(`3b0b6d38-…`) — XPS-OM writer, не IStream; IStream-QI-версия фейка дала
`CreatePrintControl → 0x80004002`. Фейк переключён на `FakeXpsTarget`
(реальный `CLSID_XpsOMObjectFactory` + `CreatePackageWriterOnStream` в
наш HGlobal-стрим) — см. план §12. Константы `DocumentTarget.h` в
uuid.lib отсутствуют → `#include <initguid.h>` до header'а.

Эмпирическая проверка трейсом теста: GUID/riid трейсованы через
`win_log(WIN_LOG_TRACE)` в `GetPackageTarget`; трейc-подход сохранён.

## §10 п.9 — replay механика

По фактам A0 (п.1/2/5): TARGET-битмап B8G8R8A8 premultiplied → DrawImage
→ CopyFromBitmap → CPU_READ|CANNOT_DRAW → Map → построчная копия
(stride ≠ pitch). Machine создаёт свой `CreateDeviceContext` от того же
`ID2D1Device` (список device-scoped). Детерминизм двух replay —
проверен на пробе. **GO**.

## §10 п.10 — row_at мутабельность

Все строки клона EXACT сразу после `brd_print_layout_create` (полный
scan до done — срез 1), `visual_to_row` → `ensure_line` — no-op
(мерить нечего). Painter-лок покрывает весь доступ среза 2 (пул пока
отсутствует). **GO**.

## §10 п.11 — тест-инфра

`test_render_win32.c` — шаблон: собственный `main` (вызов `utest_main`)
→ **фильтры работают** (perf-тесты регистрируются с `--filter`); ловушка
memo («UTEST_MAIN в файле игнорирует фильтры») обходится самим шаблоном.
Связка `bred4_print_objs + bred4_render_diag_objs + bred4_log_test_objs`
— как у render-теста; skip-77 через `g_test_asset_missing` (helper
`ensure_machine`). **GO**; тест копирует custom-main шаблон.

## §10 п.12–14 — gate-пункты

`dumpbin /imports` (нет api-ms-win-core-winrt-*), /W4 /WX чистота
C++ TU, отсутствие утечки SDK-типов в `win_d2d_print.h` — проверяются
на шаге сборки (§11 п.5). Ожидание: как у пробы A3 — dxgi.dll в импортах
нет (QI от d3d11), d2d1/DWrite/d3d11 Vista/7-safe, WIC — windowscodecs
CoCreate (in Win7 SP1+ in-box), DocumentTarget-константы через uuid.lib.

## Дополнительно (находки аудита, не в исходном списке)

1. **CmdList в `target_free`**: kind-ветки уже разыскивают поля; ветка
   CmdList — `dc->SetTarget(NULL) → cl->Release() → dc->Release()`;
   `target_release` для Wic — no-op (заимствованный), для CmdList —
   вызывать `target_free` (своя память). Внесено в §4.
2. **COM-инициализация**: машина НЕ инитит COM сама (CoInitializeEx
   меняет режим квартиры пула); контракт — тред调用ателя инициализировал
   COM (UI/фронт; тест — main). Внесено в контракт job (§3).
3. **WIC-фабрика машины** — собственный `CoCreateInstance
   (CLSID_WICImagingFactory)`, не глобальный `g_wic` wrap'а
   ( Apartment-развязка; wrap-канвасы не умирают из-за печати).
4. **Пустой документ**: `page_count == 0` → paint страницы 1 рисует
   белый лист, footer нет (строгие границы row_at). Поведение
   задокументировано; фронт среза 3 серит пункты на пустых.
5. **max_w лэйаута** — `img_w + cell_w` (floor-геометрия может дать
   строку шире img_w на клетку); NO_WRAP — ширина только для
   natural-advances. Внесено в §5.3.
6. **Фильтры utest** — custom main (см. §10 п.11); в тесте НЕ
   использовать `UTEST_MAIN()`.
7. **`brd_print_build_row` принимает spans** — тесты №2 сравнивают
   build с эталоном ДО спанов (spans NULL), color-тест №9 идёт через
   paint+replay — seam остаётся узким.

Итог: критических находок нет; правки плана внесены (mono-NULL,
COM-контракт, порядок record, поля кластера, max_w, fейк-QI). План
готов к реализации.
