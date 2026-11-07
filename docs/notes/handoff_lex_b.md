# Handoff: M7.6 tier B — интеграция `brd_lex` в bred4

Дата: 2026-11-06. Статус: **шаги 1 и 2 завершены; Debug-сборка зелёная,
`test.bat fast` — 42/42**. Код bred4 (SVN, `bred4.exe`) не коммитился и не
запускался; правки только в рабочей копии. План утверждён: B-only
вертикальный срез, tier A отложен.

Читать вместе с:
- `docs/notes/plan_t7_t10.md` — две волны/два яруса, H2–H4;
- `docs/notes/handoff_t7_t10.md` — общий статус T7/T10;
- `lex_probe1/b_runtime/report.md` — прототип B (все 13 языков, 240–1161 МБ/с,
  качество 80–99%);
- `docs/ARCHITECTURE.md` §12 — контракты pad/watermark/rendering.

## 1. Принятые решения

- **Two-tier:** A — TextMate/Pike VM (не начат), B — упрощённый быстрый
  C-рантайм. 50 МБ/с — гейт B, не A.
- **B не пишет `BrdLine.pad`.** Состояние B — отдельный `uint8_t state[]`
  (1 Б/строка) в `BrdLex`; `lex_valid_to` остаётся 0 (A ещё нет).
- **Cross-line state:** block comment / MD fence / MD table / XML CDATA
  кодируются в байт. При запросе строки состояния дозаполняются вперёд не
  более `BRD_LEX_STATE_SCAN_MAX` (2048) строк. Дальше — **нейтральный
  fallback** (принято): строка внутри многострочного комментария/фенса/CDATA
  может быть окрашена как обычный текст, пока сканирование не дойдёт.
  Задокументировать в `brd_lex.h`, покрыть тестом.
- **Dim и style — два поля.** `BrdGlyphCluster` сохраняет `dim` и получает
  `style` в свободный `pad[3]` (размер не меняется). `BrdDisplayCluster`
  получает `uint8_t style` (+1 байт). `dim` — серый маркер невидимого
  символа; `style` — 0 plain / 2..15 синтаксический класс. В D2D split
  сравнивать `(dim, style)`; кисть: `dim ? dim_brush : style>=2 ?
  syntax[style-2] : text`.
- **Язык** — по расширению при установке сессии; ручной выбор/настройки
  позже.
- **Длинные строки:** `len <= BRD_LEX_LINE_MAX (32 КБ)` — сканируется вся
  строка; длиннее — видимый срез `[off,off+len)` из `brd_grid_slice` с
  нейтрального состояния (approx).

## 2. Что уже сделано

### Новые файлы (bred4)

- `src/core/lex/brd_lang.h/.c` — `BrdLang` enum (NONE, JSON, JS, TS, CSS, MD,
  CS, PS, HTML, XML, INI, BAT, CSV, PHP), `brd_lang_from_path` (UTF-8,
  case-insensitive расширения), `brd_lang_name`.
- `tools/lexdefs.py` — определения 13 языков (портировано из
  `lex_probe1/b_runtime/b_defs.py`; BASH/PY/ODIN удалены — MD-фенсы
  поддерживают только JSON/JS/TS, остальные фенсы красятся целой строкой
  markup).
- `tools/gen_lex_tables.py` — генератор; пишет:
  - `src/core/lex/types/brd_lex_tables_<lang>.c` (13 шт.),
  - `src/core/lex/brd_lex_tables.h` (extern-таблицы),
  - `src/core/lex/brd_lex_tables_registry.c`
    (`const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT]`).
  - Баннер `GENERATED ... DO NOT EDIT`; output checked in, Python в сборке
    не участвует. Запуск: `python -I tools/gen_lex_tables.py`
    (скрипт сам добавляет `tools/` в `sys.path`, `-I` не мешает).
- `src/core/lex/brd_lex.h` — типы `BrdLexTable`, `BrdLexPrefix`, `BrdLexKw`,
  `BrdLexMode`, `BrdLexKind`, `BrdLexSpan`, `BrdLexTier`; API
  `brd_lex_attach/detach/free/gen/lang/line`. Комментарий про neutral
  fallback. Текущая сигнатура:
  `int brd_lex_line(BrdDoc*, int row, uint32_t start, uint32_t end,
  const BrdLexSpan **out, BrdLexTier *tier)`.
