# План: E15 — win32-рендер: видимость деградаций и лимит fill'ов (2026-12-14)

Вход: `handoff/handoff-2026-12-14-171847.md` (п.3); аудит E15 —
`%TEMP%\bred4_audit\notes.md:559-582`; `plan_p3_h6_perf_2026-12-13.md:49-50`;
`audit_plan_e15_win32_render_2026-12-14.md`.
Сверка с кодом на HEAD:
- **E15-2 закрыт** коммитом `4c6ef457` («Skip segments whose cluster buffer
  failed to grow»): record-путь проверяет `fill_draw_cl`
  (`win_edit_renderer_d2d.c:2026`), регрессия
  `record_glyphs_skips_failed_fill` (`test_render_win32.c:2053-2079`).
- **E15-1/E15-4 закрыты** ранее (double-геометрия блочной каретки/выделения
  `b3990411`; `g_font_families` убран в H6 `c8a59ec2`).
Остаток среза — **E15-3** и **E15-5**.

## E15-3 — деградации glyph-policy видны в Release

Сейчас Release стартует с `WIN_LOG_OFF` (`win_log.c:286`) и **не имеет
способа включить лог**: `win_log_set_level` вызывается только на shutdown
(`win_main.c:1626`), CLI-флага нет. Три события деградации пишутся ниже
WARN и в Release невидимы by construction:

1. `win_edit_renderer_d2d.c:885-890` — `utf16 clusters %u != map %u`,
   `WIN_LOG_DEBUG`, строка бланкуется;
2. `win_d2d_wrap.cpp:459-466` — `DrawGlyphRun rejected`, `WIN_LOG_DEBUG`,
   ран отклоняется с `E_INVALIDARG`;
3. `win_d2d_wrap.cpp:760-768` — `cluster sum %.3f != width %.3f`, внутри
   `debug_checks = level >= WIN_LOG_DEBUG`, лог `WIN_LOG_DEBUG`.

Правка:
- **opt-in переключатель `BRED4_LOG`** в `win_log_init` (app-сборки, не
  `WIN_LOG_TEST` — тестовая герметичность): значения `off|error|warn|info|
  debug|trace`, регистронезависимо; невалидное — игнорируется. Дефолты
  по сборке сохраняются (Debug — DEBUG, Release — OFF);
- все три сайта → `WIN_LOG_WARN` с дедупом, чтобы шторм не забил 10-МБ
  лог: п.1 — один раз на renderer (`warned_glyph_mismatch`); п.2 — один
  раз на процесс (`static std::atomic<bool>`, как «color layers drawn»);
  п.3 — проверка суммы под порогом `level >= WIN_LOG_WARN`, лог один раз
  на процесс; `debug_checks` остаётся только для TRACE-логов;
- `win_log.h` — документировать переключатель; `memo/facts-windows.md:25`
  (список DEBUG-аномалий) — WARN + `BRED4_LOG`.

Тестов на env нет: тестовая сборка его сознательно не читает; проверка —
сборка/гейт, запуск приложения — только по разрешению пользователя.

## E15-5 — fill'ы кадра не теряются на высоком viewport

Сейчас `BrdFillRect fills[MAX_FRAME_FILLS]` (256) на стеке
(`win_edit_renderer_d2d.c:1772`), `push_fill` молча режет
(`:1483-1493`). Block selection даёт 2 fill'а на видимую строку (бар
каретки + прямоугольник, `:1616-1635,1714-1730`): viewport ≥ 129 строк
(high-DPI micro-zoom) теряет выделение без следа в логе. Потолок
`2*vrows + 3` (block bars + rect + xhair row/col + scan) плюс bracket-токены
(реально ≤7 байт, `brd_lang_table.c:41`).

Правка:
- буфер fill'ов — в renderer: `BrdFillRect *fills; uint32_t fills_cap;
  uint32_t fills_dropped; bool fills_warned;`; растёт `grow()`;
  освобождается в `d2d_destroy`;
- ёмкость `frame_fills_need(r,view) = 2*viewport_rows(r) + 12
  + brk_len0 + brk_len1` (uint8-граница консервативна);
- `push_fill`/`push_bracket_cell`/`compute_fills` получают счётчик дропов;
  paint сбрасывает `fills_dropped`, при дропе или отказе `grow` пишет
  `WIN_LOG_ERROR` один раз на renderer;
- исправить устаревший комментарий «caret is pushed first»
  (`:1598-1600`) и `docs/ARCHITECTURE.md:446`: bracket cells пушатся
  раньше каретки, при динамической ёмкости дроп — только ошибка/тест;
- `record_frame_fills` сохраняет контракт «кап задаёт тест» и передаёт
  локальный/NULL sink дропов — не трогает `r->fills_dropped/fills_warned`
  (иначе тесты усечения отравят предупреждение следующих кадров);
- новый диагностический VT-метод `record_frame_fills_auto(r, view,
  uint32_t *dropped)` считает через полноразмерный буфер тем же путём,
  что paint, и возвращает число fill'ов.

Тест `render.frame_fills_capacity_covers_tall_block`:
локальный renderer (`g_vt->create(g_wnd, 96)`), `resize` до 300 видимых
строк (`высота = pad_top + 299*line_h` из `get_geometry`), документ
`uniform_doc("a", 400)`, block selection 0..399, `blk_c1 > blk_c0`,
`caret_cell >= 0`; `record_frame_fills_auto`: `dropped == 0`, count == 600
(300 bars + 300 rect). Результаты — в locals, destroy — до assert'ов
(иначе ASan-утечка при раннем возврате). Старый фиксированный кап 256
даёт count 256 и `dropped > 0` → тест валит.

## Тесты и проверки

- `build.bat Debug`, `test.bat win32` (render-набор), затем `gate.bat`.
- `build.bat DebugAsan` + `test.bat win32 Asan` — новые heap-буферы.

## Не входит

- E15-2 (закрыт), E15-1/E15-4 (закрыты ранее), E15-6/E15-7 (тестовая
  гигиена).
- E15-«gaps» (device-loss recreation, D3D paint tests и т.п.) — отдельный
  фронт, handoff.
- Изменение геометрии fill'ов, слоёв отрисовки и цвета.
