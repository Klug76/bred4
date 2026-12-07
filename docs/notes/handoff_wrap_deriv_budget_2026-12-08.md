# Handoff: byte-budget для `BrdWrap` и `BrdDeriv`

Дата: 2026-12-08. База: `main` после закрытия истории undo и
детерминизма пула (Release: 68/68 + perf 2/2). Источник — пункт §6
аудита аллокаций (`audit_alloc_flo_2026-12-07.md`): «Бюджет вне пула».
Документ самодостаточен: его можно передать другой машине/сессии.

## 1. Контекст

- Пул закрыт: история undo — байтовый cap + чанки; пул — детерминизм
  отказа в любой конфигурации. Остались две derived-структуры на
  `malloc` без границ в байтах: раскладка переносов (`BrdWrap`, на pane)
  и кластерные карты (`BrdDeriv`, на документ).
- Обе — кэши: обязаны деградировать, а не падать. В пул их не
  переносим (derived, evictable, OOM должен быть мягким; см. аудит §4.3).
- Механика деградации уже есть: wrap умеет оставлять строку estimate
  (одна визуальная строка), deriv умеет evict по числу строк. Не хватает
  **счётчика байт и порога**.

## 2. Проблема в цифрах

### BrdWrap

- `WrapPoint` = 8 Б (`cell`,`byte`), `WrapBreaks` = 8 Б на строку;
  на каждую многострочную строку хранится `rows + 1` точек. Строка
  1 МБ при ширине 80 → ≈13k точек ≈ 104 КБ; документ 1M строк при ~20
  переносах на строку и узкой ширине → десятки миллионов точек × 8 Б =
  **сотни МБ на pane**.
- Счётчика нет: `bytes` не считается, `flo_avail` не видит, `flo exit`
  не видит. Освобождение переносов есть только на `brd_wrap_reset`/
  `set_width`/`set_tab_size`/`line_invalidate` — кэш не эвиктится по
  видимости, поэтому фоновый скан (`brd_wrap_scan_step`) постепенно
  конвертирует **весь** документ в exact, и память растёт до всего файла.
- Fixed-часть раскладки (не бюджетируем): `WrapBlock` 32 Б + `rows`
  1 КБ на 256 строк + `breaks`-слоты 2 КБ на блок (лениво) + две Fenwick
  таблицы ≈ 12–24 Б/блок; на 1M строк это единицы-десятки МБ, без неё
  layout не существует.
- `scratch` — временный буфер максимальной строки (`rows×8`), живёт
  между вызовами; на строке 1 МБ при ширине 1 — до 8 МБ. Учитывать в
  бюджете, не освобождать на reset (горячий путь).

### BrdDeriv

- `BrdCmapEntry` = 16 Б (byte_off/byte_len/first_cell/cells/kind) ×
  кластеров; `BrdGridMark` = 8 Б × число ориентиров (1 на ~65536 клеток);
  заголовок `BrdDeriv` ≈ 56 Б.
- Whole-map строки 8 КБ → 8192 × 16 Б = 128 КБ; строки 64 КБ → ~1 МБ.
  Водяная марка `BRD_DERIV_WATERMARK_ROWS` = **16384 строк**: при 8-КБ
  строках это ≈1,5–2 ГБ; при 64-КБ — теоретически десятки ГБ. Байты не
  считаются.
- Evict (`brd_doc_deriv_evict`) уже принимает bands и `max_rows` от
  платформ (win/tty/mac, 4096 строк за вызов) и не трогает строки
  длиннее `BRD_DERIV_EVICT_MAX_BYTES` (64 КБ): их карты оконные
  (`whole=false`) + ориентиры, стоимость на строку ограничена.

## 3. Принятые решения

1. **Бюджет — в байтах, деградация — существующая**: wrap → estimate,
   deriv → evict. Это не OOM: `brd_oom_report` на деградации **не
   зовём** (иначе тост на каждую правку/скан).
2. **Wrap: `BRD_WRAP_BYTES_MAX` = 64 МиБ на pane** (стартово; debug-
   переопределение). Считаем `breaks` (заголовки + точки) и `scratch`;
   fixed-блоки раскладки — нет (нужны всегда).
