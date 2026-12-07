# План A-тира: LaTeX — 2026-12-07

Источник: грамматика `jlelong/vscode-latex-basics` (MIT), commit
`6bab82bd466f1b30f267895184e1daec353a77df` (2026-11-28). Это де-факто
стандартная LaTeX-грамматика для VS Code (LaTeX Workshop). Вендорим
`LaTeX.tmLanguage.json` (197 414 Б) и `TeX.tmLanguage.json` (16 906 Б);
`LaTeX` включает `text.tex`, поэтому plain TeX подсвечивается тем же языком.

## 1. Решения

- **Один язык:** `latex`, display `LaTeX`, группа `web` / «Web & Markup»
  после `md`. Отдельных записей «TeX» и «BibTeX» в v1 нет.
- **Только A-тир.** B-таблица остаётся минимальным фолбэком (строки >32 КБ
  и кадры до публикации A-спанов). Свой TEX-сканер в v1 не пишем.
- **Расширения:** `.tex`, `.ltx`, `.ctx`, `.sty`, `.cls`, `.bbx`, `.cbx` —
  объединение upstream-объявлений `latex` и `tex` из `package.json`.
  `.ctx` (ConTeXt) upstream тоже отдаёт LaTeX-грамматике, принимаем.
- **Не берём:** `.dtx`/`.ins` (DocTeX — другая грамматика, 205 КБ) и `.bib`
  (BibTeX — отдельный язык, отдельный плагин при необходимости).
- **Диагностику не делаем:** баланс `\begin`/`\end`, скобок и математики —
  отдельный этап, если понадобится.
- **`cpp-grammar-bailout` не вендорим:** 523 КБ — форк C++ ради minted;
  `source.cpp.embedded.latex` останется plain, то есть C/C++ внутри
  minted/lstlisting не подсвечивается. Embedded-языки Python, Shell,
  JS/TS, CSS, HTML, XML и YAML уже в реестре и подхватятся автоматически.
- **Образцы синтетические**, в `assets/lex/web/sample.tex`; приватных
  образцов в репозитории нет.

## 2. Реестр и язык

`tools/langdefs.py`:

- `id: "latex"`, `exts: ["tex", "ltx", "ctx", "sty", "cls", "bbx", "cbx"]`,
  `files: []`, `first: []`;
- `head`: `["\\documentclass", "\\usepackage", "\\begin{document}",
  "\\ProvidesPackage", "\\ProvidesClass", "\\NeedsTeXFormat", "% !tex",
  "%!tex"]` — sniff для файлов без полезного расширения; `% !TeX` magic
  comment тоже маркер (с пробелом и без);
- `brackets`: курированный набор из upstream
  `latex-language-configuration.json`: `{}`, `[]`, `()`,
  `\left(`→`\right)`, `\left[`→`\right]`, `\left\{`→`\right\}`,
  `\langle`→`\rangle`, `\left|`→`\right|`, `\lvert`→`\rvert`,
  `\lVert`→`\rVert`. Полный upstream-список (~70 пар, включая все
  `\bigl`/`\Biggl`) не переносим: шум в auto-close и лишние проходы
  `brd_bracket`; `\left.`/`\right.` (невидимые делимитеры) опускаем.
- `auto`: `{}`, `[]`, `()`, `\left(`→`\right)`, `\left[`→`\right]`,
  `\left\{`→`\right\}`, все с `not_in = ("comment",)`; `$` не автозакрываем.

`src/core/lex/brd_lang.h`: append-only `BRD_LANG_LATEX` перед
`BRD_LANG_COUNT`. Перегенерировать `src/core/lex/brd_lang_table.{h,c}` через
`tools/gen_lang_table.py`.

`GROUPS`: `("web", "Web & Markup", ["html", "xml", "css", "md", "latex"])`.
Порядок остальных групп не меняется; «семь/восемь групп» не трогаем.

Win32-фильтры: расширения попадут в «All supported» и групповой фильтр
автоматически. В `src/platform/win32/win_dlg_filters.c` добавить `*.tex` в
`k_compact`-строку группы `web` (7 токенов ≤ 12) — иначе в компактном
выпадающем списке LaTeX не виден. `test_dlg_filters_win32` прогоняется, но
не меняется.

## 3. A-тир: вендоринг и генерация

`tools/grammars/latex/`:

- `LaTeX.tmLanguage.json`, `TeX.tmLanguage.json` — как есть, без патчей;
- `language-configuration.json` — upstream
  `languages/latex-language-configuration.json` (провенанс; в
  `brd_lang_table` идёт курированный набор из §2);
- `LICENSE.txt` — upstream MIT.

`tools/grammars/manifest.json`: секция `external` с `repo`, `requested_branch:
main`, `commit`, `commit_date`, `files` (`bytes`, `sha256`), статус `ok`.
Пересчитать sha256 от вендоренных файлов, как для yaml/haxe/as3.

`docs/third_party.md`: строка таблицы `LaTeX | latex/LaTeX.tmLanguage.json
(+ TeX.tmLanguage.json, language-configuration.json) | MIT
(jlelong/vscode-latex-basics, commit 6bab82bd) | vendored 07.12; без патчей`.
Статусную строку дополнить 2026-12-07.

`tools/gen_lex_vm.py`: в `LANGS` добавить
`("latex", "latex", "LaTeX.tmLanguage.json", "text.tex.latex")`.
Сгенерировать `src/core/lex/types/brd_lex_vm_blob_latex.c`.

Замер компиляции на этой машине (грамматики репозитория + latex):

```
latex: OK comp=537989 raw=2375440, 4.1 c
  states=999 rules=22879 progs=4338 ins=120816 masks=539 lb=31
  backrefs=48 ext_states=41 whole_caps=52
  skip={'include-missing-#arithmetic_dollar': 40, 'include-missing-#tags': 2,
        'begin-no-end': 5}
```

`include-missing-#arithmetic_dollar` — давний пропуск shell-грамматики (он же
в `--lang sh --check`), `#tags` — из встроенной markdown/html-части;
`begin-no-end` — 5 begin-паттернов без end (влияние ожидается нулевое,
golden покажет). `external_missing`: `source.cpp.embedded.latex`, R/Julia/
Haskell/Lua/Ruby/Rust/Scala/Java/gnuplot/asymptote/dot/asy,
`text.tex.markdown_latex_combined` — остаются plain, как в VS Code без
соответствующих расширений.

`src/core/lex/brd_lex_vm_blob.c`: `extern brd_lex_vm_blob_latex` и case в
`blob_for` (рядом с `BRD_LANG_TCL`). `CMakeLists.txt`: добавить
`types/brd_lex_vm_blob_latex.c` в `BRED4_CORE_SOURCES`.

Блоб ленивый: разжатие 2,37 МБ — только при первом attach LaTeX; на процесс
кэшируется. 538 КБ сжатых — уровень cpp (580 КБ), память приемлема.

### 3.1 Класс содержимого окружений

`scope_class` (`tools/gen_lex_vm.py` и его копия в
`tools/make_lex_a_golden.py`) маппит `meta.function*` в FUNCTION (7). В
LaTeX-грамматике `meta.function.environment.{list,tikz,frame,mpost,general}`
стоят как `name` без `contentName`, поэтому текст внутри `itemize`/`tikz` и
т.п. получил бы цвет функции (жёлтый `#DCDCAA` в dark) — это видимый дефект,
а не оттенок. Добавить в оба `scope_class` ранний возврат 0 для
`meta.function.environment`; других грамматик это не касается (проверено
grep: scope встречается только в LaTeX). Проверки: прямой A-тест «текст в
`itemize` не окрашен» (§7), `gen_lex_vm.py --all --check` (существующие блобы
не меняются) и `make_lex_a_golden.py --check` (существующие golden не
меняются).

## 4. B-фолбэк

`tools/lexdefs.py`: запись `LATEX`, `kind = LANG_PLAIN`, `flags = 0`,
`line_comments: ["%"]`, `block: None`, `quotes: ""`, `keywords: {}`.
Никаких `\command`/математики: A авторитетен, B виден только на мега-строках
и до публикации A-спанов. Ограничение `\%` → комментарий в B принимаем.

`tools/gen_lex_tables.py`: `"LATEX": "BRD_LANG_LATEX"` в `LANG_NAMES`.
Перегенерировать `brd_lex_tables_latex.c`, `brd_lex_tables_registry.c`,
`brd_lex_tables.h`; добавить `types/brd_lex_tables_latex.c` в CMake.

`BRD_LEX_MODE_*` и `BRD_LEX_F_*` не меняются. Счётчики: B-таблиц 42 → 43.

## 5. Синтаксическая модель

Классы не меняются (15 kinds), маппинг `scope_class` в генераторе:

