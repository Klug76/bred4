# План M8.5 срез 1: core brd_print — пагинация печати

Дата: 2026-12-01. Контекст: ARCHITECTURE §13 (раскладка файлов),
PLAN M8.5 (срезы), план v3 §2 (контракт), threading-дизайн
`design_print_threading_2026-12-01.md` §5, отчёты Probe A/B. Срез 1 =
`src/core/brd_print.{h,c}` + `tests/test_brd_print.c` — без платформенных
зависимостей (porting rule core).

## 1. Что доказано пробами и зафиксировано проектом

- Печатный job: system вызывает наш source на пуле; страницы = command
  list + `AddPage`; page count нужен **до** показа UI (v3 §7). Срез 1
  даёт core-снапшот раскладки: приватная копия документа + wrap-пагинация
  + API рядов по страницам. Painter (срез 2) рисует `BrdWrapRow` —
  те же структуры, что экран.
- Threading: pool-колбэки читают только layout; правки идут на UI; гонка
  снимается **материализацией** — layout владеет приватной копией байтов
  документа и никогда не трогает исходный `BrdDoc` (threading §5.3,
  «снапшот — локальная копия указателя на входе»).
- Асинхронность построения: снапшот строим до показа UI с токеном отмены
  и прогрессом (threading §6(1): прогресс показывать, если раскладка
  дольше ~300 мс; порог «большого» — **по времени**, не по размеру).

## 2. Контракт `brd_print.h`

Отличия от v3 §2 — два: (а) `create` принимает хуки прогресса/отмены
(§1); (б) явное правило «непечатаемого» документа (пустой контент).
Остальное — как в v3 §2.

```c
/* brd_print.h — C17, no windows.h; porting rule core. */

typedef struct {
    uint32_t columns;       /* content width in cells; >= 1        */
    uint32_t rows_per_page; /* body rows per page (footer excluded); >= 1 */
    uint32_t tab_size;      /* tab stops in cells; >= 1             */
} BrdPrintGeom;

typedef struct {            /* immutable print style (v3 §2)        */
    bool monochrome;        /* default true                         */
    bool page_numbers;      /* default true                         */
} BrdPrintStyle;

typedef struct { uint32_t first, last; } BrdPrintPageRange; /* 1-based; painter-side */

typedef struct BrdPrintLayout BrdPrintLayout; /* owns clone + wrap */

typedef struct {                    /* optional; NULL = no hooks */
    void (*progress)(void *ud, uint64_t rows_done);
    int  (*cancelled)(void *ud);    /* nonzero → abort create     */
} BrdPrintHooks;

/* NULL: invalid args, doc clone failed, cancelled, measure failed.
 * Measures the whole document (exact rows) before returning; safe to
 * call on any thread as long as nobody else touches doc concurrently
 * (production calls it on the UI thread). The layout NEVER touches the
 * source doc again. */
BrdPrintLayout *brd_print_layout_create(BrdDoc *doc,
                                        const BrdPrintGeom *g,
                                        const BrdPrintHooks *hooks);

void     brd_print_layout_destroy(BrdPrintLayout *l);
uint32_t brd_print_content_version(const BrdPrintLayout *l);
/* Total wrapped rows; 0 for an empty document. */
uint64_t brd_print_layout_rows(const BrdPrintLayout *l);
/* ceil(rows / rows_per_page); 0 rows → 0 pages. */
uint64_t brd_print_page_count(const BrdPrintLayout *l);
/* page 1-based, index < rows_per_page; false past the end (last page is
 * partial: ceil-remainder rows only). */
bool     brd_print_row_at(BrdPrintLayout *l, uint64_t page,
                          uint32_t index, BrdWrapRow *out);
```

### 2.1 Пустой документ

«Пустой» = **сумма `brd_doc_line_len()` по всем строкам == 0** (внутренние
байты без EOL). Ловушка: `doc->text_bytes` включает EOL-байты
(«line bytes + EOLs») — `"\n"` даёт text_bytes==1 при нулевом контенте, и
текст «abc\n\n» пуст не становится. Правило: content_bytes == 0 → rows = 0
(страниц нет). Частично пустые документы (есть хоть одна непустая строка)
печатаются как обычно; внутренние пустые строки дают обычные пустые ряды
(«abc\n\n» → строки `abc`, ``, `` → 3 ряда).

