## 2026-11-06 — план исследований T10: пробник lex_probe1

**Решение автора.** До финализации plan_t7_t10 провести исследования; каталог проб по образцу filedlg_probe1.

**Создано.** `E:\cpp\work\lex_probe1\README.md` — программа проб: unknowns U1–U7 (покрытие грамматик regex-подмножеством; контекст-стеки/u16-interning; oracle/golden; размеры DFA/NFA; скорость мини-рантайма; лицензии; LSH-fallback) и пробы: **r1_census** (Python: перепись грамматик волны из VS Code raw-файлами, классификация правил ок/деградация/блокер, лицензии; гейт ≥80% правил и 0 блокеров в частых конструкциях) → **r4_automata** (NFA/DFA + Pike-VM запас, таблицы ≤4 МБ) → **r5_runtime** (C/MSVC мини-интерпретатор + QPC-харнесс: MB/s Release/Debug, видимый кадр ~50 строк, approx-слайс мега-строки, подсчёт уникальных стеков) → **r3_oracle** (Node vscode-textmate golden-сравнение; при отсутствии Node — ручные сниппеты) → **r7_lsh** (условная, при провале r1/r4). Корпус: highlighting-tests microsoft/edit, sample_minified.js, .c/.h bred4, синтетика 10 МБ XML/CSV. Окружение: Python есть; Node/Rust — опционально, проверить на старте r3/r7.

**Ссылка из плана.** §8 H0 плана T7/T10 теперь ведёт в пробник; по итогам — фактические числа в §5.1/§9, решения DFA vs Pike-VM/деградации/CSV, заготовка docs/third_party.md, затем финализация плана и перенос M7.5/M7.6 в PLAN.md.

**Не трогал.** Код bred4, SVN, exe не запускал; пробы не начинал — жду команды.
## 2026-11-06 — r1_census выполнен (подсветка T10)

**Что сделано.** `E:\cpp\work\lex_probe1\r1_census`: `fetch_grammars.py` — грамматики волны из microsoft/vscode (GitHub API + raw, commit `90ca413d`, LICENSE MIT), CSV — `mechatroner/vscode_rainbow_csv` (LICENSE 200, MIT); `census.py` — обход TextMate-графа уникальных правил (без экспоненциального размножения include) и классификатор regex по требуемой возможности движка. Артефакты: `report.md`, `census.json`; корпус грамматик — `grammars/`.

**Результаты.** Lookaround-free подмножество (как в плане до проб) проходит **4/16** (JSON/JSONC/JSONL/CSV). С lookahead+lookbehind — **15/16**; исключение Markdown (+look 77%, hard 23% — 137 backrefs в списках/frontmatter/emphasis). Hard-остаток: PHP 6%, C# 6% (рекурсивные `\g<tuple>` в tuple-паттернах), JS/TS/PS/HTML ≤1%, CSS/Batch/INI/XML/CSV 0. Переменные lookbehind: JS 52, TS 42, CSS 14, Batch 12, C# 10, PHP 8, PS 4, MD 2 — нужен обратный матч с max-width. `(?x)` extended-режим и POSIX-классы `[:alpha:]` массовы (C#/PHP/JS/TS): без них ok падает на 10–17 п.п. TextMate ищет ближайшее совпадение (search-ahead), не анкорится — движку нужен fallback «1 символ как other» или combined skip-автомат.

**План обновлён** (`docs/notes/plan_t7_t10.md`, раунд 6): §5.3 — подмножество расширено (lookahead; bounded lookbehind с max-width; x-mode/POSIX/`\p`/`\G`/`\A`/`\z`/`\B`; hard — backrefs/subroutines/условия/`\K/\X/\C`; search-ahead); §8 H0 — статус r1 и новый гейт «+look ≥80%, hard ≤20%»; §11 риск 1 — количественно. Пробник README — результат r1.

**Дальше.** r4_automata: размеры DFA/NFA и lookaround-под-автоматов на реальных паттернах, DFA vs Pike-VM; затем r5_runtime.

**Не трогал.** Код bred4, SVN, exe не запускал.
## 2026-11-06 — r4_automata выполнен

**Что сделано.** `E:\cpp\work\lex_probe1\r4_automata\r4.py`: байтовый Thompson-NFA по паттернам r1 (ordered-choice в позиции), литералы — точные UTF-8 байты, классы — high-byte аппроксимация; DFA-subset для правил без assert/lookaround; анализ ширин lookbehind; отчёт `report.md` + `programs.json` (сэмплы JSON/HTML/INI/CSV для r5). Попутно исправлены баги прототипа: `*`-цикл, индексация под-программ lookaround, литерал `{` (65 ложных skip), POSIX-класс в skip.

**Результаты.** Наивный NFA по волне — **342 880 состояний ≈ 2.6 МБ** (крупнейшие правила — литеральные списки: HTML entities 18 164, CSS property-names 17 726, PHP constants 13 700 — trie/AC сжимает на порядок). Lookbehind: ширины ≤ 16 байт (1–2: 1268, 3–4: 293, 5–8: 24, 9–16: 1), несвязываемых 4 правила (0.1%: C# `(?<!\.\s*)` ×2, JS/TS var-expr ×2). DFA-способны 1225 правил (6126 состояний), но DFA не воспроизводит leftmost-first extent — движком быть не может, только фильтром. Unsupported ~152 правила: backrefs/`\g<...>` 146 (C# tuple-рекурсия, Markdown/PHP/HTML), `(?~...)` 2 (C#), unbounded lookbehind 4.

**Архитектурная рекомендация (зафиксирована в плане §5.3).** Bytecode Pike-VM (ISA в духе LSH, расширенная lookahead/bounded-lookbehind/ленивыми), per-rule программы, first-byte dispatch по состоянию, trie/AC для крупных литеральных альтернатив; память — malloc/пул по факту. Главный вопрос производительности — стоимость крупных правил в позиции → r5_runtime.

**Документы.** plan_t7_t10.md: §5.3 п.4 переписан (Pike-VM, trie, числа r4), §8 H0 — статус r1/r4 и гейты, шапка — раунд 7. README пробника — результат r4.

**Не трогал.** Код bred4, SVN, exe не запускал.
