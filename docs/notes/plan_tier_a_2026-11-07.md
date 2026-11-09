# Ярус A (TextMate/Pike-VM): план реализации

Дата: 2026-11-07. Статус: **A0–A5 сделаны 2026-11-07; A6 — следующий**. Основание —
`docs/notes/plan_t7_t10.md` §5–§7, `docs/ARCHITECTURE.md` §12,
`docs/PLAN.md` M7.6, `docs/notes/handoff_t7_t10.md`. Прототип движка —
`lex_probe1/r6_runtime` (`rt.c` 2149 строк, `gen_programs.py` 2224 строки,
`programs.h` ~33 тыс. строк); он даёт готовую семантику VM, но не production-код.

## 0. Резюме и границы

Сейчас в bred4 работает **ярус B**: упрощённый табличный лексер, цвета по спанам,
`BrdLine.pad` не пишется, состояние — байт/строку, при прыжке >2048 строк —
нейтральный fallback. T7 (скобки) и style-plumbing сделаны, `gate.bat` 44/44 + perf
3/3.

Ярус A добавляет **достоверную** подсветку: TextMate-грамматики, Pike-VM,
контекст-стек в `BrdLine.pad`, watermark, captures, вложенные грамматики и фоновый
скан. B остаётся: он рисует строки, для которых A ещё не дошёл (approx), и строки
сверх капа. Переход B→A меняет только цвета — геометрия, `pad`-инварианты и
структурные правки не затрагиваются.

**Входит в этап:** генератор таблиц A, VM, контексты/watermark, captures, вложенные
грамматики, планировщик фонового скана, интеграция A/B в `brd_lex_line`, реестр
типов/UI/тема/персистенция (H4), T7.1, тесты, гейт, документация.

**Не входит:** LSP/семантическая подсветка, внешние regex-движки, tree-sitter,
полный backtracking без ограничений, DFA как основной движок (решение r4), C/C++
(после v1).

**Главный принцип:** сначала вертикальный срез «JSON от грамматики до экрана»,
потом расширение языков и точности. Каждый этап заканчивается зелёным
`build.bat Debug` + `test.bat fast`; полный `gate.bat` — на A3, A6, A9 и в конце.

## 1. Исходное состояние

**Есть**
- `src/core/lex/brd_lang.*` — расширение → `BrdLang` (13 языков), `brd_lex_*` B,
  per-language таблицы `tools/gen_lex_tables.py` + `src/core/lex/types/brd_lex_tables_*.c`.
- `BrdDoc.lex`, `BrdDoc.lex_gen`; `brd_lex_attach/detach/line`; спаны эфемерны.
- Рендер: `BrdGlyphCluster.style`, палитра 14 классов, split по кисти, `RowCache`
  ключ += `lex_gen`; `apply_lex_styles`.
- T7: `brd_bracket`, `BrdView.brk_*`, `BRD_FILL_BRACKET`, настройка
  `highlight_brackets`.
- Oracle-инфраструктура `lex_probe1` (r3 golden, r5/r6 движок и корпус).

**Нет (и это блокирует A)**
- `brd_doc_touch_content(doc,min_row)` — единой точки инвалидации; сейчас
  `content_version++` рассеян по `brd_doc.c`/`brd_doc_undo.c`/`brd_doc_series.c`
  (~15 мест). Без неё watermark нельзя опускать корректно.
- `lex_valid_to` (watermark), `lex_scan_*` (фоновый скан), `BrdLine.pad` как
  состояние стека (сейчас pad всегда 0/не используется).
- Генератор A и таблицы; VM; контекст-стек; captures; вложенные грамматики.
- Реестр типов/sniff, ручной выбор языка, тема, `[highlight]`, `lang` в
  MRU/recovery, `language-configuration.json`.
- Кап документа 16 МБ (сейчас не проверяется).

## 2. Решения, которые надо зафиксировать до кода

1. **Размещение.** `brd_lex` остаётся фасадом (`attach/detach/line/scan_step`);
   VM и A-таблицы — отдельный внутренний модуль `src/core/lex/brd_lex_vm.c/h`.
   B-сканер не переписывается.
2. **`pad`** — `u16` interned id контекст-стека; `0xFFFF` = unknown; 0 — стартовое
   состояние. Таблица стеков в `BrdLex`: кадр = (правило/состояние, базовый класс,
   захваты begin). Cap 65534; переполнение → сброс в plain + лог (не abort).
   На r6 уникальных стеков ≤ 5574 — запас есть.