- `src/core/lex/brd_lex.c` — B-сканер (порт `b_rt.c`): base/JSON/CSS/CS/PS/PHP,
  MD (заголовки/списки/цитаты/таблицы/ссылки/emphasis/inline code/фенсы),
  HTML/XML (теги/атрибуты/строки/комментарии/CDATA/entities), INI, BAT, CSV.
  State-байт, one-entry span cache, `ensure_states` с лимитом.

### Правки

- `src/core/brd_doc.h` — forward `typedef struct BrdLex BrdLex;`; в `BrdDoc`
  добавлены `BrdLex *lex; uint32_t lex_gen;`. `BrdLine` не менялся.
- `src/core/brd_doc.c` — `#include "brd_lex.h"`; в `brd_doc_close` —
  `brd_lex_free(doc->lex)`.
- `CMakeLists.txt` — в `BRED4_CORE_SOURCES` добавлены `brd_lang.c`,
  `brd_lex.c`, `brd_lex_tables_registry.c` и 13 таблиц;
  добавлен `bred4_add_test(test_brd_lex)`.

## 3. Шаг 1 — сделан (ядро и тесты)

`brd_lex_line` приведена к сигнатуре `(doc,row,start,end,...)`: функция сама
берёт длину/байты после state-fill; пустая строка отдаёт 0 спанов и tier B;
`!lb.ptr` при `slen>0` — 0 спанов. `tests/test_brd_lex.c` создан — 14 кейсов
(расширения, kinds, block comment, MD fence, `pad_invariant`, cache/`lex_gen`,
смена языка, нейтральный fallback >2048 строк, slice, empty line, smoke по 13
языкам, `attach_none`, bounds). `test.bat core` и `test.bat fast` — 100%.
Попутно: `(uint8_t)~LS_*` заменены на `clear_bits()` (C4310 при `/W4 /WX`).

Ниже — исходный план шага 1, оставлен как справка.

### 3.1 Заменить `brd_lex_line` в `brd_lex.c`

Важно: **нельзя** передавать `text/len`, полученные до вызова, потому что
`ensure_states` вызывает `brd_doc_line_bytes` для предыдущих строк и может
переиспользовать `doc->scratch`. Поэтому функция сама берёт длину и байты
после state-fill.

```c
int brd_lex_line(BrdDoc *doc, int row, uint32_t start, uint32_t end,
                 const BrdLexSpan **out, BrdLexTier *tier)
{
    if (out) *out = NULL;
    if (tier) *tier = BRD_LEX_TIER_NONE;
    if (!doc || !doc->lex || !doc->lex->table) return 0;
    if (row < 0 || row >= doc->line_count) return 0;

    BrdLex *l = doc->lex;
    uint32_t len = brd_doc_line_len(doc, row);
    if (start > len) start = len;
    if (end > len) end = len;
    if (start > end) start = end;

    int whole = start == 0 && end == len && len > 0;
    if (whole && !ensure_states(doc, row)) return 0;

    if (l->cache_version == doc->content_version
        && l->cache_gen == doc->lex_gen
        && l->cache_row == (uint32_t)row
        && l->cache_start == start && l->cache_end == end) {
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_B;
        return (int)l->span_count;
    }

    uint32_t slen = end - start;
    if (slen > BRD_LEX_LINE_MAX) {
        slen = BRD_LEX_LINE_MAX;
        end = start + slen;
        whole = start == 0 && end == len && len > 0;
    }

    if (slen == 0) {
        l->span_count = 0;
        l->cache_row = (uint32_t)row;
        l->cache_start = start;
        l->cache_end = end;
        l->cache_version = doc->content_version;
        l->cache_gen = doc->lex_gen;
        if (out) *out = l->spans;
        if (tier) *tier = BRD_LEX_TIER_B;
        return 0;
    }

    if (!ensure_span_cap(l, slen + 1u)) return 0;

    BrdLineBytes lb = brd_doc_line_bytes(doc, row);
    if (!lb.ptr || lb.len != len) return 0;

    EmitCtx e = { l->spans, l->span_cap, 0, start, 0 };
    uint8_t st = whole ? l->state[row] : 0;
    scan_line(l->table, &st, lb.ptr + start, (int)slen, &e);

    if (whole) {
        if ((uint32_t)row + 1u < l->state_cap)
            l->state[row + 1u] = st;
        if (l->state_valid_to < (uint32_t)row + 2u)
            l->state_valid_to = (uint32_t)row + 2u;
    }

    l->span_count = e.count;
    l->cache_row = (uint32_t)row;
    l->cache_start = start;
    l->cache_end = end;
    l->cache_version = doc->content_version;
    l->cache_gen = doc->lex_gen;

    if (out) *out = l->spans;
    if (tier) *tier = BRD_LEX_TIER_B;
    return (int)e.count;
}
```

