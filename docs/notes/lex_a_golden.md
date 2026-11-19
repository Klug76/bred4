# Ярус A2: VM и golden-сверка с oracle

Дата: 2026-11-07. Статус: A2 закрыт; цифры обновлены после A4
(`lex_a_captures.md`). Движок — `src/core/lex/brd_lex_vm.{h,c}`;
фикстуры — `tests/assets/lex_a/*.gold`; тест — `tests/test_brd_lex_a.c`.

## Что реализовано

- Pike-VM: приоритетные потоки, visited-битмап на позицию, fast-path без
  захватов (`has_caps == 0`), путь с захватами (CapNode-цепочки, пул `1<<17`),
  `CHAR/SPLIT/JMP/ASSERT/LOOK/MATCH/SAVE/LOOK_SIMPLE/LOOK_SET/XML_EMPTY_TAG`,
  trie-быстрый путь, XML-специализации `simple_kind` 5/6/7.
- `\G` = `scan_start` (начало строки, затем конец предыдущего матча), не позиция
  попытки. BOL/EOL/word/nonword/text-start/text-end — как в r6.
- `brd_lex_vm_match` — один program; `brd_lex_vm_state_try` — правила состояния в
  порядке таблицы с `bol`/first-mask отсечением; `brd_lex_vm_line_flat` —
  строка с локальным стеком; `brd_lex_vm_text_flat` — весь буфер с постоянным
  стеком контекстов (форма r6 `tokenize`, без `pad`/watermark — это A3).
- Backrefs (A4): внутренние (`match`) и внешние (begin → end/while) идут
  через детерминированный `OP_BACKREF` caps-пути; begin-захваты хранятся
  текстом в ext-атомах. Group 0 эмитится как whole-match span; фон берётся
  из `contentName`/`name` (последний ненулевой scope списка).

## Синтетические тесты (27)

literal, char-class, split/alternative, BOL, text-end, word-boundary, `\G`,
lookahead, negative lookahead, `LOOK_SIMPLE` lookbehind, `LOOK_SET` lookbehind,
zero-length/`require_end`, captures (SAVE-слоты), flat/stacks, плюс A4:
internal backref, group-0 capmap, heredoc external backref, label identity,
unset slot, label too long, cap-limit OOM, JSON background spaces; плюс A5:
HTML `<script>`/`<style>`, PHP↔HTML, XML CDATA, Markdown fences
(JSON/JS/unknown), перенос контекста через строку; аудит A1–A5 добавил
BOL-на-второй-строке и inline-link (нумерация вложенных групп).

## Golden-сверка

Фикстуры построены `tools/make_lex_a_golden.py` из `lex_probe1/r3_oracle`:
текст строк + класс на байт (16-классовая карта генератора, 0 = не подсвечено).
Прогон — `brd_lex_vm_text_flat` по всему файлу; спаны применяются «последний
побеждает» (как `compare.py`); метрики — agreement по маске подсветки и
class agreement на обоих подсвеченных байтах.

| Фикстура | Язык | Байт | Agreement | FP | FN | Class | A2 baseline (agree/class) |
|---|---|---:|---:|---:|---:|---:|---|
| `json_small` | JSON | 825 | **100.00%** | 0 | 0 | 99.4% | 99.39% / 77.4% |
| `ini_small` | INI | 333 | **100.00%** | 0 | 0 | 100.0% | 87.69% / 88.5% |
| `batch` | BAT | 715 | **99.72%** | 0 | 2 | 99.3% | 97.20% / 96.9% |
| `csv` | CSV | 920 | **100.00%** | 0 | 0 | 100.0% | 94.46% / 100.0% |

Пороги в `test_brd_lex_a` (ctest):
JSON ≥99.5 agree / ≥99.0 class; INI ≥99.0 / ≥99.0; BAT ≥99.0 / ≥98.5;
CSV ≥99.0 / ≥99.0. A5/аудит: `\G`-якорь, BOL-префильтр и нумерация
вложенных групп. Волна 2 (HTML/JS/CSS/XML/MD/PHP) — в `lex_a_nested.md`.

