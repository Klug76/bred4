# Handoff: CSV-семейство, PHP-классы и скобки (2026-11-12, после A9)

Дата: 2026-11-12. Статус: **этап закрыт, тесты зелёные**. Это история
(CSV/PHP/скобки); текущий вход — `handoff_lex_md_2026-11-12.md` (Python
M7.7 + V8 md). `handoff_lex_vm_2026-11-12.md` — история VM/A9 (секции
«позже» оставлены для контекста). Рабочая копия **не закоммичена** — SVN
ведёт автор.

## Что сделано после A9

1. **CSV/SCSV/TSV — flat-сканер в B.** CSV выведен из A: TextMate-грамматика
   имеет 10 capture-групп, а безлимитную раскраску в VS Code даёт
   semantic-token provider, не TextMate. Теперь CSV-семейство обслуживает
   `scan_csv` в B:
   - разделитель `,`/`;`/`\t`, кавычки и `""`; TSV без кавычек;
   - спан поля включает завершающий разделитель;
   - классы циклится по 10: PUNCT, KEYWORD, FUNCTION, COMMENT, STRING,
     VARIABLE, NUMBER, TYPE, MARKUP, CONST; число столбцов не ограничено;
   - срез переносит номер столбца и состояние кавычек через
     `SliceSeed.csv_col`/`EmitCtx.quote_skip`.
   Новые языки `BRD_LANG_SCSV`/`BRD_LANG_TSV`, режимы `CSV_SEMI`/`CSV_TAB`.
   Детект `.csv` — по первой строке: `,`/`;`/`\t` вне кавычек, ничья → CSV;
   `.scsv`/`.tsv`/`.tab` — по расширению. `win_session.attach_language` и
   `bench_lex` используют `brd_lang_detect`. A-грамматика CSV, `csv.gold`,
   CSV-oracle и A-тесты удалены; `tools/grammars/csv/` — reference-only.
   `assets/telemetry.csv` → `lang=scsv`, 25 столбцов, `1,47` внутри поля.
