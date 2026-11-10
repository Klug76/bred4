# Handoff: этап C1 — C/C++ (язык `cpp`)

Дата: 2026-11-10. Статус: **выполнен 2026-11-11** (включая Release-замер). Основание —
`plan_lex_compression_wave2_2026-11-10.md` §3.1; этапы A и B этой волны
закрыты (18 A/B-языков, gate зелёный). Следующий после этого плана —
этап C2 (Python), отдельным циклом.

Читать вместе с: `ARCHITECTURE.md` §12, `lex_a_golden.md`,
`handoff_cs_lookbehind_2026-11-10.md`, `memo.md` (Дежурное).

## 0. Что уже готово (использовать, не переделывать)

- Сжатые A-блобы и ленивое разжатие (`brd_lex_vm_blob.c`); бюджет
  Release exe после этапа A — 2.74 МБ.
- `BRD_LEX_F_PREPROC` в B-таблицах (введён на Haxe) — C/C++ использует
  тот же флаг для `#`-директив.
- Генератор: вложенные классы, `\p{Print}`, `begin_eol`-anchor `\G`,
  lookbehind (в т.ч. line-bounded), backrefs begin→end, scoped injections.
- Контрольный квартет: `gen_lex_vm --all --check`, `gen_lang_table
  --check`, `gen_lex_tables --check`, `make_lex_a_golden --check`.

## 1. Решения

- Один язык **`BRD_LANG_CPP`**, root `source.cpp`; `.h` относится к C++
  (решение волны-2). Отдельный `c` — только если golden покажет заметные
  C-специфичные провалы.
- Расширения (объединение C и C++ из `extensions/cpp/package.json`):
  `c, i, cpp, cppm, cc, ccm, cxx, cxxm, c++, c++m, hpp, hh, hxx, h++,
  h, ii, ino, inl, ipp, ixx, mpp, mxx, tpp, txx`.
  Известное ограничение: `*.hpp.in` / `*.h.in` определяются по последней
  точке как `in` и в `cpp` не попадут (не маппим `in` — слишком широко).
- Грамматики: microsoft/vscode, pinned commit `90ca413d` (как остальные
  VS Code языки): `cpp.tmLanguage.json` (677 КБ),
  `c.tmLanguage.json` (100 КБ, нужен oracle-раннеру для `c.c`),
  `cpp.embedded.macro.tmLanguage.json` (385 КБ, встраивается в cpp через
  `source.cpp.embedded.macro`). `platform` и `cuda-cpp` **не вендорим**:
  cpp-грамматика их не включает; CUDA — backlog.
- A-тир + B-тир; B-таблица обязательна (`brd_lex_attach_ex`).
- C — подмножество C++ для подсветки: `.c` идёт через `source.cpp`;
  отдельная golden-фикстура `c_sample` (oracle снят с `source.c`) измеряет
  дельту C-vs-C++ и документируется, но не требует отдельного языка.

## 2. Probe (снято 2026-11-10, генератор текущего состояния)

`source.cpp` (включает `source.cpp.embedded.macro`; `source.c` — только для
oracle-раннера):

| Метрика | Значение |
|---|---:|
| states / rules / progs | 1412 / 18871 / 3636 |
| ins / masks / lb / tries | 157 134 / 176 / 11 / 1 |
| backrefs / external / whole_caps | 10 / 4 / 19 |
| skip | `caps-over-63`: 2, `caps-over-77`: 2 (4 правила) |
| external_missing | `source.regexp.python`, `source.glsl`, `source.asm`, `source.x86`, `source.x86_64`, `source.arm` — по 2 include |
| approx | `subroutine_calls`: 8712, `subroutine_cap`: 2178 |

`source.c` отдельно: 141 / 3603 / 497 progs / 10 919 ins; внешние include —
asm/x86/x86_64/arm (нишевые inline-сниппеты).

Конструкции в `cpp.tmLanguage.json` (текстовые вхождения): lookbehind 1172,
lookahead 2121, `\G` 43, `\g<...>` 90 (при сборке разворачиваются в 8712
вызовов), possessive-кванторы 4367 (трактуются как greedy — приближение),
atomic-группы 2, `(?x)` 4; условных `(?(` , `\K`, `\R`, `\X`, `\p{...}`
нет. Пропусков `lb-width-N` нет — lookbehind укладывается в текущую модель.

Блоб: raw **2 624 056 Б** → comp **581 048 Б (22.1 %)**; сборка 8.55 с,
pack 0.13 с, zlib −9 0.85 с. Ожидание по продукту: Release exe
2.74 → **~3.3 МБ**; первый attach ~12–18 мс (разжатие 2.6 МБ + разбор
157k инструкций); `--all` и `--check` удлиняются примерно на 10 с.

## 3. Ключевой риск: приближение subroutine-вызовов

