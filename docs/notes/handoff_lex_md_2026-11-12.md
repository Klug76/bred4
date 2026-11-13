# Handoff: Python (M7.7) и md/V8-скан (2026-11-12)

Обновление 2026-11-13: V9 (fence-family), V2-fin (path-sensitive `first_mask`,
inline run-skip) и открытие больших md (max_cells prime) сделаны — актуальный
вход `handoff_md_2026-11-13.md`; md 10 МиБ Debug 10.78→~4.8–5.5 с, open
1096→285 мс.

Дата: 2026-11-12. Статус: **этап закрыт, тесты и гейт зелёные; Release не
перемерялся**. Это текущий вход в продолжение. История: `handoff_lex_vm_2026-11-12.md`
(VM/A9), `handoff_lex_csv_brackets_2026-11-12.md` (CSV/PHP/скобки). Рабочая
копия **не закоммичена** — SVN ведёт автор.

## Что сделано

1. **Python (M7.7), B+A.** В закреплённом VS Code `90ca413d` взята встроенная
   `extensions/python` — `MagicPython.tmLanguage.json` (MIT, MagicStack) +
   `language-configuration.json`; `MagicRegExp` **не вендорен**: MagicPython
   на него не ссылается, а `source.regexp.python` подмешивается в md/cpp.
   B-ярус: `BRD_LEX_F_TRIPLE`, `LS_MLTRIPLE`, `next_triple_char`, тройные
   кавычки, ключевые слова/builtins/types; A-блоб 479 программ / 5422
   инструкции / 19 внешних backref / 0 skip/approx. Регистрация
   `BRD_LANG_PYTHON`, расширения `.py/.rpy/.pyw/.cpy/.gyp/.gypi/.pyi/.ipy/.pyt`,
   `SConstruct`/`SConscript`, shebang, скобки/auto-pairs.
