# Handoff: tier-A VM, row-хранилище и подсветка — состояние на 2026-11-11 (вечер)

> Заменён `handoff_lex_vm_2026-11-12.md` (закрытие этапа V4/V5 +
> качество подсветки + Release-числа); этот файл — история.

Дата: 2026-11-11. Статус: **текущий срез закрыт и проверен**; V4 сделана,
следующий этап — V5 из `plan_vm_perf_2026-11-11.md` плюс кандидаты ниже.
Этот файл заменяет `handoff_lex_vm_2026-11-11.md` как вход в продолжение
(старый оставлен историей этапа фризов/V7). Рабочая копия **не
закоммичена** — SVN ведёт автор; ревизия 309 содержит предыдущий этап.

## Что сделано (не переделывать)

1. **V7 — ws-run memo.** Правило с битом `RULE_WS_RUN` (0x80 в
   `BrdLexVmRule.flags`) после провала на байте прогона {09,20}
   пропускается до конца прогона. Предикат генератора — `ws_run_safe`.
   A/B: `sample.cpp` 2534 → 1381 мс, `brd_doc.c` 2911 → 1941 мс (замер до V3).
2. **V3 — trie литеральных Alt.** `Builder._trie_*`: общий префикс — один
   CHAR-узел, приоритет сохранён сортировкой ветвей по минимальному
   индексу альтернативы; `Cap` не разворачивается. ins cpp 167 709 →
   147 207, блоб −8.4 %; `sample.cpp` 1381 → 1036 мс, `brd_doc.c` 1941 →
   1497 мс.
3. **Per-row инвалидация RowCache.** `BrdLexRowSpans.gen` (глобальный
   `a_span_gen`, 0 = B), `brd_lex_row_span_gen`; RowKey рендера =
   `doc_id/row/slice/span_cells/margin/invis/font_version/span_gen`
   (глобального `content_version` в ключе нет). Правка текста
   инвалидирует свой диапазон (`win_edit_edit_rows_range` по
   `BrdEditInfo`: same-line, insert/delete → `[row, +∞)`, `is_line_prefix`,
   `is_series`, цепочка `next`) в активной панели (`notify_doc_note`) и в
   соседней (`BRED4WM_DOC_APPLY`). Многострочные комментарии/`#if`
   перестраиваются по факту перепубликации, а не по строке правки.
4. **Ремонт и пиннинг вьюпорта.** `brd_lex_republish_rows` переиздаёт
   строки видимой полосы, уже пройденные головой (`row < a_next_row`) и
   вытесненные из store; платформа пиннит видимую полосу
   (`brd_lex_pin_rows`; `a_span_store_put` не затирает пиновые слоты) и
   ремонтирует в каждом тике, включая активный скан (бюджет 3 мс).
   `WM_PAINT` после кадра вызывает `scan_timer_sync`: прыжок в
   вытесненную область взводит TIMER_SCAN. В quiet-window ремонт видимых
   строк разрешён, если core-скан не активен.
5. **Цветовые маппинги.** `punctuation.definition.comment*` → COMMENT (1);
   `entity.other.inherited-class*` → TYPE (6); storage-ключи
   (`storage.modifier*` кроме pointer/reference/array/lambda,
   `storage.type.{class,struct,union,enum,interface,trait,function,const,
   modifier}`, неразвёрнутые `storage.type.$0/$1`) → KEYWORD (3), имена
   типов и примитивы остаются TYPE (6). Golden-фикстуры перегенерированы.
6. **Порядок открытия.** `highlight_policy_apply` не переаттачивает язык,
   если `brd_lex_lang(doc)` уже равен целевому; в `panes_set_doc`
   политика применяется **до** `win_edit_set_doc` (иначе повторный
   `brd_lex_attach` сбрасывал store/watermark после прайма).
7. **Старые A-цвета ниже in-line правки.** Строки ниже `max_row` при
   неизменном `line_count` помечаются `LEX_ROW_SPAN_OLD`: paint-путь
   (`lexa_line_spans_view`) отдаёт их прежние спаны, а
   `brd_lex_row_span_gen` — прежний `gen`, поэтому RowCache-запись
   переживает правку и строка не мерцает B-тиром. Подтверждение —
   перепубликация сканером или сходимость (меняют `gen`/версию).
   Изменение `line_count` (сдвиг номеров строк) снимает `OLD`:
   `a_note_lines` в `BrdLex` сравнивается в
   `lexa_spans_cache_note_edit`. Точный API и
   `brd_lex_republish_rows` `OLD`-записи не отдают.
