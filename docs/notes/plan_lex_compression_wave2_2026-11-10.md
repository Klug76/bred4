# План: сжатие lex-таблиц и языки второй волны

Дата: 2026-11-10. Статус: **в работе**; этапы A (сжатие) и B (YAML/Unity,
ShaderLab, HLSL, Haxe, AS3) выполнены 2026-11-10, следующий — этап C
(C/C++, Python).
Основание — обсуждение 2026-11-10 и `handoff_cs_lookbehind_2026-11-10.md`,
`plan_scoped_injections_2026-11-10.md`.

Читать вместе с:
- `docs/ARCHITECTURE.md` §12 — A/B-ядро, таблицы, упаковка;
- `docs/notes/lex_a_golden.md`, `lex_perf.md` — golden и замеры;
- `docs/notes/prof_startup_vm.md` — старт/первый кадр;
- `tests/assets/lex_a/README.md` — фикстуры и oracle.

## 0. Решения и цели

**Принято:**
- exe — сам себе дистрибутив; таблицы доминируют в Release (~94%: exe
  9.18 МБ, табличные `.obj` 8.68 МБ, gzip 2.07 МБ). Сначала сжимаем
  таблицы, потом добавляем языки: каждый новый язык после сжатия стоит
  0.1–0.5 МБ exe, а не мегабайты.
- Хранение — **сжатые C-массивы** в отдельном сгенерированном объекте;
  `src/core` остаётся переносимым C17 без `windows.h`.
- RCDATA-ресурсы — **backlog**: размер exe они не уменьшают, только
  убирают компиляцию C и дают сменные паки; вернёмся, если понадобится.
- C/C++ — **один язык `cpp`** (`source.cpp`) на `.c/.h/.cc/.cpp/.cxx/
  .hpp/.hh/.hxx/.inl/.ipp/.tpp`; C — подмножество C++ для подсветки,
  `.h` перестаёт быть неоднозначным. Отдельный `c` — только если golden
  покажет заметные C-специфичные провалы.
- Haxe/AS3 — сразу, в первой языковой волне.
- Шейдеры Unity — сразу: **ShaderLab** (`source.shaderlab`) и **HLSL**
  (`source.hlsl`).
- Память и ленивое разжатие — ок; старт не трогаем, платим при первом
  подключении языка.
- Замеры Release — да, включены в этап A (baseline до правок и после).

**Источники грамматик:**
- C/C++, Python, ShaderLab, HLSL — `microsoft/vscode`, коммит
  `90ca413deb758b0b07058d6401c2608423635eb3`, MIT:
  `extensions/cpp/syntaxes/cpp.tmLanguage.json`,
  `extensions/python/syntaxes/MagicPython.tmLanguage.json`,
  `extensions/python/syntaxes/MagicRegExp.tmLanguage.json`,
  `extensions/shaderlab/syntaxes/shaderlab.tmLanguage.json`,
  `extensions/hlsl/syntaxes/hlsl.tmLanguage.json`.
- YAML — `redhat-developer/vscode-yaml`, `syntaxes/yaml.tmLanguage.json`,
  MIT.
- Haxe — `vshaxe/haxe-TmLanguage`, `haxe.tmLanguage` (plist), MIT;
  конвертировать в JSON.
- AS3 — `BowlerHatLLC/vscode-as3mxml`,
  `distribution/src/assembly/syntaxes/AS3.tmLanguage` (plist),
  Apache-2.0; конвертировать в JSON.
- Все сторонние — LICENSE + запись commit/sha в
  `tools/grammars/manifest.json` и `docs/third_party.md`.
- `microsoft/edit` — не основной источник (tree-sitter); брать
  VS Code/TextMate-бандлы.

## 1. Этап A — сжатие lex-таблиц

### 1.1 Формат блоба

На каждый язык — один сжатый blob + дескриптор:

- magic/version, raw size, смещения и counts всех массивов
  (`ins/progs/rules/states/capmaps/masks/str/lb/tries/xml_begin`);
- все массивы идут подряд с выравниванием 8 байт; сырой размер и
  смещения проверяются при загрузке;
- сжатие — zlib raw deflate (уровень 9); декомпрессор — `puff`/miniz
  (zlib/MIT-совместимая лицензия), без внешних зависимостей;
- генератор пишет `src/core/lex/types/brd_lex_vm_blob_<lang>.c`
  (байтовый массив + дескриптор) вместо гигантских статических
  массивов; старые `brd_lex_vm_tables_<lang>.c` заменяются.

### 1.2 Рантайм

