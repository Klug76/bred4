# C# lookbehind: план работ (2026-11-10)

Дата: 2026-11-10. Статус: **план, код не менялся**. Основание —
`docs/notes/handoff_lex_refactor_2026-11-10.md` §5–6,
`docs/notes/audit_highlight_2026-11-09.md` §2. Все замеры ниже сняты в
рабочей копии на 2026-11-10.

## 0. Главное: это две разные задачи

**54 `lb-unbounded` — это не 54 правила.** `gen_lex_vm --lang cs` даёт
`skip={'lb-unbounded': 54}`, но dump `skip_patterns` показывает, что это
**два узла грамматики**, оба с одним паттерном `(?<!\.\s*)\b(await)\b`:

| Узел | Паттерн | Попыток |
|---|---|---:|
| `await-expression.match` (`csharp.tmLanguage.json:4269`) | `(?<!\.\s*)\b(await)\b` | 53 |
| `await-statement.begin` (`:1972`) | тот же begin, end — bounded-lookbehind | 1 |

53 попытки — это include `#await-expression` в 53 контекстах: при
`UnsupportedRule` генератор не кэширует неудачу и пробует снова в каждом
состоянии. Тот же паттерн приходит в Markdown через `source.cs`
(`fenced_code_block_csharp`), поэтому у MD тоже 54 из 60 skip'ов.

**112 FN C# — не lookbehind.** В `tests/assets/lex_a/src/highlighting-tests/csharp.cs`
нет ни одного `await`. `LEX_A_GOLD_DEBUG=1` показывает 112 байт: это
`string`, `int`, `List`, `Exception`, `Greeter`, `InvalidOperationException`
и два `=`. Oracle красит их через **вложенные capture-паттерны**
`beginCaptures: {"N": {"patterns": [...]}}`:

- `field-declaration` (`:1228`), `property-declaration` (`:1262`),
  `local-variable-declaration` (`:3192`), `method-declaration` и
  `new`-expression — `captures["N"] -> #type` (30 включений);
- `assignment-expression` (`:4157`) — `beginCaptures["0"] -> #assignment-operators`
  (этот самый `=`).

Генератор `capture_scope_class()` (`tools/gen_lex_vm.py:166-192`) рекурсивно
смотрит `name`/`contentName`/`patterns`, но **не разрешает `include`**:
`{"include": "#type"}` даёт класс 0 и не даёт под-спанов. Это известное
ограничение `captures.*.patterns` (`handoff_t7_t10.md:22`). Тот же механизм
не реализован в VM: `BrdLexVmCapMap` умеет только «слот → один класс».

**Следствие.** Этап A (lookbehind) чинит реальную подсветку `await`/`using`
и 17 FN Markdown (`~~strikethrough~~`), но **C# golden не изменится** — в
фикстуре нет `await`. Критерий handoff «FN заметно ниже 112» достижим только
этапом B (`captures.*.patterns`). A и B независимы, A можно сдать отдельно.

## 1. Текущая картина

### 1.1. Все `lb-unbounded` по языкам

`python -I tools/gen_lex_vm.py --all --check`:

| Язык | `lb-unbounded` | Что именно |
|---|---:|---|
| C# | 54 | `await-expression` ×53, `await-statement.begin` ×1 |
| Markdown | 60 | 54 `await` (через `source.cs`) + 4 strikethrough + 2 `using` |
| JS / TS / HTML / PHP | 1 | `using`/`await using` (общий JS/TS var-expr) |
| остальные | 0 | — |

Три различных тела lookbehind (dump AST через `tm.width`/`tm.Look`):

| # | Тело | Откуда |
|---|---|---|
| A | `.([\t-\r ]){0,}` = `\.\s*` | C#/MD `await` |
| B | `(^using\|[^word]using\|^await\s+using\|[^word]await\s+using)` | JS/TS/HTML/PHP/MD `using` |
| C | `_\1` (backref) | MD strikethrough `~{2,}` (`markdown.tmLanguage.json:3267`) |

Ограниченных lookbehind шире `MAX_LB = 32` в волне нет: `lb-width-%d` ни
разу не встречается. Поднимать `MAX_LB` не нужно — все три тела
неограниченны по существу (`\s*`, `\s+`, backref).

### 1.2. VM уже строчный

