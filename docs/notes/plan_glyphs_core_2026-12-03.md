# План M7: glyph-policy builder в core (F6)

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` (§4 — долг F6),
`handoff_print_probe_mac_2026-12-03.md` (F6),
`audit_plan_print_mac_2026-12-03_2.md` (win_edit_glyphs в
`win32/render/`). Реализация — mac-машина; win-гейт — на Windows.

## 1. Цель

`win_edit_glyphs.{h,c}` — чистый C поверх core (`brd_cluster`/`brd_sesc`/
`brd_invis`), но лежит в `src/platform/win32/render/` и тянется mac-
bridging'ом из win-каталога. Перенести его в core под именем
`brd_glyphs` и переименовать API; поведение не меняется.

## 2. Целевой вид

```
src/core/brd_glyphs.h
  BrdDisplayCluster
  uint32_t brd_glyphs_build(const uint8_t *text, uint32_t len,
                            int tab_size, uint32_t cell_col,
                            bool show_invis,
                            uint16_t *out16, uint32_t out16_cap,
                            BrdDisplayCluster *out, uint32_t max);
src/core/brd_glyphs.c
```

- Сигнатура/семантика/capacity-контракт — без изменений; меняется только
  имя функции (`win_edit_glyphs_build` → `brd_glyphs_build`) и путь.
- `BrdDisplayCluster` остаётся тем же (first_cell/cells/comp_*/style/
  dim); это контракт и для win-painter, и для mac.
- Файл компилируется в существующей static-библиотеке `bred4_glyphs`
  (target не переименовывается), источник — новый путь; `bred4_glyphs`
  и `bred4_glyphs_test` остаются.
- mac-bridging включает `core/brd_glyphs.h` вместо
  `platform/win32/render/win_edit_glyphs.h`; win-слой — так же.

## 3. Правки вызовов

| Файл | Правка |
|---|---|
| `src/platform/win32/render/win_edit_renderer_d2d.c` | include `core/brd_glyphs.h`, вызов |
| `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` | include/вызовы |
| `src/platform/mac/bridging/bred4core.h` | include core-заголовка |
| `src/platform/mac/render/RowSource.swift` | вызов |
| `src/platform/mac/print/PrintPainter.swift` | вызов |
| `tests/test_render_glyphs.c` | include/вызовы |
| `tests/test_print_win32.c` | include/вызовы |
| `tests/test_render_mac.swift`, `tests/test_print_mac.swift` | вызовы |
| `CMakeLists.txt:479/483` | путь источника |

`tests/test_edit_replay_data.c` — исторические строки с прежним путём;
не трогать. `archive/**` и старые notes — не трогать.

## 4. Риски

| Риск | Мера |
|---|---|
| Windows `/WX` | файл чистый C, зависимости те же; win-гейт после мержа |
| Include-пути win-целей | `src` уже в include_directories; заменить точный путь |
| `core_pure` | новый файл включает только core-заголовки |
| Поведение глифов | имя меняется механически; тесты test_render_glyphs/mac |
| Asan | `bred4_glyphs_test` в C-наборе; прогнать DebugAsan |

## 5. Гейт

`./build.sh Debug` + `ctest -LE perf` (61/61) + strict perf;
`./build.sh DebugAsan` + `ctest -LE perf` (49/49). Windows:
`build.bat Debug`, `test_render_glyphs`, `test_print_win32`,
`test.bat fast`, `gate.bat` — на win-машине после мержа.
