# C# lookbehind и captures.*.patterns: отчёт (2026-11-10)

Статус: **сделано**. План — `plan_cs_lookbehind_2026-11-10.md`;
основание — `handoff_lex_refactor_2026-11-10.md` §5–6. В SVN не
коммитилось.

## 1. Что сделано

**A. Line-bounded unbounded lookbehind.**

- Генератор: `mx is None` больше не `lb-unbounded`; пишется sentinel
  `BRD_LEX_VM_LB_UNBOUNDED = 0xFFFF` в `BrdLexVmIns.mask`; тело уходит в
  общий sub-program путь. Ограниченные (`lbsimple`/`lbset`) не менялись.
- `BrdLexVmProg.last_mask_plus1` — last-byte prefilter, считается по NFA
  (объединение байтов рёбер, чья цель eps-достижима из accept; прозрачны
  все zero-width рёбра; backref/пустое тело — фильтра нет).
  Подтверждение: `\.\s*` → `{'.', \t..\r, ' '}`, `using`-тело → `{'g'}`,
  `_\1` → без фильтра.
- VM `lookbehind_ok`: `max_width = pos - line_start` для sentinel;
  last-mask один раз на позицию, first-mask на кандидата; `start >=
  line_limit` отсекается. В caps-путь прокинут `init` (резолв только если
  у sub-программы есть backref), это закрыло MD `(?<=_\1)`.
- `skip_patterns` не режется до 80 символов; печать полного паттерна при
  `LEX_VM_DUMP_SKIP=1`.

**B. `captures.*.patterns`.**

- `capture_entries`/`capture_map`: capture с `patterns` получает вложенное
  состояние (`make_state(("cap", id(pats), …))`, include-stack для cap,
  рекурсивный id кэшируется; пустое/отброшенное состояние — только класс).
- ABI: `BrdLexVmCapMap.sub_state` + `BRD_LEX_VM_CAPMAP_SUBSTATE`.
- VM: `scan_capture` перетокенизирует capture-подстроку как отдельную
  строку через `scan_one_line` (параметры `root_state`/`max_depth`,
  локальный стек `CAPTURE_STACK = 8`, `cap_depth < 8`, `lb_epoch++`).
- Дополнительно: `captures` на begin/end-правилах применяется как
  fallback к `beginCaptures`/`endCaptures`/`whileCaptures` — это дало
  пунктуацию комментариев/тегов и подняло class-метрики.
- Zero-width push'и (nested `\G`-begin в `type-pattern`) ретраятся на той
  же позиции; прогресс форсируется после 8 подряд. Без этого терялся
  первый символ типа (`InvalidOperationException`, `orderby`).

## 2. Golden (Debug, `test_brd_lex_a`)

| Фикстура | Было (agree/class) | Стало | FP | FN |
|---|---:|---:|---:|---:|
| `cs` | 95.49 / 96.9 | **100.00 / 100.0** | 0 | 0 |
| `javascript` | 99.50 / 99.7 | **100.00 / 100.0** | 0 | 0 |
| `ts` | 99.69 / 100.0 | **100.00 / 100.0** | 0 | 0 |
| `markdown` | 98.99 / 91.5 | **100.00 / 95.8** | 0 | 0 |
| `html` | 100.00 / 94.8 | **100.00 / 100.0** | 0 | 0 |
| `html_small` | 100.00 / 98.1 | **100.00 / 100.0** | 0 | 0 |
| `php` | 98.34 / 96.3 | **98.51 / 99.6** | 9 | 0 |
| `xml_small` | 100.00 / 82.7 | **100.00 / 100.0** | 0 | 0 |
| `json`, `ini`, `csv`, `css`, `ps` | — | **100.00 / 100.0** | 0 | 0 |
| `batch` | 99.72 / 99.3 | 99.72 / 99.3 | 0 | 2 |

`batch` 2 FN и `php` 9 FP — предсуществующие приближения грамматик, не
регресс. Порог `lex_a_golden.cs` поднят до ≥99.5 agree / ≥99.0 class.

## 3. Таблицы и генераторы

| Язык | states | rules | progs | ins |
|---|---:|---:|---:|---:|
| C# | 195→259 | 4939→5660 | 697→749 | 33321→34895 (+4.7%) |
| MD | 1026→1155 | 21327→23333 | 4641→4907 | 161653→191612 (+18.5%) |
| PHP | 455→504 | 9973→10731 | 2357→2520 | 79713→106598 (+33.7%) |
| HTML | 327→347 | 6123→6551 | 1843→1881 | 58747→59414 |
| XML | 13 | 30 | 32 | 278→320 |
| JS/TS/PS/JSON/INI/BAT/CSV | почти без изменений (нет capture-паттернов; JS/TS +8 ins от last-mask/`captures`) |

Рост MD/PHP — вложенные fence/injection-грамматики в capture-паттернах.
`lb-unbounded` исчез из skip у всех языков. `gen_lex_vm --all --check`,
`make_lex_a_golden.py --check`, `gen_lang_table.py --check` сходятся.

## 4. Проверки

- `test.bat fast` — 47/47; `test_brd_lex_a` — 44/44 (новые:
  `lex_a_vm.lookbehind_line_bounded`, `DocFixture.cs_await_context`,
  `DocFixture.cs_capture_patterns`); `test_brd_lex` — 18/18 (обновлён
  `multiline_comment`: `/*` и `*/` теперь PUNCT, как в oracle).
- `gate.bat` — 48/48 + perf 3/3; `gate.bat release` — Release-сборка
  `/WX` без предупреждений, 48/48 + perf 3/3. C# golden в Release —
  100.00/100.0 (5.1 мс на фикстуру).
- Perf: adversarial-строка 32 КБ «16 КБ пробелов + 16 КБ токена» —
  **предсуществующая** квадратика: старый Release до правок — 18.8–19.1 с,
  новый Release — 21.7–22.7 с (+15–19% на этом синтетическом кейсе;
  строка без `a`/`await` ведёт себя так же, поэтому это не lookbehind —
  вероятно, zero-width retry и рост таблиц). Обычный скан не пострадал:
  строка `a`×32 КБ — 22 мс (было 51 мс), golden C# в Release — 5.1 мс.
  `--slice sample_minified.js` 2 МБ — 0.75 мс Debug / 0.28 мс Release
  (B-тир). Времена `test_brd_lex_a` не выросли.

## 5. Известные ограничения (не регресс)

- PHP 9 FP, batch 2 FN — старые приближения B-таблиц/генератора.
- Квадратичный скан 32-КБ строки с длинным run'ом одного класса —
  предсуществующее поведение движка (не связано с lookbehind; кандидат на
  отдельный perf-пункт).
- `span_kind_*` остаётся first-covering, рендер — last-wins; вложенные
  capture-спаны это не меняет (уже документировано).
- Инъекции в capture-состояния не добавляются (как и для всех не-root
  состояний `make_state`).
