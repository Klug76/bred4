# Handoff: T7/T10 — подсветка (состояние 2026-11-06)

Дата: 2026-11-06. Статус: **план и исследования закрыты, код в bred4 не начат**.
Читать первым этот файл; подробный план — `docs/notes/plan_t7_t10.md`; канонические
документы обновлены: `REQUIREMENTS.md` (T10 → v1), `PLAN.md` (M7.5/M7.6),
`ARCHITECTURE.md` (§12, D8/D9). Аудит плана — `docs/notes/audit_plan_t7_t10_2026-11-06.md`.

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
  фон-скан; `brd_lex_line`, два яруса.
- **H3**: HTML/CSS/XML + вложенные, Markdown fences; cap/approx длинных строк.
- **H4**: JS/TS, C#, PowerShell, PHP; filetype-реестр + sniff; тема; Settings/тулбар/меню;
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
