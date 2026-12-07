# План B-тира: LS-DYNA и LS-PrePost — 2026-12-07

Источник: приватные образцы `E:\cpp\work\lex_probe1\lsprepost` (в git не
попадают) и разбор двух VS Code-расширений. Код, грамматики и таблицы команд
не вендорим: `osullivryan/vscode-lsdyna` — GPL-3.0, `Hydrowelder/...` —
Apache-2.0, `ansys/pydyna` — MIT; для v1 достаточно собственного B-сканера.

## 1. Решения

- **Только B-тир.** A-тир не добавляем: грамматики слишком тонкие, а LS-PrePost
  в них разобран хуже, чем даст позиционный сканер.
- **Два языка:** `lsdyna` («LS-DYNA») и `lsprepost` («LS-PrePost»).
- **Расширения:** `.k`, `.dyn`, `.dyna` → `lsdyna`; `.cfile` → `lsprepost`.
  `.key` и `.inc` не добавляем: Keynote/лицензионные ключи и include-файлы
  C/PHP дают ложные срабатывания. `.dyn`/`.dyna` — осознанно, у пользователя
  есть `.dyn`, у референсного расширения — `.dyna`.
- **Группа меню:** новая `cad` с label `CAD & CAE`, оба языка в ней. Место в
  `GROUPS` — после `data`, перед `build`.
- **Образцы:** только синтетические, в `assets/lex/cad/` (правило «каталог =
  group id»). Приватные `.k`/`.cfile` остаются вне репозитория.
- **Диагностику `.cfile` не делаем.** Полная валидация команд/аргументов не
  оправдана: список команд неофициальный и неполный, `.cfile` обычно
  генерируется LS-PrePost. Если позже понадобится — отдельный этап.
- **Третьи стороны:** `valid_commands.tsv`, `pydyna`, грамматики не входят в
  рантайм и в `third_party`; `docs/third_party.md` не меняется.

## 2. Синтаксическая модель

### 2.1 LS-DYNA (`.k`, `.dyn`, `.dyna`)

- `$` — комментарий только в начале строки (после ведущих пробелов); `$` в
  середине строки — обычный символ. Это защищает заголовки и данные вида
  `cost $5`.
- `*` — заголовок секции в начале строки: `*` + `[A-Za-z0-9_]*` → `KEYWORD`.
  Регистр не важен по построению: сравнения с именами нет. Опции заголовка
  (`*KEYWORD I10=Y`, `*KEYWORD LONG=Y`, `*ELEMENT_SHELL %`) остаются plain.
- `&name` → `VARIABLE`; ссылки на параметры в free-format картах.
- Числа: знак, ведущая точка, экспонента `e/E`; отдельно поддержать
  legacy-форму `2.00000-3` (мантисса с точкой + знаковый порядок) как одно
  число. `+2`, `-1.0E+5`, `1e-05`, `.5` — тоже числа.
- Строки: `"..."` в пределах строки, без escape-модели; `\` — литеральный
  разделитель пути. Незакрытая кавычка — строка до конца строки, без
  переноса состояния на следующую строку.
- Запятые, пустые поля free-format, `=`/`%`/прочая пунктуация — plain.
- Keyword-таблицы нет; под-ключи после `_` не разделяются; `*PARAMETER_EXPRESSION`
  и bare-ссылки в нём не разбираются — принятые ограничения B-тира.
- Свободный текст после `*TITLE`/`*PART` остаётся plain; числа внутри него
  всё равно получат `NUMBER` — принято.

### 2.2 LS-PrePost (`.cfile`)

- `$` — комментарий в начале строки (после пробелов); `$` в середине — plain.
- `c`/`C` — комментарий в начале строки, если дальше пробел или конец строки,
  **только вне** встроенного deck. Внутри deck `c ...` — данные/заголовок.
- `*` — заголовок в начале строки: `*` + имя → `KEYWORD`. Строка `*END`
  закрывает deck; любая другая `*`-строка открывает/продолжает deck. Состояние
  `LS_DECK` хранится в B-состоянии строки.
- Внутри deck первое слово строки никогда не команда: заголовки `TOP CLAMP`,
  `BOTTOM_CLAMP`, `sec_top`, `blank` остаются plain; числа/строки/`&name`
  красятся как обычно.
- Вне deck первый токен `[A-Za-z_][A-Za-z0-9_]*` → `FUNCTION`. Исключение:
  строка `Message` (с заглавной `M`) + число — это вывод команды, а не команда;
  такие строки plain. Это осознанный компромисс: в неофициальном списке есть
  команда `message`, но сгенерированный вывод пишется как `Message N`;
  регистрозависимое совпадение оставляет `message 1` командой. `closewin`
  под исключение не попадает.
- `&name` → `VARIABLE` (в том числе в данных deck).
- Числа: как в LS-DYNA (знак/экспонента); `state +2` даёт `+2` как `NUMBER`.
- Строки: `"..."` в пределах строки, без escape-модели; `\` — литеральный
  разделитель пути, `"` закрывает строку. Незакрытая кавычка — строка до конца
  строки, без переноса состояния.
