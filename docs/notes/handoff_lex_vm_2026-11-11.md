# Handoff: пропускная способность tier-A VM (после закрытия фризов UI)

Дата: 2026-11-11. Статус: **этап фризов закрыт и принят; V7 (memo
провалов в пробельном прогоне), V3 (trie литеральных альтернатив) и
per-row инвалидация RowCache сделаны; следующий этап — V4/V5 плана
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
8. **Перепубликация видимых строк**: store — direct-mapped кэш на 1024
   слота, скан до конца файла вытесняет вьюпорт. Платформа пиннит видимую
   полосу (`brd_lex_pin_rows`, `a_span_store_put` не затирает пиновые
   слоты), фоновый тик сразу после `lex_scan_budget` возвращает в store
   строки полосы, уже пройденные головой (`row < a_next_row`), ≤3 мс, VM
   в фоне; paint по-прежнему без VM. Тик ремонта взводит `WM_PAINT`
   (`scan_timer_sync` после кадра); во время quiet-window ремонт видимых
   строк разрешён, если core-скан не активен. Пока видимые строки
   отсутствуют, TIMER_SCAN остаётся взведённым.
9. **Per-row инвалидация RowCache**: ключ строки — `span_gen`
   (`brd_lex_row_span_gen`, 0 = B), глобального `content_version` в
   ключе нет. Правка текста инвалидирует свой диапазон
   (`win_edit_invalidate_edit_rows` по `BrdEditInfo`) в активной панели
   (`notify_doc_note`) и в соседней (`BRED4WM_DOC_APPLY`). Строки,
   переопубликованные сканом или сходимостью, получают новый gen или
   сохраняют старый — кэш перестраивает ровно изменившиеся строки.

## Текущие числа (Debug, `bench_lex`)

| Метрика | Значение |
|---|---:|
| полный скан `sample.cpp` (67.5 КБ) | **1.04 с** (A/B без memo 2.53 с) |
| полный скан `brd_doc.c` (72.9 КБ) | **1.50 с** (A/B без memo 2.91 с) |
| покраска после публикации (80 строк) | 0.08 мс всего |
| строка 40 пробелов в теле функции (46 B) | **1.52 мс** (A/B 6.02) |
| worst row `sample.cpp` | **3.3 мс** (до V7 24.8) |

Debug примерно в 4 раза медленнее Release; Release-цифры снимаются
только по явному указанию автора. `--attach cpp` (10 МБ md-образной
синтетики) в Debug — ~729 с (~14 КБ/с): это другой корпус, с
`--profile`-числами не сравнивать.

## Где горячо (после V7 + V3)

**V7 снят.** Отступная N²-патология закрыта memo провалов: `sample.cpp`
×1.84, `brd_doc.c` ×1.50, worst row 24.8 → 3.9 мс (A/B в `lex_perf.md`
§10). Остаток прогона — ~7 % (правила с `(?:\s+)?+` и lookbehind-старты,
см. V5).

**V3 снят.** Литеральные `Alt` компилируются в префиксное дерево:
ins cpp 167 709 → 147 207 (−12.2 %), блоб −8.4 %; `sample.cpp` 1381 →
1036 мс (×1.33), worst 3.85 → 3.26; `brd_doc.c` 1941 → 1497 мс (×1.30);
golden без изменений (`lex_perf.md` §11). Порядок приоритета сохранён
сортировкой ветвей по минимальному индексу альтернативы; `Cap` не
разворачивается.

**Что осталось.** На каждой позиции `state_try` по-прежнему пробегает
все правила состояния (в теле функции — 105). Кандидаты: V5
(atomic-cut многобайтовых possessive — закроет остаток V7 и часть
ширины), V4 (обратный lookbehind), V6 (кандидат-листы по первому
байту). Отдельный запланированный этап — per-row инвалидация RowCache
(`span_gen` в store + диапазонная инвалидация по правке; снимает
пересборку вьюпорта и B-флэш на каждом вводе; многострочные
комментарии/`#if` покрываются сходимостью).

## Как мерить

```
build\bench_lex.exe --profile <file> [start_row]
build\bench_lex.exe --view <file> [from] [count]     # путь отрисовки
build\bench_lex.exe --dump <file> <row> [count]      # спаны/тир строки
build\bench_lex.exe --slice <file> <row> <start> <len>
build\bench_lex.exe --attach <lang> [mb]              # синтетика, 10 МБ
build\bench_lex.exe --edit <file> <row> <col> <del> [target]
```

- `--profile` печатает строки ≥1 мс и worst row; полный скан — сумма.
- `--view` сначала сканирует документ, затем меряет `brd_lex_line_view`
  по строкам — это и есть цена кадра после публикации.
- A/B memo: bench собрать с `FLO_DEBUG_MODE=2` (строка `bench_lex` в
  CMakeLists) и вызвать `brd_lex_vm_debug_set_ws_run(false)`; в обычной
  сборке шов отсутствует.
- `--edit` удаляет `del` байт, доводит скан до `target` (по умолчанию
  `row+40`, `-1` — весь файл) и печатает ready/tier/спаны вокруг строки
  до и после `brd_lex_republish_rows`.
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
  `lexa_republish_rows`/`a_scan_row_publish`,
  `lexa_line_spans_impl`/`_view`.
