# Handoff: T7/T10 — подсветка (состояние 2026-11-07)

Дата: 2026-11-07. Статус: **B-интеграция (шаги 1–3) и T7 (M7.5) сделаны;
`gate.bat` 44/44 + perf 3/3; следующий этап — ярус A (Pike-VM, M7.6 H2–H3),
план — `docs/notes/plan_tier_a_2026-11-07.md`**.
Читать первым этот файл; подробный план —
`docs/notes/plan_t7_t10.md`; канонические документы обновлены: `REQUIREMENTS.md`
(T10 → v1), `PLAN.md` (M7.5/M7.6), `ARCHITECTURE.md` (§12, D8/D9). Аудит плана —
`docs/notes/audit_plan_t7_t10_2026-11-06.md` (раунд 1),
`docs/notes/audit_plan_t7_t10_r2_2026-11-06.md` (раунд 2).

**Обновление 2026-11-06 (r6).** `lex_probe1/r6_runtime` повторил r5 с captures,
`while`, bounded lookbehind, begin/end backrefs, subroutine expansion, вложенными
грамматиками, trie и счётчиком стеков. Парсер разбирает все паттерны волны;
покрытие vs oracle: JSON 99.39%, XML 99.52%, BAT 97.20%, C# 93.60%, JS 92.98%,
INI 87.39%, PS 85.73%, HTML 73.55%, MD 60.86%. **Гейты H0 не проходят**:
Release JSON 24.1, XML 23.6, INI 9.9 МБ/с; JS 0.6, CSS 1.4, C# 1.2, MD 1.3;
Debug JSON 4.2, XML 6.2, INI 2.7, JS 0.2; approx 8 КБ JS 9.89/24.59 мс
Release/Debug; frame 50 строк Debug CSS 2.42, TS 3.60 мс; таблица 6.46 МБ > 4 МБ.
Причины: lookbehind 30.2 млн попыток/МБ JS, bt-fallback для backrefs (XML 676k),
captures, trie не интегрирован, approx той же грамматикой, root-only injections
(PHP wrapper не входит в PHP-код), нет `captures.*.patterns` (Markdown inline).
Уникальных стеков ≤5 574 (cap u16 ок). Подробности и рекомендации —
`lex_probe1/r6_runtime/report.md` §8–13.

**Round 2 оптимизаций (06.11).** Simple lookbehind (≤3 байта, прямые сравнения,
без под-программ) снял 72–99.8% lookbehind-вызовов; fast path без суб-спанов
(`--no-captures`) дал 1.3–2.2×: Release JSON **29.9**, XML **29.8**, INI **17.1**,
C# **2.1**, TS **1.6**, CSV **3.8**, BAT 9.4, JS 0.8, CSS 1.7, MD 1.7;
Debug JSON 5.7, XML 8.1, INI 3.5, JS 0.3. Frame Debug почти в гейте: JS 1.11,
CSS 1.99, CSV 1.14, MD 1.29, C# 0.62, PS 0.45, JSON ~0.3; **TS 2.63 — fail**.
Approx JSON 0.753 Debug (в гейте), JS 19.08 (fail). First-byte dispatch
отвергнут (6.2→15.3 МБ, +10%); XML end specialization не применилась (backref
в begin-lookahead). Release ≥50, Debug ≥10, approx JS, таблицы ≤4 МБ —
по-прежнему fail. M7.5 (T7) не зависит от этих гейтов; M7.6 требует решения:
trie/DFA/static-table + reverse-lookbehind, пересмотр гейтов/объёма v1 или
смена дизайна. Handoff round 3:
`lex_probe1/r6_runtime/HANDOFF_round3.md`.

