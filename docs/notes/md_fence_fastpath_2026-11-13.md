# V9 (fence-family) и V2-fin (first_mask + inline run-skip)

Дата: 2026-11-13. Статус: **этап закрыт**, Debug-гейт зелёный; Release не
пересобирался (по правилу — только по указанию автора). Продолжение
`handoff_lex_md_2026-11-12.md` и `lex_vm_prefilter_2026-11-12.md`.

## Что сделано

### V9 — fence-family (блоб v3)

62 markdown fence-begin'а (61 язык + unknown) шли подряд в 4 состояниях и на
каждой fence-строке перебирались полным Pike-VM до первого совпадения. Теперь
это одна запись family на состояние:

- генератор распознаёт точную AST-форму после `transform`
  (`fence_signature`): `(^|\G)`, `(\s*)`, alt из двух run'ов `` ` ``/`~`,
  `\s*`, группа языка внутри `(?i:...)`, опциональный хвост
  `((\s+|:|,|\{|\?)[^`]*)?$`, либо unknown-lookahead; контракт — `needed={2,3}`,
  одинаковые слоты indent/fence и tail-класс у всех членов;
- литеральные алиасы (folded ASCII) лежат в общем trie, payload слова = offset
  члена (порядок = порядок include, дубликаты сворачиваются к раннему правилу);
- нелитеральные алиасы (6 `\{\.<lang>.+?\}` и 4 c `.`-джокером: `css.erb`,
  `coffee.erb`, `Berksfile.lock`, `.textmate_init`) не переписываются:
  special хранит gate-префикс и `need_len`, а матч делает **оригинальная**
  begin-программа члена; для лидера (offset 0) её prog сохранён в
  `families[].orig_prog`;
- unknown — последний член family, `m = alias_start`, требует отсутствия
  forbid-байта (backtick) до `line_end`;
- синтетический prog лидера: `simple_kind=8`, `first = \s ∪ {`,`~}`,
  `min_len=3`, `has_caps=1`; выбранный член отдаёт свои push/kind/capmap;
  `state_try_impl` при промахе пропускает весь run.

Блоб v3: новые массивы `fence_families` (40 Б) и `fence_specials` (8 Б),
`TrieWord.pad` → payload, заголовок 19 counts / 20 arrays. md: 4 family
(62 правила каждая), один общий trie; raw 6,464,088 Б (+2,016), comp
1,442,722 Б (было 1,433,808; V9-only — 1,437,589), progs 13,136 (+4),
tries 24 (+1).

### V2-fin — path-sensitive first_mask и inline

`first_mask(nfa, start, subs)` теперь возвращает `(mask, unconstrained)`:

- обход только zero-width рёбер; `byte` → OR маски и стоп;
- eps/save, **все** asserts (`bol/text_start/gstart/eol/text_end/wordb/nwordb`),
  lookbehind и `xmlempty` — проход без ограничения;
- положительный lookahead: если под-программа nullable — ограничения нет,
  идём дальше; иначе OR её first-set и стоп;
- отрицательный lookahead, backref, неизвестное ребро — ALL;
- достижение accept без ограничения (zero-width match) — ALL.

Следствие: nullable-правило можно гейтить маской (`first_ok` больше не
короткозамыкает по `0x80`); `compute_state_masks` не форсирует ALL для
nullable и **не включает `while` в `stopmask`** — while исполняется только в
начале строки и не может начинать матч после первого байта. `can_match_empty`
и бит `0x80` оставлены для virtual-EOL прохода nullable-end.

В paragraph-body stopmask стал узким, run-skip заработал; заодно сузились
маски zero-width HTML-begin'ов (`(^[ \t]+)?(?=<style)` → `{space,tab,'<'}`) и
`bold`/`italic` (ветка `\b__` больше не даёт ALL).

### Тесты

- `lex_a_flat.md_fence_family_preserves_spans` (Debug-шов
  `brd_lex_vm_debug_set_fence`): сложный md-документ (индентация, `~`,
  ~~~~, `C#`, `css.erb`, `{.python}`, unknown, attrs, битый fence) — fast
  on/off, побайтовое сравнение span'ов + hits > 0.
