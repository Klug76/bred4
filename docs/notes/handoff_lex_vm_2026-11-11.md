# Handoff: пропускная способность tier-A VM (после закрытия фризов UI)

Дата: 2026-11-11. Статус: **этап фризов закрыт и принят; V7 (memo
провалов в пробельном прогоне) сделан; следующий этап — V3 плана
`plan_vm_perf_2026-11-11.md`**. Предыдущий handoff
(`handoff_lex_perf_2026-11-11.md`) описывает закрытый этап: отрисовку без
VM, row-хранилище A-спанов, quiet-window. Этот файл — вход в продолжение:
что уже нельзя ломать, чем мерить, где горячо.

## Что закрыто (не переделывать)

Живая приёмка 15:18 (Debug, `VP_LIB0.CPP` 86.8 КБ × 72 PgUp/PgDn,
`tiednf.cpp` 16.6 КБ, `xml_apply.cpp` 37.6 КБ × 73): `prof: frame` max
4.4 / 4.4 / 5.2 мс, p50 1.5 / 1.7 / 1.8, ни одного кадра >20 мс из 185
(до этапа — max 350.1 мс, p50 20.8). Выходы чистые: `flo exit: 0`.

Действующая схема:

1. **VM запускает только фоновый скан** (`a_scan_rows`); каждая
   пройденная строка публикует спаны в row-хранилище `BrdLex.a_rows`
   (1024 direct-mapped слота + арена ≤1 МБ).
2. **`brd_lex_line_view` не запускает VM**: опубликованная строка → A
   (memcpy из арены), иначе false → фасад отдаёт B-тир. Точный
   `brd_lex_line` по-прежнему умеет досканировать окно ≤64 строк/8 КБ.
3. **RowCache рендера ключуется `brd_lex_row_spans_ready`** (B/A), а не
   `lex_gen`; строка пересобирается один раз при публикации.
4. **Инвалидация store**: правка оставляет валидными строки выше
   `min_row`, ниже — `STALE`; сходимость возвращает их только при
   `row+1 > a_edit_max`, где `a_edit_max` — объединение всех правок с
   последнего догона/сходимости.
5. **Quiet-window** `LEX_INPUT_QUIET_MS` = 120 мс, общий на все панели,
   сброс в `win_edit_set_doc`/`win_edit_lex_refresh`: TIMER_SCAN не делает
   lex-шаг сразу после ввода/колеса/скролла/мыши.
6. **Inline-look** `match_prog_simple`: lookahead-подпрограмма из
   CHAR+MATCH решается по маске без `match_prog`/`caps_resolve`.
7. **WS-run memo** (V7): правило с битом `RULE_WS_RUN` пропускается до
   конца прогона {09,20} после провала на одной из его позиций;
   сброс на pop/push и при выходе из прогона. Предикат генератора —
   `ws_run_safe`.

## Текущие числа (Debug, `bench_lex`)

| Метрика | Значение |
|---|---:|
| полный скан `sample.cpp` (67.5 КБ) | **1.38 с** (A/B без memo 2.53 с) |
| полный скан `brd_doc.c` (72.9 КБ) | **1.94 с** (A/B без memo 2.91 с) |
| покраска после публикации (80 строк) | 0.08 мс всего |
| строка 40 пробелов в теле функции (46 B) | **1.57 мс** (A/B 6.02) |
| worst row `sample.cpp` | **3.9 мс** (до V7 24.8) |

Debug примерно в 4 раза медленнее Release; Release-цифры снимаются
только по явному указанию автора. `--attach cpp` (10 МБ md-образной
синтетики) в Debug — ~729 с (~14 КБ/с): это другой корпус, с
`--profile`-числами не сравнивать.

## Где горячо (после V7)

**V7 снят.** Отступная N²-патология закрыта memo провалов: `sample.cpp`
×1.84, `brd_doc.c` ×1.50, worst row 24.8 → 3.9 мс (A/B в `lex_perf.md`
§10). Остаток прогона — ~7 % (правила с `(?:\s+)?+` и lookbehind-старты,
см. V5).