- `brd_lex_vm_grammar(lang)` лениво разжимает blob при первом
  обращении, заполняет `BrdLexVmGrammar` указателями в
  выровненный heap-буфер и кэширует его;
- при ошибке (bad magic/размер/inflate) — `NULL`, откат в B-тир;
- core остаётся чистым: никакого `windows.h`; загрузчик — обычный C17
  (`malloc`/`free` или `flo_pool`), без Win32;
- модель потоков: core не создаёт потоков, attach идёт с UI-потока;
  инициализацию всё равно делаем идемпотентной и документируем
  (если появится фоновый поток — добавить провайдер-лок);
- шов на будущее: `BrdLexBlobProvider` (возвращает сжатые байты) —
  позже позволяет заменить C-массивы на RCDATA без правок VM.

### 1.3 Генератор и проверки

- `gen_lex_vm.py` дополнительно эмитит blob и дескриптор; `--check`
  **разжимает checked-in blob и сравнивает с сырыми таблицами**, а не
  сравнивает сжатые байты (детерминизм не зависит от версии zlib);
- `test_brd_lex_a_tables` и остальные тесты продолжают работать через
  `brd_lex_vm_grammar`; добавить тест «повторная загрузка идемпотентна»
  и «битый blob → NULL» (debug-only подмена);
- `brd_lex_vm_blob.c` (switch) и CMake-список обновляются на новые
  blob-файлы.

### 1.4 Замеры и критерии

- Release baseline **до** правок: размер exe, размер табличных
  объектов, gzip; после — exe, время первого attach языка, RSS,
  startup до shown;
- критерии: Release exe **≤ ~3.5 МБ** (сейчас ~9–10 МБ), первый attach
  ≤ 30 мс на MD/PHP, память — только использованные языки, gate
  зелёный, `--check` сходится;
- побочно: 44 МБ сгенерированного C → ~3 МБ blob-исходников, быстрее
  сборка и checkout.

**Итог (2026-11-10).** Release exe 2 742 784 Б (2.62 МиБ), attach md 12.0 мс /
php 10.8 мс, gate Debug 49/49 + perf, `--check` зелёный. Блоб-исходники
hex-текстом — ~14 МиБ (в 3.2 раза меньше прежних 44.5 МБ; оценка «~3 МБ» не
учитывала 6 символов hex на байт). Подробности — `lex_perf.md` §7.

### 1.5 Вне этапа

RCDATA-ресурсы, общие подграмматики (HTML/JS/CSS в MD/PHP/HTML),
упаковка инструкций в 8 байт — backlog.

## 2. Этап B — языковая волна 2a: Unity + Haxe/AS3

Порядок внутри этапа: YAML/Unity → ShaderLab → HLSL → Haxe → AS3.
Каждый язык — отдельный подэтап с probe, golden и тестами; общий gate
в конце этапа.

### 2.1 YAML / Unity

- `BRD_LANG_YAML`, root `source.yaml` (Red Hat), `.yaml/.yml`.
- Unity: `.asset/.meta/.prefab/.unity/.mat/.anim/.controller/
  .overrideController/.physicMaterial/.physicsMaterial2D/.guiskin/
  .fontsettings/.spriteatlas`; `.shadergraph/.shadersubgraph` — JSON;
  `.asmdef/.asmref` — JSON (быстрый фикс, можно внести в этом же
  подэтапе).
- sniff: `%YAML`, `%TAG`, `fileFormatVersion:`, `--- !u!`;
  бинарные `.asset/.meta` (NUL/не-текст) — plain text, не YAML.
- B-таблица: `#`-комментарии, кавычки; без особого режима.
- Oracle/corpus: обычный YAML + Unity asset/prefab/meta.

**Выполнено (2026-11-10).** Грамматика — Red Hat (probe: 23 состояния /
1114 инстр. против 175 / 4934 у VS Code bundle, у bundle 9 skip). Добавлены
`\p{Print}` и вложенные классы в `tmparse`, `begin_eol`-anchor `\G` в VM.
`yaml` golden **100.00/100.0**; `.asmdef/.asmref/.shadergraph/
.shadersubgraph` — JSON; бинарные `.asset/.meta` остаются Plain Text
(auto-attach по `BrdFile.is_binary`). Детали — `lex_a_golden.md`,
`memo.md`.

### 2.2 ShaderLab

- `BRD_LANG_SHADERLAB`, root `source.shaderlab`, `.shader`.
- Грамматика ShaderLab включает `source.hlsl`; HLSL-грамматика должна
  лежать в registry, чтобы include разрешился.
