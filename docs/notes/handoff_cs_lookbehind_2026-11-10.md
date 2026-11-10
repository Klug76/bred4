# Handoff: C# lookbehind и `captures.*.patterns`

Дата: 2026-11-10. Статус: **сделано**; Debug- и Release-гейты зелёные.
Код и основная документация закоммичены пользователем; на момент передачи
рабочей копии не закоммичены только три файла с Release-результатами
(см. §7). Отчёт — `docs/notes/lex_cs_lookbehind.md`, план —
`docs/notes/plan_cs_lookbehind_2026-11-10.md`.

Читать вместе с:
- `docs/notes/handoff_lex_refactor_2026-11-10.md` — рефакторинг `brd_lex`
  (актуальная модульная карта A/B-ядра);
- `docs/notes/lex_a_captures.md` — captures/backrefs/group 0;
- `docs/notes/lex_a_golden.md`, `lex_perf.md` — golden и замеры;
- `docs/ARCHITECTURE.md` §12 — контракты pad/watermark/рендера.

## 1. Что сделано

**A. Unbounded lookbehind → line-bounded.**
- `tools/gen_lex_vm.py`, `Builder.build`: `mx is None` больше не
  `UnsupportedRule("lb-unbounded")`; в `BrdLexVmIns.mask` пишется
  `LB_UNBOUNDED = 0xFFFF`, тело компилируется общим sub-program путём.
  Ограниченные `lbsimple`/`lbset` не менялись; `MAX_LB` не поднимался.
- `BrdLexVmProg.last_mask_plus1` — last-byte prefilter по NFA
  (`last_mask()` рядом с `first_mask()`): объединение байтов рёбер, чья
  цель eps-достижима из accept; все zero-width рёбра прозрачны;
  nullable-тело или backref ⇒ фильтра нет (0). `0` = нет фильтра, иначе
  `mask_id + 1` (memset тестовых прог в 0 безопасен).
- `brd_lex_vm.c: lookbehind_ok`: sentinel → `max_width = pos -
  line_start`; last-mask один раз на позицию, first-mask на кандидата;
  `start >= line_limit` отсекается; в `match_prog` прокидывается `init`
  (резолвится только если у sub-программы `has_backref`).
- `skip_patterns` больше не режется до 80 символов; полный дамп при
  `LEX_VM_DUMP_SKIP=1`.

**B. `captures.*.patterns`.**
- `capture_entries`/`capture_map`: capture с `patterns` получает
  вложенное состояние `make_state(("cap", id(pats), ctx.scope,
  root.scope), …)`; include-stack для `cap` — `(ctx.scope,)`; рекурсивный
  id кэшируется; пустое/отброшенное состояние — только класс.
- ABI: `BrdLexVmCapMap.sub_state` + `BRD_LEX_VM_CAPMAP_SUBSTATE` (bit 2).
  Без флага `sub_state` игнорируется (старые инициализаторы валидны).
- VM: `scan_capture` перетокенизирует capture-подстроку как отдельную
  строку через `scan_one_line` (локальный стек `CAPTURE_STACK = 8`,
  `cap_depth < MAX_CAPTURE_DEPTH = 8`, `lb_epoch++`, Mctx save/restore).
- `scan_one_line` получил параметры `max_depth` и `root_state`; все
  вызывающие передают `BRD_LEX_VM_MAX_STACK`/`g->root_state`.

**Дополнительно (найдено при верификации).**
- `captures` на begin/end-правилах теперь fallback к
  `beginCaptures`/`endCaptures`/`whileCaptures` (TextMate-семантика) —
  это дало пунктуацию комментариев/тегов и подняло class.
- Zero-width push'и (nested `\G`-begin) ретраятся на той же позиции, до 8
  подряд; прогресс форсируется после лимита. Без этого терялся первый
  символ `type-pattern` (`InvalidOperationException`, `orderby`).

## 2. Текущее состояние