## Известные расхождения

- **JSON 100.00% / 99.4%** — agreement байт-в-байт с oracle; class-остаток —
  единичные байты, где внутренний scope oracle не попадает в 16-классовую
  карту. Многострочный block-comment проходит благодаря `text_flat`.
- **INI 100.00% / 100.0%** — комментарии с CRLF и внешний wrapper
  `(^[ \t]+)?(?=#)`; после `\G`-якоря и BOL-префильтра совпадает с oracle.
- **BAT 99.72% / 99.3%** — остаток 2 FN: контексты `%%F`/`for` и подобные
  аппроксимации генератора.
- **CSV 100.00% / 100.0%** — после исправления нумерации вложенных групп
  oracle `rainbow_csv` совпадает на фикстуре.

## Ассеты и покрытие

Входные данные и oracle вендорены в `tests/assets/lex_a/`
(`src/highlighting-tests`, `src/corpus`, `oracle`), см.
`tests/assets/lex_a/README.md`; пересборка не зависит от `lex_probe1` и
`%TEMP%`. `lex_a_golden.coverage` требует фикстуру для каждого A-языка.

## Команды

```bat
python -I tools/make_lex_a_golden.py
python -I tools/make_lex_a_golden.py --check
build\test_brd_lex_a.exe
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe   :: построчные диффы
```

## 2026-11-10: полный golden

Line-bounded lookbehind + `captures.*.patterns` + zero-width retry:
`cs` 100.00/100.0 (FN 0), `javascript`/`ts` 100.00/100.0, `markdown`
100.00/95.8, `html`/`xml_small`/`json`/`ini`/`css`/`ps`/`csv` — 100/100;
`php` 98.51/99.6 (FP 9), `batch` 99.72/99.3 (FN 2) — прежние приближения.
Таблицы выросли: C# ins +4.7%, MD +18.5%, PHP +33.7% (вложенные
capture-паттерны). Отчёт — `lex_cs_lookbehind.md`.

## 2026-11-10: contentName и capture patterns

`contentName` больше не красит begin/end-делимитеры; capture с `patterns`
при успешном substate красится только собственным `name`/`contentName`.
PHP 98.51/99.6 (FP 9) → **100.00/99.6 (FP 0)**; markdown class 95.8 → 97.0.
C#-фикстура дополнена await-блоком (в т.ч. await с начала строки после
`target.`), oracle переснят, `cs` — **100.00/100.0**. Фикстура валидна:
`target.await` — член класса вне async; кросс-строчный member access
остаётся line-bounded, как в vscode-textmate. `batch` 99.72/99.3
(2 FN) — scoped injections, следующий этап. План —
`plan_php_semantics_2026-11-10.md`.

## 2026-11-10: scoped injections (batch/blade)

Простые одно-scope `L:`-селекторы применяются в состояниях с их scope:
batch `%%F` → **100.00/100.0** (было 99.72/2 FN), blade добавляет
`text.html.basic` в `meta.embedded.php.blade` (doc-тест
`php_blade_injection`). Сложные селекторы (`#php-tag`, HTML `R:`)
остаются root-only. `php` — 100.00/99.6, остальные без регресса.
PHP-таблица выросла: 504→1002 состояний, 106.6k→142.0k инструкций,
файл +51% — цена полной HTML-грамматики внутри blade. План —
`plan_scoped_injections_2026-11-10.md`.

## 2026-11-10: YAML/Unity (волна 2, этап B1)

