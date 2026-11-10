# План: семантика `contentName`/capture patterns + await-фикстура

Дата: 2026-11-10. Статус: **сделан** 2026-11-10; Debug-гейт 48/48 + perf
3/3. Основание — `handoff_cs_lookbehind_2026-11-10.md` §6,
решение по scope: PHP 9 FP и await-фикстура делаются сейчас; scoped
injections (batch 2 FN + PHP blade) — следующий этап; квадратика и
`BrdLexA` — backlog.

## 1. Цель

Закрыть PHP 9 FP как семантический баг TextMate, а не приближение
грамматики, и закрепить только что внедрённый C# lookbehind oracle-фикстурой.

Критерии:

- `php.gold`: agree 100.00%, FP 0, FN 0 (class — не хуже 99.6).
- `cs`, `javascript`, `ts`, `markdown`, `html*`, `json`, `ini`, `css`, `ps`,
  `csv`, `xml_small` — не хуже текущих значений; `batch` — без изменений.
- `gate.bat` Debug зелёный.
- `make_lex_a_golden.py --check`, `gen_lex_vm.py --all --check`,
  `gen_lang_table.py --check` сходятся.

## 2. Диагноз

PHP, строка 34 `$obj = new \DateTime('now');`:

- `contentName: meta.function-call.php` красит begin- и end-делимитеры:
  спаны `[7,21) kind=7 'new \DateTime('` и `[26,27) kind=7 ')'`.
  По TextMate `contentName` относится только к содержимому; делимитеры
  получают `name` (если он есть) или внешний фон.
- capture с `patterns` получает общий класс от первого вложенного правила
  (`storage.type` → 6) через `capture_scope_class`; из-за этого
  `\DateTime` красится в TYPE, хотя substate даёт `support.class` (0).

Batch 2 FN (`%%F` в `for`/`echo`) — отсутствие scoped injections
(`L:meta.block.repeat.batchfile`); в этот этап не входит.

## 3. Изменения

1. `tools/gen_lex_vm.py`:
   - `best_scope_class` — только `name` (span правила и begin-матч).
   - `end_kind` состояния — класс `name`, а не `content_class`; `base_kind`
     остаётся `content_class` (фон содержимого).
   - capture с `patterns`: при успешном substate класс capture — только
     собственный `name`/`contentName`; `capture_scope_class` (первое
     вложенное правило) остаётся fallback'ом, когда substate не создан.
2. `src/core/lex/brd_lex_vm.c`:
   - end/while-матч красится `end_kind` (класс `name`); fallback — внешний
     `frame_base_kind(depth - 1)`, а не фон текущего контекста.
3. Перегенерировать все `src/core/lex/types/brd_lex_vm_tables_*.c`
   (`python -I tools/gen_lex_vm.py --all`).
4. `tests/test_brd_lex_a_doc.c`: doc-тест PHP `new`-выражения —
   пробел после `new` и `)` не FUNCTION, `\` — PUNCT, `DateTime` — PLAIN
   (support.class вне 16-классовой карты).
5. Await-фикстура:
   - добавить await-блок в `tests/assets/lex_a/src/highlighting-tests/csharp.cs`
     и в ту же копию в `lex_probe1/r3_oracle`-корпусе;
   - переснять `csharp.cs.oracle.json` через `lex_probe1/r3_oracle/dump_oracle.js`;
   - скопировать oracle в `tests/assets/lex_a/oracle/`;
   - пересобрать `tests/assets/lex_a/cs.gold` (`make_lex_a_golden.py`);
   - при необходимости обновить порог `lex_a_golden.cs` (только вверх).

## 4. Проверки

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
LEX_A_GOLD_DEBUG=1 build\test_brd_lex_a.exe --filter=lex_a_golden.php
LEX_A_GOLD_DEBUG=1 build\test_brd_lex_a.exe --filter=lex_a_golden.cs
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_lang_table.py --check
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Release-гейт — только по отдельному разрешению пользователя.

## 5. Риски

- Снятие blanket-класса с capture patterns может изменить C#/MD/PHP class;
  golden покажет. Если C# просядет — сузить правило до capture без
  собственного `name` и без полного покрытия substate.
- `end_kind` как `name` затрагивает все грамматики с `contentName`;
  таблицы перегенерируются целиком, проверка — golden и `--check`.
- Пересъёмка oracle: временный корпус побайтно совпадает с вендоренным;
  если Node-дамп изменит чужие файлы, копируется только `csharp.cs`.

## 6. Вне этапа

- Scoped injections: batch 2 FN, PHP blade.
- Квадратика на 32-КБ строках.
- `BrdLexA` (этап 4 рефакторинга).
- Изменение 16-классовой карты (`support.class`).

## 7. Результат

- PHP: **100.00% / 99.6%**, FP 0, FN 0; строка `new \DateTime(...)` больше не
  красит пробел и `)` как FUNCTION, `\DateTime` — PLAIN.
- `cs` с await-блоком: **100.00 / 100.0**; старые строки oracle совпали
  побайтно. Фикстура синтаксически валидна: `await` как член класса — вне
  async; кросс-строчный member access остаётся line-bounded (как в
  vscode-textmate). `markdown` class 95.8 → **97.0**; остальные golden без
  изменений.
- Таблицы перегенерированы; значения изменились у cs/css/html/js/md/php/ts,
  счётчики состояний/правил/программ/инструкций не менялись.
- `test.bat fast` 47/47; `test_brd_lex_a` 44/44, doc 40/40, tables 15/15,
  lex 18/18, bracket 19/19; `gate.bat` 48/48 + perf 3/3.
- `gen_lex_vm --all --check`, `make_lex_a_golden --check`,
  `gen_lang_table --check` сходятся.