- `src/core/lex/brd_lex_internal.h` — `BrdLexRowSpans` (+`gen`),
  `LEX_ROW_SPAN_{SLOTS,BYTES,STALE}`, поля `a_rows/a_span_*`,
  `a_span_gen`, `a_edit_min/max`.
- `src/core/lex/brd_lex.c/h` — фасад, `brd_lex_line_view`,
  `brd_lex_row_spans_ready`, `brd_lex_row_span_gen`,
  `brd_lex_republish_rows`.
- `src/platform/win32/win_edit_input.c` — `lex_scan_budget`, `lex_prime`,
  `lex_step`, quiet-window, `scan_step_timer`, `lex_visible_missing`/
  `lex_repair_visible` (перепубликация вьюпорта), инвалидация диапазона в
  `BRED4WM_DOC_APPLY`.
- `src/platform/win32/win_edit_edit.c` — `win_edit_invalidate_edit_rows`
  (активная панель), `win_edit_edit_rows_range`.
- `src/platform/win32/win_edit_ctl.c` — `win_edit_set_doc`/
  `win_edit_lex_refresh` (сброс quiet-window).
- `src/platform/win32/render/win_edit_renderer_d2d.c` — RowKey.span_gen,
  `invalidate_rows`, paint → view API.
- `tools/gen_lex_vm.py` — `Builder.build`, `_emit`, `poss_guard`,
  `ws_run_safe` (предикат memo), `literal_seq`/`LitTrie`/`Builder._trie_*`
  (V3), `byte_atom`, `simple_of`, `LANGS`; `tools/tmparse.py` — AST.
- `tests/bench_lex.c` — режимы замера; `tests/test_brd_lex.c`
  (`ws_run_memo_preserves_spans`), `tests/test_brd_lex_a_tables.c`
  (допуск бита флагов), `tests/test_brd_lex_a_doc.c`
  (`span_gen_tracks_publish`, `republish_evicted_row`),
  `tests/test_render_win32.c` (per-row invalidation, comment/ifdef),
  `tests/test_edit_win32.c` (`EditNoteInvalidationRange`).
- Доки: `lex_a_scheduler.md` §3.1/§3.2/§5–6, `lex_perf.md` §9–11,
  `plan_vm_perf_2026-11-11.md` (V0–V7), `lex_a_golden.md`.

## Инварианты (нарушение = регресс)

1. `brd_lex_line` остаётся точным: `LexFixture.md_fence_scrolled_first`.
2. `brd_lex_line_view` не запускает VM и не двигает watermark:
   `LexFixture.paint_path_never_scans`, `view_serves_published_row`.
3. Store-запись валидна только для своей строки/версии; `STALE`
   (`UINT32_MAX`) не отдавать, не воскрешать сходимостью при
   `row+1 <= a_edit_max`; пустой результат тоже публиковать (count 0).
4. RowCache ключуется `span_gen` публикации (0 = B), не `lex_gen` и не
   глобальным `content_version`; `lex_gen` остаётся ключом точечных
   кэшей (скобки). Правка текста инвалидирует свой диапазон строк.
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
10. Перепубликация видимых строк — только фоном, в том же тике, где скан
    их вытеснил, и только для строк ниже скан-головы
    (`lexa_republish_rows`); видимая полоса пиннится
    (`brd_lex_pin_rows`); `brd_lex_line_view` не запускает VM и не
    двигает watermark. Контракты — `republish_evicted_row`,
    `pin_keeps_viewport_rows`, `LexViewportKeptPublishedDuringScan`,
    `LexViewportAfterEditFarBelow` (кадр взводит TIMER_SCAN).
11. RowCache: ключ — `span_gen`, а не `ready`/`content_version`; любая
    правка текста обязана инвалидировать свой диапазон строк
    (`win_edit_invalidate_edit_rows`), иначе устареют глифы.
    `span_gen` глобальный, не повторяется, 0 = «не опубликована».
    Контракты — `invalidate_rows_drops_only_its_rows`,
    `span_gen_rebuilds_published_row`,
    `comment_edit_rebuilds_affected_rows`,
    `ifdef_edit_rebuilds_affected_rows`, `EditNoteInvalidationRange`.

## Изменённые файлы текущего этапа (не закоммичены; SVN ведёт автор)

`src/core/lex/brd_lex_vm.c/h`, `brd_lex_vm_tables.h`, все
`src/core/lex/types/brd_lex_vm_blob_*.c` (перегенерированы `--all`);
`src/core/lex/brd_lex_a.c/h`, `brd_lex.c/h`, `brd_lex_internal.h`;
`src/platform/win32/win_edit_input.c`, `win_edit_edit.c`,
`win_edit_internal.h`, `render/win_edit_renderer.h`,
`render/win_edit_renderer_d2d.c`;
`tools/gen_lex_vm.py`; `tests/bench_lex.c`, `tests/test_brd_lex.c`,
`tests/test_brd_lex_a_tables.c`, `tests/test_brd_lex_a_doc.c`,
`tests/test_render_win32.c`, `tests/test_edit_win32.c`;
`docs/notes/plan_vm_perf_2026-11-11.md`, `lex_perf.md`,
`lex_a_scheduler.md`, `handoff_lex_vm_2026-11-11.md`;
`memo.md` (+ архив `archive/memo-full-2026-11-11c.md`).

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