Новый A/B-язык `yaml` (root `source.yaml`, грамматика
`redhat-developer/vscode-yaml`, MIT). `--probe` двух кандидатов: Red Hat —
23 состояния / 1114 инструкций, без skip; VS Code bundle — 175 / 4934,
9 skip; выбран Red Hat. Генератору понадобились `\p{Print}` в
`PROP_RANGES` и **вложенные классы** `[^\s[-?:,...]]` (Oniguruma-семантика
`[a[b]]` проверена через vscode-oniguruma: union, `]` не матчится). В VM
`\G` теперь доступен в начале строки, если begin поглотил EOL (аналог
`beginRuleCapturedEOL` vscode-textmate) — без этого block-scalars
закрывались на первой строке контента. Фикстура `yaml.gold` — из
`src/highlighting-tests/yaml.yml`, oracle переснят (существующие дампы
не изменились). Итог: `yaml` **100.00/100.0** (0 FP/FN); `cs`/`md`/`php`
и остальные — без регресса.

## 2026-11-10: ShaderLab и HLSL (волна 2, этапы B2–B3)

Два новых A/B-языка из microsoft/vscode (commit `90ca413d`, MIT):
`shaderlab` (`source.shaderlab`, `.shader`) и `hlsl` (`source.hlsl`,
`.hlsl/.hlsli/.fx/.fxh/.vsh/.psh/.cginc/.compute`). Probe: 9 состояний /
5426 инстр. и 4 / 3477, без skip и external_missing (ShaderLab встраивает
HLSL через include). Блобы: 23.5 КБ и 13.1 КБ comp. Фикстуры —
синтетические `src/corpus/shaderlab.shader` и `hlsl.hlsl`, oracle переснят
(прежние дампы не изменились). Итог: `shaderlab` **100.00/100.0**,
`hlsl` **100.00/100.0**; остальные языки без регресса.

## 2026-11-10: Haxe и ActionScript 3 (волна 2, этапы B4–B5)

Плист-грамматики сконвертированы в JSON (plistlib, indent 2): Haxe
(`vshaxe/haxe-TmLanguage`, MIT, commit `c1d8b9ba`) и AS3
(`BowlerHatLLC/vscode-as3mxml`, Apache-2.0, commit `fd5f91a7`); исходные
plist-хэши сохранены в manifest (`source_sha256`). Probe: Haxe — 81
состояние / 5905 инстр., 2 skip (висячие upstream-include
`#punctuation-brackets/-separator`, в TextMate тоже no-op); AS3 — 23 / 1569,
без skip. Блобы: 25.2 КБ и 8.1 КБ comp. Фикстуры — синтетические
`src/corpus/haxe.hx` (metadata `@:structInit`, `#if`, regex `~/.../`) и
`as3.as`; oracle переснят, прежние дампы не изменились. Итог: `haxe`
**100.00/100.0**, `as3` **100.00/100.0**; остальные без регресса.

## 2026-11-11: C/C++ (волна 2, этап C1)

Один A/B-язык `cpp` (root `source.cpp`, VS Code cpp grammar + `cpp.embedded.macro`,
MIT, commit `90ca413d`); `c.tmLanguage.json` вендорен только для oracle-раннера.
Расширения — union `c`+`cpp` из `package.json` (24 шт.; `.h` → C++, `.hpp.in`/
`.h.in` не маппятся — последняя точка даёт `in`). Probe: 1412 состояний /
18 871 правило / 157 134 инстр.; блоб 581 048 comp (22.1%) / 2 624 056 raw;
skip `caps-over-63` 2 + `caps-over-77` 2; external_missing — 6 нишевых
скоупов (asm/x86/x86_64/arm/glsl/regexp.python) по 2 include; `approx` —
subroutine_calls 8712 / cap 2178 (`SUB_DEPTH=4` → `.*`-подстановки);
possessive-кванторы и atomic-группы трактуются как greedy.

Golden: `cpp` (`highlighting-tests/cpp.cpp`) — **99.44/98.4** (FP 0, FN 9),
порог 99.0/98.0. `c_sample` (`c.c`, oracle `source.c`, подсветка `source.cpp`) —
**76.22/96.2** (FP 360, FN 4), порог 75.0/95.0. Ворота G1: дельта C-vs-C++ —
свойство самих грамматик, а не приближения: TextMate-эталон `source.cpp`
на том же тексте даёт те же 76.22/96.2 против `source.c`. Эксперимент с
`SUB_DEPTH` 6/8 не нужен, отдельный язык `c` не требуется. Oracle переснят:
добавлены `c.c`/`cpp.cpp`, sha256 прежних дампов не изменились.