`brd_lex_vm_scan_row()` (`brd_lex_vm.c:1659-1683`) кладёт в `Mctx`
`line_start = 0`, `line_end = len`, `line_limit = len + EOL`; буфер — одна
строка плюс её EOL. `brd_lex_vm_text_flat()` (`:1317-1343`) выставляет
`line_start` на начало каждой строки. `lookbehind_ok()` (`:817-829`) уже
ограничивает перебор `start >= c->line_start`.

vscode-textmate токенизирует каждую строку отдельно (буфер строки + `\n`),
поэтому **lookbehind физически не может заглянуть в предыдущую строку**.
Значит «неограниченный lookbehind» в нашей модели — это lookbehind,
ограниченный началом строки; это точная семантика, а не аппроксимация.

### 1.3. Golden сейчас

| Фикстура | Agreement | FP | FN | Class |
|---|---:|---:|---:|---:|
| `cs` | 95.49% | 0 | **112** | 96.9% |
| `markdown` | 98.99% | 0 | **17** | 91.5% |
| `javascript` | 99.50% | 0 | 9 | 99.7% |

17 FN Markdown — ровно строка `~~strikethrough~~`: правило не компилируется
из-за `_\1`. 9 FN JS — одиночные байты имён функций/переменных, к lookbehind
отношения не имеют.

## 2. Этап A — line-bounded unbounded lookbehind

Цель: `lb-unbounded` исчезает из всех skip-счётчиков; `await`/`using`
подсвечиваются; MD strikethrough закрывается; C# golden не меняется
(ожидаемо, это фиксируется в отчёте).

### A1. Генератор (`tools/gen_lex_vm.py`)

1. В `Builder.build()` (`:379-404`), ветка `tm.Look`/`kind == "lb"`:
   - `mx is None` больше не `UnsupportedRule`; вместо этого
     `mx = LB_UNBOUNDED` (`0xFFFF`, влезает в `BrdLexVmIns.mask: uint16_t`).
   - `mx > MAX_LB` оставить как есть (сейчас не срабатывает).
   - `lb_item()`/`lb_seq()` для `mx is None` не вызывать: их быстрые пути
     (`lbsimple`/`lbset`) рассчитаны на фиксированную ширину; неограниченный
     идёт в общий sub-program путь (`look` op) — он уже есть (`:397-404`).
2. Backref внутри тела (`tm.has_node(node.item, tm.BackRef)`) не запрещать:
   sub-program и так получает `has_caps = 1` (`:1131-1145`), нужно только
   прокинуть captures в рантайм (A2).
3. Диагностика (маленькое, но важное): `skip_patterns` сейчас режет паттерн
   до 80 символов (`:1286`, `:1364`, `:1428`) и `report_build()` его не
   печатает. Добавить флаг/env `--dump-skip` (или `LEX_VM_DUMP_SKIP=1`) и
   печать полного паттерна. Именно усечение скрыло, что 54 skip'а — один
   паттерн.

### A2. VM (`src/core/lex/brd_lex_vm.c`, `brd_lex_vm_tables.h`)

1. `lookbehind_ok()` (`:817-829`):
   ```c
   int max_width = in->mask;
   if (max_width == BRD_LEX_VM_LB_UNBOUNDED)
       max_width = pos - c->line_start;
   ```
2. **Last-byte prefilter (обязательный, не опция).** Без него worst case
   квадратичный даже на первой букве: правило `await` диспетчеризуется на
   каждой позиции `a` (`first`-mask = `a`), и каждая попытка сканирует
   назад весь префикс строки — 32-КБ строка из `a` даёт ~10⁹ проверок
   (~секунды). Решение: в `BrdLexVmProg` добавить `uint32_t last_mask`
   (id в общем `masks[]`, `UINT32_MAX` = нет); генератор считает его по
   NFA — объединение байтов рёбер `(u →b v)`, где `v` eps-достижим из
   accept (симметрия `first_mask`, который берёт eps-замыкание старта).
   В `lookbehind_ok` перед перебором:
   `if (pos > line_start && !(p->simple_kind & 0x80) && !mask_has(last, s[pos-1])) return 0;`
   (nullable-тела не фильтруем — 0x80 уже означает «может совпасть
   пусто»). Для `\.\s*` last = `{'.', \t..\r, ' '}` → на `aaaa…`
   отказ за O(1); для `using`-тела last = `{'g'}` — фильтр почти
   абсолютный. Работает и для ограниченных generic-lookbehind (бесплатно,
   тот же op). Семантика та же, что у `tail_mask` в `lb_set_check`
   (`:332-341`) и `TP_TAIL_*` в trie — дизайн уже привычный.
   **Оговорка:** если тело содержит backref, последний байт неизвестен
   (байты `\1` — не статическая маска), и last-mask обязан быть
   `UINT32_MAX` (без фильтра) — иначе MD-правило `_\1` отбросится
   целиком. Генератор: тело с `tm.BackRef` ⇒ нет last-mask.