3. **Классы.** Для A1–A6 используем существующие `BRD_LEX_K_*` (14 + plain);
   расширение до 32 классов — в H4/теме, если понадобится. Это сохраняет палитру,
   `RowCache` и тесты B.
4. **Backrefs.** Оставляем деградацию (без backtracking-VM) до отдельного решения:
   Markdown 23% и C# tuple 6% — осознанная потеря. `OP_BACKREF`/`match_bt` из r6
   в v1 не портируем; PHP heredoc — через захваты begin (это не backref в паттерне).
5. **Таблицы** — сгенерированные `.c`-массивы, checked in, per-language; PE RCDATA
   из r6-спайка в v1 не используем (лишняя платформенная зависимость). Если размер
   станет проблемой — отдельные per-language объектные библиотеки в CMake.
6. **Скан детерминирован в байтах, не в миллисекундах.** Core-API:
   `brd_lex_scan_step(doc, byte_budget)` → прогресс/признак завершения. Платформа
   считает бюджет из QPC (~8–10 мс/тик), тесты передают фиксированные байты —
   герметичность сохраняется.
7. **Гейты.** 50 МБ/с и approx ≤1 мс — гейты **яруса B** (уже пройдены). Для A:
   кадр ≤2 мс Debug, инкремент ≡ полный релекс, покрытие oracle, фон 10 МБ ≤2 с
   (Release). Скорость A — диагностическая метрика, а не отдельный MB/s-гейт;
   цифры фиксируются в `docs/notes/lex_perf.md` и не блокируют приёмку.
8. **Кап.** Строка >32 КБ — только B (approx-срез); документ >16 МБ — подсветка
   off с тостом. Точка проверки — `brd_lex_attach` и открытие/вставка; см. §8.

## 3. Этапы

Оценки — ориентир для планирования, не обязательство. Порядок выбран так, чтобы
каждый этап давал проверяемый срез и не ломал B/T7.

| # | Этап | Оценка | Выход |
|---|---|---:|---|
| A0 | Предусловия: `brd_doc_touch_content`, watermarks-поля, кап | 0.5–1 д | инвалидация в одной точке |
| A1 | Вендоринг грамматик + генератор A (JSON/INI/BAT/CSV) | 2–3 д | таблицы компилируются |
| A2 | VM: opcodes, fast/caps, lookahead/lookbehind, `\G` | 3–5 д | JSON/INI golden |
| A3 | Контексты: begin/end/while, pad, watermark, инкремент | 3–5 д | инкремент ≡ полный |
| A4 | Captures, contentName/name, begin-captures (PHP heredoc) | 2–4 д | классы суб-спанов |
| A5 | Вложенные грамматики: HTML↔JS/CSS, MD fences, PHP↔HTML | 3–4 д | вложенный golden |
| A6 | Планировщик: sync-кусок, gap-first фон, A/B, `lex_gen` | 3–4 д | 10 МБ без фризов |
| A7 | H4: реестр типов/sniff, язык в MRU/recovery, UI, тема | 4–6 д | переключение языка |
| A8 | Perf: trie/AC, статические lookbehind, специализации | 2–4 д | цифры в lex_perf.md |
| A9 | T7.1, приёмка, доки, полный гейт | 1–2 д | `gate.bat` зелёный |

### A0. Предусловия (0.5–1 д)

- Ввести `void brd_doc_touch_content(BrdDoc *doc, int min_row)` в
  `brd_doc.{h,c}`: бамп `content_version`, опускание `lex_valid_to` до `min_row`
  (если A подключён), сброс doc-level scan-полей; без зависимостей от платформы.
- Заменить **все** `doc->content_version++` в `brd_doc.c`, `brd_doc_undo.c`,
  `brd_doc_series.c` на вызов; для REPLACE_SERIES — min row по квадам в момент
  синхронной нотификации (не по `delta_rows`).
- Проверить undo/redo: каждая запись истории, меняющая текст, проходит через ту же
  точку; `pad` сдвигается вместе с `BrdLine[]` (split/merge) — специального кода нет.
- Добавить в `BrdLex` (или `BrdDoc`) поля `lex_valid_to`, `lex_scan_active`,
  `lex_scan_row`, `lex_scan_version`; `lex_scan_version` сверяется с
  `content_version` при старте шага.
- Тесты: `test_brd_doc` — версия/watermark после insert/delete/replace-series/undo;
  property: min_row из серии не выше фактической первой изменённой строки.
- Выход: во всём core нет прямых `content_version++`, кроме `brd_doc_touch_content`;
  `test.bat core` зелёный.