8. **V4 — обратный матчер lookbehind.** VM лениво строит обратную
   программу lb-тела (CSR обратных рёбер, без изменения блоба) и матчит
   от `pos` назад, вместо перебора до 17 стартов. Разрешены тела только
   из CHAR/SPLIT/JMP/ASSERT/SAVE/MATCH (`simple_kind != 5`); вложенные
   LOOK/LOOK_SIMPLE/LOOK_SET, BACKREF и XML идут старым путём.
   `BrdLexVm.rev` кэширует по prog id; `rev_match`/`rev_build`/
   `rev_expand`/`rev_step_char` в `brd_lex_vm.c`. Debug-шов
   `brd_lex_vm_debug_set_rev`. Числа Debug: `sample.cpp` 1064.6 →
   **520.6 мс** (×2.05, строк ≥1 мс 370 → 9), `brd_doc.c` 1511.9 →
   **653.4 мс** (×2.31, worst 4.54 → 1.86). Golden без перегенерации
   51/51, `gate.bat` 50/50 + perf 3/3.
9. **V5 — канонизация `(?:X+)?+` → `X*+`.** `canonical_possessive` в
   `gen_lex_vm.py` применяется **до** `ws_run_safe`, поэтому правило
   получает `RULE_WS_RUN`; `poss_guard` затем переводит `X*+` в
   greedy-цикл с lookahead-гардом (V1). Полный ATOMIC_END не
   понадобился: в 19 языках многобайтовых possessive-групп нет
   (единственный паттерн — `(?:\s+)?+` в cpp/md). Блобы: cpp comp
   578 997 → 578 996, md +40 Б; строка 40 пробелов 1.56 → **1.18 мс**,
   `brd_doc.c` 653.4 → **638.8 мс**. Goldens 51/51, gate 50/50 + perf.
10. **Качество подсветки (2026-11-12).** `scope_class` (обе копии):
    storage-ключи `namespace/extern/asm/decltype/template` (кроме
    `.template.argument`), C# `record/delegate/event/operator/accessor`,
    JS/TS `type` → KEYWORD (3); `storage.type.internaldeclaration` →
    COMMENT (1); `entity.name.namespace*`/`entity.name.scope-resolution*`
    → TYPE (6); `support.constant*` → CONSTANT (5);
    `support.class.{component,error,structures,surface,promise}` → TYPE;
    `support.other.attribute*` → ATTRIBUTE (13). `support.class.php` и
    `support.class.builtin.php` не тронуты (решение автора — PLAIN,
    `php_new_content_delimiters`). Goldens перегенерированы, метрики
    без изменений; Debug gate 50/50 + perf, Release 50/50.

## Текущие числа (Debug, `bench_lex`)

| Метрика | Значение |
|---|---:|
| `--profile assets/bench/sample.cpp` | **515.7–525.6 мс**, строк ≥1 мс 5–12, worst 1.68 |
| `--profile src/core/brd_doc.c` | **638.8 мс**, worst 1.55 |

Release (`/O2`, 2026-11-12): `sample.cpp` **130.9 мс** (slow rows 0,
worst 0.81), `brd_doc.c` **167.2 мс** (worst 0.73); md 10 МБ attach —
6.65 с фона / открытие 416 мс. Против baseline V1 (650/730 мс) —
×4.96/×4.37.
| покраска после публикации (80 строк) | 0.08 мс всего |
| строка 40 пробелов в теле функции (46 B) | 1.52 мс (A/B без memo 6.02) |
| ins cpp / блоб cpp comp/raw | 147 207 / 578 997 / 2 723 512 |

Golden: 51/51, cpp 99.44/98.4, c_sample 76.22/96.2, md class 97.0,
php class 99.6, остальные 100.00/100.0. `test.bat fast` 48/48,
`gate.bat` 49/49 + perf 3/3. Release/ASan не снимались (политика автора).

## Действующая схема

- VM запускает **только фоновый скан** (`a_scan_rows`); каждая строка
  публикуется в row-хранилище `BrdLex.a_rows` (1024 direct-mapped слота
  + арена ≤1 МБ) с новым `span_gen`.
- `brd_lex_line_view` **не запускает VM**: опубликованная строка →
  memcpy из арены, иначе B. Точный `brd_lex_line` умеет досканировать
  окно ≤64 строк/8 КБ. Paint по-прежнему без VM.
