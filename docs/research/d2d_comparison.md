# Разведка: сравнение d2d_two_lines / d2d_two_lines1 / d2d_two_lines2

Три эксперимента отрисовки одного и того же демо (ASCII + табуляция + CJK `你好` +
emoji `🚀`) через Direct2D/DirectWrite.

| Вариант | Техника | Таргет / фабрики | Контроль ширин | Emoji/CJK | Статус |
|---|---|---|---|---|---|
| d2d_two_lines | Один `IDWriteTextLayout` на весь текст + `DrawTextLayout` (ENABLE_COLOR_FONT) | HwndRenderTarget, `IDWriteFactory` | Нет (естественные дробные advance) | Авто-fallback, ширины неверные | Демо проблемы (~200 LOC) |
| d2d_two_lines1 | Per-line слайс + кастомный `IDWriteTextRenderer`, advance/offset на сетку | HwndRenderTarget, `IDWriteFactory2` | cellW = 12×'M'/12, снап 1/3 px; EAW-колонки (1/2); табы до стопа | Авто-fallback + принудительный 2-ячеечный advance; bitmap-emoji монохромные (документированный лимит HwndRT) | **Успех, доказан логом 9.5 МБ** (~1050 LOC, exe + лог) |
| d2d_two_lines2 | Та же сетка; D3D11+DXGI flip + `ID2D1DeviceContext4` | `ID2D1Factory1`/Device, `IDWriteFactory4` | Как в (1) | + цветные bitmap-emoji (`DrawColorBitmapGlyphRun`); SVG нет | Эксперимент; **никогда не компилировался** (брошен на ошибках API), оживлён 2026-10-10 |

## Ключевые элементы алгоритма d2d_two_lines1 (ядро для bred4)

1. **Слайсинг**: в `CreateTextLayout` уходит только видимый диапазон колонок + `kSliceMargin`
   (4 кластера) — скролл 10K-символьной строки не касается DirectWrite сверх видимого.
2. **Сетка вне DirectWrite**: `ClusterInfo {textPos, textLen, cols, gridX}` на UTF-16-кластер;
   `gridX = (col − scrollCols) * cellWidth`.
3. **Принудительный advance** в `DrawGlyphRun`: для каждого кластера
   `newAdvances[first] = cols*cellWidth − Σ(advance хвостовых глифов кластера)`; хвостовые
   глифы сохраняют естественные advance (шейпинг комбинирующих не ломается); все
   `glyphOffsets` обнуляются; origin раны = `originX + firstCluster.gridX`, снап 1/3 px.
4. **Ловушка clusterMap**: `clusterMap[i]` рана относителен — обязательно
   `+ glyphRunDescription->textPosition` (иначе «все символы ссыпаются к левому краю»).
5. **Метрики**: cellW = 12×'M' со снапом 1/3 пикселя (`SNAP_CELL_TO_INT_PIXELS 0`,
   рекомендуется — сохраняет 3 фазы ClearType); lineHeight/baseline — пробный layout `"Mg"`
   + `GetLineMetrics`. `GetDesignGlyphMetrics` не используется.
6. **Формат**: NO_WRAP + `SetIncrementalTabStop(0)` — иначе собственные табы/перенос DWrite
   ломают математику колонок; рецепт отключения лигатур (Cascadia/Fira) через
   `IDWriteTypography` (liga/clig = 0) в комментариях.
7. **ClearType-колбэки**: `IsPixelSnappingDisabled = FALSE` (критично), трансформация от RT,
   `GetPixelsPerDip = dpiX/96`.
8. Лог-доказательство: CJK 18→20, emoji 24.7148→20, Consolas 9.89648→10; каждый origin
   ровно на `8 + col*10`; kerning-оффсеты (`origOffX=-1`) обнуляются.

## Чем отличается (2) и что из него берём (M8)

- Стек: D3D11 (`BGRA_SUPPORT`, hardware→WARP) + `IDXGISwapChain1` FLIP_DISCARD/2 буфера +
  `ID2D1Bitmap1` из DxgiSurface; полный device-lost (`D2DERR_RECREATE_TARGET` /
  `DXGI_ERROR_DEVICE_REMOVED` на ResizeBuffers); `Present(0,0)`.
- Цветные глифы: `IDWriteFactory4::TranslateColorGlyphRun` (список форматов
  TRUETYPE|CFF|COLR|SVG|PNG|JPEG|TIFF|PREMULTIPLIED) → `IDWriteColorGlyphRunEnumerator1`
  → по формату: bitmap → `DrawColorBitmapGlyphRun`; COLR → обычный `DrawGlyphRun` с цветом
  слоя/paletteIndex; SVG → монохром (нужен DeviceContext6/20H1).
- 2026-10-10: оживлён под SDK 26100 (9 правок: линковка d3d11/dxgi/dxguid; NTDDI_VERSION=RS5;
  переименования `NTDDI_WIN10_RS2`, `DWRITE_3_H_INCLUDED`, `SNAP_HINT→SNAP_OPTION`;
  `BITMAP→PNG|JPEG|TIFF|PREMULTIPLIED_B8G8R8A8`; 8-арг `TranslateColorGlyphRun`;
  `GetCurrentRun1→GetCurrentRun`; COLR через обычный DrawGlyphRun). Детали — `memo.md`.
  Собран, запущен, визуально оценён автором («отрисовка отличается незначительно» —
  цветные bitmap-emoji).

## Выводы для bred4

1. Ядро рендера — алгоритм (1): слайсинг + собственная сетка + принудительные advance'ы.
2. Улучшения относительно (1): полная EAW-таблица (в (1) частичная — ambiguous едут);
   эффекты на цветовые **спаны**, не на кластеры (лог (1): 16k одноглифовых рун из-за
   per-cluster SetDrawingEffect — режет батчинг).
3. (2) — источник D3D-бэкенда M8; его вывод: CPU-выигрыш flip-модели скромный (Present-путь),
   подсветка от стека не зависит; единственный визуальный выигрыш — цветные emoji. Поэтому
   база v1 — HwndRenderTarget (Win7+), D3D — опционально позже (решение 2026-10-10).