2. **PHP `support.class*` → TYPE.** Общее правило `support.class*` → 6:
   PHP `support.class.php` (`new User`, type hints, `use`),
   `.exception.php` (catch), `.builtin.php` (`DateTime`, `PDO`, `SplStack`,
   `ArrayObject`, `Exception`), а также JS/TS `Foo.prototype`. Прежнее
   решение «PHP PLAIN» отменено. Fully-qualified префикс
   (`\App\Model\`, `support.other.namespace.php`) пока **PLAIN** — открытый
   вопрос. Для визуального просмотра — `assets/php_builtins.php`.
3. **Off и RowCache.** Off оставлял B-строки цветными: RowKey содержал только
   `span_gen`, а у B и у off он 0. В ключ добавлен `brd_lex_state_id`
   (0 = off, иначе lang+1); `RowKey`/`RowCache` включают `lex_id`.
   Регресс — `render.lex_off_drops_cached_styles`. Попутно
   `lexs_build_kind_map`/`lexs_span_kind_in` переведены на контракт
   «последний спан побеждает» (как рендер/golden).
4. **T7.1 — читаемость и примеры.** Тёмная тема: `bracket` был почти фоном
   (`0.227/0.239/0.255`), теперь `0.220/0.420/0.620`; порядок отрисовки
   selection → crosshair → **bracket** → глифы. Примеры:
   `assets/brackets_xml.xml`, `assets/brackets_js.js`,
   `assets/brackets_ts.ts`; пункты в `acceptance_m7_6.md`.
   `<!--`/`-->` помечены `comment_delim`: пара разрешена в комментарии,
   остальные `{}`/`()` внутри — нет. `pair_candidates` перебирает все пары
   для неоднозначного close (`}` у `${` и `{`). `meta.embedded.line/
   expression.*` — явная PLAIN-граница (`base_kind=0xFF`), поэтому скобки
   внутри JS/TS `${...}` — код; `meta.embedded.block.*` (Markdown fences,
   asm) не затронуты.

## Текущие числа

- **A-языков — 18**, B — 21 (включая CSV/SCSV/TSV); selectable — 21.
- Golden: 50/50 кейсов, 20 фикстур; cpp 99.44/98.4,
  c_sample 76.22/96.2 (свойство грамматик C vs C++), MD 100/97.0,
  PHP 100/99.6, JS/TS 100/100, остальные 100/100.
- Debug `bench_lex --profile`: `assets/bench/sample.cpp` ~515–526 мс,
  `src/core/brd_doc.c` ~639 мс. Release (A9, до flat-B/скобок):
  `sample.cpp` 130.9 мс, `brd_doc.c` 167.2 мс; `--attach md` 10 МБ —
  открытие 402–406 мс, скан 6.63–6.71 с, lex 14.6 МБ.
- Тесты: `test.bat fast` 49/49; `gate.bat` **50/50 + perf 3/3**;
  `test_brd_lex_a` 50/50, `test_brd_lex_a_doc` 68, `test_brd_bracket` 22,
  `test_render_win32` 56. Генераторы `--check` чисты.
- Release после flat-B/скобок **не перемерялся** — только по указанию автора.

## Инварианты

1. CSV/SCSV/TSV — **только B**; A-грамматики у них нет. Не возвращать CSV в A
   без oracle/golden и пересмотра 10-column ограничения.
2. Колоночный цикл CSV — 10 классов, спан включает разделитель; срез обязан
   переносить `csv_col`/кавычки через `SliceSeed`.
3. `scope_class` существует в двух копиях (`gen_lex_vm.py`,
   `make_lex_a_golden.py`) и они обязаны совпадать (кроме docstring). Любой
   маппинг — обе копии + `gen_lex_vm.py --all` + `make_lex_a_golden.py` +
   `test_brd_lex_a` + `gate.bat`.
4. `support.class*` → TYPE (PHP и JS/TS `.prototype`, решение 2026-11-12);
   `support.other.namespace.php` — PLAIN, решение отдельно.
5. `meta.embedded.line/expression` — `base_kind=0xFF` (explicit plain);
   `meta.embedded.block.*` сохраняет внешний фон. `frame_base_kind` обязан
   сбрасывать фон на 0xFF.
6. `RowCache` ключуется `span_gen` + `brd_lex_state_id`; любой новый вход,
   влияющий на стили строки, обязан попасть в `RowKey`. Kind-map — last-wins,
   как рендер и golden.
7. `comment_delim` разрешает пару в комментарии только для самой пары;
   `pair_candidates` перебирает кандидатов от длинного литерала к короткому.
   Bracket-заливка — выше selection и crosshair.
8. Release-сборка/тесты — только по указанию автора; SVN не модифицировать;
   `bred4.exe` запускать только с разрешения автора.

## Открытые вопросы / backlog

- **Fully-qualified PHP namespace prefix** (`support.other.namespace.php`) —
  PLAIN; посмотреть `assets/php_builtins.php` (`\App\Model\User`) и решить.
- **CSV многострочные quoted-поля** не поддерживаются (строка — единица
  сканирования); при необходимости — отдельная задача.
- **V2-остаток** (ASSERT-инструкция) и **V6** (кандидат-листы по первому
  байту) — backlog с 2026-11-12.
- Полный ATOMIC_END — только если появятся новые грамматики с
  многобайтовыми possessive-группами.
- Остальные пункты backlog — в `PLAN.md` (тёмная тема UI, CMakeLists/WinSCP,
  C/C++ уже сделан, виртуальное пространство, мультикурсор и т.д.).
- Ручная GUI/Release-приёмка — за автором; `acceptance_m7_6.md` обновлён.

## Файлы (рабочая копия)

- core/lex: `brd_lang.{h,c}`, `brd_lang_table.{h,c}` (generated),
  `brd_lex.{h,c}`, `brd_lex_scan_b.{h,c}`, `brd_lex_b.{h,c}`,
  `brd_lex_spans.c`, `brd_lex_vm.c`, `brd_lex_vm_tables.h`,
  `brd_bracket.{h,c}`; `types/brd_lex_tables_{scsv,tsv}.c`,
  `brd_lex_tables_registry.c`; A-блобы перегенерированы, CSV-блоб удалён.
- platform: `win_session.c`, `render/win_theme.c`,
  `render/win_edit_renderer_d2d.c`.
- tools: `langdefs.py`, `lexdefs.py`, `gen_lang_table.py`,
  `gen_lex_tables.py`, `gen_lex_vm.py`, `make_lex_a_golden.py`.
- tests/assets: `test_brd_bracket.c`, `test_brd_lex_a_doc.c`,
  `test_brd_lex_a_tables.c`, `test_render_win32.c`, `bench_lex.c`;
  `tests/assets/lex_a/*`; `assets/brackets_{xml.xml,js.js,ts.ts}`,
  `assets/php_builtins.php`, `assets/telemetry.csv`.
- docs: `ARCHITECTURE.md` §12, `PLAN.md` M7.6, `REQUIREMENTS.md` T10,
  `third_party.md`, `acceptance_m7_6.md`, `lex_a_golden.md`,
  `lex_a_scheduler.md`, `memo.md`; этот файл.

## Как собирать и мерить

```bat
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

```bat
build\bench_lex.exe --profile <file> [start_row]
build\bench_lex.exe --view <file> [from] [count]
build\bench_lex.exe --dump <file> <row> [count]
build\bench_lex.exe --slice <file> <row> <start> <len>
build\bench_lex.exe --attach <lang> [mb]
build\bench_lex.exe --edit <file> <row> <col> <del> [target]
build\bench_lex.exe --bracket <file> <row> <col>
```

Проверка таблиц:

```bat
python -I tools/gen_lang_table.py --check
python -I tools/gen_lex_tables.py --check
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
```

## Что не делать

- Не коммитить SVN и не запускать `bred4.exe` для приёмки без разрешения
  автора.
- Не менять одну копию `scope_class` без второй.
- Не возвращать CSV в A и не менять колоночный цикл без пересборки
  блобов/golden.
- Не менять `support.class*` без перегенерации блобов/golden; PHP и JS/TS
  `.prototype` уже TYPE. `support.other.namespace.php` — PLAIN до решения.
- Не менять `comment_delim`/`pair_candidates` без примеров в `assets/` и
  тестов `test_brd_bracket`/`test_brd_lex_a_doc`.
- Не расширять V4 на LOOK/BACKREF/XML без дифференциального теста.