- B: C-like комментарии/строки + ключевые слова `Shader/Properties/
  SubShader/Pass/CGPROGRAM/HLSLPROGRAM/...`.
- Golden: `.shader` с Properties/SubShader/Pass/CGPROGRAM.

**Выполнено (2026-11-10).** 9 состояний / 5426 инстр., без skip; блоб
23.5 КБ comp; `shaderlab` golden **100.00/100.0**.

### 2.3 HLSL

- `BRD_LANG_HLSL`, root `source.hlsl`, `.hlsl/.hlsli/.cginc/.compute`
  (при необходимости `.raytrace`).
- B: C-like; ключевые слова `cbuffer/Texture2D/SamplerState/float4/
  SV_Position/...`.
- Golden: `.hlsl` с cbuffer/структурой/функцией.

**Выполнено (2026-11-10).** Расширения по конфигу VS Code: `.hlsl/.hlsli/
.fx/.fxh/.vsh/.psh/.cginc/.compute`; 4 состояния / 3477 инстр., без skip;
блоб 13.1 КБ comp; `hlsl` golden **100.00/100.0**.

### 2.4 Haxe

- `BRD_LANG_HAXE`, root `source.hx`, `.hx`, first-line `package `,
  `class `, `typedef `, `enum `, `import `, `using `.
- Грамматика vshaxe — plist; конвертировать в JSON, сохранить LICENSE
  и commit; проверить, что `#if/#else/#end`, `~/regex/`, metadata
  `@:meta` компилируются генератором.
- B: C-like + `#if`-preprocessor; golden.

**Выполнено (2026-11-10).** plist сконвертирован в JSON (plistlib),
upstream `vshaxe/haxe-TmLanguage` commit `c1d8b9ba` (MIT). Probe: 81
состояние / 2179 правил / 5905 инстр.; 2 skip — висячие upstream-include
`#punctuation-brackets/-separator` (в TextMate они тоже no-op). Блоб
25.2 КБ comp; B-тир получил флаг `BRD_LEX_F_PREPROC` (`#`-директивы);
`haxe` golden **100.00/100.0**.

### 2.5 ActionScript 3

- `BRD_LANG_AS3`, root `source.actionscript.3`, `.as`, first-line
  `package `, `class `, `interface `, `import `.
- Грамматика vscode-as3mxml — plist, Apache-2.0; конвертировать в JSON.
- B: C-like; E4X/XML и regex — A-тир; golden.

**Выполнено (2026-11-10).** plist сконвертирован в JSON, upstream
`BowlerHatLLC/vscode-as3mxml` commit `fd5f91a7` (Apache-2.0, LICENSE
вендорен). Probe: 23 состояния / 239 правил / 1569 инстр., без skip.
Блоб 8.1 КБ comp; `as3` golden **100.00/100.0**.

### 2.6 Общий чек-лист языка

1. Вендоринг: грамматика + LICENSE + commit/sha в manifest.
2. `gen_lex_vm --probe`: states/rules/ins, skip, external_missing,
   размер таблицы; решение A/B.
3. B: `tools/lexdefs.py` (`LANG_*`, keywords, comments/quotes),
   `BRD_LEX_MODE_*` при необходимости, `brd_lex_scan_b.c`.
4. Реестр: `tools/langdefs.py` (exts/files/first/brackets/auto),
   `gen_lang_table.py`, `brd_lang.h`, `brd_lex_vm_blob.c`.
5. A: `gen_lex_vm.py` `LANGS`, таблицы/блоб, `--check`.
6. Oracle: `r1_census/grammars`, `EXT_SCOPE`, corpus, re-shoot,
   `make_lex_a_golden.py`, `.gold`, порог, `k_gold_fixtures`,
   `lex_a_golden.coverage`.
7. Тесты: doc-тесты на ключевые конструкции; `test.bat fast`,
   `test_brd_lex_a*`, `gate.bat`; docs/third_party.

### 2.7 Критерии этапа B

- у каждого A-языка есть golden-фикстура и порог; coverage зелёный;
- agree не хуже реалистичного порога после probe (для C-like — стремимся
  к 99–100%; для YAML/Haxe/AS3 — по факту oracle);
- `.asmdef/.asmref/.shadergraph` открываются как JSON;
- gate Debug зелёный; Release-замер — по разрешению.

## 3. Этап C — языковая волна 2b: C/C++ + Python

### 3.1 C/C++ (`cpp`)