### A1. Вендоринг грамматик и генератор A (2–3 д)

- Скопировать из `lex_probe1/r1_census/grammars` в `tools/grammars/<lang>/`:
  `json`, `javascript`, `typescript-basics`, `css`, `markdown-basics`, `csharp`,
  `powershell`, `html`, `xml`, `ini`, `bat`, `csv`, `php` (+ вложенные грамматики,
  на которые ссылаются `include`). Лицензии — в `docs/third_party.md`.
- `tools/gen_lex_vm.py` (Python 3, только stdlib, запуск `python -I`):
  парсинг tmLanguage JSON/plist → repository/include/begin/end/while/contentName/
  name → regex-подмножество (литералы, классы, группы, квантификаторы, `^$`, `\b`,
  lookahead, bounded lookbehind ≤16 Б, `\G`, `(?x)` снятие, POSIX/`\p` разворот) →
  bytecode; trie/AC для крупных литеральных альтернатив; детерминированный вывод.
- Вывод: `src/core/lex/types/brd_lex_vm_tables_<lang>.c` + `brd_lex_vm_tables.h` + registry;
  баннер `GENERATED ... DO NOT EDIT`; CMake-цель. Генерируется checked in.
- Начать с JSON/INI/BAT/CSV (H2-языки), остальные — заглушки registry.
- Тест генератора: фиксированный вход → фиксированный выход (hash/размер),
  отсутствие «сырого» regex в рантайме; размеры таблиц по языкам в отчёт.
- Выход: `build.bat Debug` зелёный, таблицы линкуются, B не затронут.

### A2. VM (3–5 д)

- Порт семантики r6 `rt.c`, только нужное для v1: `CHAR`, `SPLIT`, `JMP`,
  `ASSERT` (BOL/EOL/word/nonword/text-start/text-end/`\G`), `LOOK` (lookahead
  без потребления), `LOOK_SIMPLE` (≤3 Б), `LOOK_SET` (альтернативы фиксированной
  ширины, tail-byte prefilter, кэш `(set,pos)`), `SAVE`, `MATCH`.
- Pike-VM: приоритетные потоки, visited-битмап на позицию, patch-list; fast path
  без captures (`p->has_caps == 0`), caps-путь с пулом; per-rule fmask/first-byte,
  stopmask run-skip; `\G` = scan-start, а не позиция попытки; нулевые матчи с
  защитой от зацикливания.
- `brd_lex_vm.c` API (внутренний): `brd_lex_vm_new/free`, `brd_lex_vm_scan_row`,
  `brd_lex_vm_stacks_*`. Публичный `brd_lex_*` — фасад.
- Golden-тесты без Node: копия маленьких oracle-дампов из `lex_probe1/r3_oracle`
  в `tests/assets/lex_a/` (текст строк + ожидаемые kind по байтам), плюс
  синтетические программы (литерал/класс/альтернатива/lookahead/lookbehind/`\G`).
- Выход: JSON-фикстуры совпадают с oracle ≥99% по coverage (при отсутствии
  контекстов — на строках без блок-комментариев), INI/BAT/CSV — по золоту;
  `test_brd_lex_a` зелёный.

### A3. Контексты, pad, watermark (3–5 д)

- Контекст-стек: `begin` открывает кадр, `end` закрывает (поиск с текущей позиции,
  `\G` = scan-start), `while` проверяется в начале каждой строки и попает кадры;
  `contentName`/`name` дают базовый класс строки; вложенность `begin` внутри
  контекста. Интернирование стеков в `u16`; идентичность — (правило, базовый класс,
  begin-захваты).
- `brd_lex_line`: если `row < lex_valid_to` — читаем `pad[row]`, сканируем строку от
  этого состояния, возвращаем tier A; если состояния нет — ограниченный достоверный
  релекс вперёд (бюджет ~1024 строки) либо B-fallback. Строка всегда целиком
  (в A нет slice-API).
- `brd_lex_scan_step(doc, byte_budget)`: от `lex_valid_to` вниз, запись `pad`,
  остановка на сходимости (новое начальное состояние строки совпало со старым
  `pad`); продвижение watermark; `lex_gen++` при появлении достоверных строк.
- Смена языка: `brd_lex_set_language` → сброс watermark к 1, `pad` невалиден,
  `lex_gen++`, перестройка RowCache.
- Тесты: инкремент ≡ полный релекс (random edits, включая многострочные
  комментарии), сходимость watermark, `pad` только ≤ `lex_valid_to`, B не пишет
  `pad`, undo/redo, split/merge.