- RowCache рендера ключуется `span_gen`; текст инвалидируется диапазоном
  правки. Пины не дают скану вытеснить видимую полосу; ремонт закрывает
  прокрутку в вытесненные области. TIMER_SCAN взводится кадром и живёт,
  пока `lex_visible_missing`.
- Quiet-window `LEX_INPUT_QUIET_MS` = 120 мс: тяжёлый скан не идёт после
  ввода/скролла; ремонт видимых строк при простое скана разрешён.
- Инвалидация store: строки выше `min_row` остаются валидными, строки
  правки — STALE, ниже при неизменном `line_count` — `OLD` (рисуются
  прежними A-спанами); сходимость возвращает их при
  `row+1 > a_edit_max` (объединение правок с последнего догона).
  Сдвиг номеров строк (`line_count` изменился) снимает `OLD`.

## Инварианты (нарушение = регресс)

1. `brd_lex_line` остаётся точным: `LexFixture.md_fence_scrolled_first`.
2. `brd_lex_line_view` не запускает VM и не двигает watermark:
   `paint_path_never_scans`, `view_serves_published_row`.
3. Store-запись валидна только для своей строки/версии; `STALE` не
   отдавать никому, `OLD` — только paint-пути и только при неизменном
   `line_count`; не воскрешать сходимостью при `row+1 <= a_edit_max`;
   пустой результат тоже публиковать (count 0).
4. RowCache ключуется `span_gen` (0 = B), не `lex_gen` и не глобальным
   `content_version`; любая правка текста обязана инвалидировать свой
   диапазон строк (`win_edit_invalidate_edit_rows`). `span_gen`
   глобальный, не повторяется, 0 = «не опубликована». `OLD`-запись
   сохраняет прежний `gen`: правка выше не перестраивает строку, а
   перепубликация меняет `gen` и перекрашивает её один раз.
5. Golden replay гоняет VM на точном malloc: не читать `c->s[pos]` за
   `line_limit`.
6. После правки генератора: `python -I tools/gen_lex_vm.py --all`,
   `--check`, `python -I tools/make_lex_a_golden.py` (если менялся
   scope-маппинг), `test_brd_lex_a`, `test.bat fast`, `gate.bat`.
   Release — только по указанию автора.
7. SVN не трогать (коммитит автор); сборка — `build.bat` из корня,
   `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`.
8. `bred4.exe` для ручной приёмки — только с явного разрешения автора.
9. WS-run memo: пропускать только правила с `RULE_WS_RUN` и только после
   `state_try_impl == -1` внутри прогона; сброс на pop/push и при выходе
   из прогона; `brd_lex_vm_state_try` — без memo.
10. Перепубликация/ремонт — только фоном: строки ниже скан-головы,
    в том же тике, где скан их вытеснил; видимая полоса пиннится
    (`brd_lex_pin_rows`); `brd_lex_line_view` не запускает VM. TIMER_SCAN
    взводится из `WM_PAINT` (`win_edit_debug_scan_timer` — тестовый шов).
11. V3 trie: приоритет альтернатив сохраняется (сортировка по
    минимальному индексу), `Cap` не разворачивается.
12. Kind-маппинг — общий для генератора и golden-тула
    (`gen_lex_vm.scope_class` и `make_lex_a_golden.scope_class` обязаны
    совпадать); после правки — перегенерация блобов и goldens.
13. V4: обратный lb-матчер применяется только к телам из CHAR/SPLIT/
    JMP/ASSERT/SAVE/MATCH (`simple_kind != 5`); вложенные look, backref
    и XML — старый перебор стартов. Дифференциальный тест с
    `brd_lex_vm_debug_set_rev(false)` обязателен; при расширении набора
    опкодов — сверять с forward на всех goldens.
14. V5: `canonical_possessive` (`(?:X+)?+`/`(?:X*)?+` → `X*+` для
    однобайтового атома) обязан выполняться **до** `ws_run_safe`, иначе
    правило не получит `RULE_WS_RUN`. После правки генератора —
    `python -I tools/gen_lex_vm.py --all`, `--check`, golden и
    `gate.bat`; блобы cpp/md меняются, остальные обязаны остаться
    побайтно прежними.

## Как мерить

