# Handoff: производительность tier-A (C/C++), остаточные фризы PageUp/PageDown

Дата: 2026-11-11. Статус: **в работе**. Продолжение цепочки
`handoff_cpp_2026-11-10.md` (язык C/C++ уже в продукте) и
`plan_vm_perf_2026-11-11.md` (план V0–V6).

Симптом, с которого начали: на `temp/sample.cpp` (67.5 КБ, 2247 строк,
много отступов по 38 пробелов) и `src/core/brd_doc.c` (72.9 КБ)
редактор в Debug тормозил, Ctrl+End и PageUp/PageDown подвисали.

## Что уже сделано (не переделывать)

1. **UI-chunk**: `lex_scan_budget` в `win_edit_input.c` — адаптивный
   байтовый квант (64 Б … 64 КБ, цель 2 мс на вызов, сброс при смене
   документа/языка). Фиксированные 64 КБ блокировали UI на секунды.
2. **Paint не сканирует**: `brd_lex_line` остался точным API (может
   досканировать окно ≤64 строк/8 КБ), для отрисовки добавлен
   `brd_lex_line_view` (`brd_lex.c/h`, `lexa_line_spans_view` в
   `brd_lex_a.c`) — никогда не сканирует, строки за watermark → B.
   Рендерер (`render/win_edit_renderer_d2d.c`) переведён на view API.
   Это убрало каскад: обход видимых строк сверху вниз с on-demand окном
   досканировал окно за окном (в логе 13:14 — кадры 81/64/184/332/271 мс
   при 29 строках).
3. **Possessive-guard генератора** (`tools/gen_lex_vm.py`, `poss_guard`):
   `X{min,∞}+` для однобайтового X → `X{min} X* (?!X)`. Убрал
   квадратичность от отступа (50×60 пробелов: 4.28→2.15 с Debug).
   Блобы: cpp 581→632 КБ comp (+8.7 %), md +51 КБ; все golden без
   изменений (cpp 99.44/98.4, c_sample 76.22/96.2, остальные 100/100).
4. **Профилирование** (V0 плана): `bench_lex --profile <file> [row]`
   (per-row время, порог 1 мс), `--attach <lang>`, `--dump`; пробники
   `E:\cpp\work\lex_probe1\probe_cpp_lb.py`, `probe_cpp_hot2.py`
   сопоставляют program id → паттерн через `note` генератора.

Проверки на момент передачи: golden 21/21 без изменений, `test.bat fast`
48/48, `gate.bat` Debug 49/49 + perf 3/3, `test.bat full Release` 49/49.
Тест `lex.paint_path_never_scans` фиксирует контракт view API.

## Текущие числа

| файл | Release полный скан | Debug полный скан |
|---|---:|---:|
| `temp/sample.cpp` (67.5 КБ) | ~0.65 с | ~2.9 с |
| `src/core/brd_doc.c` (72.9 КБ) | ~0.73 с | ~3.3 с |

Лог последнего прогона (`build/bred4_dbg.log`, сессия 13:14, **до**
view-split): PgDn-обработчик 0.6–1.9 мс, но кадры отрисовки при прокрутке
у watermark — до 332 мс; фон после загрузки — 258 тиков по 5–14 мс за
~4.4 с. После view-split кадры прокрутки должны быть ≤ ~20 мс; фон
остаётся (это нормальная работа планировщика).

## Что осталось (по порядку)

1. **Проверить на живом exe**: пересобрать Debug, открыть
   `temp/sample.cpp`, PgUp/PgDn до ~2100–2247. В `bred4_dbg.log` смотреть
   `prof: frame` (цель < ~20 мс) и `prof: scan step`. Если фризы ещё
   есть — зафиксировать новую сессию лога и per-row `--profile`.