Проверить, что `brd_lex.c` включает `brd_doc.h` через `brd_lex.h` (да) и
что `brd_doc_line_len`/`brd_doc_line_bytes` доступны (да).

### 3.2 Создать `tests/test_brd_lex.c`

Минимум (затем расширить):
- фикстура: `FloPool` 4 МБ, teardown — `flo_live_state == 0`,
  `flo_self_test`;
- helper `open_text(pool, text, &file)` через
  `brd_file_from_mem` + `brd_doc_from_file` + `brd_cells_recompute_max`;
- helper `kind_at(spans, n, offset)`.

Кейсы:
1. `brd_lang_from_path`: `a.json`, `A.JS`, `x.ts`, `x.cs`, `x.ps1`,
   `x.html`, `x.xml`, `x.ini`, `x.conf`, `x.bat`, `x.csv`, `x.php`,
   неизвестное/`Makefile` → NONE.
2. `json`: `{"key": 42, "s": "v", // c\ntrue\n}` — ключ kind 6, число 4,
   строка 2, комментарий 1, `true` 5.
3. `js`: `const re = /ab+c/gi;\nfunction foo() {}\n` — `const` 3, `re` 8,
   regex 2, `function` 3, `foo` 7.
4. `multiline_comment`: `/* open\nstill\n*/ x\n` — строки 0–1 comment,
   строка 2 comment до `*/`, дальше plain.
5. `md_fence`: ```` ```js\nconst x = 1;\n```\n ```` — fence lines markup,
   внутри `const` 3, `1` 4.
6. `pad_invariant`: после attach и `brd_lex_line` по всем строкам
   `brd_doc_line(doc,r)->pad == 0`.
7. `cache_and_gen`: два вызова — тот же указатель/счётчик; правка
   `brd_doc_insert_cp` меняет `content_version` → спаны пересчитаны;
   `brd_lex_attach`/`detach` увеличивают `lex_gen`.
8. `language_switch`: `interface X {}\n` — JS: без keyword; TS: `interface`
   kind 3.
9. `far_jump_neutral`: 2500 строк, строка 0 `/* open`, строка 2499
   `still comment */ x`; при запросе 2499 (разрыв > 2048) ожидается
   neutral fallback: на offset 0 нет comment (допустим punctuation на `*/`).
10. `slice`: строка подлиннее, `brd_lex_line(doc,row,0,16,...)` — offsets
    в пределах строки, tier B.
11. `all_languages_smoke`: по одному образцу для 13 языков (attach, вызвать
    `brd_lex_line`, не падать; для языков с keywords проверить хотя бы один
    span).
12. `attach_none`: `brd_lex_attach(doc, BRD_LANG_NONE)` → line count 0,
    tier NONE, `brd_lex_lang` NONE.

Тестовый файл не должен использовать focus/keyboard/SystemParametersInfo
(`test_hermetic`).

### 3.3 Сборка

Из корня `E:\cpp\work\bred4`:

```bat
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat core
```

`build.bat` собирает всё; `test.bat core` гоняет `test_brd_lex` и остальные
core-тесты. Полный гейт — `gate.bat` — только после шага 2.

## 4. Шаг 2 — сделан (style-plumbing и вертикальный срез)

Выполнено (в рабочей копии, Debug зелёный, `test_render_win32` 45/45):