```
build\bench_lex.exe --profile <file> [start_row]
build\bench_lex.exe --view <file> [from] [count]
build\bench_lex.exe --dump <file> <row> [count]
build\bench_lex.exe --slice <file> <row> <start> <len>
build\bench_lex.exe --attach <lang> [mb]              # синтетика, 10 МБ
build\bench_lex.exe --edit <file> <row> <col> <del> [target]
```

- `--edit`: `del > 0` удаляет, `del < 0` вставляет `-del` байт `'x'`,
  `0` — без правки; `target` по умолчанию `row+40`, `-1` — весь файл.
  Печатает ready/tier/спаны вокруг строки до и после
  `brd_lex_republish_rows`.
- A/B ws-run memo: bench собрать с `FLO_DEBUG_MODE=2` (строка `bench_lex`
  в CMakeLists) и вызвать `brd_lex_vm_debug_set_ws_run(false)`.
- Пробники: `E:\cpp\work\lex_probe1\probe_cpp_lb.py`,
  `probe_cpp_hot2.py` — program id → паттерн через `note` генератора.
- Временная инструментация VM (счётчики шагов по prog id) — включать
  точечно и снимать; в репозиторий не попадает.

## Файлы

- `src/core/lex/brd_lex_vm.c/h` — `scan_one_line` (ws-run memo),
  `state_try_impl`, `match_prog_simple`, asserts, lookbehind; V4:
  `RevProg`, `rev_build`/`rev_expand`/`rev_step_char`/`rev_match`,
  `BrdLexVm.rev`, debug-шов `brd_lex_vm_debug_set_rev`.
- `src/core/lex/brd_lex_a.c/h` — `a_scan_rows`, store
  (`a_span_store_put/get`, `gen`, pins, `note_edit`, `commit_above`),
  `a_scan_row_publish`, `lexa_republish_rows`, `lexa_line_spans_impl/_view`,
  `lexa_row_span_gen`, `lexa_pin_rows`.
- `src/core/lex/brd_lex_internal.h` — `BrdLexRowSpans` (+gen),
  `LEX_ROW_SPAN_{SLOTS,BYTES,STALE}`, `a_span_gen`, `a_pin_first/last`.
- `src/core/lex/brd_lex.c/h` — фасад: `brd_lex_line_view`,
  `brd_lex_row_spans_ready`, `brd_lex_row_span_gen`,
  `brd_lex_pin_rows`, `brd_lex_republish_rows`.
- `src/platform/win32/win_edit_input.c` — `lex_prime`/`lex_step`,
  `lex_visible_missing`/`lex_repair_visible`, quiet-window,
  `scan_step_timer`, `scan_timer_sync` из `WM_PAINT`, `BRED4WM_DOC_APPLY`.
- `src/platform/win32/win_edit_edit.c` — `win_edit_edit_rows_range`,
  `win_edit_invalidate_edit_rows`.
- `src/platform/win32/win_edit_ctl.c/h` — `win_edit_debug_scan_timer`,
  `win_edit_debug_lex_stats`.
- `src/platform/win32/render/win_edit_renderer_d2d.c` — RowKey.span_gen,
  `invalidate_rows`, apply_lex_styles.
- `src/platform/win32/win_main.c` — `highlight_policy_apply` (без
  повторного attach), порядок в `panes_set_doc`.
- `tools/gen_lex_vm.py` — `Builder._trie_*` (V3), `ws_run_safe`,
  `canonical_possessive` (V5), `scope_class`, `literal_seq`;
  `tools/make_lex_a_golden.py` — дублирующий `scope_class`.
- Тесты: `test_brd_lex.c` (`ws_run_memo_preserves_spans`,
  `reverse_lookbehind_matches_forward`, kinds),
  `test_brd_lex_a_doc.c` (`span_gen_tracks_publish`,
  `old_spans_paint_until_scan_confirms`,
  `line_shift_does_not_serve_old_spans`, `republish_evicted_row`,
  `pin_keeps_viewport_rows`, `php_inherited_class_kind`, `incremental_*`),
  `test_render_win32.c` (`invalidate_rows_drops_only_its_rows`,
  `span_gen_rebuilds_published_row`, `comment_edit_rebuilds_affected_rows`,
  `ifdef_edit_rebuilds_affected_rows`, `edit_above_keeps_cached_rows`,
  `comment_delimiters_use_comment_style`),
  `test_edit_win32.c` (`LexViewportKeptPublishedDuringScan`,
  `LexViewportAfterEditFarBelow`, `EditNoteInvalidationRange`),
  `bench_lex.c`, `test_brd_lex_a_tables.c` (допуск бита флагов).
