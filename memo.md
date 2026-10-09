# bred4 — технический журнал

## 2026-10-10 — Разведка наследия и оживление d2d_two_lines2

### Разведка (суб-агенты, English-отчёты сохранены в чате сессии)

**bred4_deprecated_prototype** (~9.7k LOC, C17 + один C++ wrapper, CMake, 96 utest-тестов):
- Причина провала: доверие дробным advance'ам DirectWrite для моноширинной сетки + полный
  `IDWriteTextLayout` всей строки на каждый видимый ряд на каждый кадр (убивает minified-файлы).
- Спасаемое: `flo_pool` (pool с двойными указателями: клиент держит `void**`, пул сам
  переписывает слот при перемещении блока; guard-страницы, ленивый commit/decommit,
  FLO_DEBUG_MODE=2 самотест при каждой дефрагментации; 9 тестов + бенч) — переносим как есть.
- Спасаемое: DESIGN.md (`E:\cpp\work\1\docs\DESIGN.md`, 1903 строки, журнал решений);
  bred4memo.txt (CP866, идея: сырые байты на строку + ленивый lenient-декод, на сохранение
  нетронутые строки пишутся как raw, WTF-8 сохраняет непарные суррогаты).
- Спасаемое: схема «принудительных ширин ячеек» (DESIGN.md:1837-1903): классификация кластеров
  по ИЗМЕРЕННОЙ ширине (`cells = max(1, round(w/cell_w))`), `span.width = cells*cell_w`,
  сегментный рендер с центрированием широких кластеров — проект игры, никогда не кодился.
- Спасаемое: fast/slow path (порог 0x1100), кластерный кэш на ряд с `content_version`,
  `GetClusterMetrics` (НЕ HitTestTextRange), ручное слияние RI-пар (флаги), каретка по
  trailing edge, vtable-шов рендерера, identity-96-DPI + ручное масштабирование в пикселях,
  undo без текста для ENTER/MERGE, коалесцирование DELETE_BACK назад, группы с range-аннотацией
  и ОДНИМ уведомлением на группу (профилированная O(n²) ловушка), рост max_line_width
  синхронно / усадка фоновым сканом с QPC-бюджетом, h_scroll в пикселях, goal_cell как доля ячейки.
- НЕ повторять: кастомный DrawGlyphRun-перехват advances при использовании DrawTextLayout
  для хит-теста (перекрытия); полный layout строки; N уведомлений на многострочную правку;
  strict UTF-8 → U+FFFD как единственный путь (теряем байты при сохранении).

**Сравнение d2d_two_lines (0) / 1 / 2:**
- (0) — демонстрация проблемы: один TextLayout на весь текст, дробные advance.
- (1) — успех: нарезка видимого окна (+запас), сетка `ClusterInfo{textPos,len,cols,gridX}`
  вне DirectWrite, кастомный `IDWriteTextRenderer` переписывает `glyphAdvances`/
  `glyphOffsets` (`newAdvances[first] = cols*cellW − Σ хвостовых advance`), кластерная карта
  рантайн-относительная (+textPosition!), cellW = 12×'M'/12 со снапом 1/3 px, NO_WRAP +
  SetIncrementalTabStop(0), EAW-таблица (частичная), лог 9.5 МБ доказывает 18→20 (CJK),
  24.71→20 (emoji). Минус: HwndRenderTarget → bitmap-emoji монохромные; SetDrawingEffect
  на кластер режет на 1-глифовые руны (16k рун) — в bred4 вешать на спаны.
- (2) — то же ядро + D3D11+DXGI flip+`ID2D1DeviceContext4`+`IDWriteFactory4` для цветных
  bitmap-emoji (`DrawColorBitmapGlyphRun`), COLR-слои, WARP-фолбэк, обработка потери
  устройства. Никогда не компилировался (см. ниже) — оживлён сегодня.

### Оживление d2d_two_lines2 (VS 18 2026, SDK 10.0.26100.0)

Сборка: cmake из `C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin`,
out-of-source в `d2d_two_lines2/build`. Правки (все минимальные, идея эксперимента не тронута):

1. `CMakeLists.txt`: `target_link_libraries` + `d3d11 dxgi dxguid` (было скопировано из
   варианта 1 без D3D — потому линковка и не дошла).
2. `CMakeLists.txt`: `target_compile_definitions` + `_WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006`
   — иначе SDK-хедеры прячут DWrite3/D2D1.3 типы за `#if NTDDI_VERSION >= ...` (дефолт TH1).
3. `d2d_wrap.cpp`: SDK-guard `_NTDDI_WIN10_RS2` → принимает и `NTDDI_WIN10_RS2`
   (подчёркнутые макросы удалены из новых SDK; это константа, достаточно defined-проверки).