- Выход: JSON/INI/BAT/CSV — инкремент зелёный; после обычного ввода релекс
  останавливается на первой строке (проверить счётчиком строк).

### A4. Captures и фон контекста (2–4 д)

- Captures — суб-спаны внутри матча: `CapMap` (слот → kind), пул захватов с
  parent-цепочкой, лимиты (r6: `MAX_CAPS 63`, пул 2²¹ узлов); инициализация только
  при `has_caps`/begin-захватах (отложенная, как в r6 round 3).
- Фон: `contentName`/`name` begin-правила наследуется пробелами/несовпавшими
  байтами; не из captures (иначе JSON перекрашивает пробелы — грабли r3).
- Begin-захваты доступны end-программе: PHP heredoc (`<<<`, закрывающая метка),
  hard/rewrite-контексты; `end_map`/`while_map` для суб-спанов.
- Тесты: JSON ключ TYPE / строка STRING (улучшение class agreement), MD inline
  code, PHP heredoc, `contentName` фон (нет FP на пробелах).
- Выход: class agreement на JSON ≥85%, MD/PHP-heredoc кейсы зелёные.

### A5. Вложенные грамматики (3–4 д)

- Генератор разрешает `include` между файлами и `injections`-подобные вставки;
  кадр стека несёт grammar id; таблицы состояний/правил — общие, `pad`-пространство
  единое.
- Волна: HTML↔JS/CSS (`<script>`, `<style>`), Markdown fences (JSON/JS/TS + BASH/PY/
  ODIN опционально), PHP↔HTML (`<?php ?>`, `<?= ?>`), XML CDATA/entities.
- Ограничения: неизвестный fence — обычный текст; PHP вне `<?php` — HTML-грамматика,
  а не B-эвристика.
- Тесты: html-страница с script/style, md с несколькими fences, php-страница из
  корпуса; сравнение с oracle.
- Выход: HTML/JS/Markdown/PHP — вложенный golden зелёный; покрытие HTML ≥85%,
  PHP ≥80% (цель уточняется по факту).

### A6. Планировщик и A/B (3–4 д)

- Core: `lex_scan_*` (A0) + `brd_lex_scan_step`; sync-кусок при открытии —
  бюджет ~50 мс (в байтах по замеру), до низа вьюпорта + 2 высоты.
- Фон: doc-level, gap-first (пока в чьём-то вьюпорте есть approx-строки — цель в низ
  вьюпорта, повышенный бюджет ~8–10 мс/тик), иначе последовательный проход от
  watermark. Платформа: шаг в существующем `TIMER_SCAN`/отдельном таймере,
  идемпотентно для двух панелей.
- `lex_gen` — при смене языка и при продвижении watermark, которое сделало
  approx-строки достоверными; репейнт только панелей, у которых в вьюпорте есть
  approx-строки (гаситель шторма).
- `brd_lex_line` выбирает A/B по валидности `pad` и капу; B не пишет `pad`;
  переход только цвета.
- Кап: строка >32 КБ — B; документ >16 МБ — подсветка off (тост, настройка
  сохраняется).
- Тесты: фиксированный byte-budget детерминирован; открытие 10 МБ ≤2 с Release;
  прыжок в середину без фриза; прокрутка во время скана; approx не пишет pad;
  `lex_gen` не штормит (счётчик инвалидаций).
- Выход: 10 МБ файл открывается и скроллится без фризов; A/B-переход не меняет
  геометрию; гейт A6.

### A7. H4: реестр, язык, тема, UI, персистенция (4–6 д)

- `tools/package.json`-подобный реестр (глобы, filenames, `firstLineMatch`,
  `language-configuration` — brackets, comments, autoClosingPairs) → генерируемая
  таблица; `brd_lang_from_path` расширяется, sniff — только при отсутствии пути.
- Приоритет языка: per-file (recovery `lang`, MRU `lang=`) > per-type
  (`[highlight] mode/syntax`) > авто.
- UI: per-type 3-state + syntax, кнопка-иконка Syntax ▼ (`TBSTYLE_DROPDOWN`),
  View → Syntax; off-switch; смена языка мгновенная (`lex_gen++`, сброс watermark).
- Тема: `WinTheme` до 32 классов, editor-цвета; палитра в обеих точках создания
  кистей; смена темы не инвалидирует RowCache (только цвета).
- MRU/recovery: поле `lang` (round-trip, старые файлы без поля → авто).
- T7: brackets из `language-configuration` заменяют зашитую таблицу; T7.1 —
  скобки с учётом lex-спанов (A authoritative; на approx — как сейчас).