## 3. Реализация (`brd_print.c`)

Материализация — через проверенный recovery-путь:

1. `brd_print_layout_create` (вызывается на UI-потоке, без гонок):
   а) валидация `g` (columns/rows_per_page/tab_size ≥ 1);
   б) `blob = brd_doc_snapshot(doc, &len)` (malloc, graceful NULL,
      brd_oom ERROR уже пишет сам snapshot-код);
   в) `clone = brd_doc_from_snapshot(blob, len, doc_pool)`; free(blob);
      NULL → layout NULL. Клон: `doc->file` пере-собран в внутренней форме,
      линии clean, ссылки в `text_buf` клона;
   г) `w = brd_wrap_create()`; `brd_wrap_reset(w, line_count)`;
      `brd_wrap_set_width(w, line_count, g->columns)`;
      `brd_wrap_set_tab_size(w, line_count, g->tab_size)` (порядок: после
      reset, до замера);
   д) полный честный замер: цикл
      `brd_wrap_scan_step(w, clone, LINES_CAP, CLUSTERS_CAP, &done)`
      до `done`; хук `cancelled` между шагами → destroy + NULL;
      `progress(rows_done)` после каждого шага (`rows_done` =
      `brd_wrap_total_rows(w)` — честные промежуточные суммарные ряды,
      пока оценки == 1 ряд/строка, потом растут к точному);
   е) content_bytes-подсчёт пустоты: Σ `brd_doc_line_len(clone, i)` —
      проход вместе с замером (Σ text_len — не text_bytes!);
      content_bytes == 0 → rows считаем 0 (см. §2.1);
   ж) layout хранит: clone, w, captured `content_version`
      (`doc->content_version` **исходника на входе**), rows_total,
      content_bytes, geometry. Иммутабельность: все функции `const`.
2. `brd_print_row_at`: граница `page >= 1 && page <= page_count`,
   `index < rows_per_page`, `vrow = (page-1)*rpp + index < rows_total`
   (последняя страница — остаток ceil; strict, **не** полагаясь на
   clamp `brd_wrap_visual_to_row` — проверка до вызова), затем
   `brd_wrap_visual_to_row(w, clone, (int64_t)vrow, out)`.
3. `brd_print_layout_destroy` (аудит §2.1 — критическая правка):
   `brd_wrap_destroy(w)` + **`brd_doc_close(clone)` +
   `brd_file_close(clone->file)`** — `brd_doc_close` НЕ освобождает
   `doc->file`; layout хранит указатель на clone-file (calloc BrdFile +
   malloc text_buf/line_index во from_snapshot). Контрольный образец
   порядка — `tests/test_brd_snapshot.c` (`brd_file_close(doc->file)`
   после doc). NULL-аргументы во всех трёх — no-op. Срез 2 получит
   accessor байтов клона (`brd_print_layout_line_bytes`), в срезе 1 не
   добавляем (YAGNI).

Тайминги-ожидание: снапшоты recovery пишутся за ~0.5 c на гигантских
документах; полный замер 3.6M-строк через scan_step — бюджет не задаём,
прогресс/отмена обязательны (порог показа прогресса — платформа).

### 3.1 Выбор caps замера

`LINES_CAP = 256` строк/шаг, `CLUSTERS_CAP = 65536` кластеров/шаг (мега-
строки режутся на шаги — хук отмены дёргается между ними). Константы —
`brd_print.c`, платформа их не видит.

## 4. Потоки и память

- Все функции `brd_print` не реентерабельны: платформа сериализует
  (print-мьютекс, threading §5.5). Один layout ← один поток одновременно.
- Клон приватен: UI-поток никогда его не трогает; правки исходного doc
  безопасны (это и есть материализация). `content_version` расхождение
  детектит платформа: `brd_doc_version(doc) != brd_print_content_version(l)`
  → Cancel (threading §5.4: единый токен отмены).
- Память: blob (временный) + clone (на всю задачу) + wrap. Двойная
  память document bytes на время create — осознанно (снапшоты recovery
  ведут себя так же); «отказ» вместо abort: snapshot/from_snapshot —
  malloc-путь с graceful NULL (проверено: `brd_snapshot.c` free+NULL).