3. **На исчерпании бюджета фоновый скан останавливается**: в
   `scan_finish` отказ установки (строки остаются estimate) + latch
   `scan_blocked`; `brd_wrap_scan_step` докладывает `done`. Видимые
   строки меряются синхронно мимо бюджета (viewport ограничен) — это
   документируется как мягкость бюджета. Latch снимается, когда
   `bytes <= budget` (после invalidate/edit/reset).
4. **Deriv: `BRD_DERIV_BYTES_MAX` = 64 МиБ на документ**; evict
   срабатывает при `deriv_count > watermark || deriv_bytes > max` и
   освобождает, пока не опустится под оба предела (в пределах
   `max_rows` за вызов, курсор сохраняется). Строки > 64 КБ не
   эвиктятся — их оконные карты ограничены, если байты всё ещё выше,
   это принимается.
5. Счётчики — публичные для тестов/логов:
   `uint64_t brd_wrap_bytes(const BrdWrap *)`,
   `uint64_t brd_doc_deriv_bytes(const BrdDoc *)`.
6. Без debug-счётчиков «сколько раз бюджет резал» — достаточно
   `bytes`/`total`/`line_exact`; при желании — поля в `BrdWrapWalkStats`.

## 4. Этап A (S): `BrdWrap`

### 4.1 Модель

```c
struct BrdWrap {
    ...
    uint64_t bytes;         /* breaks + scratch, the budgeted part */
    uint64_t budget;        /* BRD_WRAP_BYTES_MAX unless overridden */
    bool     scan_blocked;  /* budget latch for the background scan */
};
```
Новый дефолт `#define BRD_WRAP_BYTES_MAX (64u * 1024u * 1024u)`;
`brd_wrap_create` ставит `budget = BRD_WRAP_BYTES_MAX`.

### 4.2 Учёт

- Центральная точка — `block_set_breaks` (`brd_wrap.c:267`): она
  единственная ставит/меняет/снимает список строки. Перед установкой
  считает `new_bytes = sizeof(WrapBreaks) + br->cap * sizeof(WrapPoint)`;
  `old_bytes` — у заменяемого списка; `w->bytes += new - old`.
- `block_breaks_free` (`brd_wrap.c:255`) получает `BrdWrap *w` и вычитает
  сумму по спискам блока (нужно `cap` каждого); вызывающие:
  `brd_wrap_destroy`, `brd_wrap_reset`, `brd_wrap_set_width`.
- `scratch_push` (`brd_wrap.c:301`) при росте `realloc`: `bytes +=
  (new_cap - old_cap) * 8`. `destroy` освобождает `scratch` и обнуляет.
- `brd_wrap_reset` после освобождения блоков: `bytes` оставить только
  `scratch` (он живёт), либо `bytes = scratch_bytes`. Рекомендуется
  держать `scratch_bytes` отдельным полем и `bytes = breaks_bytes +
  scratch_bytes` — так latch снимается предсказуемо.
- `brd_wrap_line_edited`/`split`/`merge` уже ходят через
  `block_set_breaks` — учёт покрывает их автоматически.

### 4.3 Отказ скана

- `scan_finish` (`brd_wrap.c:1457`): до `breaks_alloc` посчитать
  `need = sizeof(WrapBreaks) + n * sizeof(WrapPoint)`;
  `if (rows > 1 && w->bytes + need > w->budget) { w->scan_blocked = true;
  scan_cancel(w); return true; }` — строка остаётся estimate, память не
  растёт, `brd_cells_publish` не зовём.
- `brd_wrap_scan_step` (`brd_wrap.c:1480`) в начале:
  `if (w->scan_blocked) { if (w->bytes <= w->budget) w->scan_blocked =
  false; else { *done = true; return true; } }`.
- Синхронный `brd_wrap_ensure_line` (`brd_wrap.c:734`) бюджет не
  проверяет (видимая строка обязана быть точной).

### 4.4 API и тесты

- `uint64_t brd_wrap_bytes(const BrdWrap *w);`
- `void brd_wrap_debug_set_byte_budget(BrdWrap *w, uint64_t bytes);`
  (0 — вернуть дефолт).
- `test_brd_wrap.c`: ширина 20; 3–5 длинных строк; бюджет 64 КиБ;
  `scan_step` до `done` → `brd_wrap_bytes(w) <= 64 КиБ`, хотя бы одна
  строка осталась estimate, `brd_wrap_total_rows <` суммы точных rows;
  затем поднять бюджет (debug) → продолжить скан → все exact,
  `bytes <= budget`; `brd_wrap_reset`/`set_width` → `bytes` падает до
  scratch, latch снимается.