- Тесты: mapping/sniff, MRU/recovery `lang`, headless-переключение языка, тема
  (без инвалидации кэша), T7.1 (скобки в строке/комментарии не подсвечиваются).
- Выход: смена языка из UI мгновенно перекрашивает; `lang` переживает перезапуск;
  T7.1 зелёный.
- **A7.7 (сделано 07.11):** A-таблицы TS/C#/PS — отдельный план
  `plan_a7_7_2026-11-07.md`; попутно исправлены ленивые квантификаторы
  (`+?`/`*?`/`??`) в генераторе и приоритетная отсечка в VM (PS golden
  75.30% → 100.00%).

### A8. Производительность (2–4 д)

- Trie/AC обязателен для крупных альтернатив (r5: 4.7 µs/попытка без него);
  first-byte dispatch не возвращать (r6: +10% размера, без выигрыша).
- Статические lookbehind-наборы (`OP_LOOK_SET`) с tail-byte prefilter и кэшем;
  `LOOK_SIMPLE` ≤3 Б; XML begin/end специализации — только если измеренно нужно.
- `bench_lex` в bred4: MB/s по языкам (Release/Debug), кадр 50 строк, approx 8 КБ;
  цифры — в `docs/notes/lex_perf.md`; регрессии ловит perf-тест (non-blocking).
- Размер таблиц: per-language отчёт; если глобально >4 МБ — per-language объекты
  или вынос редких языков в отдельные единицы трансляции.
- Выход: цифры зафиксированы; кадр ≤2 мс Debug на всей волне; размеры приемлемы.

**Сделано 2026-11-07 (A8)**

- **Память VM.** Scratch-массивы: уровень аллоцируется при первом входе
  (`scratch_get`), visited — `ins_count`, списки потоков — по длине программы
  (`2 × max_prog + 8`), а не по всей грамматике. Кадры контекстов нормализуются
  по `ext_mask` состояния: слоты, которые end/while не могут прочитать,
  зануляются, поэтому одинаковые контексты интернируются в один узел.
  Итог на 10 МБ MD (Debug): lex **61.4 → 4.9 МБ**, процесс **126.1 → 71.1 МБ**,
  attach 20.5 → 5.6 мс; JSON без изменений (1.9 МБ).
- **`line_flat`/`text_flat`** переиспользуют `BrdLexVmStacks` внутри `BrdLexVm`
  (reset вместо new/free на каждый вызов).
- **`a_oom` виден UI:** `brd_lex_scan_failed()` + латч в `win_main.c`
  (`lex_off_notify`) — один тост на документ, скан остаётся на B.
- **Мега-строки (найдено при разборе `assets/sample_mega.json`):** `line_spans_b`
  проверял кэш **до** клампа окна 32 КБ, поэтому для строк >32 КБ кэш не
  попадал никогда, и каждый `brd_lex_span_kind_best` пересканировал 32 КБ.
  T7.1-поиск скобок на minified JSON: 4354 `{`/`}` × ~0.25 мс ≈ 1.1 с на панель
  (открытие — ~2.2 с на две панели). Исправлено: кэш-ключ по клампленному окну +
  байтовая карта `kind_map` (первый накрывающий спан) → `span_kind_best` O(1);
  probe на sample_mega.json: **1129 → 1.1 мс**. Попутно: пустая последняя строка без
  EOL больше не даёт `a_oom` (нечего сканировать — watermark двигается без
  `scan_row`). Диагностика: `bench_lex --bracket <file> [row] [col]`.
- **Рендер мега-строк (продолжение):** `apply_lex_styles` (A8 п.10) искал
  спаны по `slice_cl[].byte_off` — это смещение **относительно среза**, а
  спаны абсолютные; при `h_scroll > 0` и на хвосте мега-строки подсветка
  пропадала полностью. Теперь поиск по `c->spans[]` (абсолютные). Регресс:
  `render.mega_line_tail_styles` (50 КБ одной строкой, `h_scroll` у конца,
  ожидаем TYPE+NUMBER).
- **Срез внутри строки/комментария (JSON и JS):** у B нет состояния «внутри
  строки/комментария»; окно, начатое посреди значения, сбивало разбор (ключи
  становились строками, комментарии — кодом). Сид среза теперь — **повтор
  B-сканера по префиксу строки** с чекпоинтом (монотонный скролл идёт по
  приращению): кавычки с escape, line/block-комментарии и regex разбирает тот
  же сканер, без эвристик; состояние блочного комментария переносится через
  `st`. Регрессы: `json_slice_inside_string`,
  `js_slice_inside_string_and_comment`; хвосты `sample_mega.json` и
  `sample_minified.js` дают корректные спаны.
