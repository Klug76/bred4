# Таблицы яруса A: волна 1 (JSON/INI/BAT/CSV)

Дата: 2026-11-07. Статус: A1 — таблицы сгенерированы, checked in, линкуются.
Генератор: `tools/gen_lex_vm.py` + `tools/tmparse.py` (порт r6). ABI:
`src/core/lex/brd_lex_vm_tables.h`. Реестр: `src/core/lex/brd_lex_vm_tables.c`.
Файлы таблиц: `src/core/lex/types/brd_lex_vm_tables_<lang>.c`.
VM/сканер — этап A2; в A1 данные только валидируются C-тестом.

## Размеры

| Язык | Файл | Байт | states | rules | progs | ins | masks | lb-наборы | tries |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| JSON | `brd_lex_vm_tables_json.c` | 21 421 | 8 | 37 | 25 | 113 | 33 | 0 | 0 |
| INI | `brd_lex_vm_tables_ini.c` | 13 577 | 7 | 9 | 19 | 72 | 13 | 0 | 0 |
| BAT | `brd_lex_vm_tables_bat.c` | 265 474 | 26 | 185 | 112 | 804 | 72 | 2 | 1 |
| CSV | `brd_lex_vm_tables_csv.c` | 15 534 | 1 | 1 | 1 | 249 | 5 | 0 | 0 |
| **Итого** | 4 файла | **316 006** | 42 | 232 | 157 | 1238 | 123 | 2 | 1 |

BAT-файл велик из-за trie (1485 узлов, 322 слова) — trie включён в таблицу, как в
r6: рантайм использует его для крупных литеральных альтернатив. Без trie файл
был бы на порядок меньше; при A8 (per-language отчёт/размеры) это первая цель.

## Пропуски и приближения

Для волны 1 генератор не печатал `skip`/`external_missing`/`approx`: все правила
этих грамматик скомпилированы, внешних include нет. Остальные 9 языков в реестре
отдают `NULL` до своих этапов (A5 — вложенные грамматики, A8 — размеры).

## Детерминизм

`python -I tools/gen_lex_vm.py --all --check` — «up to date» для всех четырёх:
эмиттер печатает массивы в порядке обхода грамматики, без времени/хешей/путей
рабочей копии. Повторная генерация даёт побайтово те же файлы.

## Проверка данных

`tests/test_brd_lex_a_tables.c` (ctest, метка `fast;core`): диапазоны индексов
states/rules/progs/ins/capmaps/masks/strings/lb/trie; опкоды 1..11 и цели
переходов внутри программы; `LOOK_SIMPLE` — 10-битные id масок; `SAVE/BACKREF`
слоты < 128; trie-программы без байткода (`simple_kind == 4`); остальные языки —
`NULL`. Тест зелёный на всех четырёх языках.

## Команды

```bat
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/gen_lex_vm.py --lang json
```
