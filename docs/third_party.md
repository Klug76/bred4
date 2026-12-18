# Сторонние компоненты и лицензии

Статус: грамматики вендорены 2026-11-07…19, 2026-12-04 (SystemVerilog,
Tcl) и 2026-12-07 (LaTeX); состав сверен с `tools/grammars/manifest.json`,
лицензии — ниже. Языков вне таблицы нет.

## Грамматики подсветки (`tools/grammars/<lang>/`)

Основной источник: **microsoft/vscode** (`extensions/*/syntaxes/*.tmLanguage.json`),
commit `90ca413d` (см. `tools/grammars/manifest.json`). Репозиторий VS Code —
MIT (`LICENSE.vscode.txt` скопирован в `tools/grammars/`). Отдельные грамматики —
порты TextMate-бандлов и могут иметь собственных авторов; поле
`information_for_contributors` в JSON указывает источник для каждой. Грамматики
из других репозиториев перечислены в таблице и в секции `external` манифеста.

| Язык | Файл | Лицензия | Статус |
|---|---|---|---|
| JSON/JSONC/JSONL | `json/*.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| JavaScript | `javascript/JavaScript.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| TypeScript | `typescript-basics/TypeScript.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| HTML | `html/html.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| CSS | `css/css.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| XML | `xml/xml.tmLanguage.json` (+ `xsl`) | VS Code MIT | vendored 07.11 |
| INI | `ini/ini.tmLanguage.json` | VS Code MIT (textmate/ini.tmbundle) | vendored 07.11 |
| Batch | `bat/batchfile.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| Markdown | `markdown-basics/markdown.tmLanguage.json` | VS Code MIT | vendored 07.11 |
| C# | `csharp/csharp.tmLanguage.json` | VS Code MIT (Microsoft) | vendored 07.11 |
| PowerShell | `powershell/powershell.tmLanguage.json` | VS Code MIT (PowerShell/EditorSyntax) | vendored 07.11 |
| PHP | `php/php.tmLanguage.json` (+ `html.tmLanguage.json`) | VS Code MIT (textmate/php.tmbundle) | vendored 07.11 |
| CSV | `csv/csv.tmLanguage.json` | MIT (mechatroner/vscode_rainbow_csv) | vendored 07.11; reference only (CSV-family uses the flat B scanner since 12.11) |
| YAML/Unity | `yaml/yaml.tmLanguage.json` (+ `language-configuration.json`) | MIT (redhat-developer/vscode-yaml, commit `ee915c0f`) | vendored 10.11 |
| ShaderLab | `shaderlab/shaderlab.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT | vendored 10.11 |
| HLSL | `hlsl/hlsl.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT | vendored 10.11 |
| Haxe | `haxe/haxe.tmLanguage.json` (plist→JSON) | MIT (vshaxe/haxe-TmLanguage, commit `c1d8b9ba`) | vendored 10.11 |
| ActionScript 3 | `as3/AS3.tmLanguage.json` (plist→JSON) | Apache-2.0 (BowlerHatLLC/vscode-as3mxml, commit `fd5f91a7`) | vendored 10.11 |
| C/C++ | `cpp/cpp.tmLanguage.json` (+ `c.tmLanguage.json`, `cpp.embedded.macro.tmLanguage.json`, `language-configuration.json`) | VS Code MIT (Microsoft) | vendored 10.11 |
| Python | `python/MagicPython.tmLanguage.json` (+ `language-configuration.json`, `LICENSE.magicpython`) | VS Code MIT; upstream MagicStack/MagicPython MIT | vendored 12.11 |
| Registry | `reg/reg.tmLanguage.json` (plist→JSON) | MIT (mihai-vlc/reg-vscode, commit `e38c4190`) | vendored 14.11 |
| CMake | `cmake/CMake.tmLanguage.json` | MIT (microsoft/vscode-cmake-tools, commit `c757bfc8`) | vendored 14.11 |
| Shell | `sh/shell-unix-bash.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT | vendored 19.11 |
| Swift | `swift/swift.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT (Microsoft) | vendored 19.11 |
| Diff | `diff/diff.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT | vendored 20.11 |
| Git Commit/Rebase | `git-base/git-{commit,rebase}.tmLanguage.json` (+ language-configurations) | VS Code MIT | vendored 20.11 |
| Docker | `docker/docker.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT (Microsoft) | vendored 20.11 |
| Makefile | `make/make.tmLanguage.json` (+ `language-configuration.json`) | VS Code MIT | vendored 20.11 |
| SystemVerilog | `systemverilog/systemverilog.tmLanguage.json` (+ `language-configuration.json`) | MIT (eirikpre/VSCode-SystemVerilog; maintained copy from mshr-h/vscode-verilog-hdl-support) | vendored 04.12; compiler-directive, SVA/modern keyword, assert-label, inline-instance and header-import patches |
| Tcl | `tcl/tcl.tmLanguage.json` (+ `language-configuration.json`) | MIT (Digital-EDA/Digital-IDE; maintained copy from mshr-h/vscode-verilog-hdl-support) | vendored 04.12; escaped `\[` patch |
| LaTeX | `latex/LaTeX.tmLanguage.json` (+ `TeX.tmLanguage.json`, `language-configuration.json`) | MIT (jlelong/vscode-latex-basics, commit `6bab82bd`) | vendored 07.12; no patches |