- **Находки аудита закрыты (1–9):** `(?i)`/`(?x)` скоупятся группой; мёртвый
  `build_dispatch` и disp-поля ABI удалены; кламп повтора виден в `approx`
  (`repeat_clamped`: MD 1, PS 1); guard на >8 битов `ext_mask`; guard на mask id
  > 0xFFFF; отказ VM поднимает `lex_gen`; `line_flat` churn; ссылка на
  `gen_lex_a.py` исправлена. Тест `scan_failed_falls_back_to_b` (+ debug-шов
  `brd_lex_debug_set_cap_limit`).
- **Скорость full-scan MD** не менялась (Debug 27.3 с / 10 МБ; Release-перемер
  2026-11-09 — 6.15 с): это фон, кадр укладывается в бюджет; first-byte
  dispatch решено не возвращать (r6), при необходимости — отдельная задача
  с повторным замером на MD.
- **Release-перемер (2026-11-09):** `gate.bat release` — 47/47 + perf 3/3;
  JSON скан 13.9 мс (722 МБ/с), MD 6.15 с, память MD 71 МБ (lex 4.9);
  мега-строки: скобки 0.3 мс, сид среза 4.1 / 16.5 мс.
- Выход A8: цифры зафиксированы, кадровые perf-тесты 3/3, размеры приемлемы.

**Php-корень и баг `3_in_1.php` (сделано 2026-11-07)**

- Причина: php-таблица строилась от `source.php`; html/js/css достижимы только
  из heredoc, html вне `<?php … ?>` красился php-фолбэком (`<style>` → constant,
  `#0f172a` → comment, `/"` в JS открывал php-строку и съедал хвост). Oracle и
  golden для php тоже сняты от `source.php` (`"scope":"source.php"`), поэтому
  согласие 98.51% ничего не говорило о html-части.
- Фикс: `LANGS` php → `text.html.php` (`tools/grammars/php/html.tmLanguage.json`);
  php-острова — injection `#php-tag`, html — `text.html.derivative`→`basic`.
- Результат: skip state-depth 440 → 0, ins 74 728 → 79 073 (+5.8%, 6.5 МБ C),
  states 385 → 455, rules 6941 → 9973; новых approx нет.
- Oracle: `lex_probe1/r3_oracle/dump_oracle.js` — php → `text.html.php` плюс
  алиас `text.html.derivative` → `text.html.basic` с копией scopeName (vsctm
  регистрирует грамматику по её собственному scopeName); `php.gold` переснят.
- Golden php против корректного oracle: 98.34% agreement / 96.3% class
  (FP=9, FN=1); пороги 97.5/95.0 оставлены.
- Тесты: `nested_php_xml` + assert `<div>`/`</div>` = TAG; новая регрессия
  `lex_a_flat.php_embedded_js_regexp` (кавычка в regexp под `<script>` в php);
  smoke-сэмпл php в `test_brd_lex` — с `<?php`. Гейт: 47/47 + perf 3/3.
- Остаток (осознанно): injection применяется только к корню — `<?php` внутри
  JS-строки/атрибута не подсветится; `text.html.php.blade` не вендорена.

**Находки аудита подсветки (2026-11-07)** — все закрыты, кроме решения по
скорости full-scan MD:

1. **(сделано)** `tmparse.py` `_group`: `(?i)` утекал за пределы группы; теперь
   `_sub_expr` сохраняет и восстанавливает `extended`+`fold`.
2. **(сделано)** `gen_lex_vm.py`: `build_dispatch` и disp-поля ABI удалены.
3. **(сделано)** кламп повтора `mx = mn + 32` учитывается в `approx`
   (`repeat_clamped`: MD 1, PS 1).
4. **(сделано)** `ext_mask` >8 битов — генераторная ошибка `ext-slots`
   (правило скипается с записью в skip_reasons), молчаливой потери нет.
5. **(сделано)** mask id > 0xFFFF — `UnsupportedRule("mask-id")`.
6. **(сделано)** отказ VM поднимает `lex_gen`.
7. **(сделано)** `a_oom` → `brd_lex_scan_failed()` + тост в `win_main.c`
   (один на документ), документ остаётся на B.