Известное ограничение: raw string с вложенной кавычкой (`R"(a"b)"`) даёт
расхождение incremental-vs-full на своей строке; полный скан корректен,
doc-тест инкремента держит простой `R"(abc)"`, скобочный вариант проверяется
в `cpp_key_constructs` без инкремента. Кандидат в backlog — исследовать
round-trip состояния строки для begin-правил с backref-end.

## 2026-11-11: end на границе строки (`(?<=\n)`) — фикс VM

Симптом: на `assets/bench/sample.cpp` после строки `/////// VARIABLES` весь дальнейший
код красился комментарием. Причина — правило documentation-комментария
(`begin ^(?:\s+)?+(\/\/[!\/]+)`, `end (?<=\n)(?<!\\\n)`): в построчной модели
`Mctx.line_limit` покрывает контент+EOL, и позиции с предыдущим байтом `\n`
внутри строки нет, поэтому end не совпадал никогда (обычные `//` целы —
у их end есть альтернатива `(?=\n)`). Фикс: `scan_one_line` после основного
цикла даёт nullable-ends одну виртуальную позицию `pos == line_limit`, только
для строк с EOL (`line_limit > line_end`) и с каскадом; в `try_end` чтение
`c->s[pos]`/`first_ok` пропускается на виртуальной позиции (иначе выход за
буфер при `total == a_buf_cap` и точном malloc в golden-replay). Регресс-тесты:
`cpp_documentation_comment_end`, `cpp_documentation_comment_continuation`
(продолжение через `\`). Все golden-числа без изменений (24 oracle-дампа не
содержат `^\s*//[!/]`), gate Debug 49/49, Release 49/49, ASan 49/49.

## 2026-11-11: possessive-guard (производительность, не качество)

`gen_lex_vm.poss_guard`: `X{min,∞}+` для однобайтового X компилируется
как `X{min} X* (?!X)` вместо greedy-повтора (у VM нет atomic groups).
Причина: на отступах greedy-цикл держал поток-продолжение на каждом
байте, стоимость росла как index² (50 строк × 60 пробелов — 4.28→2.15 с
Debug; `sample.cpp` 3.72→2.91 с, `brd_doc.c` 4.53→3.32 с; Release
0.81→0.65 и 0.94→0.73 с). Семантика эквивалентна: **все golden без
изменений** (cpp 99.44/98.4, c_sample 76.22/96.2, остальные
100.00/100.0; FP/FN те же). Блобы перегенерированы: cpp 581→632 КБ comp
(+8.7 %), md 1410→1462 КБ, php/html/cs/ps — незначительно. Дальнейшие
шаги — `plan_vm_perf_2026-11-11.md` (V0-профилирование уже в нём,
`bench_lex --profile`).


## 2026-11-11: делимитеры комментариев — цвет комментария

`scope_class`: `punctuation.definition.comment*` → класс 1 (COMMENT) вместо
9 (PUNCT). Причина: TextMate-грамматики дают внешнему спану
`comment.block.*` и capture `punctuation.definition.comment.begin/end`;
рендер применяет спаны в порядке эмиссии (последний побеждает), и
делимитеры `/*`, `*/`, `//` красились как пунктуация — расходилось с
VS Code и давало видимый переход green→gray при B→A после правки (B
красит весь комментарий comment-классом). Изменены обе копии маппинга —
`gen_lex_vm.scope_class` и `make_lex_a_golden.scope_class`; golden-фикстуры
перегенерированы. Agreement/FP/FN/class всех 21 дампа без изменений
(cpp 99.44/98.4, c_sample 76.22/96.2); обновлены ожидания `json_kinds`,
`multiline_comment`, `style_recording`; новый
`render.comment_delimiters_use_comment_style`. Gate 49/49 + perf 3/3.

## 2026-11-11: inherited-class — тип, а не «нет класса»

`scope_class`: `entity.other.inherited-class*` → 6 (TYPE). В PHP имена
после `extends`/`implements` (`class-extends` → `inheritance-single` →
`entity.other.inherited-class.php`) не попадали ни в один класс и
оставались без спана; B-тир при вводе красил их как идентификатор, из-за
чего строка `final class Button extends BaseComponent` выглядела «лучше»
во время набора, чем после скана A. Маппинг добавлен в обе копии
(`gen_lex_vm`, `make_lex_a_golden`), goldens перегенерированы.
Agreement без изменений (php 100.00/99.6, html 100/100). Регресс-тест
`php_inherited_class_kind`. Gate 49/49 + perf 3/3.

## 2026-11-11: storage-ключи → keyword, имена типов → type

`scope_class`: `storage.modifier*` (кроме `pointer`/`reference`/`array`/
`lambda`) и декларационные `storage.type.{class,struct,union,enum,
interface,trait,function,const,modifier}`, а также неразвёрнутые
динамические `storage.type.$0/$1` (cpp `struct|class|union|enum`) → 3
(KEYWORD), не 6. Типовые имена (`entity.name.type/class`, `support.type`,
`entity.other.inherited-class`, `storage.type.primitive/built-in/template/
integral/cast`) остаются 6 (TYPE). Причина: `final class Button extends
BaseComponent` целиком уходило в kind 6 (один цвет); B-тир различает
ключевые слова и имена, отсюда «лучше при вводе». В oracle
vscode-textmate имя `storage.type.$0.cpp` развёрнуто в
`storage.type.class.cpp`, поэтому без правила для `$0/$1` падала
class-метрика golden. Goldens перегенерированы, agreement без изменений
(cpp 99.44/98.4, c_sample 76.22/96.2, php 100.00/99.6). Обновлены
ожидания `js_kinds`, `language_switch` (переведён на JSON→JS: вендоренные
JS/TS одинаковы), `hlsl_cbuffer`, `haxe/as3/cpp_key_constructs`,
`nested_span_styles`; добавлен `php_inherited_class_kind`. Gate 49/49 +
perf 3/3.

## 2026-11-12: namespace/scope-resolution, storage-ключи, support-классы

`scope_class` (обе копии):
- `storage.type.namespace*`, `storage.type.{extern,asm,decltype}`,
  `storage.type.template` (кроме `.template.argument`),
  `storage.type.{record,delegate,event,operator,accessor}` (C#),
  `storage.type.type` (JS/TS) → 3 (KEYWORD): декларационные ключевые
  слова красились TYPE и расходились с B; `namespace` — показательный
  случай (`storage.type.namespace.cpp`). `storage.type.internaldeclaration`
  (JSDoc `@internal`) → 1 (COMMENT), чтобы не перекрашивать комментарий.
- `entity.name.namespace*` и `entity.name.scope-resolution*` → 6 (TYPE):
  имя namespace и `std` в `std::` были без спана, а в сигнатуре функции
  `std` наследовал FUNCTION от внешнего `entity.name.function`.
- `support.constant*` → 5 (CONSTANT); `support.class.{component,error,
  structures,surface,promise}` → 6 (TYPE); `support.other.attribute*` → 13.
  `support.class.php` и `support.class.builtin.php` намеренно не тронуты:
  решение автора — PLAIN (`php_new_content_delimiters`).

Goldens перегенерированы; agreement/FP/FN/class всех 21 дампа без
изменений (cpp 99.44/98.4, c_sample 76.22/96.2, md class 97.0,
php 99.6). `bench_lex --dump`: `namespace` → 3, `ns`/`std` → 6,
`std` в сигнатуре больше не FUNCTION. Gate Debug 50/50 + perf,
Release 50/50.

## 2026-11-12: CSV-семейство → flat B-сканер

CSV выведен из A: vendored `csv.tmLanguage.json` имеет 10 capture-групп,
а безлимитную раскраску в VS Code даёт semantic-token provider расширения
rainbow_csv, не TextMate. Решение: CSV/SCSV/TSV обслуживает flat-сканер
столбцов в B (`scan_csv`): разделитель `,`/`;`/`\t`, кавычки и `""`,
спан поля включает завершающий разделитель, классы циклится по 10
(PUNCT, KEYWORD, FUNCTION, COMMENT, STRING, VARIABLE, NUMBER, TYPE,
MARKUP, CONST), число столбцов не ограничено; срез переносит номер
столбца через `SliceSeed.csv_col`.

A-грамматика CSV, `csv.gold` и oracle-дамп `csv.csv.oracle.json` удалены;
A-языков — 18, golden-фикстур — 20 (50/50 кейсов). Диалект `.csv` выбирается по первой
строке: `,`/`;`/`\t` вне кавычек, ничья → CSV; `.scsv`/`.tsv`/`.tab` —
по расширению. B-тесты: цикл на 12+ столбцах, кавычки/`""`, десятичная
запятая, срезы; `bench_lex --dump assets/telemetry.csv` → `lang=scsv`,
25 столбцов, ложных спанов от `1,47` нет.

## 2026-11-12: support.class.builtin — AS3/Haxe → TYPE

`support.class.builtin.*` (кроме `.php`) теперь → 6 (TYPE): в AS3 это
`String`/`int`/`Number` и т.п. (`support.class.builtin.actionscript.3`),
в Haxe — `support.class.builtin.hx`. Раньше они падали в PLAIN, хотя
`Event`/`void` (`support.type.*`) были TYPE — визуальная несогласованность.
`support.class.php`/`support.class.builtin.php` остаются **PLAIN** по
решению автора (`php_new_content_delimiters`).

Обе копии `scope_class` обновлены, блобы AS3/Haxe перегенерированы,
`as3.gold`/`haxe.gold` пересобраны: as3 100.00/100.0, haxe 100.00/100.0,
php 100.00/99.6 без изменений. Для визуального пересмотра PHP builtins
добавлен `assets/php_builtins.php` (`DateTime`, `PDO`, `SplStack`,
`ArrayObject`, `Exception`, свои классы) — решение по PHP отдельным шагом.

## 2026-11-12: Python (M7.7) — A 19, 21 фикстура, 51/51

Вендорена встроенная грамматика VS Code `extensions/python` (MagicPython,
MIT/MagicStack, commit `90ca413d`; `MagicRegExp` не вендорен — MagicPython
его не включает, а `source.regexp.python` подмешивается в md/cpp). Блоб: 479
программ, 19 backref (внешние begin-capture), 0 skip/approx, 29 247 Б comp /
158 440 raw. Markdown-грамматика встраивает `source.python`, поэтому md-блоб
перегенерирован (1 433 808 comp / 6 452 072 raw), `markdown.gold` пересобран
из oracle с MagicPython — метрики прежние 100/97.0. Golden `python`
(`highlighting-tests/python.py`): **99.12/99.7** (FP 0, FN 17,
порог 99.0/98.0). FN — escaped triple-quote (`\'''`/`\"""` продолжение
строки) и `meta.member.access` на `.upper()`; визуально незначимы. Debug
`bench_lex --profile` 157 строк — 4.0 мс. B-ярус: `LS_MLTRIPLE` для
тройных кавычек, `BRD_LEX_F_TRIPLE`.

## 2026-11-12 (позже): PHP support.class → TYPE

Решение по PHP пересмотрено: `support.class*` теперь **общее правило → 6
(TYPE)** в обеих копиях `scope_class`. Покрыты `support.class.php`
(user-классы после `new`), `support.class.builtin.php` (`DateTime`, `PDO`,
`SplStack`, …), `support.class.exception.php` (catch), а также
`support.class.js`/`.ts` (`Foo.prototype`). AS3/Haxe/ShaderLab уже были TYPE.

Блобы перегенерированы (`php`, `md`, `html`, `js`, `ts`; AS3/Haxe — байт-в-байт),
`php.gold` обновлён (DateTime → 6), остальные golden без изменений. Метрики:
php 100.00/99.6, js/ts 100.00/100.0. `brd_lex_spans.c` kind-map приведён к
контракту «последний спан побеждает» (как рендер/golden); обновлены ожидания
`~/, #, rem` в `test_brd_lex_a_doc.c`.

`assets/php_builtins.php` расширен: `namespace Demo`, `use App\Service\UserService`,
`new \App\Model\User()`, `new \DateTime()`. Fully-qualified префикс
`\App\Model\` имеет scope `support.other.namespace.php` и пока **PLAIN** —
открытый вопрос для отдельного решения.

## 2026-11-14: Registry и CMake — A 21, 23 фикстуры

Вендорены две MIT-грамматики: `mihai-vlc/reg-vscode` (commit `e38c4190`,
plist→JSON, `source.reg`) и `microsoft/vscode-cmake-tools` (commit `c757bfc8`,
`source.cmake`). Блобы: reg — 9 правил/208 инструкций, 0 backref/skip;
cmake — 221 правило/16 312 инструкций, 2 backref, 0 skip/approx.
В обе копии `scope_class` добавлены `entity.section` → 12 (TAG) и
`support.function.regname` → 13 (ATTR) для reg.

Синтетические семплы `reg_small.reg` и `cmake_small.cmake` лежат в
`src/corpus/` и `lex_probe1/r5_runtime/corpus`; oracle снят
`dump_oracle.js` (`EXT_SCOPE`: `reg`, `cmake`). Golden:
reg 100.00/100.0 (226 Б), cmake 100.00/100.0 (540 Б), FP/FN 0.
A-языков — 21, golden-фикстур — 23; B-языков — 25 (WinSCP без A-грамматики).

## 2026-11-19: Shell и Swift (A 23, 25 фикстур, 60/60)

Вендорены `extensions/shellscript` (`source.shell`) и `extensions/swift`
(`source.swift`) из pinned-коммита `90ca413d` (MIT). A-блобы: sh 18 065 comp /
97 182 raw, 62 состояния; swift 188 578 comp / 834 032 raw, 136 состояний,
286 backref. Skip только у самих грамматик: неопределённые include
`#arithmetic_dollar` (38), `#constraint` (1), `#member-references` (2) и
6 дублей PCRE-callout в Swift; `external_missing` нет. B-тир: sh красит
`$VAR`/`${...}`/`$1/$?`, swift — `@Attribute` и `"""` (`F_TRIPLE`).

Markdown встраивает `source.shell`/`source.swift`: md-блоб перегенерирован
(1 647 485 comp / 7 385 728 raw; было 1 433 808 / 6 452 072). Agree markdown
остался 100%, class 97.0→94.8 — ```` ```bash ```` теперь получает shell-классы,
тогда как oracle хранит для него `markup.fenced_code.block.markdown`.

Golden: sh (`highlighting-tests/shellscript.sh`, 250 строк) — **99.35/98.1**,
FP 0, FN 22 (heredoc-делимитеры/тело); swift (`src/corpus/swift.swift`,
70 строк) — **98.40/97.7**, FP 18 (разделители `\(...)`: oracle сбрасывает
`meta.embedded.*`), FN 0. Пороги 99.0/97.5 и 98.0/96.5. Oracle снят
`tools/gen_lex_a_oracle.js` на Node внутри VS Code (vscode-textmate 9.3.2,
vscode-oniguruma 1.7.0) — npm/Node в поставку не входят.

A-языков — 23, golden-фикстур — 25; B-языков — 27 (WinSCP без A-грамматики).