4. `d2d_wrap.cpp`: guard dwrite_3.h → + `DWRITE_3_H_INCLUDED` (новое имя гарда в SDK 26100).
5. `d2d_wrap.cpp`: static_assert `D2D1_COLOR_BITMAP_GLYPH_SNAP_HINT` → `..._SNAP_OPTION`.
6. `d2d_wrap.cpp`: `DWRITE_GLYPH_IMAGE_FORMATS_BITMAP` (удалён из SDK) →
   `PNG|JPEG|TIFF|PREMULTIPLIED_B8G8R8A8`.
7. `d2d_wrap.cpp`: `TranslateColorGlyphRun` 9-арг (x,y отдельно) → новая 8-арг сигнатура
   с `D2D1_POINT_2F` origin; out-параметр напрямую `Enumerator1**` без reinterpret_cast.
8. `d2d_wrap.cpp`: `GetCurrentRun1` (метода больше нет) → `GetCurrentRun` (перегрузка
   Enumerator1 по типу аргумента).
9. `d2d_wrap.cpp`: COLR-ветка: несуществующий `DrawColorGlyphRun(origin,run,mode,brush,opts)`
   → стандартный паттерн: обычный `DrawGlyphRun` на слой с цветом слоя/paletteIndex.

Результат: `build/Release/d2d_two_lines.exe` собран, запущен, визуально оценён автором
(«отрисовка отличается незначительно» от варианта 1 — ожидаемо: цветные bitmap-emoji).
Вывод: эксперимент 2 в своё время бросили именно на этих ошибках API (main.obj был,
d2d_wrap.obj отсутствовал) — теперь это референс D3D-стека.

### Вопрос выбора стека (открыт, критерии автора)

- CPU: оба стека GPU; текстовый конвейер одинаков. Разница — путь Present: HwndRT = blt-модель
  (лишняя копия кадра в поверхность DWM), D3D11+flip = буфер напрямую композитору. Для
  событийно-перерисовывающегося редактора выигрыш скромный (заметен при непрерывном скролле).
- Подсветка: от стека НЕ зависит (кисти/DrawGlyphRun одинаковы). Решает батчинг спанов,
  не RenderTarget. Единственный цветовой бонус D3D-стека — bitmap/COLR-глифы (emoji).
- Требования: HwndRT — Win7+; DeviceContext — Win8+; полный цветной путь
  (DeviceContext4/Factory4/DrawColorBitmapGlyphRun) — Win10 1703+; SVG-глифы — 20H1
  (у нас фолбэк монохромом). При таргете «Windows 10» — беспроблемно.

## 2026-10-10 (2) — Решение по стеку и план-документы

**Решение автора:** база v1 — HwndRenderTarget, минимальная платформа снижена до
**Windows 7+**; D3D11/DXGI/DeviceContext4 — позже (этап M8), за vtable-швом рендерера,
включается по возможностям системы (цветные emoji).

Следствие для Win7: в `IDWriteTextLayout` нет автоматического fallback шрифтов (появился в
Win8.1) — свой выбор шрифта по диапазонам codepoint на уровне сегментации слайса (нам и так
нужна сегментация). Цветные bitmap-emoji в v1 недоступны принципиально (нужен
ID2D1DeviceContext4) — монохром через fallback-шрифт. PerMonitorV2-манифест на Win7
деградирует в системный DPI.

**Созданы план-документы (код не пишем, как договорились):**
- `docs/REQUIREMENTS.md` — структурированные требования из потока идей (v1/позже/нет).
- `docs/ARCHITECTURE.md` — слои, flo_pool, модель документа, сетка (coerced widths),
  рендер (HwndRT, identity 96 DPI), undo, скролл, split/DPI, тесты; открытые вопросы
  D1–D4 (бережное сохранение кривых байтов; UTF-32 vs UTF-16; simdutf; draggable split).
- `docs/PLAN.md` — дорожная карта M0–M8 с критериями приёмки + риски + стратегия тестов.
- `docs/research/prototype_salvage.md` — что спасать из прототипа / что не повторять.
- `docs/research/d2d_comparison.md` — сравнение трёх d2d-экспериментов.
- `docs/legacy/DESIGN_prototype.md` — копия журнала решений прототипа (1903 строки).
- `docs/legacy/bred4memo_utf8.md` — памятка автора, конвертирована из CP1251
  (первая попытка CP866 дала мошибкод; верная кодировка — CP1251).

Следующий шаг: M0 (каркас сборки и пустое окно) по `docs/PLAN.md`.

## 2026-10-10 (3) — Правила рабочей области

Создан `AGENTS.md` (корень bred4): проект — текстовый редактор; комментарии в коде только
на английском, по умолчанию их нет (должны доказать право на существование, лучшая
спецификация — код); SVN — репозиторий модифицирует только пользователь (при потере данных
просить revert); CMake брать из VS 18 Community
(`C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe`), в PATH его нет.