8. **(сделано)** `line_flat`/`text_flat` переиспользуют `BrdLexVmStacks`.
9. **(сделано)** ссылка на `gen_lex_a.py` исправлена (A7.7).
10. **`apply_lex_styles` (сделано 07.11):** рендер брал **первый** накрывающий
    спан, из-за чего внешний `meta.function.js` (kind 7) глушил захваты
    `storage.type`/`storage.modifier` (kind 6), а в строках/тегах терялась
    пунктуация. Теперь спаны применяются в порядке эмиссии с перезаписью
    (последний побеждает) — контракт `brd_lex_vm.h` и семантика golden
    (`kind_at`). Регресс: `render.nested_span_styles`; `render.style_recording`
    обновлён под пунктуационные суб-спаны (кавычка/`//` → kind 9).

### A9. Приёмка и документы, закрытие M7.6 (1–2 д)

- Прогнать `gate.bat`, затем (по указанию автора) Release-сборку и ручную приёмку.
- Обновить `ARCHITECTURE.md` §12 (A: VM, pad/watermark, scheduling, классы),
  `PLAN.md` M7.6 (статус), `REQUIREMENTS.md` (если менялись формулировки T10),
  `docs/third_party.md` (лицензии грамматик), `memo.md`.
- Handoff: `docs/notes/handoff_tier_a.md` — состояние, грабли, что осталось
  (C/C++, backrefs, 32 класса, D3D).
- Приёмка: пара/подсветка/язык/тема/выключение; 10 МБ; wrap/split; мега-строка;
  отсутствие фризов; hermetic-тесты.

## 4. Карта файлов

**Новые**
- `src/core/lex/brd_lex_vm.c/h` — VM, контекст-стек, captures, скан-шаг.
- `src/core/lex/brd_lex_vm_tables.h`, `brd_lex_vm_tables_<lang>.c`, registry.
- `tools/gen_lex_vm.py`, `tools/grammars/<lang>/` (+ LICENSE).
- `tests/test_brd_lex_a.c`, `tests/assets/lex_a/*` (golden), `bench_lex.c`.
- `docs/notes/lex_perf.md`, `handoff_tier_a.md`.

**Правки**
- `src/core/brd_doc.{h,c}` — `brd_doc_touch_content`, cap/scan-поля.
- `src/core/brd_doc_undo.c`, `brd_doc_series.c` — вызовы touch.
- `src/core/lex/brd_lex.{h,c}` — фасад: A/B, watermark, scan_step, set_language.
- `src/core/lex/brd_lang.{h,c}` — реестр/сниф (A7).
- `src/platform/win32/render/win_edit_renderer_d2d.c` — палитра темы, прогресс.
- `src/platform/win32/win_edit_*.c`, `win_session.c`, `win_mru.c`, `win_recovery.c`,
  `win_prefs.*`, `win_dlg_settings.c`, `win_toolbar.c`, `win_main_menu.c`.
- `CMakeLists.txt`, `docs/*`, `memo.md`.

## 5. Контракты (не ломать)

- `BrdLine.pad` валиден только для строк `< lex_valid_to`; после attach —
  `lex_valid_to = 1`; `0xFFFF` — unknown.
- Инвалидация — только `brd_doc_touch_content(doc,min_row)`; REPLACE_SERIES — min row
  по квадам.
- B не пишет `pad`; A пишет только при полном сканировании строки (<32 КБ).
- Спаны эфемерны, `BrdDeriv` их не хранит; `RowCache` ключ += `lex_gen`.
- `compute_fills` видит только `BrdView`; T7 и подсветка не читают `EditState`.
- `dim` и `style` — независимые поля; палитра в кадре и PNG.
- `\G` — scan-start; фон контекста — из `contentName`/`name`, не из captures.
- Core без `windows.h`; тесты без фокуса/клавиатуры/`SystemParametersInfo`.
- Ошибка/переполнение стека/капа — деградация в plain, не abort.

## 6. Тесты и метрики

- **VM:** синтетические программы на каждый opcode; границы (пустая строка,
  нулевой матч, `\G`, lookbehind на начале строки, UTF-8/escape-байты).
- **Golden:** маленькие oracle-дампы `vscode-textmate` в `tests/assets/lex_a`
  (текст + ожидаемые kind); генератор фикстур — Python, ctest Node не требует.
- **Инкремент ≡ полный:** случайные правки (вставки/удаления/переносы/undo) на
  корпусе; после каждой — сравнение спанов и `pad` с полным релексом; отдельный
  кейс с незакрытым блок-комментарием (сходимость watermark).
- **Вода/капы:** `pad` не читается выше watermark; строка >32 КБ — B; документ
  >16 МБ — off; переполнение стека — plain.
- **Планировщик:** фиксированный byte-budget; прогресс монотонен; повторный шаг
  идемпотентен; `lex_gen` растёт только по событиям.