`tmexpand.expand_subroutines` разворачивает `\g<name>` до `SUB_DEPTH = 4`
(gen_lex_vm.py:48); на пределе вызов заменяется на `.*` (Rep(Any,0,None)) —
это **over-match**: возможны лишние подсветки (FP) и «съедание» текста.
2 178 таких замен — главный источник риска golden. 4 367 possessive-кванторов
и 2 atomic-группы компилируются как обычные — второй по значимости источник
расхождений.

**Ворота G1 (после oracle+golden, до финализации порогов):**
1. Собрать golden на текущем генераторе (`SUB_DEPTH = 4`).
2. Если `agree ≥ 98 %` и `class ≥ 93 %` для `cpp` и `c_sample` — принять
   A-тир как есть, зафиксировать отклонения в `lex_a_golden.md`.
3. Иначе — эксперимент: `SUB_DEPTH = 6` и `8`; для каждого замерить
   golden и размер блоба/время. Взять минимальную глубину, дающую
   приемлемый golden; рост блоба > ~1.2 МБ или exe > ~4 МБ — стоп.
4. Если и глубина 8 не спасает — варианты: (а) `cpp` B-only на этом
   этапе с записью в backlog «настоящие subroutine-вызовы в VM»;
   (б) разбить этап: сначала B-only, затем A отдельным спайком.
   Решение фиксируется в `memo.md` до правок тестов.

**Ворота G2 (caps-over-63, 4 правила):** поднимать `MAX_CAPS` в этом
этапе не планируем (цена: `BRD_LEX_VM_MAX_SLOTS` 128→162, рост caps в
стеке/хэше). Трогать только если golden-диагностика покажет пробелы
именно из этих правил.

## 4. План работ

### Шаг 1 — Вендоринг
- `tools/grammars/cpp/{cpp,c,cpp.embedded.macro}.tmLanguage.json` +
  `language-configuration.json`; запись `cpp` в `tools/grammars/manifest.json`
  (секция `extensions`, тот же repo/commit, sha256/bytes по файлам).
- Строка «C/C++» в `docs/third_party.md` (VS Code MIT).

### Шаг 2 — Реестр
- `src/core/lex/brd_lang.h`: `BRD_LANG_CPP` перед `BRD_LANG_COUNT`.
- `tools/langdefs.py`: запись в конец `LANGS`; ext-список из §1;
  `first: []` (sniff не нужен: `.h` и так C++; `#include` слишком общий);
  brackets `{}/[]/()`, auto-pairs из `language-configuration.json`
  (включая `/* */` и `/** */` с `notIn`); `DISPLAY["cpp"] = "C/C++"`.
- `python -I tools/gen_lang_table.py` + `--check`.

### Шаг 3 — B-тир
- `tools/lexdefs.py`: `CPP_KEYWORDS` (ключевые слова/типы/константы);
  запись `{"name":"CPP","kind":LANG_PLAIN,"flags":F_PREPROC,
  "line_comments":["//"], "block":("/*","*/"), "quotes":"\"'"}`.
- `tools/gen_lex_tables.py`: `LANG_NAMES["CPP"]="BRD_LANG_CPP"`;
  `python -I tools/gen_lex_tables.py` (файл + хедер + реестр).
- CMake: `types/brd_lex_tables_cpp.c` в `BRED4_CORE_SOURCES`.
- B-ограничения зафиксировать: raw strings/шаблоны — приближение;
  `#`-директивы — `BRD_LEX_F_PREPROC`.

### Шаг 4 — A-тир
- `tools/gen_lex_vm.py`: `LANGS += ("cpp","cpp","cpp.tmLanguage.json",
  "source.cpp")`; `PROBE_LANGS["cpp"]`.
- `python -I tools/gen_lex_vm.py --all` (MD от cpp не зависит, но `--all`
  обязателен для консистентности) → `types/brd_lex_vm_blob_cpp.c`.
- `src/core/lex/brd_lex_vm_blob.c`: extern + `case BRD_LANG_CPP`;
  CMake: блоб.

### Шаг 5 — Oracle и golden
- Скопировать `cpp`, `c`, `cpp.embedded.macro` в
  `lex_probe1/r1_census/grammars/cpp/`; снять sha256 всех
  `r3_oracle/oracle/*`; `node .../dump_oracle.js`; проверить, что
  изменились только новые дампы (`c.c.oracle.json`,
  `cpp.cpp.oracle.json` — оба файла уже в корпусе highlighting-tests,
  `EXT_SCOPE` уже знает `c/h → source.c`, `cpp → source.cpp`).
- Вендорить дампы в `tests/assets/lex_a/oracle/`.
- `tools/make_lex_a_golden.py`: `FIXTURES += ("cpp","cpp.cpp")`,
  `("c_sample","c.c")`; сгенерировать `.gold`, `--check`.