- `BrdDisplayCluster` += `uint8_t style` (+ `pad`), builder ставит `style=0`.
- `BrdGlyphCluster`: `dim, style, pad[2]`; `BrdGlyphPos` += `style`.
  `brd_dw_draw_grid_text(..., brush, dim_brush, syntax, syntax_count, ...)`;
  `cluster_brush()` = `dim ? dim_brush : (style>=2 ? syntax[style-2] : brush)`
  с fallback на `brush`; sub-run split — по указателю кисти (fast path и
  обычный). Recorded-путь пишет `style` кластера.
- `EditRenderer`: `brush_syntax[BRD_LEX_SYNTAX_COUNT]` (14 классов kind 1..14),
  `create_syntax_palette`/`release_syntax_palette`; вызовы в
  `create_standard_brushes` и `d2d_render_png` (memcpy swap/restore, локальная
  палитра PNG освобождается); release в `release_device_resources`.
  `COL_SYNTAX[14]` — палитра на белом.
- `RowKey`/`RowCache` += `lex_gen` (hash/eq/key init/store); ключ берёт
  `view->doc->lex_gen`.
- `ensure_row_cache_at`: `brd_grid_slice` до заимствования байтов, затем
  `brd_lex_line` (строка ≤32 КБ целиком, иначе `off,off+len`), затем снова
  `brd_doc_line_bytes`; `apply_lex_styles` раскладывает absolute-спаны по
  `slice_cl[i].style = kind+1` (промежутки — 0).
- `fill_draw_cl` копирует `style`; `draw_row` передаёт палитру; EOL/gutter/EOF
  — `NULL,0`.
- `win_session.c`: static `attach_language()` (UTF-8 через
  `WideCharToMultiByte`) в `install_file`, `install_recovery`, `install_new`
  (NONE). Preview `win_dlg_open.c` **не подключён** (preview владеет
  транзиентным doc вне сессии; можно позже через общий platform-хелпер).
- `tests/test_render_win32.c`: `render.style_recording` — JSON `"key": 42 // c`
  даёт style 7/5/2; после `brd_lex_attach(JS)` (без правки текста) — style 3,
  т.е. `lex_gen` инвалидирует RowCache.
- Доки: `ARCHITECTURE.md` §12.1/12.2/12.4/12.7, `PLAN.md` M7.6 — два яруса,
  B не пишет pad, 50 МБ/с — гейт B; `memo.md`.

Отклонения от исходного плана: палитра — 14 классов `BrdLexKind - 1`
(индекс `style - 2`), а не `BRD_LEX_STYLE_MAX`; fast path группирует по
указателю кисти, а не по паре `(dim,style)` (эквивалентно при общей палитре,
и запись `style` не страдает); `apply_lex_styles` — отдельная функция.

## 5. Шаг 3 — сделан (oracle CSS/CSV/PHP, только lex_probe1)

Сделано: `dump_oracle.js` — `css: 'source.css'`, `csv: 'text.csv'` и
`css.css`/`csv.csv`/`php.php` в списке корпуса (`r6_runtime/corpus` →
`r5_runtime/corpus`); `compare_oracle.py` — новые кейсы и fallback-запись
`corpus/oracle_<name>` из oracle JSON. Результаты: CSS agree **69.95%**
(class 79.1, FP 0/FN 168), CSV **85.76%** (FP 31/FN 100; class n/a — oracle
`rainbow_csv` красит колонки по индексу), PHP **51.41%** (FP 0/FN 293 —
корпус с HTML/heredoc, B без HTML-обёртки). `b_runtime/report.md` §3–§6
обновлён; bred4 не менялся.

## 6. Текущие грабли

- **Borrowed line bytes**: `brd_doc_line_bytes` умирает на любом
  `brd_doc_*`/`flo_pool` вызове; `ensure_states` внутри `brd_lex_line`
  вызывает `brd_doc_line_bytes` для предыдущих строк и может переиспользовать
  `doc->scratch`. Поэтому `brd_lex_line` сама берёт байты **после**
  state-fill; в `ensure_row_cache_at` байты строки перечитываются после
  `brd_lex_line`.
- **`BrdLine.pad` не трогать**; B state — отдельный массив. Тест
  `pad_invariant` обязателен.
- **`lex_gen`**: `brd_lex_attach/detach` инкрементируют `doc->lex_gen`; он
  входит в `RowKey` — иначе смена языка вернёт старые цвета (тест
  `render.style_recording`).