2. **md после Python.** Markdown-грамматика встраивает `source.python` для
   ```` ```python ```` fence; md-блоб перегенерирован, `markdown.md.oracle.json`
   и `markdown.gold` пересобраны с MagicPython. Метрики md прежние — 100/97.0.
3. **V8-префильтры VM (главное для md).** md 10 МиБ был 29.87 с Debug:
   в корне 76 правил, у 75 first-mask = все байты из-за `(^|\G)`, а
   `min_len` не было. Сделано:
   - `first_mask` проходит zero-width `gstart` (первый байт fence-правил —
     `{пробел, таб, обратная кавычка, тильда}`);
   - явная **nullable**: `can_match_empty` → `simple_kind & 0x80`, такие
     правила всегда пробуются, `compute_state_masks` даёт им `stopmask=ALL`;
   - **`min_len`** — нижняя граница consumed-байт (0-1 BFS по байткоду),
     поле `BrdLexVmProg.min_len`, **блоб v2** (`PACKED_PROG=64`), runtime-скип
     `min_len > line_limit - pos`.
   Без nullable сужение по `gstart` ломало cpp golden (99.44→98.50): маски
   вскрыли старую эвристику «nullable = first-mask пуст». После nullable
   cpp снова 99.44/98.4; это главный регресс-канал.
   Подробности/инварианты — `lex_vm_prefilter_2026-11-12.md`.

## Текущие числа

- Языки: **B — 22**, **A — 19** (все, кроме CSV/SCSV/TSV — у них flat-B).
- Golden **51/51**: python 99.12/99.7 (FP 0, FN 17), md 100/97.0,
  cpp 99.44/98.4, c_sample 76.22/96.2 (свойство C vs C++), остальные 100/100.
- Debug `bench_lex --profile`:
  - md 10 МиБ (`build/acceptance/bred4_md_10mb.md`) — **10.78 с** (до V8 29.87);
  - пустые строки — **1.30 с**/МиБ (до V8 26.3);
  - `assets/bench/sample.cpp` — **433.6 мс** (до V8 515.7–525.6);
  - `src/core/brd_doc.c` — **564.4 мс** (до V8 638.8);
  - `highlighting-tests/python.py` — 3.26 мс.
- Release `/O2` после V8 **не пересобирался** (правило: только по указанию
  автора). Старые Release-числа: `sample.cpp` 130.9 мс, `brd_doc.c` 167.2 мс,
  md 10 МиБ 6.65 с — до V8, не использовать как текущие.
- Тесты: `test.bat fast` **49/49**; `gate.bat` **50/50 + perf 3/3**;
  `test_brd_lex_a` 51/51. Генераторы `--check` чисты.

## Инварианты

1. **Блоб A-тира — v3** (после V9). После любой правки генератора:
   `python -I tools/gen_lex_vm.py --all`, затем `--all --check`. Старые блобы
   отвергаются по `BLOB_VERSION`.
2. `min_len == 0` означает «проверку не делать», а не «ноль байт»; так же
   помечаются nullable/неизвестные пути. Не убирать runtime-скип из
   `state_try_impl`.
3. Nullable-правило гейтится `first_mask` (ALL, если есть zero-width путь к
   MATCH без байтового/lookahead-ограничения); `0x80` нужен только
   virtual-EOL проходу. `first_mask` path-sensitive: positive lookahead —
   только при non-nullable под-программе, negative/backref — ALL; `while` не
   входит в `stopmask` (`md_fence_fastpath_2026-11-13.md`).
4. cpp/c_sample golden — **канарейка** first-mask/nullability. Если сужение
   масок ломает cpp, а md/python зелёные — искать nullable-путь, а не
   откатывать gstart.
5. `MagicRegExp` не вендорить: это меняет md/cpp (source.regexp.python).
6. `scope_class` существует в двух копиях (`gen_lex_vm.py`,
   `make_lex_a_golden.py`); при маппингах — обе копии + `--all` +
   `make_lex_a_golden.py` + `test_brd_lex_a` + `gate.bat`.
7. Python B-тир: тройные кавычки — `LS_MLTRIPLE`; slice seed/paint path
   должны переносить состояние; не откатывать к строке без cross-row state.

## Что осталось / следующий шаг

- **Ручная GUI/Release-приёмка** Python и md: `python`-fence, тройные
  кавычки/docstrings, длинные строки, split, индикатор скана, light/dark.
- **Release-числа после V8** снять только по указанию автора; ожидается
  ~2.5–3× на md относительно 6.65 с.
- Остаточные hot spots md: fence-строки (50+ почти одинаковых begin-правил)
  и inline-разбор параграфа. Следующий заметный шаг — группировка fence-правил
  по общему префиксу (combined rule/trie) или отдельный быстрый путь для
  inline; это отдельная задача, не блокирует v1.
- Полный `gate.bat release` — по указанию автора.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/gen_lex_vm.py --lang md --check
python -I tools/make_lex_a_golden.py --check
```

Профиль md (10 МБ не хранится в репозитории):

```bat
python -I tools/gen_acceptance_assets.py
build\bench_lex.exe --profile build\acceptance\bred4_md_10mb.md
```

## Файлы (рабочая копия)

- Python: `tools/grammars/python/`, `tools/langdefs.py`, `tools/lexdefs.py`,
  `src/core/lex/brd_lang.h`, `src/core/lex/brd_lex.h`,
  `src/core/lex/brd_lex_scan_b.{c,h}`, `src/core/lex/brd_lex_b.c`,
  `src/core/lex/types/brd_lex_tables_python.c`,
  `src/core/lex/types/brd_lex_vm_blob_python.c`, `CMakeLists.txt`.
- V8: `tools/gen_lex_vm.py` (`first_mask`, `can_match_empty`, `min_consumed`,
  `compute_state_masks`, `_pack_progs`, `BLOB_VERSION=2`),
  `src/core/lex/brd_lex_vm_tables.h` (`min_len`),
  `src/core/lex/brd_lex_vm_blob.c` (`PACKED_PROG=64`, unpack, version),
  `src/core/lex/brd_lex_vm.c` (`state_try_impl`), все
  `src/core/lex/types/brd_lex_vm_blob_*.c`.
- md: `tests/assets/lex_a/oracle/markdown.md.oracle.json`,
  `tests/assets/lex_a/markdown.gold`, `tests/assets/lex_a/README.md`,
  `docs/notes/lex_a_golden.md`.
- Доки: `docs/PLAN.md` (M7.7/V8), `docs/ARCHITECTURE.md` §12,
  `docs/REQUIREMENTS.md` T10, `docs/third_party.md`, `memo.md`,
  `docs/notes/lex_vm_prefilter_2026-11-12.md`.
