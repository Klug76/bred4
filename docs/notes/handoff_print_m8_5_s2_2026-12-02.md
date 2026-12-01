# Handoff: печать — M8.5 срез 2 (painter A5) сделан — 02.12.2026

Состояние на конец дня: **M8.5 срез 2 СДЕЛАНО** (plan → аудит →
реализация → gate; `win_d2d_print.{h,cpp}` + bridge/accessors + 12
тестов, fast 57/57, gate 58/58 + perf 3/3, импорт-аудит чист). Следующий
шаг — **срез 3 (WinRT frontend `win_print.{h,cpp}`)**. Этот handoff
заменяет `handoff_print_m8_5_s1_2026-12-01.md` целиком (там — контекст
проб и threading-решений; ниже — ссылки на документы). Пробы живут вне
git: `E:\cpp\work\print_probe1` (A), `E:\cpp\work\print_probe2` (B);
коммитятся только отчёты/планы.

## 1. Срез 2 — СДЕЛАНО (`37aefa3` painter + `2c1e230` memo + `54bf4de` PLAN)

- **План/аудит**: `plan_m8_5_print_painter_2026-12-01.md` (+§12 —
  результаты реализации), `audit_plan_m8_5_print_painter_2026-12-01.md`
  (14 пунктов против кода; правки: mono=NULL-syntax, порядок
  EndDraw→Close, COM-контракт, поля кластера, max_w лэйаута).
- **Реализация**: `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}`
  (машина без WinRT: D3D11 HW→WARP, SINGLE_THREADED factory1 + печатный
  `ID2D1Device` на задачу, command list на страницу, footer `N / M`,
  mono/color, спаны как контракт фронта, `std::mutex` лок на страницу —
  design §5.5); bridge `brd_d2d_cmdlist_target_create/close` (kind
  `CmdList` в `win_d2d_wrap.cpp`); core accessors
  `brd_print_layout_geom/line_bytes` (+`geom` в layout);
  `BrdDisplayCluster.first_cell/cells` (painter без doc-доступа — один
  кластерный источник с экраном); `render/win_edit_fonts.h` (общий
  k_base_fonts экран/печать); CMake: `bred4_print_objs` (без WinRT) +
  объекты в bred4 + `test_print_win32`.
- **Painter не трогает BrdDoc**: строки читаются accessor'ом клона
  (`brd_print_layout_line_bytes`), кластеры — `win_edit_glyphs_build`
  (тот же build, что экран); wrap-ряды кластерно выровнены (аудит §10.1),
  `all_simple` зеркалит `brd_grid.c:88` push_entry.
- **Тесты**: `tests/test_print_win32.c` — 12 кейсов (build-тождество с
  эталоном `win_edit_glyphs_build`, strict bounds + trailing-пустая
  строка, escape `×` dim, smoke пикселей/полос, footer toggle, partial
  last 4/3 полосы, determinism replay, mono vs color, job
  begin/add/close/cancel/reuse, null-аргументы). Окна нет; skip-77 при
  отсутствии стека.

## 2. Доказано реализацией (факты для среза 3 — `memo/facts-windows.md`, блок «Print painter M8.5 срез 2»)

- **Package target — не IStream**: `CreatePrintControl` запрашивает
  `IXpsDocumentPackageTarget` (riid `3b0b6d38-…` у GUID
  `ID_DOCUMENTPACKAGETARGET_MSXPS`; трейс в `GetPackageTarget`);
  `GetPackageTarget` вызывается уже внутри `CreatePrintControl` (writer
  создаётся на begin). GUID-константы `DocumentTarget.h` не в uuid.lib —
  `#include <initguid.h>` перед header'ом.
- **Фейк-таргет** — `FakeXpsTarget` на реальном in-box XPS-OM
  (`CLSID_XpsOMObjectFactory` → `CreatePackageWriterOnStream` в
  HGlobal-стрим): `Close` даёт честный OPC (`PK`, 44 928 байт / 3 стр.,
  ~15 КБ/стр.; add+close ~10–14 мс). Срез 3 может переиспользовать его
  для headless-проверок.
- **Cancel**: у `ID2D1PrintControl` Cancel нет — через package target
  (проба A2); модель — Cancel ломает job: `CancelStream` (делегат IStream)
  после Cancel отвечает `E_ABORT` на `Write` → `Close` фейлится; машина
  готова к следующему job'у сразу.
- **AA-нейтральность**: device context на D3D-бэкинге рисует ClearType
  по умолчанию — фринжи забивались в recorded runs и replay-битмап;
  и записывающий, и replay-контекст ставят
  `SetTextAntialiasMode(GRAYSCALE)` + `SetTextRenderingParams(NULL)`;
  **рейстеризация текста происходит в replay-контексте**, не при записи —
  AA-режимы должны совпадать для детерминизма (правило и для preview).