- `KEYWORD INPUT n` — команда `KEYWORD`; deck открывается следующей `*`-строкой
  и закрывается `*END`. `keyword updatekind` и `PART_PART` — обычные команды.
- `c`-комментарии и первый токен-команда распознаются только при
  `EmitCtx.base == 0`; срез с середины строки не считается началом строки и не
  меняет `LS_DECK`. Состояние deck обновляется только на целой строке.

## 3. Реестр и автоопределение

- `tools/langdefs.py`:
  - `lsdyna`: `exts: ["k", "dyn", "dyna"]`, `head: ["*keyword"]`,
    `brackets: []`, `auto: []`;
  - `lsprepost`: `exts: ["cfile"]`,
    `head: ["$# ls-prepost command file"]`, `brackets: []`,
    `auto: [("\"", "\"")]`.
- `DISPLAY`: `"LS-DYNA"`, `"LS-PrePost"`.
- `GROUPS`: `("cad", "CAD & CAE", ["lsdyna", "lsprepost"])` после `data`.
- `src/core/lex/brd_lang.h`: append-only `BRD_LANG_LSDYNA`,
  `BRD_LANG_LSPREPOST` перед `BRD_LANG_COUNT`.
- Перегенерировать `src/core/lex/brd_lang_table.{h,c}` через
  `tools/gen_lang_table.py`.
- Sniff: `*keyword` в первых 16 строках (комментарии до `*KEYWORD` не мешают),
  `$# ls-prepost command file` в шапке. Регистр и ведущие пробелы уже
  нормализуются `brd_lang_sniff`.

## 4. B-сканер

- `src/core/lex/brd_lex.h`: `BRD_LEX_MODE_DECK` (append в `BrdLexMode`),
  `BRD_LEX_F_CMD = 16` (append к флагам; `flags` — `uint8_t`, значение
  свободно).
- `src/core/lex/brd_lex_scan_b.h`: `LS_DECK = 0x1000u` (свободный бит;
  `LS_CONF_CONT = 0x800`). Строки не переносят state; блок-комментариев нет.
- `src/core/lex/brd_lex_scan_b.c`: `scan_deck` + case в `scan_line`.
  - `first = (e->base == 0)`; после первого токена сбрасывается.
  - `$`/`c` проверяются до строк/чисел; `*` — до первого токена-команды.
  - `&name`, числа, строки — общие помощники/локальные функции; никаких
    `open_quote`/`LS_MLSTR` для deck-строк. При `$`/`c`-комментарии
    выставлять `e->line_comment = 1`; незакрытая кавычка — строка до конца
    строки без `open_quote`.
  - `LS_DECK` меняется только при `e->base == 0`; при срезе состояние не
    трогается.
- `tools/lexdefs.py`: `LANG_DECK = 25`, `F_CMD = 16`; записи `LSDYNA` и
  `LSPREPOST`; `line_comments: []` (комментарии разбирает `scan_deck`, а не
  общий base-сканер), `quotes: '"'`, `keywords: {}`.
- `tools/gen_lex_tables.py`: `LANG_DECK → BRD_LEX_MODE_DECK`, имена
  `LSDYNA`/`LSPREPOST`, эмиссия `BRD_LEX_F_CMD`.
- `CMakeLists.txt`: добавить `types/brd_lex_tables_lsdyna.c` и
  `types/brd_lex_tables_lsprepost.c` в список `bred4_lex_objs`.
- `brd_lex_tables.h`/`brd_lex_tables_registry.c` — только генерация.
- A-блобы не появляются: `brd_lex_vm_blob.c` не меняется, `gen_lex_vm.py
  --all --check` должен остаться чистым.

## 5. Синтетические образцы