- Отдельный кейс: видимый `ensure_line` при исчерпанном бюджете
  возвращает true, строка exact (мягкость бюджета).

## 5. Этап B (S–M): `BrdDeriv`

### 5.1 Модель

- `BrdDoc`: `uint64_t deriv_bytes;` рядом с `deriv_count`
  (`brd_doc.h:218–222`).
- `#define BRD_DERIV_BYTES_MAX (64u * 1024u * 1024u)`.
- `size_t brd_deriv_bytes(const BrdDeriv *d)` =
  `sizeof(BrdDeriv) + cap*sizeof(BrdCmapEntry) + mark_cap*sizeof(BrdGridMark)`.

### 5.2 Учёт

- `deriv_push` (`brd_grid.c:60`): при росте `cap` —
  `doc->deriv_bytes += (cap_new - cap_old) * 16`. Нужен доступ к doc:
  `push_entry`/`deriv_push` уже вызываются из `rebuild_map` с doc —
  передать `BrdDoc *` в `deriv_push`.
- `brd_deriv_mark_record` (`brd_deriv.c:84`) при росте `mark_cap` —
  `+= delta * 8`; doc нет — либо передать doc, либо вынести учёт в
  обёртку `brd_deriv_mark_record` в brd_grid/split по вызовам (их два:
  `brd_cluster_walk` через `marks`, и `brd_deriv_mark_record` из grid).
  Проще: `brd_deriv_mark_record(BrdDeriv*)` вернуть флаг роста и
  учитывать в вызывающих; либо добавить `BrdDeriv *owner_doc` — не
  тащить doc в структуру, учёт вести на уровне вызывающих.
- Новый deriv: `doc->deriv_bytes += sizeof(BrdDeriv)` в
  `brd_deriv_ensure` и `ensure_map_common`.
- Уничтожение: `free_deriv` (`brd_doc.c:348`) —
  `deriv_bytes -= brd_deriv_bytes(d)` до `brd_deriv_destroy`;
  `brd_doc_deriv_evict` — то же перед destroy. `brd_deriv_destroy`
  остаётся чистым.
- `mark_clear` только обнуляет `mark_count`, память остаётся —
  учёт по `cap`, не по `count`.

### 5.3 Evict

`brd_doc_deriv_evict` (`brd_deriv.c:59`):
```c
uint64_t budget = deriv_byte_budget();           /* debug override */
if (doc->deriv_count <= limit && doc->deriv_bytes <= budget) return 0;
...
while (looked < max_rows
       && (doc->deriv_count > limit || doc->deriv_bytes > budget)) { ... }
```
Условие «строка ≤ EVICT_MAX_BYTES» сохраняется; длинные строки
пропускаются (оконные карты ограничены). Платформы не меняются.

### 5.4 API и тесты

- `uint64_t brd_doc_deriv_bytes(const BrdDoc *doc);`
- `void brd_deriv_debug_set_byte_budget(uint64_t bytes);` (0 — дефолт;
  рядом с `brd_deriv_debug_set_watermark`).
- `test_brd_grid.c` (там живут deriv-тесты): бюджет 64 КиБ, водяная
  марка высокая (0 = 16384, чтобы срабатывал именно байтовый порог);
  построить карты на 20–30 строках по 8 КБ через `brd_grid_ensure_map`;
  `brd_doc_deriv_evict` с band вокруг первой строки и `max_rows`
  большим → `brd_doc_deriv_bytes <= 64 КиБ`, ближние deriv целы,
  дальние освобождены, повторный `ensure` перестраивает; закрытие
  документа → `deriv_bytes == 0`.
- Кейс «длинная строка (>64 КБ) не эвиктится»: байты остаются выше
  бюджета — ожидаемо (документировать).

## 6. Документация

- `docs/ARCHITECTURE.md` §3/§4: у wrap и deriv — байтовый бюджет,
  значения, поведение на пределе (estimate / evict), отличие от пула.
- `memo/facts-common.md`: пункт «Бюджет вне пула» — снять «открыто»,
  описать бюджеты и счётчики.
- `audit_alloc_flo_2026-12-07.md` §9 — снять пункт byte-budget.
- Новый план/хендофф — этот файл.

## 7. Что не делать