**V3 — ширина NFA.** Теперь основной остаток: на каждой не-пробельной
позиции `state_try` всё ещё пробегает все правила состояния (в теле
функции — 105, 37 с пробелом в first-set; большие
declaration/keyword/identifier-правила до 3256 инструкций). Census:
326 Alt из литералов, 58 473 плоских байтовых инструкции против 38 819
в trie (экономия ~19.6k из 167.7k ins, ~12 %), и она сосредоточена в
116-словном негативном lookahead type/identifier-правил. Ожидание —
скромнее записанного ×1.5–2; критерий прежний: golden без изменений,
шагов/байт мерить `--profile`.

**Порядок:** V3 → замер; если отступы/ширина ещё горячи — V5
(atomic-cut многобайтовых possessive, закроет остаток V7), затем V4
(обратный lookbehind) и V6 (кандидат-листы по первому байту).
V2-остаток (генераторная ASSERT-инструкция с маской вместо
guard-подпрограмм) — необязателен: минус ~8.7 % блоба cpp, ×1.1–1.2.

## Как мерить

```
build\bench_lex.exe --profile <file> [start_row]
build\bench_lex.exe --view <file> [from] [count]     # путь отрисовки
build\bench_lex.exe --dump <file> <row> [count]      # спаны/тир строки
build\bench_lex.exe --slice <file> <row> <start> <len>
build\bench_lex.exe --attach <lang> [mb]              # синтетика, 10 МБ
```

- `--profile` печатает строки ≥1 мс и worst row; полный скан — сумма.
- `--view` сначала сканирует документ, затем меряет `brd_lex_line_view`
  по строкам — это и есть цена кадра после публикации.
- A/B memo: bench собрать с `FLO_DEBUG_MODE=2` (строка `bench_lex` в
  CMakeLists) и вызвать `brd_lex_vm_debug_set_ws_run(false)`; в обычной
  сборке шов отсутствует.
- Пробники: `E:\cpp\work\lex_probe1\probe_cpp_lb.py`,
  `probe_cpp_hot2.py` — program id → паттерн через `note` генератора.
- Временная инструментация VM (счётчики шагов по prog id) — включать
  точечно и снимать; в репозиторий не попадает.

## Файлы

- `src/core/lex/brd_lex_vm.c` — `scan_one_line` (ws-run memo),
  `state_try_impl` (`skip_ws_run`), `add_thread_fast/caps`, `match_prog`,
  `match_prog_simple`, asserts, `lookbehind_ok`, trie-специализации.
- `src/core/lex/brd_lex_vm_tables.h` — `BRD_LEX_VM_RULE_WS_RUN` (0x80) в
  `BrdLexVmRule.flags`.
- `src/core/lex/brd_lex_a.c` — `a_scan_rows`, row-хранилище
  (`a_span_store_*`, `lexa_spans_cache_note_edit`,
  `a_spans_cache_commit_above`, `lexa_row_spans_ready`),
  `lexa_line_spans_impl`/`_view`.
- `src/core/lex/brd_lex_internal.h` — `BrdLexRowSpans`,
  `LEX_ROW_SPAN_{SLOTS,BYTES,STALE}`, поля `a_rows/a_span_*`,
  `a_edit_min/max`.
- `src/core/lex/brd_lex.c/h` — фасад, `brd_lex_line_view`,
  `brd_lex_row_spans_ready`.
- `src/platform/win32/win_edit_input.c` — `lex_scan_budget`, `lex_prime`,
  `lex_step`, quiet-window, `scan_step_timer`.
- `src/platform/win32/win_edit_ctl.c` — `win_edit_set_doc`/
  `win_edit_lex_refresh` (сброс quiet-window).
- `src/platform/win32/render/win_edit_renderer_d2d.c` — RowKey.lex_a,
  paint → view API.