- **Render:** A/B-переход меняет только цвета; `RowCache` инвалидация по
  `lex_gen`; палитра темы.
- **Perf:** `bench_lex` (MB/s, кадр, approx), `gate.bat`; Debug-кадр ≤2 мс на
  всей волне; фон 10 МБ ≤2 с Release.

## 7. Риски и меры

| Риск | Мера |
|---|---|
| Watermark штормит на правках внутри длинных комментариев | сходимость по `pad`; ограниченный релекс; тест «правка в блоке» |
| `pad` u16 исчерпан (экзотические стеки) | cap 65534, сброс в plain, лог; измерить уникальные стеки на корпусе (r6 ≤5574) |
| Память captures/стеков | пул с лимитом; captures только при `has_caps`; отложенная инициализация |
| Размер таблиц >4 МБ | per-language отчёт; per-language объекты; trie вместо развёрнутых альтернатив |
| Точность генератора regex → bytecode | golden r3/r6; property-тесты; фиксировать расхождения в отчёте |
| Вложенные грамматики ломают `pad`/контекст | единое пространство стеков; тесты HTML/MD/PHP; cap глубины |
| A/B-переход мигает/штормит | менять только цвета; `lex_gen` + гаситель по вьюпорту |
| Фон ест кадр | byte-budget, gap-first, QPC-бюджет, perf-тест |
| Backrefs (MD/C#) | осознанная деградация; отдельное решение, не блокер v1 |
| 16 МБ кап не проверяется на всех путях | проверка в attach/открытии/вставке; тест с синтетическим размером |

## 8. Открытые вопросы

1. **Где считать байты документа** для капа 16 МБ: `BrdFile.text_len` + правки
   (O(1) счётчик) или сумма по строкам (O(n), дорого). Предложение: кэш
   `doc->content_bytes`, обновляемый в `brd_doc_touch_content`/правках.
2. **Классов 14 или 32 в v1.** Предложение: 14 на A1–A6, 32 — вместе с темой H4,
   чтобы не переделывать палитру дважды.
3. **Порт `match_bt` (backrefs).** Предложение: нет; при необходимости — отдельный
   этап после v1.
4. **Формат таблиц:** `.c`-массивы (предложение) vs PE RCDATA (r6-спайк). Решить по
   размеру/времени линковки после A1.
5. **Синхронный бюджет при открытии:** 50 мс — в байтах или в QPC? В core —
   байты, в платформе — QPC; зафиксировать число после A2.
6. **Репейнт при прогрессе скана:** отдельное сообщение `BRED4WM_LEX_PROGRESS` или
   `lex_gen` + инвалидация в существующем таймере? Предложение: `lex_gen` +
   проверка approx-строк в вьюпорте, без нового сообщения.

## 9. Команды

```bat
:: генерация таблиц A (после правок грамматик)
python -I E:/cpp/work/bred4/tools/gen_lex_vm.py

:: сборка/тесты (из корня bred4)
cd /d E:\cpp\work\bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat core
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
:: гейт — на A3, A6, A9
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Проверка A-тестов:

```bat
build\test_brd_lex_a.exe --list-tests
build\test_brd_lex_a.exe --filter=BrdLexVm.*
```

## 10. Definition of done (M7.6)

- [ ] `brd_doc_touch_content` — единственная точка инвалидации; прямых
      `content_version++` в core нет.
- [ ] A-таблицы для всех 13 языков генерируются, checked in, линкуются.
- [ ] VM покрывает lookahead, bounded lookbehind, `\G`, begin/end/while,
      contentName/name, captures, вложенные грамматики.
- [ ] `pad`/watermark: инкремент ≡ полный релекс; B→A только цвета.
- [ ] Фон: 10 МБ ≤2 с Release, кадр ≤2 мс Debug, прыжок без фриза.
- [ ] Капы: строка 32 КБ → B, документ 16 МБ → off.
- [ ] Покрытие: JSON-подобные ≥99%, XML ≥95%, INI ≥95% (после полной модели
      контекстов); цифры в `docs/notes/lex_perf.md`.
- [ ] Язык: реестр/sniff, ручной выбор, per-type, MRU/recovery `lang`, off-switch.
- [ ] Тема: палитра в кадре и PNG, смена без инвалидации RowCache.
- [x] T7.1: скобки учитывают строки/комментарии (A-спаны, иначе B; A7.5).
- [ ] `gate.bat` зелёный; ручная приёмка автора; доки/memo/handoff обновлены.
