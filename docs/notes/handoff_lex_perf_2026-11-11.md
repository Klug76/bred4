# Handoff: производительность tier-A (C/C++), фризы PageUp/PageDown

Дата: 2026-11-11. Статус: **этап закрыт, живая приёмка пройдена**. Продолжение
цепочки `handoff_cpp_2026-11-10.md` (язык C/C++ уже в продукте) и
`plan_vm_perf_2026-11-11.md` (план V0–V7).

Симптом, с которого начали: на `assets/bench/sample.cpp` (67.5 КБ, 2247 строк,
много отступов по 38 пробелов) и `src/core/brd_doc.c` (72.9 КБ)
редактор в Debug тормозил, Ctrl+End и PageUp/PageDown подвисали.

## Что сделано (не переделывать)

1. **UI-chunk**: `lex_scan_budget` в `win_edit_input.c` — адаптивный
   байтовый квант (64 Б … 64 КБ, цель 2 мс на вызов, сброс при смене
   документа/языка).
2. **Possessive-guard генератора** (`tools/gen_lex_vm.py`, `poss_guard`):
   `X{min,∞}+` для однобайтового X → `X{min} X* (?!X)`. Квадратичность
   отступа снята (50×60 пробелов: 4.28→2.15 с Debug).
3. **Inline-look в VM** (`match_prog_simple`): lookahead-подпрограмма из
   одних CHAR+MATCH (весь guard V1) решается по маске без `match_prog`
   и без `caps_resolve`. Отступ 38→20 мс, 60→32 мс Debug (было 26/43);
   полный `sample.cpp` 2.83→2.55 с.
4. **Row-хранилище A-спанов** (`BrdLex.a_rows` + `a_span_buf`, см.
   `lex_a_scheduler.md` §3.1): сканер публикует спаны каждой строки.
   `brd_lex_line_view` **не запускает VM**: опубликованная строка → A,
   иначе false → фасад отдаёт B. Покраска — memcpy: 80 строк 0.08 мс
   Debug (было до 12–25 мс на строку).
5. **Инвалидация store по строкам**: правка оставляет валидными спаны
   выше `min_row`, ниже — `STALE`. Сходимость возвращает их только при
   `row+1 > a_edit_max`, где `a_edit_max` — объединение всех правок с
   последнего догона/сходимости (replace-all снизу вверх; без объединения
   сходимость вставала раньше правленой строки — поймано
   `test_brd_lex_a_doc.incremental_*`).
6. **Ключ RowCache** — `brd_lex_row_spans_ready(doc,row)`, не `lex_gen`:
   строка пересобирается один раз при публикации. `lex_gen` остался
   ключом точечных кэшей (скобки).
7. **Quiet-window** (`LEX_INPUT_QUIET_MS` = 120 мс): TIMER_SCAN не делает
   lex-шаг после ввода/колеса/скролла/мыши. Окно одно на все панели
   (общий UI-поток/документ), сброс — `win_edit_lex_quiet_reset` из
   `win_edit_set_doc`/`win_edit_lex_refresh`. Тик фона стоит минимум одну
   строку (20–25 мс Debug) и больше не приходит между нажатиями.
8. **Профилирование**: `bench_lex --profile <file> [row]` и
   `--view <file> [from] [count]` (путь отрисовки после полного скана);
   пробники `E:\cpp\work\lex_probe1\probe_cpp_*.py`.

Проверки: golden 21/21 без изменений, `test.bat fast` 48/48, `gate.bat`
Debug 49/49 + perf 3/3. Тесты контракта: `lex.paint_path_never_scans`
(строка за watermark → B без скана), `lex.view_serves_published_row`
(опубликованная строка → A, спаны = точный API, watermark не двигается).

**Живая приёмка 15:18** (Debug, три сессии): `VP_LIB0.CPP` (86.8 КБ,
2703 строки, 72× PgUp/PgDn), `tiednf.cpp` (16.6 КБ, 713, 29×),
`xml_apply.cpp` (37.6 КБ, 1459, 73×). `prof: frame`: max 4.4 / 4.4 /
5.2 мс, p50 1.5 / 1.7 / 1.8 — ни один из 185 кадров не превысил 20 мс
(до фикса: max 350.1 мс, p50 20.8, 38 из 73 >20 мс, 5 >100 мс).
`prof: scan step` >20 мс — два тика на три сессии, оба в простое
(догон после остановки). Выход чистый: `flo exit: 0 live blocks`.

## Текущие числа (Debug)

| файл | полный скан |
|---|---:|
| `assets/bench/sample.cpp` (67.5 КБ) | ~2.55 с |
| `src/core/brd_doc.c` (72.9 КБ) | ~2.96 с |

Покраска опубликованных строк: 80 строк `sample.cpp` — 0.08 мс, 60 строк
`brd_doc.c` — 0.06 мс; отступный хвост (2160..2199) — 0.00 мс.
Живой лог 13:22 (до этапа) — кадры 83/189/350/281/304/344 мс; причина:
RowCache по `lex_gen` пересобирал весь вьюпорт каждый тик, каждый A-ряд
заново прогонялся VM (12–25 мс).

