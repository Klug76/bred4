# Аудит плана A-тира: LaTeX — 2026-12-07

Проверен `docs/notes/plan_latex_2026-12-07.md` против реестра языков,
A-генератора/VM, B-таблиц, тестов, меню/фильтров и документации. Код не
менялся: аудит — чтение, сверка точек интеграции и пробы в temp.

## 1. Вердикт

План реализуем, архитектурных блокеров нет. Найден один **P1** — содержимое
`itemize`/`tikz`/… окружений красилось бы как FUNCTION (жёлтый цвет),
и восемь **P2** — неточная модель классов, завышенная оценка md-блоба,
пропущенные счётчики/доки, неполные гейты, pinned-манифест и явная проверка
markdown golden. После правок F1–F8 и F15 (внесены в план) реализация
возможна без изменения архитектуры; оценка ~2 рабочих дня выглядит
реалистичной.

## 2. Что проверено

- `BrdLang`/`BRD_LANG_COUNT` (42 → 43), append-only enum, 64 ID-слота Win32,
  TTY-меню, фильтры Open/Save.
- `tools/langdefs.py` (расширения, `head`, скобки, auto pairs),
  `gen_lang_table.py`, `GROUPS`/`DISPLAY`.
- `tools/lexdefs.py`, `gen_lex_tables.py`, `brd_lex_tables_*` (B-таблица).
- `tools/gen_lex_vm.py`, `brd_lex_vm_blob.c`, `CMakeLists.txt`; компиляция
  pinned-грамматики (`LaTeX.tmLanguage.json`, `TeX.tmLanguage.json`).
- `make_lex_a_golden.py`, `test_brd_lex_a.c`, `test_brd_lex_a_tables.c`,
  `test_brd_lex.c`, `test_brd_bracket.c`, `test_dlg_filters_win32.c`,
  `test_hermetic`.
- Markdown-грамматика (include `text.tex.latex`) и пересборка md-блоба с
  LaTeX; fence-таблица.
- `README*`, `ARCHITECTURE`, `PLAN`, `REQUIREMENTS`, `assets/README`,
  `tests/assets/lex_a/README.md`, `memo/facts-common.md`.
- Лицензия/манифест/pinned commit; sha256 файлов.

## 3. Находки

| # | Severity | Находка | Статус в плане |
|---|---|---|---|
| F1 | P1 | `meta.function.environment.*` маппится в FUNCTION (7); у `list`/`tikz`/`frame`/`general` нет `contentName`, поэтому тело окружения красится как функция | Исправлено: §3.1 — исключение 0 в двух `scope_class`, прямой A-тест, `--all --check` |
| F2 | P2 | Модель §5 неточна: `\begin`/`\end` — `support.function.be` (7), а не KEYWORD; `\cite`/`\ref` — `keyword.control` (3); `\frac` — CONST (5); `\left(` — PUNCT (9) | Исправлено: таблица §5 |
| F3 | P2 | Оценка md-блоба завышена: фактическая Δ = **69 703 comp / 392 848 raw**, а не 538 КБ/2,37 МБ — md переиспользует уже встроенные грамматики | Исправлено: §6 |
| F4 | P2 | `memo/facts-common.md:30` («~3,9 МиБ … на 30 языков») не учтён — нужен 31 язык и ~4,5 МиБ | Исправлено: §8 |
| F5 | P2 | Счётчики golden разбросаны: `ARCHITECTURE:1002` (30/32, 67/67), `PLAN:440` (65/65, 30), `REQUIREMENTS:64` (30) — план упоминал только часть | Исправлено: §8 |
| F6 | P2 | В гейтах не было `make_lex_a_golden.py --check` и perf-прогона `bench_lex` | Исправлено: §7/§9 |
| F7 | P2 | Манифест должен браться с pinned commit, а не с `main`; проверенные sha256 совпали, но фиксировать нужно явно | Исправлено: §3, значения ниже |
| F8 | P2 | Исключение §3.1 меняет общий `scope_class`; нужны обе копии (генератор и golden) и проверка, что другие блобы не меняются | Исправлено: §3.1; `--all --check` + `make_lex_a_golden --check` |
| F9 | P3 | `% !tex` без пробела (`%!tex`) не матчился; добавлен вариант | Исправлено: §2 |
| F10 | P3 | `.sty/.cls` upstream отдаёт plain-TeX, мы — LaTeX; принято, записано в ограничения | §10 |
| F11 | P3 | C++ в minted (`source.cpp.embedded.latex`), R/Julia/Haskell/Lua/Ruby/Rust/Scala/Java/gnuplot/asymptote/dot/asy остаются plain | §10 |
| F12 | P3 | `begin-no-end` 5 и shell `#arithmetic_dollar` 40 — известные пропуски; golden подтвердит | §10 |
| F13 | P3 | B-фолбэк: `\%` красится как комментарий; только мега-строки/переходный кадр | §10 |
| F14 | P3 | Курированные скобки не включают `\bigl`/`\Biggl` и `\left.`/`\right.` | §10 |
| F15 | P2 | Markdown golden ожидается неизменным, но это надо проверить явно: fence-таблица не меняется (`fence=4/248`) | §6/§7 |