3. First-byte prefilter на кандидата (в цикле по `w`):
   `if (start >= c->line_limit) continue;`
   `if (!first_ok(prog_at(c->g, in->a), c->s[start])) continue;`
   Для `\.\s*` first-mask sub-program — только `'.'`.
4. Backrefs в lookbehind: сигнатуру `lookbehind_ok()` расширить
   `const uint32_t *init` и передавать его в `match_prog(..., init, ...)`.
   В caps-пути (`add_thread_caps`, OP_LOOK `:683-698`) резолвить
   `linit` так же, как это уже делает lookahead (`:689-691`); в
   fast-пути передавать `NULL` — там lookbehind с внутренним backref
   невозможен: backref ⇒ у паттерна есть группа ⇒ `has_caps = 1` ⇒
   caps-путь.
5. `#define BRD_LEX_VM_LB_UNBOUNDED 0xFFFFu` — в `brd_lex_vm_tables.h`
   рядом с op-кодами; генератор пишет то же значение.
6. Аудит всех мест инициализации `Mctx` (`scan_row` `:1672`,
   `text_flat` `:1322`, `line_flat`, публичные `brd_lex_vm_match` /
   `brd_lex_vm_state_try`): везде `line_start` = начало строки/буфера,
   т.е. line-bound lookbehind корректен во всех входах, а не только в
   `scan_row`.
7. Ограниченные lookbehind (`lbsimple`/`lbset`) не трогать.

### A3. Производительность

Замеры (методика `lex_perf.md`):

- `build\bench_lex.exe --dump tests\assets\lex_a\src\highlighting-tests\csharp.cs 0 159`;
- **C#-корпус ~10 МБ** — фикстура всего 158 строк, конкатенацией до
  объёма (как 10-МБ корпуса в `lex_perf.md`);
- **adversarial-строки**, без них квадратичный хвост не виден:
  (a) 32 КБ `a…a` — проверка, что last-mask режет его за O(1);
  (b) 16 КБ пробелов + 16 КБ `a…a` — last-mask пропускает (перед `a` —
  пробел), остаётся w-цикл по пробелам;
  (c) `. ` × 8 КБ + `a` × 8 КБ — у каждой `a` точка-кандидат рядом,
  каждая отказывает за O(1), но кандидатов O(n) → та же серия, что (b).
  Контроль: точка, за которой чистый пробельный run до `await`,
  завершается early-success на ближайшем кандидате — O(run);
- `build\bench_lex.exe --slice assets\sample_minified.js <…>` (2.35 МБ) —
  контроль общего регресса;
- JS/TS с `using` — редкое правило, но проверить.

Расчёт остаточного риска после A2: с last-mask + first-mask основной
случай — O(run пробелов) на позицию после точки/пробельного run'а.
Кейс (b) остаётся O(n·k): w-цикл бежит по пробелам с дешёвой проверкой
first-mask (`.` не подходит) — ~16 К проверок × 16 К позиций ≈ 2,6·10⁸
простых операций, единицы сотен мс. Если замер подтвердит:

- **A3.1 (контингенси, только по замеру).** Тело вида `prefix + C*`:
  единственный кандидат — байт перед максимальным run'ом класса `C`,
  далее prefix матчится от run-старта (переиспользовать `lb_set_check`:
  его альтернативы уже умеют матчиться назад от заданной позиции).
  O(1) амортизированно. Дешёвая альтернатива — мемо «начало текущего
  пробельного run'а» в VM (позиции monotone), без нового op-кода.

Отдельный суффиксный префильтр для `using` не нужен — его закрывает
last-mask (`'g'`).

`MAX_LB` не поднимать.

### A4. Тесты

- `tests/test_brd_lex_a.c`: мини-грамматика (как `heredoc_*`) с
  `(?<!\.\s*)await` и `(?<=\.\s*)await`: `await`, `.await`, `.   await`,
  `x.await`, начало строки; отдельно — что lookbehind не пересекает границу
  строки (`text_flat`, две строки).
