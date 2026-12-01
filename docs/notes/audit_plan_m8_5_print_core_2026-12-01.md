# Аудит плана: M8.5 срез 1 (core brd_print)

Дата: 2026-12-01. Объект: `plan_m8_5_print_core_2026-12-01.md`. Метод:
каждое предположение плана проверено чтением кода
(`brd_snapshot.c`, `brd_doc.c/h`, `brd_wrap.c/h`, `CMakeLists.txt`,
`tests/`). Итог: план принимается с **тремя правками** (критическая —
утечка file при destroy).

## 1. Подтверждено кодом

| # | Предположение плана | Проверка |
|---|---|---|
| 1 | Clone-отказ graceful: `brd_doc_from_snapshot` не абортится на нехватке пула | ✅ построение `BrdFile` — calloc/malloc → `free`+NULL; doc-массив через `brd_doc_from_file`, у которого отказ-гвард `flo_avail` (`brd_doc.from_file.guard` → `brd_oom_report` → `free(doc)` → NULL) |
| 2 | `brd_doc_snapshot` — malloc-путь | ✅ malloc + `brd_oom_report("malloc", "brd_snapshot.write", …)` → NULL |
| 3 | `brd_wrap_destroy(NULL)` — no-op | ✅ `if (!w) return;` |
| 4 | `brd_doc_close(NULL)` — no-op | ✅ `if (!doc) return;` |
| 5 | `text_bytes` включает EOL | ✅ «Cached total size (line bytes + EOLs)» + `from_file`: `doc->text_bytes = file->text_len` — пустая одна строка `"\n"`: text_len=1 при нулевом контенте — план прав (считать Σ `brd_doc_line_len`) |
| 6 | Клон не сохраняет `doc->tab_size` исходника | ✅ `brd_doc_from_file` ставит `doc->tab_size = BRD_TAB_SIZE` (дефолт); снапшот несёт только encoding/BOM/EOL — `Geom.tab_size` авторитетен; клетки клона стартуют `BRD_CELLS_UNKNOWN` (пересчёт под новый tab при замере) |
| 7 | `visual_to_row` клампит вне диапазона | ✅ header: «Out-of-range rows clamp» — строгая предварительная проверка `vrow < rows_total` в `row_at` обязательна (в плане есть) |
| 8 | Монотонность `total_rows` при scan_step | ✅ оценка строки = 1 ряд, точное ≥ 1; после reset total = line_count, растёт; `brd_wrap_create` → calloc (0), поэтому порядок reset → set_width → set_tab обязателен и достаточен (оба сеттера лишь переоценивают) |
| 9 | scan_step caps | ✅ header: «at most `lines_cap` lines and at most `clusters_cap` clusters (0 = no in-line limit)» — план 256/65536 корректен, мега-строки чанкуются |
| 10 | Регистрация теста | ✅ `function(bred4_add_test)` — `tests/<name>.c` + VMEM, линки `bred4_core_test`, LABELS `fast;core`, TIMEOUT 120; имя `test_brd_print` свободно |
| 11 | Список core-источников | ✅ **один список** `BRED4_CORE_SOURCES` (строки ~100–132) используется и `bred4_core_objs`, и `bred4_core_test_objs` (FLO_DEBUG_MODE различие пер-целью) — `brd_print.c` добавляется один раз |
| 12 | `brd_doc_line_len` доступна | ✅ (`uint32_t brd_doc_line_len(BrdDoc*, int)`) |
| 13 | Проверка правок исходника тестом 7 | ✅ `brd_doc_touch_content` — единственная точка bump; правки идут через неё; клона они не касаются |
| 14 | `brd_doc_from_snapshot` сохраняет paste_eol/is_mixed | ✅ (не критично для печати) |
| 15 | `brd_doc_close` НЕ освобождает `doc->file` | ❌ **находка, см. §2.1** |

## 2. Правки плана

### 2.1 Критическая: destroy должен освобождать и file клона

`brd_doc_close` освобождает линии, history, lex, diag, scratch и сам doc —
**`doc->file` не трогает** (контракт: владелец платформа). У снапшот-клона
файл выделен `brd_doc_from_snapshot` (`calloc BrdFile` + `malloc text_buf
+ line_index`). Тест `test_brd_snapshot.c` делает ровно это:
`brd_file_close(doc->file)` после `brd_doc_close`. Правка плана: layout
хранит указатель на clone-file; destroy = `brd_wrap_destroy(w)` +
`brd_doc_close(clone)` + `brd_file_close(clone->file)` (порядок: doc
раньше file — линии ссылаются text_buf file'а, doc_close текст не читает,
но flo-освобождения линий происходят до освобождения буфера; контрольный
пример — `test_brd_snapshot.c:89,98`).

### 2.2 Уточнение: один список CORE_SOURCES

План §5 говорил «в оба core-списка» — фактически список один
(`BRED4_CORE_SOURCES`, объектные цели различаются только defines). Правка
текстовая.

### 2.3 Дополнение: accessor байтов — потребность среза 2

Painter'у (срез 2) нужны байты ряда/строки из клона: в срезе 1 добавить
заготовку не делаем (YAGNI), но PLAN M8.5 срез 2 должен явно включить
`brd_print_layout_line_bytes(l, line)`-подобный accessor над клоном
(brd_doc_line_bytes приватен). Отметка в плане среза 1 — пункт «выход на
срез 2».

### 2.4 Незакрытые (выходят за срез — не правки)

- Lex-клон: `brd_doc_from_file` lex не attaches (plain) — печать lex не
  нужна; escape-байты U+DCxx идут в клона как есть (внутренняя форма);
  painter-политика escape — тема среза 2 (в плане среза 1 замечание уже есть).
- `brd_doc_verify(doc, "load")` в конце from_file — debug цепочка; в тестах
  (FLO_DEBUG_MODE=2) выполняется всегда — ок, это бесплатная проверка клона.

## 3. Вердикт

План допускает реализацию после внесения правки §2.1 (обязательная),
§2.2/§2.3 (текстовые). Гонка-безопасность среза 1 (клон + иммутабельность)
аргументирована; контракт не противоречит v3 §2 с двумя явно
зафиксированными расширениями (hooks; пустота по Σ text_len).