## 4. P1 подробно

**F1. Содержимое окружений.** Oracle-дамп на пробном `.tex` показывает для
строки `  \item First --- 42` стек `text.tex.latex
meta.function.environment.list.latex`; `scope_class` маппит `meta.function*`
в 7 (FUNCTION, dark `#DCDCAA`). В VS Code этот scope не окрашивается, и текст
списка остаётся обычным. Правило затрагивает `all-balanced-env` (list,
tikz, frame, mpost, general) и `unbalanced-env`; у math/tabular есть
`contentName`, они не страдают, `songs-env` тоже имеет `contentName`.

Фикс: ранний `return 0` для `meta.function.environment` в `scope_class`
(`tools/gen_lex_vm.py:137` и `tools/make_lex_a_golden.py:60`). Других
грамматик это не касается — grep по `tools/grammars` не находит
`meta.function.environment`; существующие A-блобы и `.gold` не меняются.
Проверки: прямой тест `lex_a` (`plain` в `itemize` == 0), полный
`gen_lex_vm.py --all --check`, `make_lex_a_golden.py --check`.

## 5. P2 подробно

- **F2.** По oracle: `\begin` → `support.function.be` (7); `\cite`/`\ref`/
  `\label` → `keyword.control` (3); имена меток → `constant.other.reference`
  (5); `\frac`/`\int` → `constant.other/general.math` (5); `\left(`/
  `\bigl[` → `punctuation.math.bracket.pair.big` (9); `\langle` — CONST (5).
  Плановая таблица §5 приведена к этому виду.
- **F3.** Пересборка md с LaTeX (те же грамматики, что в репозитории):
  1 658 373 / 7 430 816 → **1 728 076 / 7 823 664**; Δ 69 703 / 392 848,
  `fence=4/248` не меняется, `begin-no-end` 6 → 9. Оценка «≈2,20 МБ / 9,8 МБ»
  в плане была неверной; память md растёт на ~0,39 МБ raw, не на 2,37 МБ.
- **F4.** `memo/facts-common.md:30` содержит «~3,9 МиБ сжатых данных на
  30 языков»; после LaTeX это 31 язык и ~4,5 МиБ (0,54 МБ LaTeX + 0,07 МБ
  дельты md). Строка 38 — «A/B — 30, B — 42» — тоже правится.
- **F5.** `ARCHITECTURE:1002` («30 A-языков, 32 фикстуры; 67/67 кейсов»),
  `PLAN:440` («Golden 65/65 (30 фикстур)») и `REQUIREMENTS:64` («Golden:
  30 фикстур») устарели уже сейчас; при обновлении нужно писать фактические
  31/33 и счёт кейсов после гейта, а не механически +1.
- **F6.** `tools/make_lex_a_golden.py --check` — обязательный гейт после
  правки `scope_class` (иначе `.gold` могут разойтись с oracle-маппингом);
  `bench_lex --profile` — не гейт, но нужен для цифр 22 879 правил.
- **F7.** Pinned commit `6bab82bd466f1b30f267895184e1daec353a77df`
  (2026-11-28). Проверенные файлы и sha256:
  `LaTeX.tmLanguage.json` — 197 414 Б,
  `7221ab8d2cee4e0d1c6a87311f75321c9fe40eab920d35491f518057228d689d`;
  `TeX.tmLanguage.json` — 16 906 Б,
  `4d42253bf1fda49a48fe5700309bff0f05321d1e3fce458e33475c0f913e79b4`;
  `language-configuration.json` — 3 360 Б,
  `843492638337b0af1612843e5d9a027e18d397ce501631db8f77831c1441e518`;
  `LICENSE.txt` — 1 045 Б,
  `62b9b932cf5effd097de675f6604f05dc1fa57553ad5e25381563c0cd9a922b4`.
  Манифест собирать по URL pinned commit, не `main`.