- OOM контрактов нет новых: NULL возвращается, ошибки уже залогированы
  (`OOM: malloc brd_snapshot.*`).

## 5. CMake

- `src/core/brd_print.c` — в список `BRED4_CORE_SOURCES` рядом с
  `brd_snapshot.c` (список один: оба объектных цели `bred4_core_objs` /
  `bred4_core_test_objs` различаются только defines; аудит §2.2).
- Тест: `bred4_add_test(test_brd_print)` → `tests/test_brd_print.c`,
  LABELS fast;core, TIMEOUT 120 (шаблон `function(bred4_add_test)`).
- Регистрация в fast-наборе происходит автоматически метками.

## 6. Тесты (`tests/test_brd_print.c`)

Обязательные кейсы (одно название = один кейс; стиль существующих core
тестов — check-функции + счётчик):

1. `empty_doc_zero_pages` — `""` → rows 0, page_count 0, row_at false.
2. `eol_only_lines_zero_pages` — `"\n\n"` (3 строки по 0 байт) → 0.
3. `mixed_eol_lines_print` — `abc\n\n` → строки 3, rows 3, page_count 1
   (rpp 3).
4. `pages_math_exact_remainder` — 7 строк × 1 ряд, rpp 3 → 3 страницы;
   row_at(page3, 0) true, row_at(page3, 1) false; row_at(page4, 0) false.
5. `row_at_maps_wrapped_rows` — колонки малы (напр. 8 клеток), длинная
   ASCII-строка → несколько рядов; для каждого (page, index) `BrdWrapRow`
   совпадает с прямым `brd_wrap_visual_to_row` над эталонным wrap;
   start_byte/end_byte корректны; конец строки на последнем ряду —
   `end_byte == len`.
6. `tab_size_reflected` — строка с табами, tab_size 4 vs 8 → разное число
   рядов при тех же columns.
7. `snapshot_isolated_from_source_edits` — create; правка исходника
   (insert/delete через brd_doc API); `row_at` возвращает байты, которые
   были на момент create (сравнить побайтово строку страницы);
   `content_version(layout)` не изменился.
8. `content_version_matches_source` — version(layout) == doc->content_version
   на входе.
9. `hooks_progress_and_cancel` — progress вызывается ≥ 1 раз с
   монотонными rows_done (≤ final rows); cancelled-хук, вернувший 1 со 2-го
   вызова → create NULL.
10. `invalid_args_null` — NULL doc / NULL geom / columns 0 / rows_per_page
    0 / tab_size 0 → NULL (и повторные create корректны — деградации нет).
11. `multirow_pagination_stress_moderate` — 2000 строк, каждая длиннее
    columns (2–3 ряда), rpp 17 → rows/page_count/checks row_at; время
    кейса < 1 c (fast).
12. `destroy_idempotent_via_null` — NULL передали в destroy — no-op
    (контракт как у brd_wrap_destroy: сверить с ним; если там assert на
    NULL — следовать brd_doc_close: проверить в аудите).

Ожидания по числам (5–6) строятся против прямых вызовов brd_wrap —
не против хардкода (двойная книга).

## 7. Аудит

Проведён (`audit_plan_m8_5_print_core_2026-12-01.md`): 15 предположений
проверено кодом; одна критическая находка (утечка clone-file при destroy,
§2.1 — внесена в §3 п.4), две текстовые правки (один список CORE_SOURCES;
accessor среза 2). Открытым остаётся только painter-политика escapes
(срез 2). Бывшие «открытые вопросы» раздела — закрыты аудитом: clone-отказ
graceful (`from_file`-гвард `flo_avail` → NULL), `total_rows` монотонен
(оценка = 1 ряд ≤ точное), tab клона — дефолт `BRD_TAB_SIZE` (Geom.tab_size
авторитетен), порядок reset → width → tab достаточен, `test_brd_print`
свободен.

## 8. Порядок работ

1. Этот план → аудит (отдельный проход, проверка каждого предположения
   против кода, правка плана).
2. Реализация `brd_print.h/c` + CMake; `build.bat Debug` зелёный.
3. `tests/test_brd_print.c`; `test.bat fast` → зелёный, затем core.
4. Gate (Debug, полный набор при готовности среза), коммит.

Выход среза 1: core-контракт пагинации готов к painter-срезу (A5) без
изменений API.
