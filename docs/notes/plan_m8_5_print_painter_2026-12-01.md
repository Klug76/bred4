# План M8.5 срез 2: painter (A5) — D2D print-машина без WinRT

Дата: 2026-12-01. Контекст: ARCHITECTURE §13 (раскладка), PLAN M8.5
(срез 2), threading-дизайн §5.5 (лок на страницу), отчёт Probe A
(A0 — command list → replay → PNG, A1/A2 — PrintControl/AddPage/Close),
факты `memo/facts-windows.md` («Print probe A0 — D2D pitfalls», п. 1–15).
Срез 1 СДЕЛАНО (`src/core/brd_print.{h,c}`), срез 2 = painter-склейка
БЕЗ WinRT и БЕЗ UI-слоёв.

## 1. Состав среза

1. `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` — печатная машина:
   device-стек на задачу, command list на страницу, painter поверх общих
   `win_edit_glyphs_build` + `brd_dw_draw_grid_text`, `CreatePrintControl`/
   `AddPage`/`Close` против абстрактного package target, in-memory fake
   target для тестов, replay страницы в BGRA-битмап (PNG-smoke без PNG),
   mono/color. Per-TU Win10-дефайны по образцу `win_d2d_wrap.cpp`.
2. `src/core/brd_print.{h,c}` — минимальное расширение: accessor байтов
   клона + геометрия layout (painter читает байты клона, не doc).
3. `src/platform/win32/render/win_edit_glyphs.{h,c}` — `BrdDisplayCluster`
   получает `first_cell`/`cells` (build их уже считает; painter рисует по
   клеткам без доступа к doc-карте). Аддитивно: экран не меняется.
4. `win_d2d_wrap.{h,cpp}` — recording-target: command list как
   `BrdRenderTarget` (kind `CmdList`), чтобы рисовать в список общим
   глифовым рендером.
5. `render/win_edit_fonts.h` — список базовых шрифтовых кандидатов в
   общем заголовке (один источник шрифтов экран/печать).
6. `tests/test_print_win32.c` — интеграционный тест (фактический D2D/D3D,
   без окон): build/page/job/mem-target/color.
7. CMake: `bred4_print_objs`, объекты в exe, тест `test_print_win32`.

Не в срезе: WinRT-frontend (срез 3), lex-спаны из клинта (параметр есть,
источник — срез 3), реальная бумага/margins (фронтенд), page range,
`brd_print_layout_line_bytes` выше среза 1, mac.

## 2. Ключевое решение: painter не трогает BrdDoc

Экранный painter строит срезы из grid-карты (`brd_grid_ensure_map_seeded`)
над doc. Печать читает **клон** через bytes-accessor, карта кластеров не
нужна: у `win_edit_glyphs_build` внутри уже есть полный кластерный проход
(`brd_cluster_next` — тот же источник клеток, что у grid-карты), он только
не выдавал наружу координаты. Расширяем выдачу (`first_cell`/`cells`) — и
painter строит `BrdGlyphCluster[]` (`left = first_cell * cell_w`, `cols =
cells`) чисто из bytes-accessor. Сверка с экраном держится на тождестве
функции: один build, один `brd_dw_draw_grid_text`, те же сабституции
(escape → `×` dim, show_invis=false — невидимые печатаются как контент).

