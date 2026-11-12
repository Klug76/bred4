# Handoff: tier-A VM, подсветка и row-хранилище — закрытие этапа (2026-11-12)

> **Исторический срез.** Текущий вход в продолжение —
> `handoff_lex_md_2026-11-12.md` (Python M7.7, md/V8). История
> CSV/PHP/скобок — `handoff_lex_csv_brackets_2026-11-12.md`.
> Детали V8 — `lex_vm_prefilter_2026-11-12.md`.

Дата: 2026-11-12. Статус: **этап закрыт**. Сделаны V4/V5, сняты
Release-числа, добито качество подсветки. Предыдущий срез —
`handoff_lex_vm_2026-11-11b.md` (оставлен историей; этот файл его
заменяет как вход в продолжение). Рабочая копия **не закоммичена** —
SVN ведёт автор; ревизия 309 содержит этап до V3/V7.

## Итог этапа (delta к 11b)

1. **V4 — обратный матчер lookbehind.** VM лениво строит CSR обратных
   рёбер на lb-программу и матчит от `pos` назад вместо перебора до 17
   стартов. Разрешены тела только из CHAR/SPLIT/JMP/ASSERT/SAVE/MATCH;
   вложенные LOOK/LOOK_SIMPLE/LOOK_SET, BACKREF, XML и
   `simple_kind == 5` идут старым путём. Кэш — `BrdLexVm.rev[prog_id]`,
   функции `rev_build`/`rev_step_char`/`rev_expand`/`rev_match` в
   `brd_lex_vm.c`; блоб не менялся. Debug-шов
   `brd_lex_vm_debug_set_rev` + `brd_lex_vm_debug_rev_matches`,
   дифференциальный тест `reverse_lookbehind_matches_forward`.
2. **V5 — канонизация possessive.** `canonical_possessive` в
   `gen_lex_vm.py`: `(?:X+)?+`/`(?:X*)?+` над однобайтовым атомом →
   `X*+`, **до** `ws_run_safe` (иначе правило не получает
   `RULE_WS_RUN`); затем `poss_guard` даёт greedy-цикл с
   lookahead-гардом. Полный ATOMIC_END не понадобился: в 19 языках
   многобайтовых possessive-групп нет (единственный паттерн —
   `(?:\s+)?+` в cpp/md).