- `tests/test_brd_lex_a_doc.c`: C#-документ с `await Task.Delay(1);`,
  `var x = obj.await;`, `obj.   await` — проверить
  `brd_lex_span_kind_best()` на позиции `await`; `using` в JS/TS.
- **Дыра oracle-покрытия:** в C#-фикстуре нет `await`, значит golden не
  сверяет новое правило с VS Code. Опционально (по решению автора):
  добавить await-блок в фикстуру и переснять oracle-дамп пробником
  `lex_probe1/r3_oracle`, затем `make_lex_a_golden.py` (фикстура+oracle
  идут парой). Минимум — ручная сверка ожиданий с VS Code в отчёте.
- Golden: `markdown` должен закрыть 17 FN (порог поднять после замера);
  `cs` пока остаётся 112 FN — в тесте `lex_a_golden.cs`
  (`test_brd_lex_a.c:1393-1403`) исправить комментарий: FN не от
  lookbehind, а от captures; порог не менять до этапа B.
- `test_brd_lex_a_tables`: новые инварианты — op `LOOK` с
  `mask == 0xFFFF` ссылается на lb-kind prog; `last_mask` либо
  `UINT32_MAX`, либо валидный id в `masks[]`.

### A5. Приёмка A

- `gen_lex_vm --all --check`: `lb-unbounded` = 0 во всех языках.
- `markdown` golden: 17 FN → 0 (или объяснённый остаток), agreement ≥ 99.5.
- `cs` golden: без изменений (95.49 / 96.9, FN 112) — это ожидаемо.
- Остальные golden — не хуже.
- `test.bat fast`, `gate.bat` зелёные. `gate.bat release` — только с
  явного разрешения пользователя.
- Perf: нет регресса > 10%; иначе A3.

## 3. Этап B — `captures.*.patterns` (реальная причина 112 FN)

Цель: вложенная токенизация capture-подстроки, как в vscode-textmate:
capture с `patterns` — это не один класс, а под-грамматика, которая
раскрашивает захваченный текст своими правилами.

### B1. Генератор

1. Заменить `capture_classes(node, key)` (`:195-210`) на
   `capture_entries(node, key, ctx, root, depth)`:
   - для каждой capture-записи `(class, sub_state)`:
     `class = capture_scope_class(v)` (fallback `name`/`contentName`);
   - если есть `patterns`: разрешить includes в контексте правила
     (`resolve_include(inc, ctx, root)`) и собрать состояние через
     `make_state(("cap", id(pats), ctx.scope, root.scope), pats, ctx, root,
     depth + 1)`; пустое состояние → без sub_state;
   - `UnsupportedRule`/`state-depth` → деградация до класса, счётчик
     `capture-state` в `skip_reasons`.
2. `cap_entries()` (`:216-226`) переносит `(kind, sub_state)` в capmap.
3. ABI: в `BrdLexVmCapMap` (`brd_lex_vm_tables.h:54-57`) добавить
   `uint16_t sub_state` и флаг `BRD_LEX_VM_CAPMAP_SUBSTATE` (bit 2).
   Старые инициализаторы `{slot, kind, flags}` остаются валидными: без
   флага `sub_state` игнорируется (пропущенное поле в C равно нулю, поэтому
   наличие sub-state определяется только флагом).
   `_add_capmap()`/`_emit_capmaps()` (`:1031-1040`, `:2104-2111`) — 4-й
   элемент.
4. Кэш capmap'ов ключуется уже с sub_state (tuple сортируется как сейчас).
5. Не разрешать include-циклы: `make_state` кладёт id в `state_cache` до
   обхода patterns, поэтому рекурсия через тот же `id(pats)` завершается;
   дополнительно ограничить `depth` (например, 8) и считать деградации.
6. Режим `no_captures` (probe) — sub-states не собирать, как и классы
   captures сейчас (`:1258`).
7. Контроль роста таблиц: `#type`-состояние одно на грамматику, но rules
   дублируются в каждом capture-состоянии; сверить `states/rules/ins`
   до/после (`--probe cs|md|php|css|html`) — ожидание — единицы процентов.

### B2. VM

1. `emit_map()` (`:1069-1090`): после эмиссии capture-спана, если
   `m->flags & BRD_LEX_VM_CAPMAP_SUBSTATE`, вызвать `scan_capture()`.