Wrap-ряд — гарантированно кластерная граница, включая whitespace-конец
(`wrap_walk`: break-точки кладутся на границу кластера), так что
`[start_byte, end_byte)` — срез кластеров; `start_cell` = клетка первого
кластера (tab-стопы абсолютны к логической строке — cell_col в build
= `row.start_cell`, tab'ы совпадают с wrap-клетками).

## 3. Контракт `win_d2d_print.h` (pure C ABI, стиль win_d2d_wrap.h)

```c
/* win_d2d_print.h — C ABI over the D2D print machine (no WinRT). */

typedef struct BrdPrintMachine BrdPrintMachine;

typedef struct {
    BrdColor ink, dim, footer;   /* text / substitutions / footer    */
    const BrdColor *syntax;      /* style 2..N; may be NULL          */
    int             syntax_count;
} BrdPrintColors;

/* Lex span substitute (byte range -> style index); slice 3 fills it
 * from brd_lex_line_view on the clone; slice-2 tests pass synthetic. */
typedef struct {
    uint32_t byte_off, byte_len; /* line-relative byte range          */
    uint8_t  style;              /* drawn as syntax[style-2] (>=2)   */
    uint8_t  pad[3];
} BrdPrintSpanStyle;

typedef struct {
    float page_w, page_h;        /* DIPs (96/inch, A4 = 793.7x1122.5) */
    float img_l, img_t, img_r, img_b;   /* imageable rect, page DIPs  */
    BrdPrintStyle style;         /* immutable copy per page           */
    BrdPrintColors colors;       /* copied; palette outlives the call */
    const BrdPrintSpanStyle *spans;
    uint32_t span_count;
} BrdPrintPage;

/* Owns the task device stack: D3D11 (hardware, WARP fallback), D2D
 * factory (SINGLE_THREADED) + device, DWrite factory, WIC factory. */
BrdPrintMachine *brd_print_machine_create(void);
void  brd_print_machine_destroy(BrdPrintMachine *m);  /* NULL-safe */

/* Base font (same candidate list as the screen renderer) at `font_px`
 * DIPs; measures the cell metrics the frontend geometry needs
 * (columns = img_w/cell_w, footer band = line_h + 8 DIP, rpp =
 * body_h/line_h). int 0 on failure (font not found, no metrics). */
int   brd_print_machine_set_font(BrdPrintMachine *m, float font_px,
                                 float *out_cell_w, float *out_line_h,
                                 float *out_ascent);

/* One printed page: fresh command list, closed; NULL out on failure.
 * Page fill = white across the whole sheet; rows of `page` (1-based,
 * strict brd_print_row_at bounds) top-left at the imageable origin;
 * footer "N / M" in the reserved band when style.page_numbers. */
HRESULT brd_print_machine_paint_page(BrdPrintMachine *m,
                                     BrdPrintLayout *l, uint64_t page,
                                     const BrdPrintPage *p,
                                     BrdDCmdList **out_page);
void    brd_print_page_release(BrdDCmdList *page);   /* NULL-safe */

/* Smoke seam: replay a closed page into a premultiplied BGRA bitmap,
 * top-down rows, stride = w*4, scale 1 = page DIPs (96 dpi preview). */
typedef struct { uint8_t *data; uint32_t w, h, stride; } BrdPrintBitmap;
HRESULT brd_print_machine_replay_page(BrdPrintMachine *m,
                                      const BrdDCmdList *page,
                                      float page_w, float page_h,
                                      UINT32 scale, BrdPrintBitmap *out);
void    brd_print_bitmap_free(BrdPrintBitmap *b);    /* NULL-safe */

/* Print job against a package target (frontend A passes the real
 * IPrintDocumentPackageTarget via QI; tests pass the memory target).
 * raster_dpi — print-control property (probe default 300). A job is
 * begin → add_page× → close; Cancel is non-blocking; Close afterwards
 * fails with the cancel code (probe A2: 0x8007003F). The CALLING THREAD
 * must have COM initialized (UI thread — frontend's duty; pool — MTA;
 * tests — CoInitializeEx in main). */
HRESULT brd_print_job_begin(BrdPrintMachine *m, IUnknown *package_target,
                            float raster_dpi);
HRESULT brd_print_job_add_page(BrdPrintMachine *m, BrdDCmdList *page,
                               float page_w, float page_h);
HRESULT brd_print_job_close(BrdPrintMachine *m);   /* blocking */
void    brd_print_job_cancel(BrdPrintMachine *m);  /* non-blocking */

/* In-memory package target: GetPackageTargetTypes {MSXPS, OPENXPS},
 * GetPackageTarget → IStream (HGLOBAL), Cancel sets a flag. Slice-2
 * tests only; harmless if a future "print to memory" uses it. */
HRESULT brd_print_mem_target_create(IUnknown **out);
HRESULT brd_print_mem_target_data(IUnknown *target,
                                  const uint8_t **out_bytes, size_t *out_len);
bool    brd_print_mem_target_cancelled(IUnknown *target);

/* Diagnostic seam (tests): the exact row build the body painter uses —
 * display clusters + display text for `index` of `page`, style spans
 * applied. 0 past the end. Capacity contract as win_edit_glyphs_build:
 * 0 return = too small out. */
uint32_t brd_print_build_row(BrdPrintLayout *l, uint64_t page, uint32_t index,
                             const BrdPrintSpanStyle *spans, uint32_t span_count,
                             uint16_t *out16, uint32_t out16_cap,
                             BrdDisplayCluster *out, uint32_t max);
```

`brd_print_build_row` — единственная тест-развязка painter'а; производственный
путь тот же `build_row` внутри `paint_page`.

## 4. `win_d2d_wrap` дополнения (recording target)

```c
typedef struct ID2D1Device      BrdD2DDevice;
typedef struct ID2D1CommandList BrdDCmdList;

/* Command-list record target: SetTarget(list) once; begin/end bracket
 * the recording (EndDraw does NOT close the list). */
HRESULT brd_d2d_cmdlist_target_create(BrdD2DDevice *dev, BrdRenderTarget **out);
HRESULT brd_d2d_cmdlist_target_close(BrdRenderTarget *rt, BrdDCmdList **out);
/* rt is released either way; the list is closed and AddRef'd to caller. */
```

- `BrdRenderTarget` + kind `CmdList`: держит `ID2D1DeviceContext` (создан
  от `dev`) и command list; `base = d2d_ctx`. `brd_d2d_target_color` →
  false (color-глифы в печати v1 не рисуем), begin_draw/end_draw — как у
  остальных (для WIC/D3D их семантика не меняется), fill/clear/brush —
  через `base`, общие.
- Деструктор kind-специфичный: `d2d_ctx->SetTarget(NULL)`, `cl->Release()`,
  `d2d_ctx->Release()`.
- Всё рисование строк идёт через `brd_dw_draw_grid_text(rt, …)` —
  `GridGlyphRenderer::g_target = rt->base` (контекст с target=command
  list), глифовый источник один (архитектура §13).

## 5. Реализация painter'а (`win_d2d_print.cpp`)

### 5.1 Device-стек машины

1. `D3D11CreateDevice(HARDWARE, BGRA_SUPPORT)` → fallback `WARP` (проба);
   оба промаха → NULL (лог + тест skip 77).
2. `D2D1CreateFactory(SINGLE_THREADED, ID2D1Factory1)` — своя фабрика
   машины (долгоживущая экранная не трогается, threading §5.5).
3. QI `IDXGIDevice` → `factory1->CreateDevice` — печатный `ID2D1Device`
   **на задачу**; `CreateDeviceContext(NONE)` по требованию.
4. `DWriteCreateFactory(SHARED, IDWriteFactory)` + WIC
   `CoCreateInstance(CLSID_WICImagingFactory)`.
5. Lock-примитив: `std::mutex` m_lock — держится на страницу
   (paint_page: рисование + Close списка; job_add_page; job_close) и на
   SetFont (метрики). Дизайн §5.5: лок на страницу, Close под мьютексом.

### 5.2 Шрифты и метрики

- `set_font(font_px)`: `brd_dw_pick_font_family(dwf, k_base_fonts, N)`
  (список из `render/win_edit_fonts.h` — тот же, что у экрана) →
  `brd_dw_create_text_format` → `brd_dw_measure_cell` (cell_w/line_h) +
  `measure_ascent`. Метрики в DIP-масштабе (формат создан на font_px DIP,
  контексты DPI 96 — px == DIP).
- Формат NO_WRAP; табы не настраиваем (tabs laid out by cell map —
  глифам форсируется grid-advance).

### 5.3 paint_page

```
lock
rt = cmdlist_target_create(dev)
brushes: white (страница), ink, dim, footer, syntax[0..n) — создаются на rt
begin_draw(rt)
fill_rect(rt, 0, 0, page_w, page_h, white)                 /* лист */
for index = 0; ; index++:
    if (!brd_print_row_at(l, page, index, &row)) break     /* strict */
    bytes = brd_print_layout_line_bytes(l, row.line)       /* accessor */
    slice = [row.start_byte, row.end_byte)
    build_row(l, page, index, spans, span_count, u16, cap16, cl, capcl)
    all_simple = mirror-правило deriv (см. §5.4)
    layout = brd_dw_create_text_layout(dwf, u16, u16_len, fmt, img_w, line_h)
    draw: brd_dw_draw_grid_text(rt, layout, origin_x = img_l,
          baseline = row_y + ascent, ink/dim/syntax-щётки, clusters, …,
          cell_w, all_simple, clip_top = row_y, clip_h = line_h)
    row_y = img_t + index * line_h
end_draw(rt)  →  hr (провал EndDraw → release rt, FAIL, список не закрываем)
cmdlist_target_close(rt, out_page)     /* Close списка */
brd_d2d_target_release(rt)
unlock
```

- **Строки**: `row_y` считается от `img_t`; `index` не ограничен вручную —
  `brd_print_row_at` сам отсекает `index >= rows_per_page` и остаток
  ceil последней страницы (строгие границы среза 1). Все строки клона
  EXACT после create (полный замер) — `visual_to_row`/`row_at` не меряют
  ничего заново, painter-лок полностью покрывает единственный доступ.
- **max_w лэйаута строки** = `img_w + cell_w` (columns·cell_w может
  выступать за img_w на десятки DIP при floor-геометрии; NO_WRAP — ширина
  на shape не влияет).
- **Footer** (`style.page_numbers` && page_count > 0): текст `"%llu / %llu"`
  (N=page, M=brd_print_page_count), ASCII → кластеры 1 клетка строим
  инлайн (digits — plain), `origin_x = img_r − len*cell_w`, baseline =
  `img_b − line_h + ascent` (полоса последняя, 8 DIP-запас под базовой).
  Полоса **резервируется геометрией фронта всегда** (ARCHITECTURE §13);
  painter рисует текст только при включённом тумблере.
- **Монохром**: при `style.monochrome` painter передаёт
  `syntax = NULL, syntax_count = 0` — `cluster_brush` уже падает к ink
  для style ≥ 2 (проверено по коду), отдельный массив не нужен. Цвет:
  palette из `colors.syntax` (синт-щётки создаются на rt страницы).
- **Спаны**: binary search по byte_off + пометка `cluster.style` перекрытых
  кластеров (правило `apply_lex_styles`; span.style кладётся как есть —
  фронт передаёт уже kind+1).
- brush-объекты на rt создаются на страницу (probe делал так же);
  щётки не переживают rt.

### 5.4 build_row и all_simple

- Единый внутренний `build_row` (используется и paint_page, и тест- seam):
  буферы u16/cl — machine scratch (растущие векторы), caps: `u16_cap =
  slice_len + 16`, `cl_cap = slice_len` (build вернёт 0 при нехватке —
  не должно случаться: u16 ≤ байт кластера, clusters ≤ байт → вернёт
  ровный результат; аудит проверит).
- `all_simple` зеркалит `brd_deriv` `push_entry` (brd_grid.c:88):
  каждый кластер `kind == BRD_CLUSTER_NORMAL && cells == 1 && cp < 0x1100`;
  по display-кластерам: kind NORMAL, cells==1, первый u16 < 0x1100,
  comp_count == 0. Ноль кластеров → NOT simple (пусто — рисовать нечего,
  draw не вызывается).

### 5.5 Job: PrintControl/AddPage/Close

- `job_begin(target_unk, raster_dpi)`: QI `IPrintDocumentPackageTarget`;
  props `{D2D1_PRINT_FONT_SUBSET_MODE_DEFAULT, raster_dpi, SRGB}` →
  `dev->CreatePrintControl(wic, target, &props)`.
- `job_add_page(cl, page_w, page_h)` → `AddPage(cl, SizeF(w,h), nullptr)`
  (сигнатура подтверждена по пробе: tag1 NULL, tag2 — C++-дефолт).
- `job_close` → `Close()` (блокирующий — контракт среза 3: вызов вне
  UI-потока). `job_cancel` → `Cancel()` (неблокирующий). Ошибки — HRESULT
  в поле машины + лог.
- Порядок записи страницы (проба record_page): SetTarget(cl) → BeginDraw →
  рисование → EndDraw → `cl->Close()` (порядок аудирован: Close ПОСЛЕ
  EndDraw; SetTarget(NULL) — в релизе CmdList-target).
- Повторный job: begin после close/cancel пересоздаёт print control;
  старый отпускается.

### 5.6 Mem target (fake)

- COM-класс `MemPrintTarget : IPrintDocumentPackageTarget` (refcount);
  `GetPackageTargetTypes` → `{ID_DOCUMENTPACKAGETARGET_MSXPS,
  ID_DOCUMENTPACKAGETARGET_OPENXPS}`; `GetPackageTarget(guid, riid)` →
  **QI внутреннего IStream по запрошенному riid** (CreateStreamOnHGlobal);
  провал → лог GUID/riid (эмпирическая развязка: какие GUID/riid реально
  запрашивает print control — увидим трейсом в тесте); `Cancel` → флаг.
- `mem_target_data`: после Close — Seek(0) + Read всех байтов в буфер
  fake'а; тест читает len > 0. Магию пакета не asserts'им (nonEmpty +
  успешный второй job), первые байты логируем для отчёта.

### 5.7 Replay (PNG-smoke без PNG)

По фактам A0: DrawImage на TARGET-битмапе B8G8R8A8 (premultiplied), затем
CopyFromBitmap в CPU_READ|CANNOT_DRAW, Map, построчная копия (stride ≠
pitch), Unmap. Replays детерминированы (проба: байт-в-байт). Machine dc
от того же `ID2D1Device`, что command list.

### 5.8 Страница → бумага (константы)

- Размер страницы: DIP 96/inch (A4 = 210/25.4*96; Letter = 8.5*96 и т.п.)
  — приходят в `BrdPrintPage` от фронта (срез 3: DEVMODE/PrintPageDescription).
- `AddPage` page dims = page W/H DIPs (probe A1/A2).
- Белая подложка — весь лист (probe record_page).

## 6. `brd_print.h` расширение

```c
BrdPrintGeom brd_print_layout_geom(const BrdPrintLayout *l);
/* Line bytes of the private clone (line-relative, no EOL); {NULL,0}
 * outside. Painter-side accessor: builds rows without doc access. */
BrdLineBytes brd_print_layout_line_bytes(const BrdPrintLayout *l, int line);
```

- Структура layout дополняется `BrdPrintGeom geom` (копия на входе;
  immutability как у остальных полей). Аудит среза 1 (§7) прямо
  планировал accessor на срез 2 — «в срезе 1 не добавляем».
- Обе функции const-безопасны (как brd_print_row_at — не const по
  факту ensure_line; line_bytes — чистое чтение).

## 7. `win_edit_glyphs` расширение

```c
/* BrdDisplayCluster += */
uint32_t first_cell;   /* absolute cell of the cluster (line axis) */
uint32_t cells;        /* grid cells the cluster occupies          */
```

- `win_edit_glyphs_build` заполняет оба (внутри уже есть `cell`/`c.cells`
  — просто копия). Экранный рендер поля не читает (спаны приходят из
  grid-карты); тесты render_glyphs аддитивны.
- Мотивация: painter обязан иметь ровно один кластерный источник —
  build — и рисовать по клеткам, не дублируя проход.

## 8. CMake

- `BRED4_PRINT_SOURCES = src/platform/win32/d2d_com/win_d2d_print.cpp`;
  `add_library(bred4_print_objs OBJECT …)` + include src +
  `bred4_warnings_as_errors` (как bred4_render_objs). Per-TU Win10-дефайны
  — в самом .cpp (копия блока win_d2d_wrap.cpp: `_WIN32_WINNT=0x0A00`,
  `NTDDI 0x0A000007`), НЕ через CMake.
- exe: `+ $<TARGET_OBJECTS:bred4_print_objs>` в bred4 (WinRT-объекты
  срез 3 позже; painter сам WinRT не тянет).
- Тест:
  ```cmake
  add_executable(test_print_win32 tests/test_print_win32.c ${VMEM_SRC}
    $<TARGET_OBJECTS:bred4_print_objs>
    $<TARGET_OBJECTS:bred4_render_diag_objs>   /* record-режим глифов */
    $<TARGET_OBJECTS:bred4_log_test_objs>)
  target_link_libraries(test_print_win32 PRIVATE bred4_core_test bred4_glyphs_test
    d2d1 dwrite d3d11 dxgi dxguid windowscodecs ole32 uuid)
  target_compile_definitions(test_print_win32 PRIVATE WIN_LOG_TEST FLO_DEBUG_MODE=2)
  add_test(... TIMEOUT 120 LABELS "fast;win32" SKIP_RETURN_CODE 77)
  ```
- render-тесты Win7-VM печать не линкуют (объекты добавлены только в exe
  и отдельный тест — требование §13 соблюдено).
- Проверка линковки: painter не должен добавлять WinRT-импорты —
  `dumpbin /imports test_print_win32.exe` — api-ms-win-core-winrt-* нет.

## 9. Тесты (`tests/test_print_win32.c`)

Стиль test_render_win32: UTEST + собственный main с asset_exit_code;
окно не создаётся; D3D/WARP без HWND. `ensure_machine()` — при провале
`g_test_asset_missing = true` + return (skip 77), т.к. D2D 1.1/D3D11
может отсутствовать.

1. `metrics_after_set_font` — font_px 15: cell_w > 0, line_h ≥ cell_w,
   ascent ∈ (0, line_h]; повторный set_font — те же метрики.
2. `build_row_matches_glyphs_build` — doc с ASCII/CJK/табами/escape-байтами
   (например "ab\t你好 «invalid bytes»") × wrap-геометрия (columns 24,
   rpp 4): для каждой (page,index) по brd_print_row_at — кластеры build_row
   побитово == win_edit_glyphs_build(accessor slice, tab, start_cell,
   show_invis=false); `first_cell` монотонен, `cells` > 0.
3. `build_row_strict_bounds` — 7 строк × rpp 3: page 3 index 0 ok,
   index 1 → 0; page 4 → 0; последняя строка документа на последней
   странице end_byte == len (по accessor).
4. `escape_dim_policy` — doc с невалидными UTF-8 байтами: кластер escape
   (`kind == BRD_CLUSTER_ESCAPE`), dim 1, u16 0x00D7; build_row ==
   screen-reference (тот же build — тождество, охраняет дрейф painter'а).
5. `paint_page_smoke` — A4-геометрия + 1" inset: paint 1 стр → cl != NULL;
   replay @1: весь лист белый; в imageable есть ink-пиксели; ВНЕ
   imageable ink-пикселей нет; footer-текст ink при page_numbers.
6. `paint_page_footer_toggle` — page_numbers=false: footer-полоса пуста
   (пиксели white); body тот же.
7. `paint_page_partial_last` — rpp известен геометрией (7 строк, rpp 3):
   page 3 build_row index 1 = 0; replay: ink-ряды == 1 полоса строки.
   (косвенно через подсчёт ink-строк, без хардкода пикселей)
8. `replay_deterministic` — replay одной страницы ×2 → memcmp 0.
9. `mono_vs_color` — спаны по строке (style 2): mono=true → пиксели
   строки = ink; mono=false → есть пиксели, не равные ink (синт-цвет).
   Bit-scanning по банду строки (не по всему листу).
10. `job_close_produces_bytes` — 3 страницы: paint → begin(mem,300) →
    add_page×3 → close OK → `mem_target_data` len > 0; Cancel-флаг false;
    вторая задача после reset-цепочки (begin/add/close) работает.
11. `job_cancel_fast` — begin → add ≥1 → cancel → close FAILED (док.
    коды A2: 0x8007003F/0x8899002B — проверяем FAILED, не конкретный код)
    → машина пригодна для нового job.
12. `invalid_args_null` — paint(NULL l|p) → FAILED; build_row(NULL) → 0;
    add_page без begin → FAILED; begin(NULL target) → FAILED;
    destroy(NULL) no-op.
13. Тайминги (не блокирующий) — log мс на paint+replay страницы в выводе
    (без ASSERT).

Asset-зависимостей нет — файл `test_print_win32` не требует BRED4_TEST_ASSETS_DIR.

## 10. Аудит (что проверить против кода/проб)

1. `wrap_walk` break-точки — только границы кластеров (включая
   whitespace-конец); `visual_to_row` end_byte == длина строки на
   последнем ряду.
2. `push_entry` all_simple правило (cells==1, NORMAL, cp<0x1100) —
   mirror по display-кластерам эквивалентен; comp_count==0 для 1-cell.
3. `brd_dw_draw_grid_text` контракт: `left` относительно origin_x,
   `text_pos` относительно сегмента u16 (у нас сегмент = вся строка →
   text_pos = u16_off), clip_top/clip_h — что режут.
4. `BrdGlyphCluster.style/dim/comp_*` копирование из BrdDisplayCluster —
   сверить с fill_draw_cl (экранный путь) на тождество полей.
5. `win_edit_glyphs_build` capacity: возврат 0 при нехватке — caps u16
   `slice_len + 16` и clusters `slice_len` действительно всегда
   достаточны (escape: 1 u16 на кластер + sesc-продолжения ≤ байт/кластер;
   CJK: 2 u16 на байт ≤ 4 байт).
6. `BrdDisplayCluster` после добавления полей: падение размера,
   выравнивание, все потребители (RowCache slice_cl, test_render_glyphs).
7. AddPage сигнатура (D2D1_TAG* аргументы — NULL?), порядок
   EndDraw → cl.Close → AddPage по пробе.
8. Fake target: какие GUID/riid запрашивает ID2D1PrintControl у
   GetPackageTarget — эмпирическая проверка трейсом теста.
9. Replay механика: TARGET|CANNOT_DRAW опции, Map флаги, копирка per-row,
   premultiplied BGRA; device-same-dc ограничение командного списка.
10. `brd_print_row_at` mutable semantics (ensure_line может мерить строку)
    — paint под локом, клона никто другой не трогает в срезе 2.
11. Тест-инфра: WIN_LOG_TEST-объекты + diag-объекты совместно линкуются
    (как test_render_win32); SKIP 77-механика через g_test_asset_missing.
12. `dumpbin /imports` после сборки: нет api-ms-win-core-winrt-*.
13. Warnings: /W4 /WX в C++ TU — fake-класс COM-методы, WIC-инклуды,
    DocumentTarget.h не дают шумных предупреждений.
14. Хедер-зависимости painter'а: wincodec.h/DocumentTarget.h — чисто C++
    TU, не протекают в .h.

## 11. Порядок работ

1. Этот план → аудит (проверка §10 против кода, правка плана).
2. `brd_print` accessors + `win_edit_glyphs` поля + `win_edit_fonts.h` +
   `win_d2d_wrap` cmdlist-target; `build.bat Debug` зелёный.
3. `win_d2d_print.{h,cpp}` + CMake; собрать.
4. `tests/test_print_win32.c`; `test.bat fast` зелёный (включая
   test_render_win32/test_render_glyphs — аддитивные правки).
5. `dumpbin /imports test_print_win32.exe` (WinRT-аудит среза).
6. Гейт Debug (`gate.bat`), коммит, лог в `memo/log-windows.md`.

Выход среза 2: painter готов к срезу 3 (frontend B зовёт machine API
из PrintJobContext; page/jobs API не изменится).

## 12. Результат реализации (02.12, все 12 кейсов зелёные, gate 58/58)

- **Статик импортов** (`dumpbin /imports`): test_print_win32.exe и
  bred4.exe — ни одного `api-ms-win-core-winrt-*`, documenttarget.dll,
  XpsPrint/xpsservices, dxgi.dll в таблицах нет; WIC и XPS-OM ходят
  через `CoCreateInstance` (ole32) — DLL грузятся in-proc в runtime.
- **Пакет-таргет — не IStream**: `CreatePrintControl` запрашивает у
  target'а `IXpsDocumentPackageTarget` (riid
  `3b0b6d38-…`, GUID `ID_DOCUMENTPACKAGETARGET_MSXPS`), трейсом в тесте.
  Мем-фейк отвечает реальным in-box XPS-OM: CoCreateInstance
  `CLSID_XpsOMObjectFactory` → `CreatePackageWriterOnStream` в наш
  HGlobal-стрим → после `Close` честный OPC-пакет (head `PK`,
  44 928 байт на 3 страницы, ~15 КБ/стр.) — добавление `FakeXpsTarget`
  вместо стрим-QI (п. 8 аудита закрыт).
- **Отмена на фейке**: print control не опрашивает таргет сам; работает
  модель пробы A2 — Cancel ломает writer. `CancelStream` (делегат IStream
  поверх HGlobal) после Cancel каждый `Write` отвечает `E_ABORT` →
  `Close` фейлится; машина пригодна для следующего job'а.
- **AA-нейтральность**: контексты записи и replay переводятся в
  `D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE` — ClearType-фринжи (D3D-контексты
  AA'ятся ClearType по умолчанию) иначе попадают в recorded glyph runs
  и в replay-битмап (mono-тест ловил 169 «синих» пикселей).
- **Байт-границы листа**: replay-битмап `ceil(page)` — дробные page dims
  давали AA-кайму fill-по-краю листа (все 302 «вне imageable» пиксели
  были каймой правого/нижнего края); тестовые страницы — целые DIP.
- **Trailing-пустая строка**: документ `…текст\n` имеет пустую
  последнюю строку → +1 печатный ряд (правило пустоты строки — только
  «весь документ пуст»); тесты сведены к строкам без хвостового \n или
  к честному rows+1.
- Тайминги: paint+replay страницы ~1.4–10 мс; job add+close 3 страниц
  ~10–14 мс (в лог теста, не блокирующие пороги — приёмка среза 3).
