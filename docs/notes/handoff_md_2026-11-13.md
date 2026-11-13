# Handoff: md-подсветка и открытие (V9/V2-fin, max_cells prime)

Дата: 2026-11-13. Статус: **этап закрыт**, Debug-гейт зелёный; Release не
пересобирался (по правилу — только по указанию автора). Рабочая копия **не
закоммичена** — SVN ведёт автор. История: `handoff_lex_md_2026-11-12.md`
(Python/M7.7 + V8), `handoff_lex_vm_2026-11-12.md` (VM/A9),
`handoff_lex_csv_brackets_2026-11-12.md` (CSV/PHP/скобки). Подробности этого
этапа — `md_fence_fastpath_2026-11-13.md` и `md_open_max_cells_2026-11-13.md`.

## Что сделано

1. **V9 — fence-family (блоб v3).** 62 md fence-begin'а (61 язык + unknown)
   в 4 состояниях заменены одной записью family на состояние. Генератор
   распознаёт точную AST-форму (`fence_signature`); литеральные алиасы — в
   общем folded-trie (payload = offset члена, дубликаты к раннему правилу);
   нелитеральные (6 `\{\.<lang>.+?\}` + `css.erb`/`coffee.erb`/
   `Berksfile.lock`/`.textmate_init`) — specials с gate/need_len и матчем
   оригинальной begin-программой; unknown — последний, `m = alias_start`.
   Синтетический prog лидера: `simple_kind=8`, `first = \s ∪ {`,`~}`,
   `min_len=3`, `has_caps=1`; выбранный член отдаёт свои push/kind/capmap.
   Блоб v3: `fence_families` (40 Б), `fence_specials` (8 Б), `TrieWord.pad` →
   payload, заголовок 19 counts / 20 arrays. md: `fence=4/248`, comp
   1 442 722 Б / raw 6 464 088 Б (+2 КБ), progs 13 136 (+4), tries 24 (+1).
   Debug-шов `brd_lex_vm_debug_set_fence`; дифференциальный тест
   `lex_a_flat.md_fence_family_preserves_spans`.
2. **V2-fin — path-sensitive `first_mask` + inline run-skip.** `first_mask`
   проходит asserts/lookbehind; positive lookahead учитывает first-set
   под-программы только при non-nullable, negative lookahead/backref → ALL;
   zero-width путь к MATCH без ограничения → ALL. Nullable-правило гейтится
   маской (`first_ok` больше не короткозамыкает по `0x80`; бит оставлен
   virtual-EOL проходу nullable-end); `while` исключён из `stopmask`.
   В paragraph-body включился run-skip; сузились маски zero-width
   HTML-begin'ов и bold/italic. cpp/c_sample golden не изменились.
3. **Открытие больших md.** `brd_cells_max_prime` на load/recovery: сид
   `max_cells` верхней оценкой (`bytes + (BRD_TAB_SIZE−1)·tabs`, табы через
   `memchr`, без UTF-8) + существующий инкрементальный shrink-проход в
   фоновом таймере. `brd_cells_recompute_max` остаётся для тестов/полных
   пересчётов; `bench_lex --attach` печатает фазу `prime`.
4. **Пробники md.** `assets/acceptance/md_acceptance.md` (312 строк: inline,
   blockquote/списки/таблицы/HTML, все группы fence-алиасов, attributes,
   тильды, индентация, вложенность, unknown, unclosed EOF, длинные строки,
   Unicode); `md_frontmatter.md` (repro известного бага); README обновлён.
   `tools/gen_acceptance_assets.py` получил `--realistic` (round-robin
   prose/lists/tables/fences, ~1 fence на 17 строк) и `--mb N`.

## Текущие числа

Debug, `bench_lex --profile` (машинный шум ±10–15 %):

| | было | стало |
|---|---:|---:|
| md 10 МиБ synthetic | 10 790 мс | **4.8–5.5 с** |
| md 10 МиБ realistic | — | **3.99–4.02 с** |
| `sample.cpp` | 419.6 | 412–423 мс |
| `brd_doc.c` | 571.9 | 545–570 мс |
| open md 10 МиБ (`--attach md 10`) | 1096.4 мс | **285.3 мс** |
| — doc | 227.1 | 224.9 |
| — cells/prime | 840.2 | **31.1** |
| — attach | 29.0 | 29.3 |

Golden 51/51 без изменений: md 100/97.0, cpp 99.44/98.4, c_sample
76.22/96.2, python 99.12/99.7. `test.bat fast` **49/49**; `gate.bat`
**50/50 + perf 3/3**. `gen_lex_vm.py --all --check` и
`make_lex_a_golden.py --check` зелёные.