2. `scan_capture(c, state, s, e, out, cap, count, overflow)`:
   - сохранить `c->line_start/line_end/line_limit`, `c->anchor`, `c->ext`;
   - выставить `line_start = s`, `line_end = line_limit = e`;
   - локальный `Frame stack[8]`, `depth = 1`, `stack[0].state = state`,
     `anchor = UINT32_MAX`, caps = 0xFF;
   - вызвать `scan_one_line()` (`:1134`) — он уже умеет `while`/push/zero-width;
   - восстановить Mctx.
   Семантика совпадает с vscode-textmate: capture-подстрока
   токенизируется как отдельная строка, поэтому `^`/`$`/`\b`/`\G`/
   lookbehind видят её границы.
3. Защита от рекурсии: `c->cap_depth < 8`, иначе только fallback-класс.
   Локальный стек — маленький (8 кадров), не `MAX_STACK`.
4. Порядок: сначала родительский capture-спан, затем вложенные (рендер —
   last-wins). Учесть известную непоследовательность `span_kind_*`
   (first-covering) в отчёте.
5. Overflow/`cap_oom` — существующие механизмы (`emit_span`, повтор
   `lexa_line_spans` с большим буфером). Вложенные спаны увеличат их
   число на type-тяжёлых строках в 2–4× — рост ёмкости через
   существующий retry, не баг.
6. Реентерабельность: `emit_map` вызывается и из `try_end`/`while`
   (`:1112`, `:1171`) — там мы уже вне `match_prog`, `c->depth` на
   базовом уровне; `scan_capture` использует только локальный стек.
   `match_prog` сбрасывает `vm->cap_n` при `depth == 0` — безопасно,
   т.к. caps родительского матча уже материализованы в `mcaps`.
7. `lb_cache`: ключ `(set_id, pos)` не включает границы скана, а у
   capture-скана они уже. Позиции capture-сканов не пересекаются с
   позициями внешнего скана (внешний никогда не возвращается внутрь
   потреблённого матча), но для гарантии — `vm->lb_epoch++` на входе в
   `scan_capture` (дёшево, снимает вопрос целиком).

### B3. Тесты

- Синтетическая мини-грамматика: match-правило с `captures` →
  sub-state, проверить под-спаны.
- `test_brd_lex_a_doc.c`: C# `string`, `int`, `List<int>`, `Exception`,
  `=` — `brd_lex_span_kind_best()` на каждом.
- Golden C#: после замера выставить пороги с запасом; цель — FN < 10,
  FP 0, agreement ≥ 99.5, class ≥ 99.0.
- `test_brd_lex_a_tables`: `sub_state` в границах `state_count`.
- Perf: C# с большим числом объявлений; JS/TS (у них capture-паттернов 0)
  не должны измениться.

### B4. Приёмка B

- C# golden: 112 FN → < 10 (ожидаемо почти 0), FP 0, class ≥ 99.
- Все 13 golden — не хуже; MD закрыт этапом A.
- `gen_lex_vm --all --check`, `make_lex_a_golden.py --check`,
  `gen_lang_table.py --check` сходятся.
- Debug/Release гейты зелёные (Release — по разрешению).

### B5. Отвергнутая альтернатива: один класс на capture

Дешёвый вариант — разрешить includes в `capture_scope_class` и красить
весь capture одним классом первой попавшейся вложенной `name`. Считаем по
фикстуре: 112 FN = 73 байта keyword.type (класс 3: `string`, `int`) +
33 байта entity.name.type (класс 6: `List`, `Exception`, `Greeter`) +
4 punctuation + 2 operator. Любой единый класс закрывает agreement, но
класс угадывает максимум 73 из 112; при текущем `both` class-agreement
падает с 96.9% до ~95.5% — ниже порога 96.0 теста. Правильная
вложенная токенизация воспроизводит все четыре класса. Отвергнуто.

## 4. Файлы