**Golden (Debug; Release C# совпадает).**

| Фикстура | agree / class | FP | FN |
|---|---:|---:|---:|
| `cs` | **100.00 / 100.0** | 0 | 0 |
| `javascript`, `ts` | **100.00 / 100.0** | 0 | 0 |
| `markdown` | **100.00 / 95.8** | 0 | 0 |
| `html`, `html_small`, `xml_small` | **100.00 / 100.0** | 0 | 0 |
| `json`, `ini`, `css`, `ps`, `csv` | **100.00 / 100.0** | 0 | 0 |
| `php` | 98.51 / 99.6 | 9 | 0 |
| `batch` | 99.72 / 99.3 | 0 | 2 |

PHP 9 FP и batch 2 FN — предсуществующие приближения, не регресс.
Порог `lex_a_golden.cs` — ≥99.5 agree / ≥99.0 class.

**Гейты.** `test.bat fast` 47/47; `test_brd_lex_a` 44/44,
`test_brd_lex_a_doc` 39/39, `test_brd_lex_a_tables` 15/15,
`test_brd_lex` 18/18, `test_brd_bracket` 19/19.
`gate.bat` — 48/48 + perf 3/3; `gate.bat release` — Release `/WX` без
предупреждений, 48/48 + perf 3/3.

**Таблицы (после `--all`).**

| Язык | states | rules | progs | ins |
|---|---:|---:|---:|---:|
| C# | 259 | 5660 | 749 | 34895 |
| MD | 1155 | 23333 | 4907 | 191612 |
| PHP | 504 | 10731 | 2520 | 106598 |
| HTML | 347 | 6551 | 1881 | 59414 |
| XML | 13 | 30 | 32 | 320 |
| JS/TS/PS/JSON/INI/BAT/CSV | без структурных изменений (только ABI/last-mask) | | | |

`lb-unbounded` в skip отсутствует у всех языков; остались прежние
`state-depth` (MD 3), `include-missing-#tags`, `begin-no-end`.

## 3. Где что лежит

| Файл | Что |
|---|---|
| `tools/gen_lex_vm.py` | `LB_UNBOUNDED`; `last_mask()`; `capture_state`/`capture_entries`/`capture_map`; `cap_entries` (4-tuple); `_emit_capmaps`; `_emit_progs.last_mask_plus1`; `skip_patterns`/`LEX_VM_DUMP_SKIP` |
| `src/core/lex/brd_lex_vm_tables.h` | `BRD_LEX_VM_LB_UNBOUNDED`; `BrdLexVmProg.last_mask_plus1`; `BrdLexVmCapMap.sub_state`; `BRD_LEX_VM_CAPMAP_SUBSTATE` |
| `src/core/lex/brd_lex_vm.c` | `lookbehind_ok` (clamp/prefilter/init); `scan_capture`; `scan_one_line(max_depth, root_state)`; zero-width retry; `emit_map` (SUBSTATE) |
| `src/core/lex/types/*.c` | перегенерированы все 14 языка |
| `tests/test_brd_lex_a.c` | `lookbehind_line_bounded`; порог C# |
| `tests/test_brd_lex_a_doc.c` | `cs_await_context`, `cs_capture_patterns` |
| `tests/test_brd_lex_a_tables.c` | инварианты `flags/sub_state/last_mask_plus1` |
| `tests/test_brd_lex.c` | `multiline_comment`: `/*`/`*/` теперь PUNCT |

## 4. Инварианты, которые нельзя ломать

- **Line-bounded LB.** `ins.mask == 0xFFFF` означает «до начала строки»;
  vscode-textmate токенизирует строку целиком, lookbehind не видит
  предыдущую строку. `lookbehind_ok` не читает `s[start]` без
  `start < line_limit`.
- **`last_mask_plus1`.** 0 = нет фильтра; backref-тело и nullable-тело —
  всегда 0. Маска должна быть надмножеством возможных последних байтов
  (заузить = ложно отбросить правило).
- **Capmap.** `sub_state` валиден только при `flags & SUBSTATE`; биты
  flags — только `WHOLE|SUBSTATE`. Старые `{slot, kind, flags}` в
  тестах должны оставаться рабочими.
- **`scan_capture`.** Подстрока capture — независимая строка для
  `^`/`$`/`\b`/lookbehind; локальный стек, без утечки контекста наружу;
  `lb_epoch++` на входе (ключ `lb_cache` не включает границы).
- **Zero-width retry.** До 8 zero-width матчей на одной позиции; лимит
  обязателен (иначе цикл), но и меньше нельзя — nested `\G`-begin
  требует минимум двух.
- **`scan_one_line`.** `max_depth` — фактическая ёмкость переданного
  стека (не `MAX_STACK`); `root_state` — состояние при underflow.
- **Порядок captures.** `beginCaptures`/`endCaptures`/`whileCaptures`
  переопределяют `captures` целиком; `captures` — fallback.
- **`span_kind_*`** остаётся first-covering, рендер — last-wins
  (известная непоследовательность, не регресс).
- **A/B диспетчер** и B-тир не менялись: B-тир regex/lookbehind не
  использует.

## 5. Проверки

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
MSYS_NO_PATHCONV=1 cmd /c gate.bat release   # только по разрешению
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_lang_table.py --check
```

Диагностика:

```
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe --filter=lex_a_golden.cs
set LEX_VM_DUMP_SKIP=1 && python -I tools/gen_lex_vm.py --probe cs
build\bench_lex.exe --dump tests\assets\lex_a\src\highlighting-tests\csharp.cs 145 2
build\bench_lex.exe --slice assets\sample_minified.js 0 0 2000000
```

## 6. Что осталось / возможные следующие шаги

1. **PHP 9 FP и batch 2 FN** — предсуществующие приближения; каждый
   разбирается отдельно (сначала `LEX_A_GOLD_DEBUG=1`, затем правило в
   грамматике/генераторе). Не регресс.
2. **Oracle-фикстура с `await`** — сейчас есть только doc-тест; опционально
   добавить await-блок в C#-фикстуру и переснять oracle `r3_oracle`
   (Node), затем `make_lex_a_golden.py`.
3. **Квадратика на 32-КБ строках** с длинным run'ом одного класса —
   предсуществующая; новый Release на синтетике +15–19% (zero-width
   retry/рост таблиц, не lookbehind). Отдельный perf-пункт; строка
   ограничена `BRD_LEX_LINE_MAX = 32768`.
4. **Опционально:** вынести поля A-тира в `BrdLexA` (этап 4
   рефакторинга) — не нужно, пока A не растёт.
5. **Ручная приёмка `bred4.exe`** — только по разрешению пользователя.

`MAX_LB` поднимать не нужно; A3.1 (tail-class специализация) не
понадобилась.

## 7. Рабочая копия и SVN

- Код и основная документация закоммичены пользователем 2026-11-10.
- На момент передачи не закоммичены (Release-результаты, дописаны после
  коммита):
  `docs/notes/lex_cs_lookbehind.md`,
  `docs/notes/plan_cs_lookbehind_2026-11-10.md`, `memo.md`.
- `memo.md` ротирован (`archive/memo-full-2026-11-10d.md`), записи —
  «C# lookbehind и captures.*.patterns», «Release-гейт».
- Новые неверсионные файлы при первом коммите:
  `docs/notes/handoff_cs_lookbehind_2026-11-10.md`,
  `docs/notes/lex_cs_lookbehind.md`, `archive/memo-full-2026-11-10d.md`.
- `svn commit`/`revert` — только пользователь. Запуск `bred4.exe` — только
  с явного разрешения (AGENTS.md).

## 8. Замеры (Release)

- C# golden: 5.1 мс на фикстуру, 100.00/100.0.
- `--slice sample_minified.js` 2 МБ: 0.28 мс (Debug 0.75).
- Adversarial 32 КБ «16 КБ пробелов + 16 КБ токена»: старый Release
  18.8–19.1 с → новый 21.7–22.7 с (+15–19%, предсуществующая квадратика;
  строка без `await` ведёт себя так же). `a`×32 КБ: 51→22 мс.