- `assets/lex/cad/sample.k` — LS-DYNA free-format, 40–60 строк:
  `$#`-шапка, `$`-комментарии, `*KEYWORD`, `*TITLE` со свободным текстом,
  `*PARAMETER` с `r ...`, `*CONTROL_*` с числами/экспонентой, mixed-case
  `*mat_add_erosion`, `&param`, запятые/пустые поля, `*ELEMENT_SHELL`,
  `*INCLUDE`, `*END`. I10/LONG-опции и legacy `2.00000-3` — в inline-тестах,
  не в образце: смешивать `*KEYWORD I10=Y` с free-format картами некорректно.
  Все имена/ID вымышленные.
- `assets/lex/cad/sample.cfile` — LS-PrePost, 40–60 строк:
  `$#`-шапка, `c`-комментарии, `openc keyword "..."`, `genselect`, `occfilter`,
  `line param`, `save`, `Message 1`/`Message 0`, вымышленный путь с `\`,
  `KEYWORD INPUT 1` → `*PART` → `$#`-карты → title-строка → данные → `*END` →
  `keyword updatekind` → `PART_PART` → `exit`, `&param`, `state +2`.
- `assets/README.md`: `cad/` в раскладке и в перечне групп; пометка, что
  образцы синтетические.
- `tests/test_asset_paths.h`: добавить `"lex/cad/"` в `subdirs` — иначе
  `asset_find_path` не найдёт образцы по bare name.

## 6. Тесты