| Файл | Этап | Что меняется |
|---|---|---|
| `tools/gen_lex_vm.py` | A, B | sentinel `0xFFFF`; dump skip; capture sub-states; capmap 4-tuple |
| `src/core/lex/brd_lex_vm_tables.h` | A, B | `LB_UNBOUNDED`; `BrdLexVmCapMap.sub_state` |
| `src/core/lex/brd_lex_vm.c` | A, B | line-bounded clamp, prefilter, init; `scan_capture` |
| `src/core/lex/types/*.c` | A, B | перегенерация (`--all`) |
| `tests/test_brd_lex_a.c` | A, B | mini-lookbehind, golden thresholds |
| `tests/test_brd_lex_a_doc.c` | A, B | `await`, `using`, типы C# |
| `tests/test_brd_lex_a_tables.c` | A, B | инварианты новых полей |
| `docs/notes/plan_cs_lookbehind_2026-11-10.md` | — | этот план |
| `docs/notes/handoff_lex_refactor_2026-11-10.md` | A/B | статус, корректная причина FN |
| `docs/notes/audit_highlight_2026-11-09.md` | B | исправить атрибуцию 112 FN |
| `docs/notes/lex_a_golden.md`, `docs/notes/lex_perf.md` | A/B | новые цифры/пороги, замеры |
| `memo.md` | конец | запись по факту (перед ней — ротация: файл ~40 КБ, на пороге) |

## 5. Порядок и оценки

1. **A1–A2** — генератор + VM: sentinel, last-mask, first-mask, init:
   ~1 день.
2. **A4** — тесты A + adversarial-замеры: ~0.5 дня.
3. **A3.1** — только если замеры требуют: ~0.5 дня.
4. **B1** — генератор capture-состояний + ABI: ~0.5–1 день.
5. **B2** — runtime `scan_capture`: ~0.5–1 день.
6. **B3** — тесты/golden: ~0.5 дня.
7. Гейты/доки: ~0.5 дня.

Итого ~4–6 дней. A и B сдаются отдельными коммитами/этапами; A не трогает
C# golden и безопасен сам по себе.

## 6. Риски

- **O(n²) на патологических строках.** Основной сценарий убивает
  last-mask (A2 п.2): строка из `a` без `.`/пробела перед позицией — отказ
  за O(1). Остаток — пробельный run + много `a` (~2,6·10⁸ дешёвых
  проверок на 32-КБ строке, A3.1 по замеру). Строка ограничена
  `BRD_LEX_LINE_MAX = 32768`.
- **FP от новых правил.** `await-statement` — begin/end-контекст
  (end `(?<=})|(?=;|})` — zero-width): после компиляции правило
  появится в 54 состояниях C# и в MD; при расхождении pop-момента с
  oracle возможны FP/FN, которые golden по текущим фикстурам **не
  увидит** (await там нет) — закрывает doc-тест A4 и опциональный
  oracle-дамп. Аналогично JS/TS `using`.
- **Рост таблиц от новых состояний.** `await-statement` тянет include
  `#expression` — новое состояние с полным замыканием правил; следить за
  `state-depth`/`state-cap` в skip и `states/rules/ins` после `--all`.
- **Backref в lookbehind.** `_\1` без `init` даёт не «нет матча», а
  неверный матч (negative-lookahead инвертирует отказ) — поэтому A2.4
  обязателен в одном коммите с A1, иначе MD strikethrough может дать FP.
- **Вложенные captures.** Возможны циклы/глубокая рекурсия; спасают
  `state_cache`, `cap_depth` и деградация до класса. Нужен тест на
  `List<List<int>>`.
- **Порядок спанов.** Родитель + дети в порядке last-wins; `span_kind_*`
  (first-covering) останется непоследовательным — это уже
  задокументировано, не регресс.
- **MD/PHP/HTML/CSS** тоже имеют capture-паттерны (38/22/25/12 блоков) —
  этап B может изменить их golden; проверять все 13, а не только C#.
- **Откат.** Оба этапа — генератор+VM+перегенерированные таблицы;
  откат = вернуть три файла и перегенерировать `--all`. SVN не трогать;
  `svn commit`/`revert` — только пользователь. Новые файлы — без
  `svn add`.

## 7. Открытый вопрос

Включать этап B в текущую работу? Рекомендация — **да**: без него
критерий handoff «C# FN заметно ниже 112» недостижим, а 112 FN — это
единственная крупная претензия к C#. Этап A имеет самостоятельную
ценность (`await`/`using`, MD strikethrough) и может быть сдан первым.

## 8. Проверки (команды)

```
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_lang_table.py --check
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
MSYS_NO_PATHCONV=1 cmd /c gate.bat release   # только по явному разрешению
```

Диагностика golden:

```
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe --filter=lex_a_golden.cs
build\bench_lex.exe --dump tests\assets\lex_a\src\highlighting-tests\csharp.cs 0 159
```