| Конструкция | Scope | Класс |
|---|---|---|
| `%`-комментарий | `comment.line.percentage.*` | 1 COMMENT |
| `\begin`/`\end` | `support.function.be.*` | 7 FUNCTION |
| `\cite`, `\ref`, `\label`, `\\`, `\if...` | `keyword.control.*` | 3 KEYWORD |
| прочие команды (`\section`, `\textit`, …) | `support.function.*` | 7 FUNCTION |
| имена окружений, параметры | `variable.parameter.*` | 8 VARIABLE |
| математика `$...$`, `\[...\]`, equation/align | `support.class.math.*` | 6 TYPE |
| числа/константы внутри | `constant.numeric.*` | 4 NUMBER |
| математические команды (`\frac`, `\int`) | `constant.other.general.math.*`, `constant.character.math.*` | 5 CONST |
| имена меток/ссылок в `\ref{}`/`\cite{}` | `constant.other.reference.*` | 5 CONST |
| скобки и пунктуация | `punctuation.*` | 9 PUNCT |
| verbatim, raw | `markup.raw.*` | 14 MARKUP |
| URL | `markup.underline.link` | 8 VARIABLE |
| minted/lstlisting | embedded scope | классы вложенного языка |
| содержимое list/tikz/… окружений | `meta.function.environment.*` | 0 (plain, §3.1) |

`\left(`/`\right)` и `\bigl`-варианты получают
`punctuation.math.bracket.pair.big` → PUNCT; `\langle`/`\rangle` —
`constant.character.math` → CONST. Пары скобок в реестре дают навигацию.

## 6. Побочный эффект: markdown-блоб

`tools/grammars/markdown-basics/markdown.tmLanguage.json:1913` включает
`text.tex.latex`. Сейчас `--lang md --check` показывает
`external_missing={'text.tex.latex': 1}`; после вендоринга md-блоб при
генерации встроит LaTeX:

- md: 1 658 373 comp / 7 430 816 raw → **1 728 076 comp / 7 823 664 raw**
  (Δ **69 703 comp / 392 848 raw**). Это существенно меньше блоба LaTeX:
  md уже встраивает Python/HTML/JS/TS/CSS/XML/YAML/Shell, и LaTeX-сборка
  переиспользует их, добавляя в основном собственные правила;
- `gen_lex_vm.py --all --check` станет красным, пока md не перегенерирован;
- golden-фикстура markdown (`tests/assets/lex_a/src/highlighting-tests/
  markdown.md`) не содержит ```tex, поэтому ожидаем неизменный markdown
  golden; прогон `lex_a_golden.markdown` обязателен. Замер сборки md
  подтверждает неизменный `fence=4/248`;
- бонус: ```tex в markdown начнёт подсвечиваться; отдельный тест в v1 не
  добавляем (нет фикстуры/oracle).

Порядок генерации: `--lang latex`, затем `--lang md`, затем
`--all --check`. Точные новые размеры — в memo.

## 7. Golden и тесты

Синтетический корпус `tests/assets/lex_a/src/corpus/latex.tex` (50–70 строк):
`%`-комментарии и `\%`; `\documentclass` с опциями; `\usepackage`;
`\newcommand` с аргументами и optional `[...]`; `\section*`/`\label`/`\ref`/
`\cite`; inline `$...$` с `\frac`, `\left(\right)`, `\text`; display
`\[...\]` и `$$...$$`; `equation`/`align` с `&` и `\\`; `itemize`/`enumerate`;
`tabular`; `figure`+`center` (вложенность); `verbatim`, `\verb|...|`;
`lstlisting` с Python (проверяет встраивание); `\url`/`\href`; unicode;
`\end{document}`; комментарий с `\begin{...}` (проверка подавления).

Oracle:

```sh
BRED4_VSCODE_APP="C:\Users\admin\AppData\Local\Programs\Microsoft VS Code\<hash>" \
ELECTRON_RUN_AS_NODE=1 "C:\...\Code.exe" tools/gen_lex_a_oracle.js \
  --grammars tools/grammars --source tests/assets/lex_a/src/corpus/latex.tex \
  --scope text.tex.latex --out tests/assets/lex_a/oracle/latex.tex.oracle.json
```

(на этой машине ресурсы VS Code в версионной подпапке `661626d0e7`; oracle
для пробы уже снят успешно). Затем:

- `tools/make_lex_a_golden.py`: `("latex", "latex.tex")` в `FIXTURES`,
  получить `tests/assets/lex_a/latex.gold`;