**Round 3 (06.11).** Профилирование (`--profile`, `prog_sources*.txt`);
прямой многовариантный lookbehind `OP_LOOK_SET` (альтернативы фиксированной
ширины, tail-byte prefilter, кэш `(set,pos)`) — VM-lookbehind JS/CSS/TS/MD → 0;
специализация XML begin-backref `(?=(\\s[^>]*)?></\\2>)` (`sk=6` no-caps,
`sk=7` full с begin-захватами) — bt 676k → 0; trie в VM с ordered alternation
(CSS/BAT/PHP, 11 правил) — BAT 9.4 → **21.0**; статические таблицы PE RCDATA
(`build_static.bat`, загрузка 2.43 → 0.09 мс, MB/s без изменений); отложенная
инициализация captures + memset дали Debug JSON 5.7 → **15.1**, XML 8.1 → **19.2**.
Release no-caps: XML **43.3**, JSON 30.2, INI 17.7, BAT 21.0, CSS 2.3, JS 1.7,
TS 1.7; full: XML 33.4, BAT 14.8, JS 1.2. Debug JSON/XML ≥10 — **PASS**;
кадр 50 строк Debug ≤2 мс на всех 13 языках (max TS 1.81 full / 1.52 no-caps) —
**PASS**. Approx JSON 0.40 Debug — PASS; JS 10.2 — fail. Таблицы 6.03 (nocap) /
6.12 МБ (full) глобально; per-language оценка ≤1.6 МБ (MD) — гейт достижим только
split'ом. Покрытие не изменилось (XML class 76.9 → 77.5%). Остаток: per-rule
Pike-VM/captures в JS/TS/CSS/MD, MD-backrefs (810k) и `captures.*.patterns`,
PHP root-only injections, approx JS. Подробности — `report.md` §14.

**r7_lsh спайк (06.11).** Собран `lshc` из `microsoft/edit` (commit
`b7f8322`), добавлен in-process `bench`, прогнаны 6 языков корпуса. `lsh` —
не TextMate: рукописные `.lsh`-определения + register-VM построчно
(нет lookaround/backrefs/context stack). Скорость: JSON 67.6, XML 89.6,
JS 56.0, MD 79.9, PS 65.7, C# 25.8 МБ/с (r6 no-caps 30.2/43.3/1.7/1.8/6.0/
2.1); frame 50 строк 0.004–0.034 мс; approx JS 8 КБ 0.200 мс. Качество vs
oracle: согласие JSON 95.64% (r6 99.39), XML 85.10 (99.52), JS 82.80 (92.98),
C# 78.94 (93.60), MD 56.86 (60.86), PS 90.38 (85.73); FP=0, но больше FN.
Вывод: **50 МБ/с достижимы только на упрощённых грамматиках**; lsh — кандидат
в быстрый ярус B (approx/кадр/длинные строки), не на замену TextMate-ядра v1:
в edit нет TS/HTML/CSS/INI/bat/PHP/CSV, а качество на JSON/XML/JS/C# ниже.
Отчёт: `lex_probe1/r7_lsh/report.md`.

**Решение по M7.6 (06.11): two-tier.** Ярус A — TextMate + Pike VM (точность,
фон, `pad`/watermark, покрытие 93–99%). Ярус B — упрощённые быстрые грамматики
на своём C-рантайме построчно (комментарии/строки/числа/ключевые слова,
без lookaround/backrefs/`while`/captures), цель 50 МБ/с и approx ≤1 мс,
качество 80–95%. B не пишет `pad`; B→A меняет только цвета; B используется для
видимого кадра, approx и длинных строк, пока A не догнал. **50 МБ/с — гейт
яруса B**, не полного TextMate-движка; таблицы per-language. Полный порт на
lsh отклонён (потеря TextMate-совместимости/oracle, 7 грамматик отсутствуют).

**Прототип B (06.11):** `lex_probe1/b_runtime` — табличный C-лексер на все
13 языков волны (MD-фенсы через BASH/PY/ODIN). Release 240–1161 МБ/с, Debug
82–479 МБ/с, frame Debug ≤24 мкс, approx 8 КБ 0.024–0.090 мс (JS 32 КБ
0.440 мс Debug). Качество vs oracle (coverage agreement): JSON 95.5, JS 80.4,
MD 88.3, C# 82.8, PS 89.3, XML 98.75, HTML 87.2, INI 98.8, BAT 89.7%.
Бюджеты B подтверждены на всей волне; CSS/CSV/PHP quality не измерялся.
Отчёт: `lex_probe1/b_runtime/report.md`.

**T7 (M7.5) сделан (06.11).** `brd_bracket` (лимиты 256 КБ/4096 строк, наборы пар
зашиты до вендоринга `language-configuration` в H4), `BrdView.brk_*` + кэш в
`EditState` (`set_caret`/`set_doc`/`DOC_APPLY`), две заливки `BRD_FILL_BRACKET`
(wrap-aware, кисть `COL_BRACKET`), настройка `highlight_brackets` (default on,
чекбокс Application, `[settings]`). Тесты: `test_brd_bracket` 11/11,
`render.bracket_fills`, `Edit.BracketHighlightFollowsCaret`. T7.1 — после M7.6.