- `tools/gen_lex_vm.py` — `Builder.build`, `_emit`, `poss_guard`,
  `ws_run_safe` (предикат memo), `byte_atom`, `simple_of`, `LANGS`;
  `tools/tmparse.py` — AST.
- `tests/bench_lex.c` — режимы замера; `tests/test_brd_lex.c`
  (`ws_run_memo_preserves_spans`), `tests/test_brd_lex_a_tables.c`
  (допуск бита флагов), `tests/test_brd_lex_a_doc.c`,
  `tests/test_render_win32.c` — контракты.
- Доки: `lex_a_scheduler.md` §3.1 (store), `lex_perf.md` §9–10,
  `plan_vm_perf_2026-11-11.md` (V0–V7), `lex_a_golden.md`.

## Инварианты (нарушение = регресс)

1. `brd_lex_line` остаётся точным: `LexFixture.md_fence_scrolled_first`.
2. `brd_lex_line_view` не запускает VM и не двигает watermark:
   `LexFixture.paint_path_never_scans`, `view_serves_published_row`.
3. Store-запись валидна только для своей строки/версии; `STALE`
   (`UINT32_MAX`) не отдавать, не воскрешать сходимостью при
   `row+1 <= a_edit_max`; пустой результат тоже публиковать (count 0).
4. RowCache ключуется публикацией, не `lex_gen`; `lex_gen` остаётся
   ключом точечных кэшей (скобки).
5. Golden replay гоняет VM на точном malloc: не читать `c->s[pos]` за
   `line_limit`.
6. После правки генератора: `python -I tools/gen_lex_vm.py --all`,
   `--check`, `test_brd_lex_a` (golden), `test.bat fast`, `gate.bat`.
   Release — только по указанию автора.
7. SVN не трогать (коммитит автор); сборка — `build.bat` из корня,
   `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`.
8. `bred4.exe` для ручной приёмки — только с явного разрешения автора.
9. WS-run memo: пропускать только правила с `RULE_WS_RUN` и только после
   `state_try_impl == -1` внутри прогона {09,20}; сбрасывать на pop/push
   и при выходе из прогона; `brd_lex_vm_state_try` — без memo.
   Контракт — `ws_run_memo_preserves_spans` + golden; флаг живёт в
   `BrdLexVmRule.flags` (раскладка блоба не меняется).

## Изменённые файлы текущего этапа (не закоммичены; SVN ведёт автор)

`src/core/lex/brd_lex_vm.c/h`, `brd_lex_vm_tables.h`, все
`src/core/lex/types/brd_lex_vm_blob_*.c` (перегенерированы `--all`);
`tools/gen_lex_vm.py`; `tests/bench_lex.c`, `tests/test_brd_lex.c`,
`tests/test_brd_lex_a_tables.c`; `docs/notes/plan_vm_perf_2026-11-11.md`,
`lex_perf.md`, `handoff_lex_vm_2026-11-11.md`; `memo.md` (+ архив
`archive/memo-full-2026-11-11c.md`).

## Открытые вопросы

- **Скобки**: `brd_lex_span_kind_best` всё ещё может досканировать окно
  ≤64 строк/8 КБ, если строка каретки впереди watermark меньше чем на
  64 строки. В живых прогонах не проявлялось (обработчик PgUp/PgDn —
  p50 0.7 мс, max 2.6 мс), но это латентный синхронный VM-вызов; при
  жалобах на ввод — перевести `bracket_lex_kind` на опубликованные
  спаны (B-фолбэк уже есть).
- **Мега-строки** (>32 КБ): paint идёт срезом через B-тир, A для них не
  публикуется (`lexa_line_spans_view` отказывает по `BRD_LEX_LINE_MAX`) —
  это осознанно, не ломать.
- **Два документа в сплите**: quiet-window общий на процесс (один
  UI-поток), поэтому ввод в одной панели откладывает скан и второй —
  приемлемо; при необходимости делать per-doc.
- **Release-числа** после этапа не снимались (политика автора).