- `tests/test_brd_lex_a.c`: фикстура `{ BRD_LANG_LATEX, "latex" }`,
  `UTEST(lex_a_golden, latex)`; стартовые пороги `agree >= 99.0`,
  `class >= 98.0`; если VM структурно просядет — понижать не ниже 98/96 с
  записью причины (прецеденты MD 98/90, PHP 97.5/95);
- `tests/test_brd_lex_a_tables.c`: `UTEST(lex_a_tables, latex)`;
- `tests/test_brd_lex.c`: `lang_from_path` (`.tex`, `.TEX`, `.ltx`, `.sty`,
  `.cls`, `.bbx`, `.cbx`, `.ctx`), display `LaTeX`, sniff
  (`\documentclass`, `\usepackage`, `% !TeX` после комментария),
  `all_languages_smoke` (`"\\documentclass{article}\n\\begin{document}\n"`),
  `latex_b_tier` на мега-строке с `% note` (COMMENT в B);
- `tests/test_brd_lex_a.c::coverage` подхватит язык автоматически;
- `tests/test_brd_lex_a.c`: прямой тест §3.1 — `brd_lex_vm_text_flat` на
  `\begin{itemize}\n  plain\n\end{itemize}\n`, `kind_at("plain") == 0`
  (без исключения `meta.function.environment` тест падает с FUNCTION);
- `tests/test_brd_bracket.c`: пара тестов на `\left(`↔`\right)` и
  longest-first (`\left(` не должен матчиться как `(`);
- `tests/test_dlg_filters_win32.c`: прогнать (расширения попадут в filters);
- `bench_lex --profile` на синтетическом `.tex` ~1 МБ (Debug и Release) —
  не гейт, цифры в memo; `bench_lex --attach latex 1` дополнительно проверяет
  attach/скан.

## 8. Документация и memo

- `README.md`/`README_RU.md`: 42 → 43 языка, добавить LaTeX в перечень.
- `docs/ARCHITECTURE.md` §12.1: B 42 → 43, A 30 → 31; в A-список добавить
  LaTeX и абзац про `text.tex.latex` (includes `text.tex`, embedded
  minted/lstlisting, missing R/Julia/… остаются plain); §12.5:
  Auto/Off 42 → 43, занято 42 → 43; §12.7 (строка ~1002):
  «30 A-языков, 32 фикстуры; 67/67 кейсов» → 31/33 и фактический счёт
  кейсов после гейта.
- `docs/PLAN.md` M7.6: B 42 → 43, A 30 → 31, LaTeX в A- и B-списки; строка
  ~440 «Golden 65/65 (30 фикстур)» → фактический счёт после гейта
  (сейчас 32 фикстуры, будет 33).
- `docs/REQUIREMENTS.md`: статус B 43 / A 31, A-языков 30 → 31
  (golden-фикстур 32 → 33: у html и cpp по две), строка ~64 «Golden:
  30 фикстур» — тот же фактический счёт, упомянуть LaTeX.
- `memo/facts-common.md`: строка ~30 «~3,9 МиБ сжатых данных на 30 языков»
  → 31 язык и ~4,5 МиБ (LaTeX 0,54 МБ + дельта md 0,07 МБ); строка ~38
  «A/B — 30, B — 42» → 31/43 + LaTeX в перечне.
- `tests/assets/lex_a/README.md`: корпус — `latex.tex`; oracle — 35 → 36
  файлов; упомянуть LaTeX golden.
- `assets/README.md`: `web/` — добавить LaTeX (`sample.tex`).
- `memo/log-windows.md`: запись `## 2026-12-07 — LaTeX: план A-тира`
  (черновик в temp, затем `cat >>`).
- Не трогать: `archive/`, старые `handoff_*`/`audit_*`,
  `tests/test_edit_replay_data.c`.

## 9. Гейты

```sh
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c test.bat full
MSYS_NO_PATHCONV=1 cmd /c gate.bat
python -I tools/gen_lang_table.py --check
python -I tools/gen_lex_tables.py --check
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
build/bench_lex --profile <large .tex>      # perf, не гейт
```

Release и запуск `bred4.exe` — только по явному разрешению. Ручная приёмка:
`assets/lex/web/sample.tex`, View → Syntax → Web & Markup → LaTeX,
статусная строка, скобки `\left(`/`\right)`.

## 10. Ограничения