`extensions/python/syntaxes/MagicRegExp.tmLanguage.json` не вендорен: MagicPython
на него не ссылается, а его регистрация как `source.regexp.python` подмешивается
в md/cpp-грамматики (raw regex strings, fenced `regexp_python`) и меняет их
A-блобы вне задачи Python.

SystemVerilog и Tcl взяты из `mshr-h/vscode-verilog-hdl-support` (MIT), где
лежат поддерживаемые копии грамматик `eirikpre/VSCode-SystemVerilog` и
`Digital-EDA/Digital-IDE` с уведомлениями `THIRD_PARTY_NOTICES.md`; их
лицензии продублированы в `tools/grammars/systemverilog/` и
`tools/grammars/tcl/`. В вендоренных копиях по одной правке: у SystemVerilog
имена compiler-директив переведены из `string.regexp` в
`keyword.control.preprocessor` (иначе `` `include ``/`` `ifdef `` красились как
строки), у Tcl открывающая `[` получила negative lookbehind `(?<!\\)`, чтобы
`\[` в именах сигналов не считалась command substitution. Правки записаны в
`conversion` манифеста, `source_sha256` хранит исходный файл. `path_semantics`
в шапке фиксирует, что `extensions[].files[].path` — локальный путь от
`tools/grammars/`, а `external[].files[].path` — upstream-путь (локальный
файл — `<dir>/<name>`); `tools/check_grammars_manifest.py` сверяет
bytes/sha256 всех локальных файлов (ctest `grammars_manifest`).

LaTeX взят из `jlelong/vscode-latex-basics` (MIT, commit `6bab82bd`):
`LaTeX.tmLanguage.json` включает `text.tex` из `TeX.tmLanguage.json`,
`LICENSE.txt` продублирован в `tools/grammars/latex/`. Пары скобок и
autoClosingPairs в `tools/langdefs.py` — курированное подмножество upstream
`latex-language-configuration.json` (полный список ~70 пар, включая все
`\bigl`/`\Biggl`, не переносится), файл вендорен для провенанса.
`cpp-grammar-bailout.tmLanguage.json` (C++ в minted) и
`markdown-latex-combined.tmLanguage.json` не вендорятся.

## Конфигурации языка (`tools/langdefs.py`)

Пары скобок и autoClosingPairs перенесены из встроенных
`extensions/*/language-configuration.json` VS Code, commit `90ca413d`
(`json`, `javascript`, `typescript-basics`, `css`, `html`, `xml`,
`markdown-basics`, `php`, `csharp`, `powershell`, `cpp`, `python`,
`shellscript`, `swift`, `diff`, `git-base`, `docker`, `make`). Лицензия —
VS Code MIT
(`tools/grammars/LICENSE.vscode.txt`). Данные входят в генерируемую таблицу
`src/core/lex/brd_lang_table.c`. Для INI и Batch встроенного конфига в VS Code
нет — сохранён прежний набор `()[]{}`; у CSV пар нет. YAML-конфигурация взята из
`redhat-developer/vscode-yaml` (MIT, `tools/grammars/yaml/`). Конфигурации
SystemVerilog и Tcl взяты из `mshr-h/vscode-verilog-hdl-support` (MIT,
`tools/grammars/systemverilog/language-configuration.json` и
`tools/grammars/tcl/language-configuration.json`).