- Один `BRD_LANG_CPP`, root `source.cpp`, расширения `.c/.h/.cc/.cpp/
  .cxx/.hpp/.hh/.hxx/.inl/.ipp/.tpp`; `.h` — сюда же.
- VS Code cpp grammar (MIT, 677 КБ JSON) — probe обязателен: ожидаются
  `\G`, lookbehind, backrefs, `$base`, рекурсивные include; зафиксировать
  skip и решить, какие фиксы генератора нужны.
- B: C-like (`//`, `/* */`, строки/символы, числа, preprocessor `#`).
- Если C-специфика заметно страдает — отдельный `c` (source.c) позже,
  не в этом этапе.

Выполнено 2026-11-11 (handoff `handoff_cpp_2026-11-10.md`): реализован
`cpp` с union-списком расширений C+C++; блоб 581 КБ comp (22.1%);
golden `cpp` 99.44/98.4, `c_sample` 76.22/96.2 — дельта C-vs-C++
воспроизведена TextMate-эталоном, поэтому отдельный `c` не нужен.
Бюджет exe и Release-замер — по разрешению; gate см. memo.

### 3.2 Python

- `BRD_LANG_PY`, root `source.python`, `.py/.pyw/.pyi`, first-line
  `#!/usr/bin/env python`, `#!/usr/bin/python`.
- MagicPython + MagicRegExp (MIT) — оба файла в registry; probe.
- B: новый/расширенный режим для `#`-комментариев и triple-quoted
  строк; golden.

### 3.3 Критерии

- probe-отчёт по обоим до реализации; если грамматика требует
  несоразмерных фиксов VM — зафиксировать и разбить на подэтапы;
- golden пороги реалистичные, без регресса остальных языков;
- таблицы/блоб в пределах бюджета после сжатия; gate зелёный.

## 4. Backlog

- **RCDATA-ресурсы** для таблиц: provider seam, platform/win32,
  ресурсы в test exe, CMake RC; выигрыш — сборка/репозиторий/паки,
  не размер exe.
- Pascal, Delphi, VBS: сначала B-only; A-тир — если найдётся
  MIT/Apache-грамматика (GPL/LGPL не подходят).
- Общие подграмматики HTML/JS/CSS (сейчас дублируются в MD/PHP/HTML).
- Упаковка инструкций (12→8 байт) и дедупликация таблиц.
- Квадратика 32-КБ строк; `BrdLexA` (этап 4 рефакторинга).
- Внешние injection-грамматики (`injectionSelector`, JSDoc).
- ShaderLab/HLSL-варианты (Shader Graph уже JSON; `.hlsl` include).
- CUDA/Objective-C расширения для `cpp` — по необходимости.

## 5. Проверки

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
build\test_brd_lex_a.exe
build\test_brd_lex_a_doc.exe
build\test_brd_lex_a_tables.exe
build\test_brd_lex.exe
build\test_brd_bracket.exe
python -I tools/gen_lex_vm.py --all --check
python -I tools/make_lex_a_golden.py --check
python -I tools/gen_lang_table.py --check
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Release-замер/гейт — только по явному разрешению пользователя.

## 6. Риски

- **C++/Python**: грамматики большие и используют неподдержанные
  конструкции; probe до реализации, иначе можно утонуть.
- **Plist-конвертация** Haxe/AS3: проверить эквивалентность JSON и
  сохранить оригинал/license.
- **Сжатие**: ABI/загрузчик, выравнивание, валидация, детерминизм
  `--check`, возможный рост первого attach; fallback B.
- **Рост таблиц**: compression обязателен до языков; иначе exe
  15–20 МБ.
- **Лицензии**: Haxe MIT, AS3 Apache-2.0, YAML MIT, VS Code MIT;
  Pascal/Delphi/VBS — проверять отдельно.
- **Unity**: бинарные `.asset/.meta`, `.asmdef` JSON, `.shadergraph`
  JSON; sniff не должен ложно срабатывать.
- **Golden**: пороги для C++/Python после probe, не обещать 100%.

## 7. Definition of done

- Этап A: Release exe ≤ ~3.5 МБ, lazy attach ≤ 30 мс, gate/`--check`
  зелёные, документированный формат блоба.
- Этап B: YAML/Unity, ShaderLab, HLSL, Haxe, AS3 — A-тир (или
  обоснованный B-only), golden/coverage/тесты, gate.
- Этап C: `cpp` и Python — A-тир по результатам probe, golden,
  gate; таблицы в бюджете.
- `memo.md`, `lex_a_golden.md`, `third_party.md` обновлены; план
  помечен выполненным по этапам.
