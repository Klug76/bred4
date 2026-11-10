# Handoff: подсветка — аудит S1–S6 закрыт, `brd_lex` разделён на модули

Дата: 2026-11-10. Статус: **аудит `audit_highlight_2026-11-09` закрыт
(S1–S6 + дополнительные находки); рефакторинг этапов 1–3 завершён; Debug- и
Release-гейты 48/48 + perf 3/3.** Код только в рабочей копии — SVN не
трогали, коммит за пользователем.

Читать вместе с:
- `docs/notes/audit_highlight_2026-11-09.md` — находки S1–S6 и их статус
  (§4), исходные замеры;
- `docs/notes/handoff_tier_a.md` — A-тир, golden, история;
- `docs/notes/lex_a_golden.md`, `lex_a_scheduler.md`, `lex_a_tables.md`,
  `lex_perf.md` — A-грамматики и замеры;
- `docs/ARCHITECTURE.md` §12 — контракты pad/watermark/рендера.

## 1. Что сделано

**Аудит (S1–S6):**
- S1 — удвоенные кавычки: закрытость строки на конце префикса сообщает
  сканер (`EmitCtx.open_quote/open_esc/edge_quote/edge_esc`), сид продолжает
  строку по флагу, удвоенные пары — `next_doubled_char`, пара/хвост на
  границе среза — `skip`.
- S2 — ключ сида: `content_version` + `row`, `lex_gen` убран (фоновый
  A-скан больше не инвалидирует сид).
- S3 — скобки в хвосте мега-строки: `span_kind_best` классифицирует 32-КБ
  блок вокруг колонки (сид стартует с чекпоинта сетки, блок кэшируется).
- S4 — BAT `REM` в таблице (`line_comments` + `BRD_LEX_F_ICASE`).
- S5 — сетка чекпоинтов сида каждые 64 КБ: прыжок назад ≤64 КБ replay,
  вперёд O(delta); сетка не обрезается.
- S6 — тесты сида: границы/экранирование/блок-комментарий/CSV/правка.

**Дополнительно:**
- `ensure_states` off-by-one: первый запрос строки > 0 не вычислял
  `state[row]` (цикл начинал с ещё неизвестного состояния) — исправлено,
  тест `md_fence_scrolled_first`.
- B-state расширен до `uint16_t`; `LS_MLSTR`/`LS_MLDQ`: C# verbatim
  (`@"…"`, `@$"`, `$@"`) и PS here-string (`@"`/`@'` в конце строки,
  закрытие `"@`/`'@` только в колонке 0).
- PS-строки в B-сканере: backtick экранирует в двойных кавычках, удвоение —
  в обоих стилях, backslash литерален (`scan_string_ps`).
- Комментарии языка MD-фенса в сиде: признак `EmitCtx.line_comment`, а не
  таблица MD (`line_comment_at` удалён).
- Латч тостов cap/scan-limit вынесен в `win_lex_notice.c`, покрыт
  `test_lex_notice_win32`.

**Рефакторинг `brd_lex`:**
- этап 1 — чистый B-сканер в `brd_lex_scan_b.c` (+ внутренний header);
- этап 2 — `BrdLexB` (state + seed + ckpt) в `brd_lex_b.c`;
- этап 3 — A-тир в `brd_lex_a.c`, общий span-кэш/kind-map в
  `brd_lex_spans.c`, окно B — `lexb_line_spans`; фасад — 275 строк.

## 2. Карта модулей

| Файл | Строк | Ответственность |
|---|---:|---|
| `brd_lex.c` | 275 | фасад: attach/detach и cap-политика, `brd_lex_line` (диспетчер A→B), `span_kind_at/best`, gen/lang |
| `brd_lex_a.c` | 370 | A-тир: VM-скан строки, pad/watermark, публичные `brd_lex_scan_*`, `note_content_change*` |
| `brd_lex_b.c` | 390 | B-тир: `BrdLexB` (uint16 state, seed, сетка 64 КБ), `slice_seed`, `lexb_line_spans` |
| `brd_lex_scan_b.c` | 1149 | чистый побайтовый сканер `scan_line` + `EmitCtx` (не знает про `BrdLex`) |
| `brd_lex_spans.c` | 108 | общий выход/кэш: spans, cache key, kind-map, first-covering lookup |
| `brd_lex_internal.h` | 28 | `struct BrdLex { lang, table, BrdLexB b, BrdLexSpans s, a_* }`; видят только фасад и `brd_lex_a.c` |
| `brd_lex_scan_b.h` | 74 | `LS_*`, `QUOTE_ESC_*`, `EmitCtx/emit`, общие хелперы сканера |
| `brd_lex_b.h` | 56 | `BrdLexB`, `SliceSeed`, `lexb_*` |
| `brd_lex_spans.h` | 38 | `BrdLexSpans`, `lexs_*` |
| `brd_lex_a.h` | 9 | `lexa_release/reset_watermark/line_spans` |

Публичный `brd_lex.h` не менялся.

## 3. Инварианты, которые нельзя ломать

- **State word** (uint16): bit0 block, bit1 MD fence, bit2 MD table, bit3
  CDATA, bit4 fence-block, bits5..7 fence language, bit8 `LS_MLSTR`, bit9
  `LS_MLDQ`.
- **`scan_line` с `LS_MLSTR` всегда начинается с колонки 0.** Поэтому
  mid-line окна с MLSTR обрабатываются в `lexb_line_spans`/`slice_seed`, а
  не в сканере.