- **`brd_lex_tables[BRD_LANG_BASH]` не существует**: в bred4-таблицах MD-fence
  только JSON/JS/TS; неизвестный fence — целая строка markup.
- **State bits**: bit0 block, bit1 fence, bit2 md_table, bit3 cdata,
  bit4 fence_block, bits5–7 fence id (1 JSON, 2 JS, 3 TS).
- **`BRD_LEX_STATE_SCAN_MAX 2048`** — нейтральный fallback; не «исправлять»
  на бесконечный скан в кадре. Строка, впервые показанная после прыжка, может
  быть нейтральной до фонового дозаполнения; кэш строки при этом не
  инвалидируется (принято).
- **C4310**: `(uint8_t)~MASK` — ошибка при `/W4 /WX`; использовать
  `clear_bits()` (как в `brd_lex.c`).
- **`brd_lex_tables`** — extern-массив в registry; в `brd_lex.c` есть
  `extern const BrdLexTable *const brd_lex_tables[BRD_LANG_COUNT];`.
- **`core_pure`**: в `brd_lang.c`/`brd_lex.c` нет windows.h; не добавлять.
- **`windows.h`/focus** в тестах запрещены (`test_hermetic`).
- **SVN/exe**: не трогать; `bred4.exe` не запускать без разрешения.

## 7. Команды

```bat
:: генерация таблиц (после правок tools/lexdefs.py)
python -I E:/cpp/work/bred4/tools/gen_lex_tables.py

:: сборка/тесты (из корня bred4)
cd /d E:\cpp\work\bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat core
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
:: полный гейт — после шага 2
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Проверка конкретного теста:
```bat
build\test_brd_lex.exe --list-tests
build\test_brd_lex.exe --filter=BrdLex.*
```

## 8. Файлы/SVN

Новые (пользователь добавляет сам, SVN не трогаю):
- `src/core/lex/brd_lang.h`, `brd_lang.c`
- `src/core/lex/brd_lex.h`, `brd_lex.c`
- `src/core/lex/brd_lex_tables.h`
- `src/core/lex/brd_lex_tables_registry.c`
- 13 × `src/core/lex/types/brd_lex_tables_<lang>.c`
- `tools/lexdefs.py`, `tools/gen_lex_tables.py`
- `tests/test_brd_lex.c` (создан, 14 кейсов)

Изменены:
- `src/core/brd_doc.h`, `src/core/brd_doc.c` (`lex`/`lex_gen`, `brd_lex_free`)
- `src/platform/win32/render/win_edit_glyphs.h/.c` (`style`)
- `src/platform/win32/d2d_com/win_d2d_wrap.h/.cpp` (style, палитра, split)
- `src/platform/win32/render/win_edit_renderer_types.h` (`BrdGlyphPos.style`)
- `src/platform/win32/render/win_edit_renderer_d2d.c` (палитра, `lex_gen`,
  `apply_lex_styles`)
- `src/platform/win32/win_session.c` (`attach_language`)
- `tests/test_render_win32.c` (`render.style_recording`)
- `CMakeLists.txt`

Доки обновлены: `docs/ARCHITECTURE.md` §12.1/12.2/12.4/12.7,
`docs/PLAN.md` M7.6.

## 9. Открытые вопросы/решения

- **Tier A** (TextMate/Pike VM, `brd_doc_touch_content`, watermark,
  background scan) — следующий этап; текущий API/`lex_gen` под него
  подготовлены.
- **Dim+style**: принято два поля; `BrdGlyphCluster` не растёт,
  `BrdDisplayCluster` +1 байт. Если позже нужны цветные dim-маркеры —
  отдельная dim-палитра/смешивание, не bit 0x80.
- **Neutral fallback** при прыжке > 2048 строк принят; при необходимости
  позже добавить `brd_lex_prime`/checkpoints/фоновый state-fill.
- **CSS/CSV/PHP quality** пока не измерены; oracle-фикстуры — шаг 3.
- **Settings/UI** (Syntax ▼, per-type, MRU/recovery `lang`) — H4, позже.
- **PHP↔HTML injection** — отдельное решение; B сейчас PHP-код без
  HTML-обёртки.
