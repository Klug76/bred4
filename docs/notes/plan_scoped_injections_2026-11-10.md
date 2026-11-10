# План: scoped injections (batch 2 FN + PHP blade)

Дата: 2026-11-10. Статус: **сделан** 2026-11-10; Debug-гейт 48/48 + perf
3/3. Основание — `handoff_cs_lookbehind_2026-11-10.md`
§6 и решение по scope: следующий этап после contentName/capture patterns.

## 1. Цель

Применять TextMate injections не только к корню грамматики, а к состояниям,
чей scope-стек удовлетворяет селектору. Закрыть batch 2 FN (`%%F` в
`for`/`echo`) и документированное ограничение «PHP-инъекция только на корне»
(blade).

Критерии:

- `batch.gold`: agree 100.00%, FN 0 (было 99.72/2 FN).
- `php`, `html`, `markdown`, `cs`, `js`, `ts`, `css`, `ps`, `json`, `ini`,
  `csv`, `xml_small` — agree не хуже, class не хуже.
- `gate.bat` Debug зелёный; `gen_lex_vm.py --all --check`,
  `make_lex_a_golden.py --check`, `gen_lang_table.py --check` сходятся.

## 2. Диагноз

- `GrammarBuild.build_root` берёт `grammar.injections` и применяет все
  инъекции к root: селектор разбирается только на наличие `L:` (до/после).
- `#repeatParameter` batch-грамматики инжектится селектором
  `L:meta.block.repeat.batchfile`; состояние `for`-правила имеет
  `name: meta.block.repeat.batchfile`, но инъекция в него не попадает.
- PHP `L:meta.embedded.php.blade` (include `text.html.basic`) должен
  применяться в состояниях blade-heredoc/nowdoc (`name:
  meta.embedded.php.blade`, `contentName: text.html.php.blade`), а сейчас
  применяется только к `text.html.php`.
- vscode-textmate 9.3.2 (`r3_oracle/node_modules`) матчит инъекции в рантайме
  против `contentNameScopesList.getScopeNames()`; селектор — список
  альтернатив через запятую, каждая с приоритетом `L:` (-1), `R:` (+1) или 0;
  выражения: scope (dot-prefix), пробел (descendant), `-` (not), `|`/`,` в
  скобках (or). При совпадении позиции `L:` бьёт базу, база бьёт `R:`.

## 3. Дизайн

1. Портировать токенайзер/парсер/матчер селекторов vscode-textmate
   (`createMatchers` → `d`/`f`) в `tools/gen_lex_vm.py`.
2. Ввести scope-стек состояния:
   - root — `(scopeName,)`;
   - content begin-состояния — родительский стек + `name` + `contentName`
     (каждый разбивается по пробелам);
   - capture-состояние — стек родителя + `name`/`contentName` capture;
   - полный стек входит в ключ `state_cache` (иначе разные контексты
     сольются и дети получат чужой стек).
3. `make_state` вычисляет совпавшие инъекции и добавляет их правила:
   `L:`-инъекции — до собственных правил, остальные — после; паттерны
   инъекций резолвятся относительно root-грамматики (`#…`/`$self`).
4. Приоритет оставить на уровне инъекции (наличие `L:` в строке селектора),
   как сейчас: это сохраняет текущий порядок `#php-tag` в PHP root.
5. Инъекции в capture-состояниях — по стеку capture; отдельный тест не
   обязателен, golden покажет.

## 4. Изменения

- `tools/gen_lex_vm.py` — селекторы, `scopes`, ключи состояний, инъекции в
  `make_state`.
- `src/core/lex/types/brd_lex_vm_tables_*.c` — перегенерировать все.
- `tests/test_brd_lex_a_doc.c` — doc-тест `batch_repeat_parameter`.
- `docs/notes/lex_a_golden.md`, `memo.md`, этот план — результаты.

## 5. Проверки

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
LEX_A_GOLD_DEBUG=1 build\test_brd_lex_a.exe --filter=lex_a_golden.batch
build\test_brd_lex_a.exe
build\test_brd_lex_a_doc.exe
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_lang_table.py --check
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

## 6. Риски

- Рост числа состояний из-за полного scope-стека в ключе; мерить
  `states/rules/progs/ins`, при взрыве — ключ по совпавшему набору инъекций
  и отдельная передача стека детям.
- Расхождение с vscode-textmate на `*`-селекторах: портируется фактическое
  поведение 9.3.2 (без wildcard), а не предполагаемое.
- Порядок инъекций на равной позиции — приближение «до/после»; проверка —
  golden и существующие nested-тесты.

## 7. Вне этапа

- Внешние injection-грамматики (`injectionSelector` в отдельных файлах,
  JSDoc).
- Точная рантайм-семантика tie-break между несколькими инъекциями.
- Квадратика 32-КБ строк и `BrdLexA`.

## 8. Уточнение реализации

Полный порт selector-матчера и флаги по альтернативам в статической
компиляции не пошли: `$self`-рекурсия PHP размножает состояния
(1734–3373 состояний, `state-depth` до 2594) и теряет правила. Полная
семантика vscode-textmate требует рантайм-матчинга инъекций в VM, это
отдельный архитектурный этап.

Итоговая реализация:

- scoped-инъекции только для **простых одно-scope `L:`-селекторов**
  (`L:meta.block.repeat.batchfile`, `L:meta.embedded.php.blade`):
  булев флаг «активна» наследуется состоянием и включается собственным
  `name`/`contentName`-scope правила;
- сложные селекторы (`#php-tag`, HTML `R:`) остаются root-only, как раньше;
- `include_depth` отделён от `state_depth` в `add_patterns` — латентный
  баг: инъекции в глубоких состояниях больше не съедают лимит состояний.

## 9. Результаты

- `batch`: 99.72/99.3 (2 FN) → **100.00/100.0**, FP/FN 0.
- `php`: **100.00/99.6** без изменений; появился doc-тест
  `php_blade_injection` (HTML-тег внутри `<<<BLADE`).
- Остальные golden: agree 100.00, class без регресса (markdown 97.0).
- Таблицы: batch 49/314/178/1091 (файл +17%); PHP 504→1002 состояний,
  106.6k→142.0k инструкций, файл 8.58→12.96 МБ (+51%) — цена полной
  HTML-грамматики внутри blade; MD +3 правила от разделения depth.
  Остальные языки побайтно не изменились.
- `test.bat fast` 47/47; `test_brd_lex_a` 44/44, doc 42/42, tables 15/15,
  lex 18/18, bracket 19/19; `gate.bat` 48/48 + perf 3/3; генераторные
  `--check` сходятся.
- В backlog: рантайм-инъекции в VM (сложные селекторы, рост таблиц),
  квадратика 32-КБ строк, `BrdLexA`.