**B integration (06.11): шаги 1–2 сделаны.** Ядро `brd_lang`/`brd_lex`
(13 языков, per-language таблицы, B не пишет `pad`), `test_brd_lex` (14 кейсов),
style-plumbing рендера (`BrdGlyphCluster`/`BrdGlyphPos.style`, палитра 14 классов,
fast path + PNG), `RowCache` ключ += `lex_gen`, `apply_lex_styles` в
`ensure_row_cache_at`, язык по расширению в `win_session_install_*`;
`render.style_recording` в `test_render_win32`. Debug-сборка зелёная,
`test.bat fast` 42/42, `gate.bat` 43/43 + perf 3/3. Шаг 3 (только
`lex_probe1`): oracle-качество CSS **69.95%**, CSV **85.76%** (oracle
`rainbow_csv` красит колонки, class неприменим), PHP **51.41%** (корпус с
HTML/heredoc, B без HTML-обёртки). Статус, отклонения и следующие шаги —
`docs/notes/handoff_lex_b.md`.

## 1. Принятые решения

| Вопрос | Решение |
|---|---|
| Формат определений | TextMate/VS Code грамматики (исходники vendored), движок **свой** |
| Движок | bytecode Pike-VM: lookahead + bounded lookbehind, `\G`=scan-start, `contentName`/`name`-фон, captures |
| Backrefs | внутри паттерна **не поддерживаются**; begin→end heredoc (PHP) через захваты begin |
| Деградация | Markdown (backrefs, 23%) и C# tuple (`\g<…>`, 6%) — осознанно |
| Крупные альтернативы | trie/AC + first-byte dispatch **обязательны** |
| Капы | строка 32 КБ (approx), документ 16 МБ (подсветка off) |
| UI | per-type 3-state + синтаксис; кнопка-иконка Syntax ▼ + View → Syntax |
| Персистенция | MRU и recovery — поле `lang`; per-type — `settings.ini [highlight]` |
| Языки v1 | JS/TS, JSON, HTML/CSS/XML, INI/Markdown/bat, CSV, C#, PowerShell, PHP |
| C/C++ | первым после v1, тем же генератором |
| Пакет | `tools/grammars/<lang>/` + LICENSE + сгенерированные таблицы |

## 2. Артефакты исследований (`E:\cpp\work\lex_probe1`)

- `README.md` — программа проб и результаты r1–r3.
- `r1_census/` — грамматики (commit `90ca413d`), `census.py`, `report.md`, `census.json`.
- `r4_automata/` — `r4.py`, `report.md` (размеры NFA/DFA, lookbehind-ширины).
- `r5_runtime/` — `rt.c`, `gen_programs.py`, `programs.h`, `gen_corpus.py`,
  `report.md`, `run.bat` (Release), `run_od.bat` (Debug).
- `r3_oracle/` — `dump_oracle.js` (vscode-textmate 9.3.2), `compare.py`, `report.md`,
  `oracle/` (golden-дампы).

## 3. Результаты (кратко)