- `tests/test_brd_lex.c`:
  - `lang_from_path`: `.k`, `.K`, `.dyn`, `.DYN`, `.dyna`, `.cfile`, `.CFILE`.
  - `lang_from_name_and_files`: display names; round-trip имён уже проверяется
    циклом по `BRD_LANG_COUNT`.
  - `lang_sniff`: `*KEYWORD`, `$# comment\n*KEYWORD`, `$# LS-PrePost command
    file`, ведущие пробелы.
  - `all_languages_smoke`: `{LSDYNA, "*KEYWORD\n*END\n"}`,
    `{LSPREPOST, "genselect target geomobject\n"}`.
  - `lsdyna_deck`: комментарий, `*KEYWORD`, mixed-case заголовок, title-строка
    plain, `&param`, `2.00000-3`, запятые, `I10=Y`.
  - `lsprepost_commands`: `$#` и `c` комментарии, команда, `Message 1` plain,
    `message 1` и `closewin` — команды, строка с `\`, deck `*PART`/`*END`,
    title-строка внутри deck plain, команда после deck, `&param`.
  - Срез: `lex_row` с `start > 0` не считает середину строки началом;
    `*`/команда в срезе не появляются.
  - `$` в середине строки не комментарий (LS-DYNA title, LS-PrePost аргумент).
- `tests/test_brd_lex_a_tables.c`: добавить `BRD_LANG_LSDYNA` и
  `BRD_LANG_LSPREPOST` в `unsupported_languages` (A-грамматики нет).
- `tests/test_brd_lex_a.c`: не меняется; `coverage` пропускает языки без
  `brd_lex_vm_grammar`.
- `tests/test_dlg_filters_win32.c`: не меняется, но прогнать: новые расширения
  попадут в фильтры через реестр.
- `tests/test_brd_bracket.c`: не меняется, пар скобок у новых языков нет.
- Диагностика не добавляется: `BrdDiagLang`, `diag_lang_for`, `test_brd_diag`
  не трогаем.

## 7. Документация и memo

- `README.md` (строка ~33, «about 40 languages») и `README_RU.md` (строка ~34,
  «около 40 языков»): 42 языка, добавить LS-DYNA и LS-PrePost.
- `docs/ARCHITECTURE.md`:
  - §12.1 (строка ~715): B-таблицы 40 → 42; добавить LS-DYNA/LS-PrePost;
  - §12.2: bullet про deck-сканер (`*`/`&`/`$`/`c`/deck state);
  - §12.5 (строка ~938): Auto/Off 40 → 42 языков, занято 40 → 42;
  - строка ~201: «семь групп» → «восемь групп».
- `docs/PLAN.md` M7.6: B 40 → 42, добавить языки в B-список; в перечне
  B-only исключений для A добавить LS-DYNA/LS-PrePost; A 30 не меняется.
- `docs/REQUIREMENTS.md` (строка ~53): B 40 → 42, упомянуть LS-DYNA/LS-PrePost;
  A 30 и список диагностик не меняются.
- `assets/README.md`: группа `cad/` и образцы.
- `memo/facts-common.md` (строка ~38): A/B — 30, B — 40 → B — 42; добавить
  LS-DYNA (B, `.k/.dyn/.dyna`) и LS-PrePost (B, `.cfile`).
- `memo/facts-windows.md` (строка ~55): «семь групп» → «восемь групп».
- `memo/log-windows.md`: запись `## 2026-12-07 — LS-DYNA и LS-PrePost: план
  B-тира`.
- Не трогать: `archive/`, старые `docs/notes/handoff_*`, `audit_*`,
  `tests/test_edit_replay_data.c` (строка «37 языков» — данные replay, не
  счётчик меню).
- `docs/third_party.md` не меняется: сторонних данных/кода нет.

## 8. Гейты

```sh
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c test.bat full
MSYS_NO_PATHCONV=1 cmd /c gate.bat
python -I tools/gen_lang_table.py --check
python -I tools/gen_lex_tables.py --check
python -I tools/gen_lex_vm.py --all --check
```

Release и `bred4.exe` — только по явному разрешению. Ручная приёмка:
`assets/lex/cad/sample.k` и `sample.cfile`, статусная строка, View → Syntax →
CAD & CAE.

## 9. Ограничения B-тира

- В `.k` title-строка, начинающаяся с `*`, будет принята за секцию; редко.
- В `.cfile` deck-состояние эвристическое: вход по любой `*`-строке, выход по
  `*END`; файл без `*END` останется в deck-режиме.
- Заголовочные опции (`I10=Y`, `LONG=Y`, `%`) и под-ключи после `_` — plain.
- `*PARAMETER_EXPRESSION` и bare-ссылки в нём не разбираются.
- `&param` внутри строки остаётся строкой (подсветки суб-спанов нет).
- Числа внутри title/`*INCLUDE`-путей могут краситься как `NUMBER`.
- Строки без escape: `""` — две соседние строки; для путей Windows это
  безопаснее, чем C-style escape.
- `Message N` считается выводом; `message N` (строчная) остаётся командой.
  `Warning`/`Error` выводом не считаются и могут покраситься как команды.
- `.dyn`/`.dyna` могут встречаться у других инструментов; binary-гейт спасает
  только бинарные файлы.

## 10. Порядок и оценка

1. Реестр/enum + генерация `brd_lang_table` — 1–2 ч.
2. `scan_deck`, mode/flag/state, `lexdefs`, генерация B-таблиц, CMake — 3–4 ч.
3. Синтетические образцы, `test_asset_paths.h`, тесты — 2–3 ч.
4. Документация/memo, генераторные `--check`, гейты — 1–2 ч.

Итого ≈ 1 рабочий день. Логические коммиты: (1) реестр + B-сканер + тесты,
(2) синтетические образцы, (3) документация/memo.

## 11. Вне скоупа

- A-тир, TextMate-грамматики, VM-блоб, oracle/golden.
- Диагностика `.cfile` (команды, аргументы, кавычки, deck balance).
- Таблица `valid_commands.tsv`, hover, автодополнение, include tree, keyword
  index, fold по `*KEYWORD`.
- Проверка 80-колоночного формата LS-DYNA.
- `.key` и `.inc`.

## 12. Статус (2026-12-07)

Реализовано в B-тире: `lsdyna` (`.k/.dyn/.dyna`) и `lsprepost` (`.cfile`) в
группе `cad` / «CAD & CAE»; `BRD_LEX_MODE_DECK` + `F_CMD`, `LS_DECK`,
`&param`, `$`/`c`-комментарии, `Message`-исключение, срезы через
`EmitCtx.base == 0`. Синтетические образцы — `assets/lex/cad/`, путь добавлен
в `test_asset_paths.h`. Счётчики: B 42, A 30, групп 8.

Проверки: `test_brd_lex` **54/54**, `gate.bat` — Debug **63/63** + perf
**3/3**, `gen_lang_table.py --check`, `gen_lex_tables.py --check`,
`gen_lex_vm.py --all --check` чистые. Реальные приватные `solve1s_freeformat.k`
и `lspost.cfile` проверены через `bench_lex --dump`: язык определяется,
`Message N` не красится как команда, цифры внутри `keywordbyi10fmt` не
выделяются как число. Попутно устранена недетерминированность
B-таблицы SystemVerilog: `SV_TYPES` — множество, теперь обходится
`sorted(SV_TYPES)`; таблица перегенерирована, `--check` стабилен.

Не делалось: диагностика `.cfile`, ручная GUI-приёмка (нужно разрешение на
запуск `bred4.exe`), Release-сборка.