- Доки: `lex_a_scheduler.md` §3.1/§5/§6, `lex_perf.md` §9–12,
  `plan_vm_perf_2026-11-11.md` (V0–V7), `lex_a_golden.md`.

## Открытые вопросы / дальше

- **V5** закрыт канонизацией 2026-11-11 (см. §Что сделано): остаток V7
  `(?:\s+)?+` канонизируется в `X*+` до `ws_run_safe`. Полный
  ATOMIC_END для многобайтовых `(?:...)*+` остаётся вариантом, если
  появятся новые грамматики с такими конструкциями.
  **V4** сделана 2026-11-11: lb-тела давали 57.2 % шагов на `sample.cpp`
  и 62.5 % на `brd_doc.c`; обратный матчер дал ×2.05 (520.6 мс) и
  ×2.31 (653.4 мс).
  **V6** (кандидат-листы по первому байту) и **V2-остаток**
  (ASSERT-инструкция, минус ~8.7 % блоба cpp) — **backlog** с
  2026-11-12: текущих чисел после V4/V5 достаточно.
- **V2-остаток** (генераторная ASSERT-инструкция вместо guard-подпрограмм)
  — необязателен: минус ~8.7 % блоба cpp, ×1.1–1.2.
- **Неотображённые scope.** Census по 19 грамматикам (правила, не
  покрытие): ~530 уникальных имён дают kind 0; после батча 2026-11-12
  закрыты `entity.name.namespace`, `entity.name.scope-resolution`,
  `support.constant`, `support.class.{component,error,structures,surface,
  promise}`. Остались в основном `meta.*`/`fenced_code.*` (фоновые
  scopes, не цветятся намеренно) и единичные `entity.name.label`,
  `entity.name.section`, `support.package.hx`. `support.class.php` и
  `support.class.builtin.php` — PLAIN по решению автора
  (`php_new_content_delimiters`). Любой новый маппинг требует
  перегенерации goldens и правки тестов.
- **Латентный синхронный VM-вызов** в скобках: `brd_lex_span_kind_best`
  может досканировать окно ≤64 строк/8 КБ; в живых прогонах не
  проявлялось, при жалобах — перевести на опубликованные спаны.
- **Мега-строки** (>32 КБ): paint срезом через B, A для них не
  публикуется — осознанно.
- **Quiet-window общий на процесс**: ввод в одной панели откладывает
  скан второй — приемлемо, при необходимости per-doc.
- **Release-числа** после этапа не снимались (политика автора).
- **B-тир остаётся приблизительным**: при вводе возможны краткие
  отличия от A (B->A за ≤тик); устойчивые расхождения считать багом.
- **win_main-порядок** (`panes_set_doc`/`highlight_policy_apply`) не
  покрыт автотестом (модуль приложения не линкуется в ctest).

## Изменённые файлы рабочей копии (не закоммичены; SVN ведёт автор)

`src/core/lex/brd_lex_a.c/h`, `brd_lex.c/h`, `brd_lex_internal.h`,
`brd_lex_vm.c/h` (V4-обратный матчер и debug-шов);
все `src/core/lex/types/brd_lex_vm_blob_*.c` (перегенерированы `--all`);
`src/platform/win32/win_edit_input.c`, `win_edit_edit.c`, `win_edit_ctl.c`,
`win_edit.h`, `win_edit_internal.h`, `win_main.c`,
`render/win_edit_renderer.h`, `render/win_edit_renderer_d2d.c`;
`tools/gen_lex_vm.py`, `tools/make_lex_a_golden.py`;
`tests/bench_lex.c`, `tests/test_brd_lex.c`, `tests/test_brd_lex_a_doc.c`,
`tests/test_render_win32.c`, `tests/test_edit_win32.c`,
`tests/assets/lex_a/*.gold`;
`docs/notes/plan_vm_perf_2026-11-11.md`, `lex_perf.md`,
`lex_a_scheduler.md`, `lex_a_golden.md`, `handoff_lex_vm_2026-11-11.md`,
`handoff_lex_vm_2026-11-11b.md`; `memo.md` (+ архивы
`archive/memo-full-2026-11-11c.md`, `…-11d.md`).

Предыдущий этап (V7: `brd_lex_vm.c/h`, `brd_lex_vm_tables.h`,
`test_brd_lex_a_tables.c`) уже в ревизии 309; V3/цвета/row-cache —
в рабочей копии.