- **r1**: lookaround-free подмножество проходит 4/16; с lookahead+lookbehind — 15/16.
  Markdown hard 23% (backrefs), PHP 6%, C# 6% (`\g<tuple>`), JS/TS/PS/HTML ≤1%.
  Переменные lookbehind: JS 52, TS 42, CSS 14, Batch 12, C# 10, PHP 8, PS 4, MD 2;
  несвязываемых — 4. `(?x)` и POSIX-классы массовы (C#/PHP/JS/TS). TextMate ищет
  ближайшее совпадение (search-ahead), не анкорится.
- **r4**: наивный Thompson — 342 880 состояний ≈ 2.6 МБ; крупнейшие правила — списки
  ключевых слов (HTML entities 18k, CSS properties 17.7k, PHP constants 13.7k) → trie;
  lookbehind-ширины ≤16 Б; DFA не движок (leftmost-first extent).
- **r5**: Release JSON **51.8 МБ/с**, XML 153.6, INI 26.9; Debug 20.5/71.6/12.4;
  кадр 50 строк 41.6/99 µs; approx 8 КБ 0.132/0.308 мс; CSS property-names
  **4.7 µs/попытка** без trie. Оптимизации: patch-list Thompson, fast paths
  (литерал/класс/run), stopmask run-skip, BOL-якорь, per-state fmask.
- **r3**: покрытие vs VS Code — **JSON 100.00%**, INI 87.4%, XML 45.1%; класс-совпадение
  JSON 75.4% (нужны captures). Найдены обязательные требования: фон контекста из
  `contentName`/`name`; `\G` = начало текущего скана (конец прошлого токена).

## 4. Контракты, которые нельзя ломать

- `BrdLine.pad` — u16, интернированный id контекст-стека. После attach валидна только
  строка 0 (`lex_valid_to = 1`); pad строк ≥ watermark — мусор. Split/merge двигают
  `BrdLine[]`, состояния сдвигаются вместе со строками и ниже правки остаются верными.
- Инвалидация — единая точка `brd_doc_touch_content(doc,min_row)` (аудит P1.2), а не
  ~18 рассеянных `content_version++`. REPLACE_SERIES — min row по квадам.
- Спаны **эфемерны** (не в `BrdDeriv`); в `BrdDeriv` — только чекпойнты длинных строк
  (backlog). `RowCache` ключ += `lex_gen`; тема меняет только палитру.
- Ярус B (approx) **не пишет pad**; переход B→A меняет только цвета. Капы: 32 КБ/16 МБ.
- `\G` сравнивается с scan-start (конец прошлого токена), end/while — с ним же.
- Фон контекста наследует `contentName`/`name` begin-правила (не captures!).
- Captures — суб-спаны внутри матча; begin-захваты доступны end-программе (PHP heredoc).
- `compute_fills` получает только `BrdView`; T7-матч должен ехать в `BrdView.brk_*`
  (`brd_view_assign` копирует структуру целиком).
- Рендер: `BrdGlyphCluster.style` (0 plain, 1 dim, 2..N), палитра в **обеих** точках
  создания кистей (кадр + PNG); `SetDrawingEffect` не использовать.

## 5. Следующие шаги

### M7.5 — T7 (первым)

1. `src/core/brd_bracket.c/h`: `brd_bracket_match(doc,row,col,opts,out)` — скобка под
   кареткой (байт в `col`, затем `col-1`), пара из `language-configuration`, вложенность,
   лимит 256 КБ/4096 строк (превышение = «пары нет»); ASCII-байты безопасны внутри UTF-8.
2. `BrdView`: `brk_kind/row0/col0/row1/col1` + валидность; `EditState` — кэш
   `(content_version,row,col)`, расчёт на перемещении каретки.
3. `BrdFillKind` += `BRD_FILL_BRACKET`; `compute_fills` — две заливки (wrap-aware);
   цвет глифа — позже через style (T7.1).
4. `highlight_brackets` в `WinSettings` + Settings; тесты core/fill/perf.

### M7.6 — T10 (H1→H5)

- **H1**: style-plumbing (`BrdGlyphCluster`, `brd_dw_draw_grid_text`, палитра, `lex_gen`),
  T7 можно закрывать параллельно.
- **H2**: `brd_lex` (pad/watermark/`brd_doc_touch_content`), простые языки JSON/INI/bat/CSV,
  фон-скан; `brd_lex_line`, два яруса. **Tier B**: упрощённый быстрый рантайм
  (комментарии/строки/числа/ключевые слова, без lookaround/backrefs/`while`/
  captures) и B-грамматики; B не пишет `pad`, 50 МБ/с — его гейт.
- **H3**: HTML/CSS/XML + вложенные, Markdown fences; cap/approx длинных строк;
  B-грамматики для CSS/MD (approx/кадр).
- **H4**: JS/TS, C#, PowerShell, PHP; B-грамматики для JS/TS (approx/кадр);
  filetype-реестр + sniff; тема; Settings/тулбар/меню;
  MRU/recovery `lang`; лицензии.
- **H5**: T7.1 (контекст), полировка, `gate.bat`, ручная приёмка.

## 6. Карта файлов (создать/править)

- core: новые `brd_lang.c/h`, `brd_lex.c/h`, `brd_lex_tables_*.c/h`, `brd_bracket.c/h`;
  правки `brd_doc.h/.c` (pad, `brd_doc_touch_content`), `brd_deriv.h`.
- platform: `win_edit_internal.h` (EditState), `win_edit_view.c` (кэш T7, `lex_gen`),
  `render/win_edit_renderer_d2d.c` (span→style, brushes, fills), `d2d_com/win_d2d_wrap.h/.cpp`
  (`BrdGlyphCluster.style`, палитра), `win_prefs.c/h`, `win_dlg_settings.c`,
  `win_toolbar.c`, `win_main_menu.c`, `win_mru.c/h`, `win_recovery.c/h`.
- tests: новые `test_brd_lex`, `test_brd_bracket`; oracle-golden в `tests/assets`;
  `bench_lex`; CMake-цели.
- tools: `tools/gen_lex_tables.py`, `tools/grammars/<lang>/`; `docs/third_party.md`.

## 7. Грабли

- Не доверять старым «Debug»-числам r5: `run.bat` всегда запускал `rt_o2.exe`; для Debug —
  `run_od.bat` (настоящий Debug JSON 20.5, не 14.8).
- `BrdLine.pad` ниже watermark — мусор; не читать без релекса. После attach — `valid_to=1`.
- `content_version++` рассеян; при реализации watermark не забыть REPLACE_SERIES/undo.
- `compute_fills` не видит `EditState` — T7 без `BrdView.brk_*` не доедет до кадра.
- `brd_view_assign` копирует структуру целиком; новые поля — забота владельца.
- Кисти создаются в двух местах (`create_standard_brushes` + PNG-путь).
- Без trie крупная литеральная альтернатива стоит ~5 µs/попытка (CSS).
- `\G` как позиция попытки ломает line-comment контексты (INI был 36% покрытия).
- Фон контекста из captures (а не name) перекрашивал пробелы (JSON: 143 FP,
  согласие 82.7% до фикса).
- Markdown/C# не «чинить» backref-VM без отдельного решения; PHP heredoc — через captures.
- Node нужен только в `lex_probe1`; ctest не должен зависеть от Node.

## 8. Команды

```bat
:: пробы
python -I E:/cpp/work/lex_probe1/r1_census/census.py
python -I E:/cpp/work/lex_probe1/r4_automata/r4.py
python -I E:/cpp/work/lex_probe1/r5_runtime/gen_programs.py
MSYS_NO_PATHCONV=1 cmd /c "E:\cpp\work\lex_probe1\r5_runtime\build.bat"
MSYS_NO_PATHCONV=1 cmd /c "E:\cpp\work\lex_probe1\r5_runtime\run.bat"      :: Release
MSYS_NO_PATHCONV=1 cmd /c "E:\cpp\work\lex_probe1\r5_runtime\run_od.bat"   :: Debug
node E:/cpp/work/lex_probe1/r3_oracle/dump_oracle.js
python -I E:/cpp/work/lex_probe1/r3_oracle/compare.py
```

Проект (после начала кода): `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`,
`MSYS_NO_PATHCONV=1 cmd /c test.bat fast`, гейт — `gate.bat`.

## 9. Открытые хвосты

- Докачать `package.json` / `language-configuration.json` для глобов, скобок и
  `firstLineMatch` (сейчас есть только грамматики).
- Поштучно подтвердить лицензии грамматик (PHP/PS/Markdown/XML/INI/bat/CSV) в
  `docs/third_party.md`.
- Реализовать trie/AC в генераторе (H2/H3) — обязательный пункт.
- Измерить число уникальных контекст-стеков на реальном корпусе (cap u16 = 65 534).
- Семантика `while` (Markdown 72, C# comments) — реализовать и покрыть тестами.
- Тема (H4) и индекс иконки Syntax из `tools24.bmp` — выбрать.
- INI/XML: целевое покрытие ≥95% после полной модели контекстов (прототип 87/45).
- C/C++ — после v1.

## 10. Не делать

- Не добавлять внешний runtime (tree-sitter, Oniguruma, движки на C++).
- Не использовать regex в рантайме (только таблицы/автоматы).
- Не модифицировать SVN; не запускать `bred4.exe` без разрешения автора.
- Не «улучшать» Markdown/C# через полный backtracking-VM без нового решения.