Для nginx, Apache, Samba, systemd и ssh встроенных конфигураций VS Code нет:
пары заданы локально в `langdefs.py`, A-грамматик у этих языков нет (только
B-таблицы).

## Тестовые ассеты подсветки (`tests/assets/lex_a/`)

- `src/highlighting-tests/` — корпус VS Code `highlighting-tests` (MIT,
  `src/LICENSE.vscode.txt`), 27 файлов; исходные сниппеты для oracle/golden.
- `src/corpus/` — малые семплы из пробника `lex_probe1/r5_runtime/corpus`
  (JSON/INI/HTML/CSS/PHP/XML/CSV) и синтетические `swift.swift`,
  `docker.dockerfile`, `make.makefile`; большие стресс-файлы не входят.
- `oracle/` — дампы `vscode-textmate` 9.3.2 (`lex_probe1/r3_oracle` и
  `tools/gen_lex_a_oracle.js`), 33 файла, MIT; используются только
  `tools/make_lex_a_golden.py`, не тестами.
- `*.gold` — сгенерированные фикстуры (hex текста + класс на байт); читаются
  ctest без Node.

## Тестовые ассеты кодировок (`assets/encodings/`)

`KOI8.TXT` (KOI8-R) и `mixed_eol.txt` (UTF-8, смешанные CRLF/LF/CR) —
синтетические, генерируются `tools/gen_encoding_samples.py`; стороннего
текста не содержат. Исторические образцы (`VIRLIST.TXT`, старый `KOI8.TXT`,
`B_RTF.TXT`) в публичный репозиторий не входят и хранятся только локально
в `local-assets/` (gitignored); в истории git до 03.12.2026 они остаются.

## Unicode Character Database (UCD)

`tools/data/ucd/` — официальные файлы **Unicode 18.0.0** (Unicode, Inc.;
условия использования — `https://www.unicode.org/terms_of_use.html`,
уведомление продублировано в шапке каждого файла):

| Файл | Дата | Источник (`https://www.unicode.org/Public/18.0.0/ucd/`) |
|---|---|---|
| `EastAsianWidth.txt` | 2026-06-29 | `EastAsianWidth.txt` |
| `DerivedCoreProperties.txt` | 2026-08-07 | `DerivedCoreProperties.txt` |
| `DerivedGeneralCategory.txt` | 2026-06-29 | `extracted/DerivedGeneralCategory.txt` |
| `emoji-data.txt` | 2026-01-30 | `emoji/emoji-data.txt` |
| `CaseFolding.txt` | 2026-02-03 | `CaseFolding.txt` |

Таблицы `src/core/brd_unicode_tables.{c,h}` (EAW, Grapheme_Extend +
Emoji_Modifier, Extended_Pictographic, Alphabetic | Nd) и
`src/core/brd_fold_table.{c,h}` (простое case folding, статусы C/S)
генерируются `tools/gen_tables.py` и `tools/gen_fold_table.py`,
чек-инятся и проверяются ctest `generated_tables` (режим `--check`,
сверка с источниками). Баннер таблицы перечисляет все источники с
версиями. Обновление UCD — замена файлов в `tools/data/ucd/`
(плоские имена) и регенерация.

`src/core/brd_width_table.c` — отдельная генерируемая таблица ширин
глифов **Consolas 7.00** (`tools/gen_width_table.py`; нужен
Windows-шрифт и fontTools). В ctest она не входит — регенерация
ручная на Windows; правки ширины проверяются `test_brd_width`.

## Не поставляется (только пробники/референсы)

