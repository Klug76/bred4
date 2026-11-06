## 2026-11-06 — план T7/T10 (план плана)

**Решения.** Обсуждение T7/T10: определения берём из TextMate/VS Code грамматик, движок свой строчный, regex — только в оффлайн-генераторе таблиц (`tools/`), в рантайме regex нет. T7 и T10 переведены в v1: после M7 идут M7.5 (T7) и M7.6 (T10), затем приёмка v1; M8 остаётся после. Первая волна языков — JS/TS, JSON, HTML/CSS/XML, INI/Markdown/bat, CSV; C/C++ — позже тем же генератором. Вложенные языки (HTML→JS/CSS, Markdown→fences) входят в объём первой волны и являются главным риском движка.

**Записано.** `docs/notes/plan_t7_t10.md`: цели и границы, опора в коде, архитектура (состояние лексера в `BrdLine.pad` u16, watermark `lex_valid_to`, эфемерные спаны только для видимых строк, чекпойнты длинных строк в `BrdDeriv`, style-байт в `BrdGlyphCluster` + палитра кистей, `BRD_FILL_BRACKET`), генератор TM→таблицы с отчётом покрытия, этапы H0–H5, приёмка/тесты/риски/дефолты. Канонические PLAN/REQUIREMENTS/ARCHITECTURE не трогались — ждут подтверждения.

**Факты разбора.** `BrdLine.pad` свободен; `BrdDeriv` doc-owned; рендер умеет только normal/dim (`BrdGlyphCluster.dim`, сплит sub-run'ов в `brd_dw_draw_grid_text`), цветных спанов нет — утверждение ARCHITECTURE «эффекты на спаны уже готовы» проектное; фоновый QPC-скан wrap переиспользуется; реестра типов файлов нет (только ext→encoding hint).

**Дальше.** H0 — спайк генератора (JSON, HTML+JS, JS на `sample_minified.js`), gate ≥ ~80% правил + perf/память; затем H1 (T7) и H2–H5.

**Журнал.** memo ротирован в `archive/memo-full-2026-11-06.md` (порог ~40 КБ).

**Не трогал.** Код, SVN, exe не запускал; canonical docs не менял.
## 2026-11-06 — разбор подсветки microsoft/edit (LSH)

**Что посмотрел.** Склонирован `microsoft/edit` (MIT) в temp; разобраны `crates/lsh` — собственный line-oriented DSL `.lsh` → байткод → VM (16 регистров: `line`/`off`/`hs`/`pc` + stack; инструкции `mov/add/sub`, `call/ret`, jumps, `jeol`, `jc` (charset gobble min/max), `jp`/`jpi` (prefix/case-insensitive), `flush`, `await input`; `yield kind` и каптивы). Определения: 28 языков, C 49 строк, JS 68, XML 78, Markdown 250; компиляция на этапе сборки в таблицы `ASSEMBLY/STRINGS/CHARSETS/LANGUAGES/FILE_ASSOCIATIONS/HighlightKind`. Editor-обвязка: `HighlighterCache` с чекпойнтами каждые 16 (debug) / 1024 (release) строк, `invalidate_from`, кап строки `MAX_LINE_LEN = 32 КБ` (длинные строки не подсвечиваются), спаны `{start, kind}` + sentinel. Filetype-ассоциации — глобы `#[path = "**/*.json"]`.

**Вывод.** Модель совпадает с нашим планом (строчный корутинный лексер, спаны только для видимых строк, состояние между строками, отсутствие per-line спанов). Берём: кап строки 32–64 КБ вместо чекпойнтов в v1; ISA-подобную компиляцию regex (charset/prefix/jumps вместо общего DFA); спан-модель `{start,kind}` + sentinel; глоб-ассоциации файлов; атрибуты стиля (bold/italic/underline) для Markdown; тестовый корпус `assets/highlighting-tests` (MIT). Не берём: их чекпойнт-кэш с O(n) репарсом после правки (наш watermark + u16 на строку лучше для 1M строк), полный снимок VM (плохо ложится на per-line u16), отсутствие T7/тем/HTML+JS вложений и дырки покрытия (CSS/CSV/bat/TS; `.html` идёт через `xml.lsh`, JS без regex-литералов). LSH зафиксирован как запасной путь, если H0 по TextMate провалится.

**Записано.** `docs/notes/plan_t7_t10.md` — новый §14 «Внешний ориентир», поправки §5.1/§7/§8/§12 (кап длинной строки). Решение TextMate не менялось.

**Не трогал.** Код проекта, SVN, exe не запускал.
## 2026-11-06 — аудит плана T7/T10

**Объект.** `docs/notes/plan_t7_t10.md` сверен с кодом. Итог — `docs/notes/audit_plan_t7_t10_2026-11-06.md`: 2 P1, 7 P2, 8 P3; критических противоречий нет.

**Подтверждено кодом.** `BrdLine.pad` свободен и везде ноль-инициализирован (compound literal, brd_doc.c:569/622/1516); рендер только normal/dim (win_d2d_wrap.cpp:584-633); ключ RowCache (win_edit_renderer_d2d.c:414-452) — `lex_version` добавляется механически; кисти в двух точках; `compute_fills` получает только view; `brd_view_assign` копирует структуру целиком; settings.ini игнорирует неизвестные ключи (совместимо); content_version++ рассеян по ~18 местам.

**Главные пробелы.** P1.1 — T7-матч не доходит до `compute_fills` (нужны поля в `BrdView`, владелец — панель); P1.2 — не выбран механизм watermark (рекомендация: единая точка `brd_doc_touch_content(doc, min_row)` вместо ~18 рассеянных бампов — заодно закрывает F5 аудита 05.11). P2: семантика pad при load/split (`lex_valid_to=1` после attach; pad ниже watermark — мусор; зато split/merge сдвигает pad'ы бесплатно и они остаются верны ниже правки — инвариант стоит записать); lex-скан — per-doc по шаблону `max_scan_active` (pane-таймеры идемпотентны); тема НЕ требует инвалидации RowCache (только кисти); атрибуты bold/italic — backlog (font-варианты на ран, не только ink overflow); `brd_lex_slice(from,to)` противоречит капу — достаточно line-API; смена языка при Save As/Reload As/preview/MRU не покрыта; метрика гейта H0 «80% правил» не определена и TS нет в спайке — включить.

**Мелочи.** Лишний «кэш спанов панели»; 16 классов → до 32; лимит T7 ≠ unmatched; `<`/`>` по языкам из language-configuration; целевой MB/s для фон-скана; keys.md/статусбар в §13; per-language объектники в риски.

**Не трогал.** Код, SVN, exe не запускал; правки в план не вносились — жду решения по рекомендациям.