3. **Качество подсветки.** Батч `scope_class` (обе копии —
   `gen_lex_vm.py` и `make_lex_a_golden.py`):
   - storage-ключи → KEYWORD (3): `namespace*`, `extern/asm/decltype`,
     `template` (кроме `.template.argument`), C# `record/delegate/
     event/operator/accessor`, JS/TS `type`;
   - `storage.type.internaldeclaration` (JSDoc `@internal`) → COMMENT;
   - `entity.name.namespace*`/`entity.name.scope-resolution*` → TYPE;
   - `support.constant*` → CONSTANT;
   - `support.class*` → TYPE (общее правило; PHP `support.class.php`,
     `.exception.php`, `.builtin.php` и JS/TS `.prototype` — с 2026-11-12);
   - `support.other.attribute*` → ATTRIBUTE.
   Блобы и goldens перегенерированы; метрики golden без изменений.
4. **Release-числа** сняты по указанию автора; V2-остаток и V6
   переведены в backlog.
5. **A9 — доки закрыты (2026-11-12).** `ARCHITECTURE.md` §12 описывает
   row-хранилище/публикации, V4/V5 и текущие golden/perf-числа; `PLAN.md`
   M7.6 и `REQUIREMENTS.md` T10 отмечают 21 язык (CSV-семейство — flat B)
   и A7.7/A8; `third_party.md`
   — состав грамматик волн 1–2. Ручная GUI/Release-приёмка — за автором.

## Текущие числа

### Debug (`bench_lex --profile`)

| Метрика | Значение |
|---|---:|
| `assets/bench/sample.cpp` | **515.7–525.6 мс**, slow rows 5–12, worst 1.68 |
| `src/core/brd_doc.c` | **638.8 мс**, worst 1.55 |
| строка 40 пробелов (46 Б) | **1.18 мс** (до V5 1.56) |
| cpp блоб comp / raw | 579 084 / 2 724 104 |
| md блоб comp / raw | 1 402 675 / 6 272 952 |

### Release (`/O2`)

| Метрика | Значение |
|---|---:|
| `assets/bench/sample.cpp` | **130.9 мс**, slow rows 0, worst 0.81 |
| `src/core/brd_doc.c` | **167.2 мс**, slow rows 0, worst 0.73 |
| `--attach md` 10 МБ | скан 6.65 с, открытие 416 мс, lex 14.6 МБ |

Против baseline V1 (650/730 мс) — ×4.96/×4.37. MD — фоновый worst
case (1.35M строк), не блокирует открытие.

### Тесты

- Golden: 50/50 (CSV A-golden удалён 12.11); cpp 99.44/98.4, c_sample 76.22/96.2, md 100/97.0,
  php 100/99.6, остальные 100/100.
- cpp 9 FN — **пробелы** внутри внешнего `entity.name.function`-span
  (`operator==`), глифы совпадают; визуального эффекта нет.
- c_sample 76 % — свойство грамматик C vs C++ (oracle `source.c` на
  `source.cpp` даёт те же 76.22/96.2), не баг движка.
- `test.bat fast` 49/49 (Debug), `gate.bat` 50/50 + perf 3/3,
  `test.bat full Release` 50/50.

## Инварианты (дополнение к 11b)

1. V4: обратный lb-матчер только для тел CHAR/SPLIT/JMP/ASSERT/SAVE/
   MATCH; вложенные look/backref/XML — старый перебор. Дифференциальный
   тест с `brd_lex_vm_debug_set_rev(false)` обязателен; при расширении
   набора опкодов — сверять с forward на всех goldens.
2. V5: `canonical_possessive` обязан выполняться **до** `ws_run_safe`;
   после правки генератора — `gen_lex_vm.py --all`, `--check`, golden,
   `gate.bat`. Блобы cpp/md меняются, остальные — побайтно прежние.
3. `scope_class` существует в двух копиях и они обязаны совпадать
   (кроме docstring). Любой новый маппинг — обе копии + `make_lex_a_golden.py`
   + `gen_lex_vm.py --all` + `test_brd_lex_a` + `gate.bat`.
4. `support.class*` → TYPE (включая PHP `support.class.php`,
   `.exception.php`, `.builtin.php`; решение 2026-11-12). Fully-qualified
   namespace prefix (`support.other.namespace.php`) — PLAIN, открытый вопрос.
5. Release-сборка/тесты — только по явному указанию автора
   (`gate.bat release` / `test.bat full Release`); SVN не трогать.

## Как мерить

```
build\bench_lex.exe --profile <file> [start_row]
build\bench_lex.exe --view <file> [from] [count]
build\bench_lex.exe --dump <file> <row> [count]
build\bench_lex.exe --slice <file> <row> <start> <len>
build\bench_lex.exe --attach <lang> [mb]
build\bench_lex.exe --edit <file> <row> <col> <del> [target]
```

Release-бинарь — `build\Release\bench_lex.exe`. Проверка таблиц:
`python -I tools/gen_lex_vm.py --all --check`,
`python -I tools/make_lex_a_golden.py --check`.

## Файлы (рабочая копия, не закоммичено)

- `src/core/lex/brd_lex_vm.c/h` — V4: `RevProg`, `rev_*`, `BrdLexVm.rev`,
  debug-шов; `brd_lex_vm_tables.h`/`brd_lex_vm_blob.c` не менялись.
- `tools/gen_lex_vm.py` — `canonical_possessive` (V5), цветовой
  `scope_class`; `tools/make_lex_a_golden.py` — дублирующий `scope_class`.
- все `src/core/lex/types/brd_lex_vm_blob_*.c` — перегенерированы
  (`--all`); `tests/assets/lex_a/*.gold` — перегенерированы.
- `tests/test_brd_lex.c` — `reverse_lookbehind_matches_forward`,
  `ws_run_memo_preserves_spans`; `tests/test_brd_lex_a_doc.c` —
  `php_new_content_delimiters` (обновлён: `support.class.builtin.php` → TYPE),
  `php_class_name_kinds`, row-store тесты 11b; `tests/test_render_win32.c` —
  row-cache/стили 11b; `brd_lex_spans.c` — kind-map «последний спан побеждает»
  (как рендер/golden).
- row-store-часть (flicker/B→A, `LEX_ROW_SPAN_OLD`) — из 11b:
  `brd_lex_a.c/h`, `brd_lex.c/h`, `brd_lex_internal.h`,
  `win_edit_input.c`, `win_edit_edit.c`, `win_edit_ctl.c`,
  `render/win_edit_renderer_d2d.c`, `win_main.c`.
- Доки: `plan_vm_perf_2026-11-11.md` (V4/V5, backlog),
  `lex_perf.md` §12–14, `lex_a_golden.md` (2026-11-12), `ARCHITECTURE.md` §12,
  `PLAN.md` M7.6, `REQUIREMENTS.md` T10, `third_party.md`,
  `acceptance_m7_6.md`, `handoff_lex_vm_2026-11-11b.md` (история), этот файл; `memo.md`.

## Открытые вопросы / backlog

- **V2-остаток** (ASSERT-инструкция вместо guard-подпрограмм) и
  **V6** (кандидат-листы по первому байту) — **backlog** с 2026-11-12:
  текущих чисел достаточно.
- Полный ATOMIC_END (многобайтовые `(?:...)*+`) — только если появятся
  новые грамматики с такими конструкциями.
- **Остаточные unmapped scope** (сознательно не маппим):
  `meta.*`, `fenced_code.block.language/attributes.markdown` (фоновые
  scopes; внешний markup уже красит), `entity.name.label` (B/VS Code —
  без цвета), `entity.name.section.markdown` (внешний markup.heading
  уже даёт MARKUP), `support.package.hx` (низкий impact).
- **Латентный синхронный VM-вызов** в скобках: `brd_lex_span_kind_best`
  может досканировать окно ≤64 строк/8 КБ; в живых прогонах не
  проявлялось. При жалобах — перевести на опубликованные спаны.
- **Мега-строки** (>32 КБ): paint срезом через B, A не публикуется —
  осознанно.
- **Quiet-window общий на процесс** — приемлемо; при необходимости
  per-doc.
- **B-тир приблизителен при вводе** (B→A за ≤тик); устойчивое
  расхождение — баг.
- **win_main-порядок** (`panes_set_doc`/`highlight_policy_apply`) не
  покрыт автотестом (модуль приложения не линкуется в ctest).
- Ручная GUI-приёмка цветов (A9) — за автором; чек-лист —
  `acceptance_m7_6.md`; `bred4.exe` запускать только с его разрешения.
  Release-часть A9 выполнена 2026-11-12: `gate.bat release` — 50/50 +
  perf 3/3, замеры `bench_lex` — в чек-листе.

## 2026-11-12 (позже): CSV-семейство → flat B

CSV/SCSV/TSV переведены на собственный flat-сканер столбцов в B
(`scan_csv`): разделитель `,`/`;`/`\t`, кавычки/`""`, цикл 10 классов,
число столбцов не ограничено; диалект `.csv` выбирается по первой строке
(`,`/`;`/`\t` вне кавычек, ничья → CSV). CSV выведен из A: грамматика
осталась reference-only, blob/golden/oracle удалены; A-языков 18,
golden-фикстур 50. `assets/telemetry.csv` → `lang=scsv`, 25 столбцов.

## 2026-11-12 (позже): Off и RowCache

Симптом: после View → Syntax → Off часть строк оставалась цветной.
Причина: RowKey содержал только `span_gen`, а у B-строк он 0 и при Off
тоже 0, поэтому кэш отдавал старые цвета. В ключ добавлен
`brd_lex_state_id` (0 = подсветка off, иначе lang+1). Попутно
`brd_lex_spans.c` kind-map приведён к контракту «последний спан
побеждает» (как рендер/golden). Регресс — `render.lex_off_drops_cached_styles`.

## 2026-11-12 (позже): примеры скобок и comment-delim

Добавлены `assets/brackets_xml.xml` и `assets/brackets_js.js` для ручной
проверки T7.1. `<!--`/`-->` помечены флагом `comment_delim` в
`langdefs.py`/`BrdLangBracketPair`: пара разрешена в комментарии, остальные
`{}`/`()` внутри — нет. `bench_lex --bracket` досканирует A до строки
запроса, чтобы диагностика совпадала с приложением. Закрывающий `}` может
принадлежать `${` или `{`: `pair_candidates` перебирает все пары (длинный
литерал первым), поэтому обратный поиск от `}` объекта находит внешний `{`
(регресс `template_close_backward`). `meta.embedded.line/expression` — явная
PLAIN-граница (`base_kind=0xFF`): в JS/TS `${(a + b)}` скобки выражения
теперь код и парятся; `meta.embedded.block.*` (Markdown fences, asm) не
затронуты. Регресс — `js_template_expr_is_code`.

## Что не делать

- Не коммитить SVN и не запускать `bred4.exe` для приёмки без
  разрешения автора.
- Не менять одну копию `scope_class` без второй.
- Не менять `support.class*` без перегенерации блобов/goldens; PHP и
  JS/TS `.prototype` уже TYPE с 2026-11-12. `support.other.namespace.php`
  (fully-qualified префикс) пока PLAIN — решение отдельно.
- Не расширять V4 на LOOK/BACKREF/XML без дифференциального теста.
