# Аудит плана M7 (glyph-policy builder в core)

Дата: 2026-12-03. Объект: `plan_glyphs_core_2026-12-03.md`. Проверено по
коду (`win_edit_glyphs.{h,c}`, все call sites, CMake-цели, policy-скрипты).

## Вердикт

**GO.** Перенос механический; зависимостей от Win32 нет. Единственные
риски — include-пути и непроверяемый здесь Windows `/WX`; закрываются
win-гейтом после мержа.

## Проверено

- `win_edit_glyphs.c` включает только `win_edit_glyphs.h`, `core/brd_grid.h`,
  `core/brd_invis.h`, `core/brd_sesc.h`, `<string.h>`; платформенных
  заголовков нет. `core_pure` пройдёт.
- `win_edit_glyphs.h` включает `core/brd_cluster.h`; `BrdDisplayCluster`
  — чистый C-контракт.
- Call sites (без `test_edit_replay_data.c`): `win_edit_renderer_d2d.c`,
  `win_d2d_print.{h,cpp}`, mac bridging `bred4core.h`, mac
  `RowSource.swift`/`PrintPainter.swift`, `test_render_glyphs`,
  `test_print_win32`, `test_render_mac.swift`, `test_print_mac.swift` —
  20 вызовов, все по имени `win_edit_glyphs_build`.
- CMake: единственный источник — строки 479/483 (`bred4_glyphs`,
  `bred4_glyphs_test`); target-имена менять не нужно. Include-каталог
  `src` уже доступен и win-, и mac-целям, и тестам.
- `test_edit_replay_data.c` содержит исторические строки с путём
  `src/platform/win32/render/win_edit_glyphs.c` — это данные истории,
  не код; не трогать.
- `archive/**`, старые `docs/notes/**` с прежним путём — исторические,
  не править; обновить только `ARCHITECTURE` §13/§6 (актуальная
  раскладка) и handoff/план F6.
- Asan-дерево собирает `test_render_glyphs` (C, без Swift); имя/путь
  источника поменяются — цель останется.

## Замечания к реализации

1. Переименование делать одним именем `brd_glyphs_build`; `BrdDisplayCluster`
   не переименовывать (двойное изменение API не нужно).
2. `git mv` сохраняет историю файла; старый каталог
   `src/platform/win32/render/` остаётся с renderer-файлами.
3. После `git mv` в `brd_glyphs.c` include `"brd_glyphs.h"` (или
   `"core/brd_glyphs.h"` — выбрать один стиль; в core принят
   относительный `"..."` для своего заголовка).
4. `win_d2d_print.h` — C-ABI для win_print.cpp; include core-заголовка
   не меняет ABI.
5. Windows-гейт обязателен: `test_render_glyphs`, `test_print_win32`,
   `test.bat fast`, `gate.bat`; здесь проверить нельзя.

## Правки плана

- Добавить в §3 `docs/ARCHITECTURE.md` §13 (строка файловой раскладки
  `render/win_edit_glyphs`) и §6 (glyph-policy путь).
- В §5 явно: win-гейт — после мержа, не блокирует mac-гейт.