- `.sty`/`.cls` идут через LaTeX-грамматику (upstream отдаёт их plain-TeX);
  `\ProvidesPackage`/`\DeclareOption` получают только generic
  `support.function`, специальных правил пакетов нет.
- `.ctx` (ConTeXt) — generic-команды; LaTeX-специфика не мешает, но и не
  помогает.
- minted/lstlisting: подсвечиваются Python, Shell, JS/TS, CSS, HTML, XML и
  YAML; C/C++ (`source.cpp.embedded.latex`), R/Julia/Haskell/Lua/Ruby/Rust/
  Scala/Java/gnuplot/asymptote/dot/asy — plain.
- `\begin`/`\end` красятся как FUNCTION (`support.function.be`), а не
  KEYWORD — так устроена грамматика; содержимое `itemize`/`tikz`/… после
  §3.1 остаётся plain.
- `\begin`/`\end` не валидируются: диагностики нет, несбалансированное
  окружение подсветку не ломает (но и не сигнализирует).
- B-фолбэк: `\%` красится как комментарий, команды/математика не красятся;
  это только строки >32 КБ и переходный кадр.
- Глобальные капы A: строка 32 КБ, документ 16 МБ — без изменений.
- `\left.`/`\right.` не входят в пары скобок; полный upstream-набор
  `\bigl`/`\Biggl` не переносим.
- Пропуски генератора (`begin-no-end` 5, shell `#arithmetic_dollar`) —
  ожидаются без видимого эффекта; golden подтвердит.

## 11. Порядок и оценка

1. Реестр (`langdefs`, enum, генерация, B-таблица, CMake) + тесты реестра —
   2–3 ч.
2. Вендоринг грамматики, manifest/third_party, A-блоб, `blob_for`, CMake,
   структурный тест, исключение `meta.function.environment` в двух
   `scope_class` — 4–5 ч.
3. Корпус, oracle, golden, пороги, golden-тест, прямой тест содержимого
   окружения — 3–4 ч.
4. Перегенерация md-блоба, полный регресс, `bench_lex --profile` — 2–3 ч.
5. Документация, memo, `--check`-генераторы, гейты — 2–3 ч.

Итого ≈1,5–2 рабочих дня. Логические коммиты: (1) реестр + B-фолбэк,
(2) A-грамматика + блоб + golden, (3) md-блоб и документация/memo.

## 12. Вне скоупа

- BibTeX (`.bib`), BibTeX style (`.bst`), DocTeX (`.dtx`/`.ins`), Pweave/
  RSweave/JLweave, `markdown-latex-combined`.
- `cpp-grammar-bailout` и подсветка C++ внутри minted.
- Диагностика LaTeX (баланс окружений/скобок/математики), fold по
  `\begin`, автодополнение команд, include tree, spellcheck.
- Отдельный TEX B-сканер (вернуться, если ручная приёмка покажет, что
  переходный B-кадр мешает).
- Release-сборка, `test.bat full Release`, ручной запуск exe.

## 13. Статус (2026-12-07)

Реализовано. Вендорены `LaTeX.tmLanguage.json` (197 414 Б, sha256
`7221ab8d…`), `TeX.tmLanguage.json` (16 906 Б, `4d42253b…`),
`language-configuration.json` (3 360 Б, `84349263…`) и `LICENSE.txt`
(`62b9b932…`) из commit `6bab82bd…`; манифест и `third_party.md` обновлены.
A-блоб: 537 967 comp / 2 375 440 raw; md перегенерирован с LaTeX —
1 726 939 / 7 816 832 (Δ 68 566 / 386 016), существующие `.gold` не
изменились. `scope_class` получил исключение для
`meta.function.environment` в обеих копиях; добавлены тесты реестра,
A-таблицы, прямого содержимого окружения, B-фолбэка и скобок. Golden LaTeX:
**agree 99.71%, class 98.1%**, пороги 99/98 пройдены; `test_brd_lex_a`
**69/69**. Гейт: Debug **63/63** + perf **3/3**; `gen_lang_table`,
`gen_lex_tables`, `gen_lex_vm --all`, `make_lex_a_golden` — `--check` чистые.
Perf: `bench_lex --profile` на 1 МБ `.tex` — 273.55 мс (worst row 1.61 мс);
`--attach latex 1` — open 46.4 мс (attach 10.6), full scan 406.5 мс,
lex-память 4.3 МБ. Release, ручная GUI-приёмка и `bred4.exe` не запускались.
Аудит — `docs/notes/audit_plan_latex_2026-12-07.md`.