- **F8.** Исключение в `scope_class` — единственное изменение общих tools;
  оно не должно менять существующие A-блобы (scope есть только в LaTeX) и
  существующие `.gold` (в oracle-дампах его нет). Это проверяется
  `--all --check` и `make_lex_a_golden --check`.
- **F15.** Markdown golden: в фикстуре нет ```tex; fence-family не изменился,
  но прогон `lex_a_golden.markdown` обязателен (входит в `test.bat full`).

## 6. Ёмкости и совместимость

- **Win32:** 43 языка ≤ 64 ID-слота (`IDM_VIEW_SYNTAX_FIRST..+63`);
  `_Static_assert(BRD_LANG_COUNT - 1 <= 64)` проходит.
- **Open/Save:** `WIN_DLG_FILTER_MAX = 16`; фильтров 11 (All supported,
  Text, 8 групп, All files); `All supported` ~1 116 Б расширений < 2048;
  `compact_spec` web 6 → 7 токенов ≤ 12.
- **TTY:** `TTY_SYNTAX_MAX = BRD_LANG_COUNT + 16 = 59`; элементов
  Auto + Off + 8 заголовков + 43 языка = 53 — запас есть.
- **B-состояние:** LaTeX использует `LANG_PLAIN`, новых битов нет;
  B-таблиц 42 → 43.
- **A-тир:** LaTeX-блоб 537 989 comp / 2 375 440 raw; attach ленивый;
  md-блоб +69 703 comp / +392 848 raw. `g_grammar`/`g_state` массивы
  `BRD_LANG_COUNT` растут на один элемент.
- **Потоки/память:** новых глобалов вне существующего кэша грамматик нет.

## 7. Лицензии

- `jlelong/vscode-latex-basics` — MIT; `LICENSE.txt` вендорится в
  `tools/grammars/latex/`. Грамматика — де-факто стандарт LaTeX Workshop;
  в `docs/third_party.md` фиксируется commit и отсутствие патчей.
- `cpp-grammar-bailout.tmLanguage.json` (523 282 Б) и
  `markdown-latex-combined.tmLanguage.json` (79 977 Б) не вендорятся:
  C++ внутри minted и markdown внутри `\begin{markdown}` остаются plain.
- `language-configuration.json` — 3 360 Б, MIT; в `langdefs.py` попадает
  курированное подмножество (не полный upstream-список), это фиксируется в
  `third_party.md`.

## 8. Остаточные риски

- VM/TextMate-расхождения golden покажет; стартовые пороги 99/98, при
  структурных ограничениях — не ниже 98/96 с записью причины.
- `begin-no-end` 5 (плюс 3 от md-встраивания) — ожидается без видимого
  эффекта; если golden просядет, разобрать конкретный паттерн.
- Глубина вложенности окружений > `MAX_STATE_DEPTH` (128) теоретически
  обрежет стек; для реальных `.tex` маловероятно.
- `.sty/.cls` получают LaTeX-грамматику, а не plain-TeX upstream; пакетные
  команды вроде `\DeclareOption` красятся только generic-правилом.
- `.ctx` (ConTeXt) — generic-команды, LaTeX-специфика не помогает.
- B-фолбэк `\%` и отсутствие математики/команд на мега-строках.
- Скобки: только курированный набор, без `\bigl`/`\Biggl` и невидимых
  `\left.`/`\right.`.
- Скорость скана LaTeX (22 879 правил, больше cpp) не измерена; `bench_lex`
  даст цифры, при регрессе — отдельный разбор `first_mask`/prefilter.

## 9. Вывод

После F1–F8 и F15 план можно реализовывать: в ядре меняются реестр/enum,
сгенерированные таблицы и два `scope_class` (узкое исключение), плюс
вендоренная грамматика, блоб, B-фолбэк, golden и доки. Архитектура A/B,
палитра и платформенные слои не переделываются; главный риск — качество
golden и скорость скана, оба проверяемы штатными гейтами.
