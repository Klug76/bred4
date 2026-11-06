# Сторонние компоненты и лицензии

Статус: заготовка (2026-11-06). Заполняется по мере вендоринга грамматик; каждая
запись помечается `verified` после сверки LICENSE/уведомления upstream.

## Грамматики подсветки (`tools/grammars/<lang>/`)

Источник: **microsoft/vscode** (`extensions/*/syntaxes/*.tmLanguage.json`), commit
`90ca413d` (см. `lex_probe1/r1_census/grammars/manifest.json`). Репозиторий VS Code —
MIT (`LICENSE.txt`, скопирован в пробник). Отдельные грамматики — порты TextMate-бандлов
и могут иметь собственных авторов; поле `information_for_contributors` в JSON указывает
источник для каждой.

| Язык | Файл | Лицензия | Статус |
|---|---|---|---|
| JSON/JSONC/JSONL | `extensions/json/syntaxes/*` | VS Code MIT | verify upstream |
| JavaScript | `extensions/javascript/syntaxes/JavaScript.tmLanguage.json` | VS Code MIT | verify upstream |
| TypeScript | `extensions/typescript-basics/syntaxes/TypeScript.tmLanguage.json` | VS Code MIT | verify upstream |
| HTML | `extensions/html/syntaxes/html.tmLanguage.json` | VS Code MIT | verify upstream |
| CSS | `extensions/css/syntaxes/css.tmLanguage.json` | VS Code MIT | verify upstream |
| XML | `extensions/xml/syntaxes/xml.tmLanguage.json` | VS Code MIT | verify upstream |
| INI | `extensions/ini/syntaxes/ini.tmLanguage.json` | VS Code MIT (textmate/ini.tmbundle) | verify upstream |
| Batch | `extensions/bat/syntaxes/batchfile.tmLanguage.json` | VS Code MIT | verify upstream |
| Markdown | `extensions/markdown-basics/syntaxes/markdown.tmLanguage.json` | VS Code MIT | verify upstream |
| C# | `extensions/csharp/syntaxes/csharp.tmLanguage.json` | VS Code MIT (Microsoft) | verify upstream |
| PowerShell | `extensions/powershell/syntaxes/powershell.tmLanguage.json` | VS Code MIT (PowerShell/EditorSyntax) | verify upstream |
| PHP | `extensions/php/syntaxes/php.tmLanguage.json` (+ `html.tmLanguage.json`) | VS Code MIT (textmate/php.tmbundle) | verify upstream |
| CSV | `mechatroner/vscode_rainbow_csv` (`syntaxes/csv.tmLanguage.json`) | MIT (LICENSE присутствует) | verify |

## Не поставляется (только пробники/референсы)

- **vscode-textmate 9.3.2** и **vscode-oniguruma** — oracle в `lex_probe1/r3_oracle`
  (MIT). В поставку не входят; тесты используют сохранённые golden-дампы, не Node.
- **microsoft/edit (LSH)** — только референс архитектуры (план Б, §14
  `plan_t7_t10.md`); код не вендорится.
- `utest.h` (sheredom), `ubench.h` — тесты/бенчи, уже в репозитории; лицензии — в
  шапках файлов.

## Темы

Одна встроенная тема (H4) из open-source набора; автор и лицензия указываются при
добавлении. Импорт внешних тем — backlog.
