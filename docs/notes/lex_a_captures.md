# Ярус A4: захваты, фон контекста, backrefs

Дата: 2026-11-07. Статус: A4 закрыт; цифры ниже — A4-срез. После A5 и
аудита A1–A5 актуальные метрики — `lex_a_golden.md` / `lex_a_nested.md`.
Основание — `plan_a4_2026-11-07.md`.
Движок — `src/core/lex/brd_lex_vm.{h,c}`, генератор — `tools/gen_lex_vm.py`,
тесты — `tests/test_brd_lex_a.c`, `tests/test_brd_lex.c`.

## Что реализовано

- **Составные scope.** `scope_list_class()` режет строку по пробелам и берёт
  **последний** ненулевой класс; применяется в `best_scope_class`,
  `content_class`, `capture_classes`. JSON-ключ
  `"string.json support.type.property-name.json"` стал TYPE (6), а не STRING.
- **Фон контекста.** `content_class` берёт только `contentName` → `name` →
  0; captures/patterns в фон не попадают. Пробелы вне контекста остаются
  kind 0 (нет FP), пробел внутри строки — STRING.
- **Group 0.** `captures["0"]`/`beginCaptures["0"]`/`endCaptures["0"]`/
  `whileCaptures["0"]` эмитятся как `CapMap` с флагом
  `BRD_LEX_VM_CAPMAP_WHOLE`; `emit_map()` подставляет span самого матча
  (правило/end/while), не читая caps. Порядок: сначала span правила, затем
  captures — кавычки JSON стали punctuation (9), ключ — TYPE.
- **Внутренние backrefs.** `OP_BACKREF` в caps-пути Pike-VM: строка берётся
  из cap-цепочки (`cap_get`), сравнивается байт за байтом по мере продвижения
  потоков (`Thread.rpos`). Несовпадение/неустановленный слот/выход за строку
  отбрасывает поток — деградация «нет матча», без backtracking.
- **Внешние backrefs (begin → end/while).** Генератор собирает `ext_mask`
  состояния из `\N` в end/while-программах (слоты begin-программы). При push
  `ext_capture()` копирует текст захватов (≤8 слотов, ≤256 Б каждый) в
  интернированные ext-атомы `BrdLexVmStacks`; `ext_idx` входит в кадр и в
  хэш/идентичность стека. `try_end`/`while` передают ext верхнего кадра в
  VM; `backref_bytes()` читает атом. Метка — часть личности стека: два разных
  label дают два разных id.
- **Лимиты захватов.** `BrdLexVm.cap_limit` (по умолчанию `1<<17`), при
  исчерпании — `cap_oom`; `brd_lex_vm_scan_row` возвращает -1, и `brd_lex.c`
  детерминированно уходит в tier B для документа. `state_try_impl` больше не
  мемсетит `mcaps` на каждое правило: инициализация — только если правило
  имеет capmap, push или XML-специализацию; на успешном матче без caps
  массив заполняется 0xFF, чтобы кадр и публичный API оставались
  детерминированными.

## Golden: до и после

| Фикстура | Agreement до | Agreement после | Class до | Class после |
|---|---:|---:|---:|---:|
| `json_small` | 99.39% (FN 5) | **100.00%** (FN 0) | 77.4% | **99.4%** |
| `ini_small` | 87.69% | 87.69% (FP 9, FN 32) | 88.5% | **90.2%** |
| `batch` | 97.20% | **98.04%** (FN 2) | 96.9% | **99.3%** |
| `csv` | 94.46% | 94.46% (FP 51) | 100.0% | 100.0% |

Пороги `test_brd_lex_a`: JSON ≥99.5 agree / ≥99.0 class; INI ≥87.0 / ≥89.5;
BAT ≥97.5 / ≥98.5; CSV ≥93 / ≥99. Фикстуры не перегенерировались — oracle
не менялся, изменились только ожидаемые классы.

Остаток JSON class 99.4% — единичные байты, где oracle берёт внутренний
scope, отсутствующий в 16-классовой карте (не регресс). INI/BAT остатки —
аппроксимации генератора, не связанные с A4.

## Синтетические тесты