- **vscode-textmate 9.3.2** и **vscode-oniguruma** — oracle в `lex_probe1/r3_oracle`
  (MIT). В поставку не входят; тесты используют сохранённые golden-дампы, не Node.
  Новые фикстуры снимаются `tools/gen_lex_a_oracle.js` на Node внутри VS Code
  (`ELECTRON_RUN_AS_NODE`), пакеты берутся из ресурсов VS Code.
- **microsoft/edit (LSH)** — только референс архитектуры (план Б, §14
  `plan_t7_t10.md`); код не вендорится.
- `utest.h` (sheredom), `ubench.h` — тесты/бенчи, уже в репозитории; лицензии — в
  шапках файлов.

## Декомпрессор (miniz tinfl)

`src/core/lex/miniz/` — подмножество **miniz** (tinfl, только декомпрессия),
MIT (Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC; 2013-2014
RAD Game Tools and Valve Software). Файлы: `miniz_common.h`, `miniz_tinfl.h`,
`miniz_tinfl.c` (near-verbatim) + локальный `miniz_config.h`. Источник —
`richgel999/miniz`, commit `2c50092b3a4010760df02e7842960abdc3f25ee3`.
Используется `brd_lex_vm_blob.c` для разжатия блобов A-таблиц.

## JSON-схемы (`tools/schemas/*.json`)

Встроенные schema-валидаторы JSON (diagnostics). Источник: **SchemaStore/schemastore**,
commit `e2606e03284e60792672dc9e7e930f3c496c5c3d` (14.11.2026), `src/schemas/json/*.json`.
Репозиторий SchemaStore — MIT. Схемы `tsconfig.json`/`jsconfig.json` — производные
от MIT-схемы TypeScript (microsoft/TypeScript); `package.json` — сводная схема
SchemaStore (npm-поля из открытых источников). Текст схем компилируется в
`src/core/diag/brd_schema_data.c` (`tools/gen_schemas.py`); проверка лицензий
полей конкретных схем — при добавлении новых. Валидатор использует поднабор
draft-07; сетевых загрузок нет, локальный `$schema` — только файлы пользователя.

## Шрифт печати (`assets/fonts/`)

`DejaVuSansMono.ttf` — **DejaVu Fonts 2.37** (30.07.2016): база —
Bitstream Vera, дополнения DejaVu под лицензией Bitstream Vera (ре-дистрибуция
и модификация разрешены, уведомление сохраняется); текст лицензии —
`assets/fonts/LICENSE-DejaVu.txt`. Источник —
`github.com/dejavu-fonts/dejavu-fonts`, тег `version_2_37`; sha256
`b4a6c3e4faab8773f4ff761d56451646409f29abedd68f05d38c2df667d3c582`.
Встраивается в бинарник `br4` блобом
(`src/platform/tty/tty_print_font_blob.c`, генерируется
`tools/gen_font_blob.py`) и уходит в PDF как FontFile2 без модификаций.

## Темы

Одна встроенная тема (H4) из open-source набора; автор и лицензия указываются при
добавлении. Импорт внешних тем — backlog.

## Тёмный хром UI (darkmodelib)

`third_party/darkmodelib/` — **darkmodelib 0.77.0**, upstream
**ozone10/darkmodelib**, commit `e8ec95ba631462f01e238e63f7d06c1e6829a7a1`,
вендорен 2026-11-19 (probe-копия 18.11 перенесена без изменений файлов).
Лицензия — **MPL-2.0** (`LICENSE.md`; входящие фрагменты — MIT,
`LICENSE-MIT.md`, `licenses/`). MPL 2.0 — file-level copyleft: изменения
допускаются и публикуются в этом же репозитории. Локальный патч один —
`src/DmlibHook.cpp` (`TaskDlgTheme`): системный класс
`DarkMode_Explorer::TaskDialog` отдаёт тёмно-синий цвет инструкции светлой
темы, нечитаемый на тёмной панели, поэтому цвета текста инструкции и контента
принудительно берутся из fallback-констант библиотеки (помечено `bred4`
в файле, см. `UPSTREAM.txt`). Остальное — near-verbatim upstream. Собирается
отдельной статической целью `bred4_darkmodelib` (C++20, `/W0`, вне `/WX`),
линкуется только в `bred4`.