## Инварианты

1. **Блоб v3.** После любой правки генератора — `python -I
   tools/gen_lex_vm.py --all`, затем `--all --check`. Старые блобы
   отвергаются по `BLOB_VERSION`.
2. **Family** — непрерывный run одинаковых по контракту fence-правил:
   `needed={2,3}`, одинаковые слоты indent/fence, tail-класс и fence-пара;
   unknown ровно один и последний; body state `ext_mask ⊆ {indent,fence}`.
   Приоритет — порядок членов (не длина); specials по возрастанию offset с
   ранним выходом; specials матчатся оригинальными программами (offset 0
   берёт `orig_prog` family).
3. **first_mask**: ALL при zero-width MATCH без байтового/lookahead-
   ограничения; positive lookahead ограничивает только при non-nullable
   под-программе; negative lookahead/backref/неизвестное — ALL. Nullable
   гейтится маской; `0x80` — только virtual-EOL. `while` не входит в
   `stopmask`.
4. **max_cells**: seed — верхняя оценка (`cells <= bytes + tab-slack`), точный
   проход публикует только после полного прохода; до этого скролл может быть
   шире (безопасная сторона); правки во время прохода grow-sync. Фоновый
   проход — 2 мс/15 мс тик.
5. cpp/c_sample golden — канарейка first-mask/nullability; md-family —
   дифференциальный тест fast on/off.
6. `MagicRegExp` не вендорить (меняет md/cpp).

## Исправлено после handoff

**md-frontmatter (13.11).** `\A`/`\z` переведены на границы документа
(`BRD_LEX_VM_DOC_START/END` в `scan_row`), плюс VM переносит захваты из
positive lookahead: без этого end `\1` из begin `\A(?=(-{3,}))` не разрешался
и блок не закрывался даже без ложного переоткрытия. Подробности —
`md_frontmatter_doc_anchors_2026-11-13.md`; repro больше не воспроизводится.

## Что осталось / следующий шаг

- **Ручная GUI-приёмка**: открыть `assets/acceptance/md_acceptance.md`
  (fences/specials/inline/тильды/вложенность), затем realistic 10 МиБ
  (`build/acceptance/bred4_md_10mb_real.md`) — оценка открытия и фонового
  скана; проверить `md_frontmatter.md` (YAML-блок, заголовки, линейка).
- **Release-числа и `gate.bat release`** — только по указанию автора.
- **Doc-фаза open** ~225 мс на 1.35M строк (заполнение `BrdLine[]` из
  line-index) — bulk-transform/ленивый line-index, отдельная задача.
- **Backlog**: спец-матчер fence-end (backref `\2/\3`), heading, V6
  (per-state кандидат-листы).
- SVN-коммит рабочей копии — за автором.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_acceptance_assets.py --realistic
python -I tools/gen_acceptance_assets.py --realistic --mb 50
build\bench_lex.exe --profile build\acceptance\bred4_md_10mb_real.md
build\bench_lex.exe --attach md 10
```

GUI-лог открытия: `bred4_dbg.log` (`loaded <path>: ... max_cells=..., <ms>`);
после фикса `max_cells` в логе — seed-оценка, точная приходит фоновым проходом.

## Файлы (рабочая копия)

- Lexer: `tools/gen_lex_vm.py`, `src/core/lex/brd_lex_vm.c`,
  `brd_lex_vm.h`, `brd_lex_vm_blob.c`, `brd_lex_vm_tables.h`,
  `src/core/lex/types/brd_lex_vm_blob_*.c` (все 20).
- Open: `src/core/brd_doc.c/.h`, `src/platform/win32/win_doc_load.c`,
  `win_main_recovery.c`, `tests/bench_lex.c`, `tests/test_brd_doc.c`.
- Тесты: `tests/test_brd_lex_a.c`, `test_brd_lex_a_tables.c`,
  `test_edit_win32.c` (ScanMark tolerates fast finish).
- Пробники: `assets/acceptance/md_acceptance.md`,
  `md_frontmatter.md`, `assets/acceptance/README.md`,
  `tools/gen_acceptance_assets.py`.
- Доки: `docs/notes/md_fence_fastpath_2026-11-13.md`,
  `docs/notes/md_open_max_cells_2026-11-13.md`, `docs/PLAN.md` (M7.6),
  `docs/ARCHITECTURE.md` §4/§12, `docs/REQUIREMENTS.md` T10, `memo.md`
  (+ `archive/memo-full-2026-11-13.md`).