- `tests/test_brd_lex_a.c`: `k_gold_fixtures` — обе фикстуры на
  `BRD_LANG_CPP` (как HTML с двумя); `UTEST(lex_a_golden, cpp)` и
  `UTEST(lex_a_golden, c_sample)` с порогами по факту (сначала 0.0/0.0,
  затем замер → пороги; ворота G1).
- Перепроверить, что остальные goldens не изменились.

### Шаг 6 — Тесты
- `tests/test_brd_lex.c`: path-кейсы всех расширений (`x.c`, `x.h`,
  `x.cpp`, `x.hpp`, `x.ixx`, …), display `C/C++`, smoke-образец,
  brackets/auto-pairs; B-preproc: 33-КБ строка `#include ...` → tier B и
  `K_PREPROC` (по образцу `haxe_preproc_b_tier`).
- `tests/test_brd_lex_a_tables.c`: `UTEST(lex_a_tables, cpp)` через
  `check_grammar()`.
- `tests/test_brd_lex_a_doc.c`: `incremental_cpp`; ключевые конструкции:
  `#include`/`#define`, шаблон (`template <typename T>`), raw string
  (`R"(...)"`), класс с модификаторами доступа; `c_sample`-инкремент не
  обязателен (достаточно golden).

### Шаг 7 — Документация и гейт
- `ARCHITECTURE.md` §12.1 (18→19 A/B-языков, `C/C++`), UI-счётчик;
  `tests/assets/lex_a/README.md` (19 языков, 24 oracle-дампа, фикстуры);
  `lex_a_golden.md` (запись с метриками и отклонениями);
  `memo.md` (Дежурное: A/B 18→19, CPP, `source.cpp`; LOG-запись);
  `plan_lex_compression_wave2_2026-11-10.md` §3.1 — выполнено/ворота.
- Проверки:
```
python -I tools/gen_lex_vm.py --all --check
python -I tools/gen_lang_table.py --check
python -I tools/gen_lex_tables.py --check
python -I tools/make_lex_a_golden.py --check
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
build\test_brd_lex.exe; build\test_brd_lex_a.exe
build\test_brd_lex_a_doc.exe; build\test_brd_lex_a_tables.exe
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```
- Release-замер — только по явному указанию пользователя; для C1 он
  важен (бюджет exe/attach), поэтому запросить отдельно: exe ≤ ~3.5–4.0 МБ,
  первый attach `cpp` ≤ 30 мс, память — только при использовании языка.

## 5. Definition of done

- `cpp` A-тир: `external_missing` только нишевые asm/glsl/regex-сниппеты
  (документировано), golden `cpp` и `c_sample` с порогами, coverage
  зелёный, structural/doc/B-preproc тесты.
- Блоб в бюджете (ожидание ~0.58 МБ, exe ~3.3 МБ); `--all` укладывается в
  разумное время (сейчас ~+10 с).
- `--check` квартет и gate Debug зелёные; документация обновлена.
- Отклонения приближений (`subroutine_cap`, possessive) записаны в
  `lex_a_golden.md` с числами.

## 6. Риски

- **Качество A-тира** из-за 2178 `.*`-подстановок и possessive —
  главный риск; закрывается воротами G1 (измерение до фиксации порогов).
- **Размер/сборка**: +0.58 МБ блоб, `--all`/`--check` медленнее на ~10 с,
  память процесса +2.6 МБ при первом `cpp`-документе.
- **Внешние include** (asm/x86/x86_64/arm/glsl/regexp.python) не
  вендорены — соответствующие вставки без подсветки; при необходимости
  отдельный backlog-пункт.
- **`.h` → C++**: C-файлы подсвечиваются C++-грамматикой (решение
  волны-2); `c_sample` измеряет дельту, отдельный `c` — только по факту
  заметных провалов.
- **MAX_CAPS (63)**: 4 правила пропущены; не трогаем без доказанной
  необходимости (G2).

## 7. Чек-лист

- [x] Вендоринг `cpp/c/cpp.embedded.macro` + manifest + third_party
- [x] `BRD_LANG_CPP`, langdefs (exts, brackets/auto, DISPLAY), реестр
- [x] B-тир: `CPP_KEYWORDS`, `F_PREPROC`, генерация, CMake
- [x] A-тир: `LANGS`/`PROBE_LANGS`, `--all`, blob extern/switch, CMake
- [x] Probe-числа и решение G1 зафиксированы в memo
- [x] Oracle re-shoot с контролем sha256, дампы вендорены
- [x] `cpp`/`c_sample` golden + пороги + k_gold_fixtures
- [x] Тесты detect/structural/doc/B-preproc
- [x] Документация, `--check` квартет, gate
- [x] Release-замер по разрешению (exe/attach/RSS): 4 048 896 Б, attach 10.3 мс, lex +5.7 МБ
