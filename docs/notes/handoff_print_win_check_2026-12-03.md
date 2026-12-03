# Handoff: win-проверка после mac-слайса печати (2026-12-03)

Mac-слайс M0–M6 и долги Q4/Q5/F4/F6 закрыты на mac-машине. На Windows
не проверялись изменения общего слоя; прогнать гейт и два ручных
сценария.

## Что изменилось в общем коде

- `src/core/brd_print.c`: клон наследует `content_version` источника
  (Q7; `RelayoutKeepsSourceVersion`).
- `src/core/brd_print_spans.c`: перед сбором спанов страницы tier-A scan
  клона прогревается до последней строки (`brd_lex_scan_to`, чанки
  64 КиБ) — дальняя страница, запрошенная первой, больше не теряет
  цвет; тест `FarPageFirstSeesBlockComment`.
- `src/core/brd_glyphs.{h,c}`: `win_edit_glyphs` перенесён из
  `win32/render/` (F6), API `brd_glyphs_build`, `BrdDisplayCluster` без
  изменений; win-render/painter/tests и mac обновлены.
- mac-специфичное (`src/platform/mac/print/**`, `mac_vmem`,
  `AppController`/`SettingsStore`, Page Setup/accessory) на win не
  влияет.

## Windows-гейт

Из корня рабочей области:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

- `test_render_glyphs` — include/API после переноса;
- `test_print_win32` — 15/15 (spans из core);
- `test_brd_print` — 22/22 (версия клона + far-page);
- `gate.bat` — Debug 59/59 + perf 3/3 (ожидаемо; счётчики win не
  менялись).
- Release/Asan — только по указанию автора.

## Ручные сценарии (win)

1. **Правка до печати → смена бумаги в flyout**: документ изменить
   (версия > 0), открыть Print, сменить бумагу/orientation — preview
   должен перестроиться, не «Nothing to print»/NULL layout.
2. **Прыжок на дальнюю страницу с блочным комментарием**: 3000+ строк,
   `/*` с первой строки; открыть preview сразу на дальней странице —
   комментарий должен быть цветным (прогрев), страница 1 — тоже.
3. Реальный принтер (Q10): ColorSwitch, media list, hardware margins,
   landscape; Dummy PDF — только A4/фикс media.
4. GUI-приёмка win-печати (если ещё не закрыта): B&W/Page numbers,
   диапазоны, Save as PDF/MS Print to PDF.

## Ожидаемый результат

Кодовых регрессий нет; отличаться может только скорость первого
прыжка на дальнюю страницу (O(prefix) прогрев). Если win-тест дальнего
lex падает — сверить `brd_print_spans`/`brd_lex_scan_to`.