2. **Фон крадёт UI во время прокрутки** (вероятный остаток): TIMER_SCAN
   15 мс, lex-бюджет 5 мс, но один `scan_to` = минимум одна строка
   (5–14 мс Debug на отступных строках). Кандидат: пауза/задержка
   фонового A-скана на 100–150 мс после последнего ввода/скролла
   (`win_edit_input.c`: `scan_step_timer`, `lex_step`; крючки —
   WM_KEYDOWN/WM_MOUSEWHEEL/`scan_timer_sync`). Цель: во время серии
   PgDn тики не выполняются, догон — после остановки.
3. **V2 плана** (`plan_vm_perf_2026-11-11.md`): байтовый assert вместо
   lookahead-подпрограммы в possessive-гарде — дешевле на каждом байте
   прогона (сейчас guard вызывает `(?!X)` как sub-program через
   `match_prog`).
4. **V3**: Alt-литералов → префиксное дерево NFA (генератор). Главный
   оставшийся источник ширины — identifier/declaration/keyword-
   альтернативы cpp.
5. **V4**: обратный матчер lookbehind; **V5**: atomic-cut для
   многобайтовых possessive; **V6**: кандидат-листы по первому байту.
   Структурный вариант на будущее — worker-thread для A-скана
   (сейчас UI-поток сканирует сам).

## Где что лежит

- `src/core/lex/brd_lex_a.c`: `a_scan_rows` (бюджет только между
  строками, минимум одна строка за вызов), `lexa_line_spans_impl`
  (`allow_scan`), watermark, `BRD_LEX_ONDEMAND_*`.
- `src/core/lex/brd_lex.c/h`: `brd_lex_line` (точный),
  `brd_lex_line_view` (отрисовка, без скана).
- `src/platform/win32/win_edit_input.c`: `lex_scan_budget`, `lex_prime`,
  `lex_step`, `scan_step_timer` (`TIMER_SCAN` 15 мс, `SCAN_BUDGET_MS` 2).
- `src/platform/win32/win_edit_internal.h`: `LEX_SCAN_*`, `lex_chunk`.
- `src/platform/win32/render/win_edit_renderer_d2d.c`: paint → view API.
- `tools/gen_lex_vm.py`: `poss_guard`, `byte_atom`, `SUB_DEPTH=4`,
  `LANGS`, `--probe`; `gen_lex_vm.py --all` / `--check`.
- `docs/notes/plan_vm_perf_2026-11-11.md` — план оптимизаций с числами.
- `docs/notes/lex_a_scheduler.md` — контракт планировщика/watermark.
- `docs/notes/lex_a_golden.md` — golden и записи о фиксах (включая
  пользовательский `(?<=\n)` end-boundary фикс).
- `docs/notes/lex_perf.md` — замеры; §8 — per-row профиль и guard.

## Грабли / инварианты

- `brd_lex_line` обязан оставаться точным: на нём держится
  `LexFixture.md_fence_scrolled_first` (первый запрос строки ниже
  watermark должен отыграть строки выше, а не начать с unknown state).
- Golden replay гоняет VM на точном malloc: не читать `c->s[pos]` за
  `line_limit` (уже учтено в фиксе `(?<=\n)`, см. lex_a_golden).
- После любого изменения генератора: `python -I tools/gen_lex_vm.py
  --all`, `--check`, `test_brd_lex_a` (golden), `test.bat fast`,
  `gate.bat`, `test.bat full Release`.
- Debug в ~4 раза медленнее Release; фризы воспроизводятся в Debug.
- SVN не трогать; сборка только через `build.bat` из корня
  (`MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`).
- `bench_lex --profile` вызывает `brd_lex_scan_to` напрямую — это не
  paint-путь; для проверки каскада нужен живой exe или тест view API.

## Журнал решений

- Почему не убрали `brd_lex_line`-доскан совсем: точный API нужен
  тестам/точечным запросам; проблему создавал только paint-каскад.
- Почему guard, а не atomic groups: для однобайтового X `X*(?!X)`
  эквивалентно possessive и не требует изменения VM/формата блоба;
  полноценный atomic-cut оставлен на V5.
- Ожидания: V2 ~×1.2–1.5 на отступах; V3 ~×1.5–2 на cpp; цель —
  ≥300 КБ/с Release на cpp (сейчас ~100 КБ/с).
