# Handoff: классы Markdown для Windows — 25.11.2026

Снимок после правки маппинга классов Markdown и контраста `markup` на
мак-линии. Win-линия на `ff3b6bc` (MRU M1 + Release-гейт); здесь — что
приезжает pull'ом, что проверить и чем это грозит. Причина такая же, как на
mac: md «выглядел выключенным», потому что все `markup.*` шли в один класс.

## 1. Что пришло

| Коммит | Содержание | Влияние на win |
|---|---|---|
| `688d676` | mac-рендер индексирует палитру как win (`style - 2`); регресс-тест | нет (mac-only); палитры теперь согласованы |
| `62d8eca` | факты про Dock-симлинк и отложенное install-правило | нет |
| `b24c3a7`, `8f75bd8` | mac-иконка без красного бейджа «4» (генератор, PNG/ICNS) + поправка memo | нет: `res/ico1.ico` не менялся |
| `8ec0728` | **классы Markdown**: заголовки/код/ссылки в свои классы; блобы md/php/cpp и `markdown.gold` перегенерированы; `win_theme.c`: `markup` 0.30 → 0.42 | **да**: ядро (блобы), тест-данные, палитра |

Механика: в `scope_class` (`tools/gen_lex_vm.py` и `tools/make_lex_a_golden.py`,
функции обязаны совпадать) добавлены правила:

- `markup.heading` / `meta.heading` → **3 keyword** (синий заголовок);
- `markup.inline.raw` → **2 string** (красный inline-код);
- `string.other.link` / `markup.underline.link` / `constant.other.reference.link`
  → **8 variable** (синие заголовок ссылки и URL);
- остальной `markup` (жирный, курсив, списки, цитаты) — по-прежнему **14**.

Номера классов и формат блобов не менялись. Блобы `php` и `cpp` тоже
перегенерированы: в их грамматиках есть те же markup-scopes, это ожидаемо.
`gen_lex_vm.py --all --check` на mac чист.

## 2. Что сделать на Windows

```
git pull --rebase
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

- `build.bat Debug` пересоберёт ядро: изменились `brd_lex_vm_blob_{md,php,cpp}.c`
  и `win_theme.c`.
- Ожидаемо на гейте: полный Debug-набор и perf зелёные (на прошлом гейте было
  53/53 + perf 3/3). `test_brd_lex_a` и `test_brd_lex_a_doc` читают обновлённый
  `tests/assets/lex_a/markdown.gold` — должны проходить без правок.
- Проверить генератор на Windows: `python -I tools/gen_lex_vm.py --all --check`
  должен быть чистым. Если `md`/`php`/`cpp` снова OUT OF DATE — это
  платформенная зависимость генератора (уже ловили на md 25.11), разбираться
  отдельно, блоб вручную не править.
- Release — по указанию в конце этапа: `gate.bat release`.

## 3. Живая приёмка

Открыть любой `.md` (например, `docs/PLAN.md` или короткий файл с заголовком,
жирным, inline-кодом, ссылкой и ```` ```c ````-блоком):

- заголовок — синий (`#`-маркер серый), inline-код — тёмно-красный, текст
  ссылки и URL — синие;
- жирный/курсив/списки — серый `markup`, заметнее прежнего (0.42);
- содержимое ```` ```c ````/```` ```json ```` — цветное, как обычный C/JSON;
- `View → Syntax → Off` снимает всё, `Auto` возвращает.

## 4. Инварианты и ловушки

- `scope_class` продублирован в двух генераторах; при следующей правке
  менять обе функции одинаково, иначе golden и блоб разойдутся.
- Блобы — только через `python -I tools/gen_lex_vm.py`, golden — через
  `python -I tools/make_lex_a_golden.py` (oracle-JSON уже в `tests/assets/lex_a/oracle`,
  VS Code не нужен). `--check` обязателен после правок.
- Классы 1..15 и `BRD_LEX_SYNTAX_COUNT` не менялись; палитра — 15 слотов,
  маппинг `style = kind + 1`, индекс `style - 2` (win так и делал, mac
  поправлен в `688d676`).
- `markup` в win-теме поднят только для светлой палитры (`k_light`); тёмная
  не тронута. Если оттенок не нравится — это одна строка в
  `src/platform/win32/render/win_theme.c`.
- Жирного/курсива как начертаний нет: модель 15 классов их не выражает, это
  не регресс. Настоящие bold/italic — отдельный этап со style-run'ами.
- Иконка Windows не менялась (правка `b24c3a7` — только mac).

## 5. Указатели

- `src/platform/win32/render/win_theme.c` — палитра win (слот `markup`).
- `tools/gen_lex_vm.py` — `scope_class` и генерация блобов;
  `tools/make_lex_a_golden.py` — тот же маппинг для golden.
- `tests/assets/lex_a/markdown.gold` — обновлённые классы по байтам.
- `memo/log-macos.md` — запись «Markdown: заголовки/код/ссылки по классам».
- `docs/notes/audit_mru_keys_2026-11-25.md` — не про подсветку, но там
  зафиксирован общий принцип «не трогать ФС ради UI» (для MRU).