- **Статик импортов чист** (`dumpbin 14.51.36231`):
  api-ms-win-core-winrt-* / documenttarget.dll / XpsPrint / xpsservices /
  dxgi.dll отсутствуют в `test_print_win32.exe` и `bred4.exe`; WIC и
  XPS-OM — только `CoCreateInstance` (in-proc load).
- Ловушки цикла (коротко): дробные page dims дают AA-кайму fill-края
  листа в replay-битмапе `ceil(page)` (тесты — целые листы);
  trailing-пустая строка `…текст\n` — +1 печатный ряд; helper-функция не
  может звать utest-ASSERT (teardown — только макросы в теле теста);
  `MSYS_NO_PATHCONV=1 cmd /c` не совмещать с `//c`.

## 3. Production-документы (обновлены)

- **PLAN M8.5**: срез 2 помечен СДЕЛАНО с краткой выкладкой + указатели;
  срез 3 — описание WinRT-frontend'а без изменений.
- **FACTS** (`memo/facts-windows.md`): новый блок «Print painter M8.5
  срез 2 — production-факты» (9 фактов).
- **LOG** (`memo/log-windows.md`): запись 01/02.12 — срез 2.
- ARCHITECTURE §13 / REQUIREMENTS Т16 не менялись (раскладка совпала).

## 4. Threading-контракт (без изменений, срез 3 его реализует)

`design_print_threading_2026-12-01.md` §5: `PrintJobContext` на
shared_ptr (копия на входе колбэка), иммутабельный style (атомарная
замена), единый токен отмены (системный Cancel + content_version
mismatch + teardown), teardown по трём дверям, marshal через общую
очередь `WM_APP` с таймаутом, D2D SINGLE_THREADED + печать вне UI
(`Close` блокирующий ~10 с на 100 стр.). Painter API срез 2 уже
соответствует («лок на страницу», machine на задачу) — frontend звонит
machine из колбэков: `paint_page` в `MakePage`/`MakeDocument`,
`job_*` в `MakeDocument`, `content_version` mismatch → `Cancel` + тост.

## 5. Следующие шаги

1. **Срез 3 (WinRT frontend)** — `win_print.{h,cpp}` (стиль
   `win_dlg_system.cpp`): `IPrintManagerInterop::GetForWindow` →
   `ShowPrintUIForWindowAsync` (`IAsyncOperation<bool>`), source
   (`IPrintDocumentSource` + `IPrintDocumentPageSource` +
   `IPrintPreviewPageCollection`), preview через
   `IPrintPreviewDxgiPackageTarget::DrawPage` (ленивые `MakePage`),
   печать через painter machine (`CreatePrintControl`/`AddPage`/`Close`
   — срез 2 API). Опции до UI: A4 `put_MediaSize(IsoA4)`, тумблеры
   `CreateToggleOption` (B&W/numbers), диапазоны `PageRangeOptions`;
   MIDL-ловушки пробы B — `memo/facts-windows.md` блок «Print probe B».
   Рантайм-гейт Win7/нет фабрики; объекты `bred4_print_fe_objs`
   (архитектура §13); `File → Print` в меню (пустой документ — серые).
2. После среза 3: **Release + Asan гейты** (`gate.bat release`,
   `test.bat full Asan`) — по явному указанию автора (конец крупного
   этапа), затем GUI-приёмка печати автором (диалоги интерактивны,
   запуск exe — только по разрешению) и чек-лист тестера с физическим
   принтером; mac slice — отдельный этап (handoff mac без него не
   начинаем).

## 6. Артефакты и индекс

- Коммиты: `37aefa3` painter (14 файлов), `2c1e230` memo, `54bf4de` PLAN.
- План/аудит: `plan_m8_5_print_painter_2026-12-01.md` (§12 — итоги),
  `audit_plan_m8_5_print_painter_2026-12-01.md` (§10 п.8 — резолюция фейка).
- Дизайн threading: `design_print_threading_2026-12-01.md` (v2).
- Пробы: отчёты `print_probe_a_2026-12-01.md` (A0–A3),
  `print_probe_b_2026-12-01.md` (B0–B4); планы
  `plan_print_probes_2026-12-01.md` (§12 — решение);
  коридоры пробы вне git (`print_probe1`, `print_probe2`).
- Факты: `memo/facts-windows.md` — «Print probe A0 — D2D pitfalls»,
  «Print probe B», «Print painter M8.5 срез 2 — production-факты».
- Срез 1: `plan_m8_5_print_core_2026-12-01.md` (+аудит), коммит `0797dbf`.