- **Сид:** ключ (row, content_version); сетка только дописывается
  (позиции растут, повторы пропускаются); `skip` означает «второй байт пары
  или escaped-байт после backtick»; line-comment до EOL.
- **Span-кэш:** ключ (row, start, end, content_version, lex_gen, tier);
  один общий буфер для A и B; kind-map — first-covering (рендер —
  last-wins, это известная непоследовательность, была и раньше).
- **A/B диспетчер:** whole-line сначала A (`lexa_line_spans`), при отказе —
  B. Срезы и мега-строки (>32 КБ) всегда B.
- **`ensure_states`:** сканирует с `state_valid_to - 1` до `row`
  включительно; дальше `BRD_LEX_STATE_SCAN_MAX` (2048) строк — нейтральный
  state (документированный fallback).
- **A-тир:** строки >32 КБ пропускает, перенося контекстный стек «как есть»
  (описано в `lex_a_scheduler.md`).

## 4. Проверки

Итеративно:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
```

Конец этапа:

```
MSYS_NO_PATHCONV=1 cmd /c gate.bat
MSYS_NO_PATHCONV=1 cmd /c gate.bat release   # только по явному разрешению
```

Текущие результаты (2026-11-10): `test_brd_lex` 18/18, `test_brd_lex_a`
43/43, `test_brd_lex_a_doc` 37/37, `test_brd_lex_a_tables` 15/15,
`test_brd_bracket` 19/19; `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3;
`gate.bat release` 48/48 + perf 3/3. `bench_lex --slice sample_minified.js` у 2 МБ:
Debug 31 мс, Release 13.9 мс.

Генераторы: `python -I tools/gen_lex_vm.py --all --check`,
`python -I tools/make_lex_a_golden.py --check`,
`python -I tools/gen_lang_table.py --check` сходятся.

## 5. Что осталось

1. **C# lookbehind — сделан 2026-11-10.** 54 skip'а оказались одним
   паттерном `(?<!\.\s*)\b(await)\b` (2 узла грамматики), а 112 FN — не
   lookbehind, а необработанными `captures.*.patterns` (`#type`,
   `#assignment-operators`). Реализованы line-bounded unbounded lookbehind,
   вложенная токенизация capture-паттернов, `captures`-fallback на
   begin/end и zero-width retry для `\G`-begin. Golden C# **100.00/100.0,
   FN 0**; JS/TS — 100.00; MD — 100.00 (class 95.8). Подробности:
   `lex_cs_lookbehind.md`, план — `plan_cs_lookbehind_2026-11-10.md`.
2. **Документированные ограничения** (не баги, см. audit §3 и `brd_lex.h`):
   - нейтральный fallback после 2048 строк;
   - PS-закрытие here-string только в колонке 0 (PS 7 с отступом не
     поддержан);
   - CSV: кавычки с переводом строки внутри поля не отслеживаются;
   - MD-фенсы: вложенные только JSON/JS/TS;
   - PHP-инъекция только на корне;
   - посессивные квантификаторы как жадные;
   - A-тир пропускает строки >32 КБ;
   - PHP/C# и прочие приближения B-таблиц;
   - PHP 9 FP и batch 2 FN в golden — прежние приближения.
3. **Опционально:** этап 4 рефакторинга — вынести поля A-тира в отдельный
   `BrdLexA` (сейчас они лежат прямо в `struct BrdLex`, функции — в
   `brd_lex_a.c`). Не нужно, пока A не начнёт расти.
4. **Опционально (perf):** предсуществующая квадратика на 32-КБ строках
   с длинным run'ом одного класса (не связана с lookbehind).

## 6. Как делался C# lookbehind (итог)

Исходная гипотеза §6 (разделить 54 правила на группы и поднимать
`MAX_LB`) не подтвердилась: неограниченных тел всего три (`\.\s*`,
`using`, `_\1`), все ограниченные ≤32 уже компилировались. Сделано:

1. `lb-unbounded` компилируется как line-bounded (`mask = 0xFFFF`):
   vscode-textmate токенизирует строку целиком, lookbehind не видит
   предыдущую строку.
2. Last-byte prefilter в `BrdLexVmProg` (иначе O(n²) на каждой `a`).
3. `init` в lookbehind sub-program — для backref-тел (MD strikethrough).
4. `captures.*.patterns` — вложенная перетокенизация capture-подстроки;
   именно это дало 112→0 FN.
5. `captures` как fallback для begin/end/while и zero-width retry —
   добили class/FN.

Критерий §6.4 выполнен: C# FN 112→0, гейты Debug зелёные, perf без
регресса.

## 7. Рабочая копия и SVN

- Репозиторий не модифицировался: `svn commit`/`revert` — только
  пользователь. На момент этапа 3 `svn status` показывает `brd_lex.c`,
  `CMakeLists.txt`, `memo.md` и новые `brd_lex_{a,b,spans}.c/h`,
  `brd_lex_internal.h`; `brd_lex_scan_b.*` и более ранние правки могли быть
  уже закоммичены — сверяйтесь со статусом.
- `memo.md` ротирован; свежие записи — в `archive/memo-full-2026-11-10*.md`.
- Запуск `bred4.exe` для ручной приёмки — только с явного разрешения
  пользователя (см. AGENTS.md).