- `test_brd_lex_a_tables`: `kind=8` без bytecode, границы family/special,
  payload слов.
- `Edit.ScanMarkRepaintsWhilePending`: допускает fast-finish (INI-скан теперь
  укладывается в первые 20 тиков); completion-invalidation при этом уже учтён
  в снимке.

## Числа (Debug, `bench_lex --profile`)

| файл | было | V9 | V9+V2 |
|---|---:|---:|---:|
| md 10 МиБ (`build/acceptance/bred4_md_10mb.md`) | 10 790 мс | 7 944–8 123 мс | **4 766–5 533 мс** |
| `assets/bench/sample.cpp` | 419.6 мс | 421–461 мс | 412–423 мс |
| `src/core/brd_doc.c` | 571.9 мс | 562.5 мс | 545–570 мс |

Разброс md — машинный шум ±10–15 % (параллельные прогоны завышают); после V2
медленных строк в профиле почти нет (0–4 вместо 104 до V8; worst 0.8–1.3 мс).
Golden 51/51 без изменений: md 100/97.0, cpp 99.44/98.4, c_sample 76.22/96.2,
python 99.12/99.7. `test.bat fast` 49/49; `gate.bat` 50/50 + perf 3/3.

## Инварианты

1. **Family** — только непрерывный run одинаковых по контракту fence-правил:
   `needed={2,3}`, одинаковые слоты indent/fence, tail-класс и fence-пара;
   unknown ровно один и последний. Матчер заполняет только эти слоты; body
   state обязан иметь `ext_mask ⊆ {indent_slot, fence_slot}`.
2. **Priority**: trie-слова в порядке членов; дубликат folded-алиаса остаётся
   за ранним правилом; specials идут по возрастанию offset, и при
   `rule_off >= best_off` цикл прекращается. Не сортировать по длине.
3. **Specials**: матч — оригинальной begin-программой; offset 0 берёт
   `orig_prog` family (лидеру подменён `prog` на синтетический). Gate и
   `need_len` — только необходимые условия, не семантика.
4. **first_mask**: ALL, если есть zero-width путь к MATCH без
   байтового/lookahead-ограничения; positive lookahead даёт ограничение только
   при non-nullable под-программе; negative lookahead/backref/неизвестное —
   ALL. Негативный lookahead нельзя отбрасывать по `unconstrained`: asserts в
   под-программе могут не выполниться.
5. Nullable-правило гейтится маской; бит `0x80` больше не означает
   «всегда пробовать» и нужен только virtual-EOL проверке nullable-end.
6. `while` не входит в `stopmask`.
7. Блоб **v3**: после правки генератора — `python -I tools/gen_lex_vm.py
   --all`, затем `--all --check`; старые блобы отвергаются по `BLOB_VERSION`.
8. cpp/c_sample golden — канарейка first-mask/nullability; md-family
   дополнительно проверяется дифференциальным тестом on/off.

## Файлы

- `tools/gen_lex_vm.py`: `fence_signature`, `_alias_*`, `build_fence_families`,
  `first_mask` (path-sensitive), `compute_state_masks`, `Trie` payload,
  blob v3.
- `src/core/lex/brd_lex_vm_tables.h`, `brd_lex_vm_blob.c`, `brd_lex_vm.c`,
  `brd_lex_vm.h`.
- `src/core/lex/types/brd_lex_vm_blob_*.c` (все 20).
- `tests/test_brd_lex_a.c`, `test_brd_lex_a_tables.c`, `test_edit_win32.c`.

## Backlog

- Спец-матчер fence-end (backref `\2/\3`) и heading — отдельные задачи.
- V6 (per-state кандидат-листы) — по-прежнему backlog.
- Release-числа и ручная GUI-приёмка — по указанию автора.