`test_brd_lex_a` (27 кейсов, +8 к базе A2/A3):

- `backref_internal` — `(ab)\1`: `abab` матчится, `abac`/`ab` — нет,
  позиции capture-слотов проверены.
- `capmap_whole_match` — group 0: span правила, затем whole-match span
  (later wins); несохранённый слот не эмитится.
- `heredoc_external_backref` — мини-грамматика `<<<(\w+)` + end `^\1$`:
  двухстрочный heredoc закрывается, стек возвращается в root.
- `heredoc_label_identity` — `<<<A` и `<<<B` дают разные id стеков
  (ext входит в идентичность).
- `heredoc_unset_slot` — внешний ref на несохранённый слот: нет матча,
  контекст остаётся открытым, без крэша.
- `heredoc_label_too_long` — метка > 256 Б: атом не сохранён, end не
  матчится (детерминированная деградация).
- `cap_limit_oom` — `cap_limit=2`: `match` и `scan_row` дают -1,
  `cap_oom` выставлен; после сброса лимита VM снова работает.
- `json_background_spaces` — `{"a": "x y"}`: пробел между токенами kind 0,
  пробел внутри строки kind 2, ключ TYPE, кавычки PUNCT.

`test_brd_lex` обновлён под A-точность: кавычки — PUNCT, ключ — TYPE,
`//` комментария — PUNCT, тело — COMMENT; `kind_at` использует «последний
победил» (как рендерер).

## Генераторные проверки MD/PHP

`python -I tools/gen_lex_vm.py --probe md|php` (таблицы не пишутся):

| Язык | States | Rules | Ins | Backref ins | External | Состояний с ext |
|---|---:|---:|---:|---:|---:|---:|
| Markdown | 1026 | 21 327 | 161 615 | 190 | 153 | 88 |
| PHP | 385 | 6 941 | 74 728 | 31 | 21 | 21 |

`skip` не содержит `backref-*`/`ext-ref-missing`: правила с backrefs
компилируются (MD `#raw`, PHP heredoc/nowdoc). Полные таблицы MD/PHP —
A5, вместе с вложенными грамматиками.

## 2026-11-10: `captures.*.patterns` и `captures`-fallback

- Capture-запись с `patterns` компилируется в отдельное состояние
  (`("cap", id(pats), ctx.scope, root.scope)`, include-stack как у root);
  `BrdLexVmCapMap.sub_state` + `BRD_LEX_VM_CAPMAP_SUBSTATE`.
- VM `scan_capture` перетокенизирует capture-подстроку как независимую
  строку через `scan_one_line` (локальный стек 8 кадров, `cap_depth < 8`,
  `lb_epoch++`); `scan_one_line` получил параметры `root_state`/`max_depth`.
- `captures` на begin/end-правилах применяется как fallback к
  `beginCaptures`/`endCaptures`/`whileCaptures` (TextMate-семантика).
- Zero-width begin/push'и ретраятся на той же позиции (до 8 подряд) —
  иначе nested `\G` в C# `type-pattern` терял первый символ.
- Итог по golden: C# 95.49/96.9 → **100.00/100.0**, JS/TS → 100.00,
  HTML/XML class → 100.0, PHP FN 0 (FP 9 прежние), MD 100.00/95.8.
  Подробности — `lex_cs_lookbehind.md`.

## Известные расхождения

- Детерминированный backref ≠ Oniguruma на неоднозначных паттернах
  (нет backtracking-перебора): возможен «нет матча» там, где oracle
  матчит. Крэшей и зацикливаний нет, расхождение видно как FN.
- Более 8 слотов в `ext_mask` или атом > 256 Б → слот не сохраняется,
  внешний ref не матчится.
- `cap_oom` деградирует в B весь A-скан документа (до сброса/перескана),
  а не отдельную строку: после неудачного матча стек контекста уже
  недостоверен.
- Group 0 часто дублирует span правила (оба kind совпадают) — лишняя
  пара в списке спанов, на рендер не влияет.

## Команды

```bat
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/gen_lex_vm.py --probe md
python -I tools/gen_lex_vm.py --probe php
build\test_brd_lex_a.exe
```