- Не переносить wrap/deriv в `flo_pool`: derived, evictable, OOM —
  мягкий (аудит §4.3).
- Не считать в бюджете wrap fixed-массивы блоков/Fenwick: без них
  layout не существует; их стоимость — ~O(lines), отдельная строка
  в docs.
- Не звать `brd_oom_report` на деградации: это не отказ памяти.
- Не эвиктить long-line deriv ради бюджета: их оконные карты
  ограничены, а rebuild дорог (аудит §4.3/`BRD_DERIV_EVICT_MAX_BYTES`).
- Не вводить per-line бюджеты/поколения — достаточно document-wide.

## 8. Гейты

Итерации: `./build.sh Debug` + `ctest -L fast`. Конец этапа:
Debug `-LE perf`, DebugAsan, UBSan; perf (`-L perf`) — скан wrap и
evict deriv не должны регрессировать; Windows `gate.bat`; Release — по
указанию.

## 9. Риски и открытые вопросы

1. **Мягкость wrap-бюджета**: видимые строки меряются мимо бюджета,
   поэтому долгий просмотр гигантского файла может превысить 64 МиБ
   на сумму видимых строк. Если замеры покажут проблему — этап A2:
   эвикция переносов строк вне видимой полосы (`brd_wrap_evict(w,
   first_vrow, last_vrow, max_lines)` + вызовы платформ по образцу
   `brd_doc_deriv_evict`). В этап A не входит.
2. **64 МиБ — стартовая величина.** Перед фиксацией прогнать замер:
   документ 1M строк, ширина 20/80, скан до `done`; сравнить
   `brd_wrap_bytes`/`brd_doc_deriv_bytes` с ручным подсчётом.
3. **Deriv: длинные строки.** Если после evict байты выше бюджета
   из-за строк > 64 КБ — принимаем (оконные карты ~O(окно + ориентиры)).
   При необходимости — отдельный cap числа ориентиров на строку.
4. **Счётчик deriv и `mark_record`**: вызовы без doc (через
   `brd_cluster_walk(marks)`) — учесть рост `mark_cap` в месте роста
   (вернуть признак/сделать учёт в обёртке), не тащить doc в структуру.
5. **Windows**: счётчики/бюджеты платформенно-независимы; приёмка —
   gate.bat + прогон новых кейсов.

## 10. Порядок и критерии готовности

1. A: wrap-бюджет + счётчик + latch; тесты; гейты.
2. B: deriv-бюджет + счётчик + evict-условие; тесты; гейты.
3. Замеры 64 МиБ, docs/facts, закрыть пункт аудита.

Готово, когда:
- скан wrap на узкой ширине упирается в бюджет: `bytes <= budget`,
  часть строк остаётся estimate, `done` докладывается; поднятие
  бюджета продолжает скан; reset/width освобождают;
- evict deriv опускает `deriv_bytes` под бюджет, ближние строки целы,
  перестройка работает; закрытие документа обнуляет счётчик;
- ни одна деградация не пишет `brd_oom_report`;
- Debug/ASan/UBSan/perf и Windows `gate.bat` зелёные.

## 11. Статус (08.12)

Этапы A и B реализованы: `BRD_WRAP_BYTES_MAX`/`BRD_DERIV_BYTES_MAX` = 64 МиБ,
счётчики `brd_wrap_bytes`/`brd_doc_deriv_bytes`, latch скана и evict по байтам;
кейсы `byte_budget_*` в `test_brd_wrap`/`test_brd_grid`. Гейты macOS: Debug
68/68, DebugAsan 56/56, UBSan 56/56, perf 2/2.

Замер 64 МиБ выполнен (`tools/probe_wrap_deriv_budget.c`, Release): 1M×30 Б —
512 Б при ширине 80 (однорядные строки без списков) и 38 МиБ при 20; 1M×110 Б
при 20 упирается в 64 МиБ на 932 060 exact строках; deriv 2000×4000 Б — 125 МиБ
до свипа, свип останавливается на 63.99 МиБ (1021 строка); paint с evict раз в
64 строки — пик 68 МиБ (+4 МиБ один интервал). Счётчики совпадают с ручным
`sizeof`-счётом. Риск 2 закрыт, величина фиксируется; риск 1 ограничен
viewport'ом — этап A2 не нужен. Windows `gate.bat` выполнен 08.12
(владелец, другая машина) — этап закрыт, открытых пунктов нет.