## Что осталось (по порядку)

1. **Приёмка пройдена** (15:18, фризов нет, цифры выше). Живой перепроверки
   не требует; новые кандидаты ниже — только скорость фона.
2. **V3 плана**: Alt-литералов → префиксное дерево NFA (генератор).
   Главный оставшийся источник ширины — identifier/declaration/keyword-
   альтернативы cpp. Ожидание ×1.5–2 на cpp.
3. **V7 плана** (новое наблюдение): на строке из одних пробелов работа
   ~45·N²/2 — `state_try` перебирает ~45 правил с пробелом в first-set,
   и каждое правило с `\s++` съедает run заново с каждой позиции.
   20→1.9 мс, 40→4.3, 80→13.7, 160→45.2 Debug. Кандидат: post-whitespace
   first mask на правило или пропуск стартов внутри `\s`-прогона.
4. **V4**: обратный матчер lookbehind; **V5**: atomic-cut для
   многобайтовых possessive; **V6**: кандидат-листы по первому байту.
5. **V2-остаток** (необязательно): генераторная ASSERT-инструкция с
   маской вместо guard-подпрограмм — минус ~8.7 % блоба cpp, ×1.1–1.2.
6. **Release-цифры** — только по явному указанию автора.

## Где что лежит

- `src/core/lex/brd_lex_a.c`: `a_scan_rows` (бюджет только между
  строками), `a_span_store_{get,put,reset}`, `a_spans_cache_commit_above`,
  `lexa_spans_cache_note_edit`, `lexa_row_spans_ready`,
  `lexa_line_spans_view`, `lexa_line_spans_impl` (точный API),
  watermark, `BRD_LEX_ONDEMAND_*`.
- `src/core/lex/brd_lex_internal.h`: `BrdLexRowSpans`, `LEX_ROW_SPAN_*`,
  `LEX_ROW_SPAN_STALE`, поля `a_rows/a_span_*`, `a_edit_min/max`.
- `src/core/lex/brd_lex.c/h`: `brd_lex_line` (точный),
  `brd_lex_line_view` (без VM), `brd_lex_row_spans_ready`.
- `src/core/lex/brd_lex_vm.c`: `match_prog_simple` (inline-look).
- `src/platform/win32/win_edit_input.c`: `lex_scan_budget`, `lex_prime`,
  `lex_step`, `lex_quiet_touch`/`lex_quiet_active`, `scan_step_timer`.
- `src/platform/win32/win_edit_internal.h`: `LEX_*`, `lex_quiet_until`.
- `src/platform/win32/render/win_edit_renderer_d2d.c`: paint → view API,
  RowKey.lex_a.
- `tests/bench_lex.c`: `--profile`, `--view`, `--attach`, `--dump`,
  `--slice`, `--bracket`.
- `tools/gen_lex_vm.py`: `poss_guard`, `byte_atom`, `SUB_DEPTH`, `LANGS`.
- `docs/notes/lex_a_scheduler.md` §3.1 — контракт row-хранилища;
  `docs/notes/lex_perf.md` §9 — замеры; `plan_vm_perf_2026-11-11.md` —
  план V0–V7.

## Грабли / инварианты

- `brd_lex_line` обязан оставаться точным: на нём держится
  `LexFixture.md_fence_scrolled_first`.
- `brd_lex_line_view` не имеет права запускать VM и менять watermark:
  `LexFixture.paint_path_never_scans`.
- Store-запись валидна только для своей строки/версии: не отдавать
  `STALE` (UINT32_MAX), не «реанимировать» её при сходимости, если
  `row+1 <= a_edit_max`.
- Пустой результат тоже публикуется (count 0), иначе старая запись
  строки, ставшей пустой, воскреснет при сходимости.
- Golden replay гоняет VM на точном malloc: не читать `c->s[pos]` за
  `line_limit`.
- После любого изменения генератора: `python -I tools/gen_lex_vm.py
  --all`, `--check`, `test_brd_lex_a`, `test.bat fast`, `gate.bat`.
- Debug в ~4 раза медленнее Release; фризы воспроизводятся в Debug.
- SVN не трогать; сборка только `build.bat` из корня
  (`MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`).

## Журнал решений

- Почему paint больше не считает A: VM-проход на каждую видимую строку
  дублировал работу фонового скана и давал 350 мс кадры; теперь paint —
  чтение опубликованного (memcpy), а точность появляется по мере скана.
- Почему ключ RowCache — флаг публикации, а не `lex_gen`: глобальная
  генерация меняется на каждом фоновом шаге; ключ по ней пересобирал
  весь вьюпорт на каждый кадр.
- Почему объединение правок, а не последняя `max_row`: replace-all
  идёт снизу вверх, и одиночная `max_row` разрешала сходимости встать
  раньше правленой строки.
- Почему quiet-window, а не только бюджет: ядро проверяет бюджет между
  строками, минимум одна строка — 20–25 мс Debug; тик между нажатиями
  всё равно выглядел фризом.
