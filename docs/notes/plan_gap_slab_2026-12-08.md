# План: slab для `BrdGap` ctrl — 2026-12-08

Источник: `audit_alloc_flo_2026-12-07.md` §4.2 (почему не co-location),
§7 п.5, таблица §5. Задача: убрать malloc/free на каждую активацию
строки, не меняя инвариант «`BrdGap` ctrl неподвижен».

## 1. Решение

- `BrdGapSlab` в `brd_gap.h`: страницы ~4 КиБ (`BRD_GAP_SLAB_SLOTS`
  вычисляется из `sizeof(BrdGap)`), freelist, `live`, `bytes`.
  Свободный слот хранит ссылку списка в собственной памяти
  (`BrdGapSlot` — union `BrdGap`/`BrdGapSlot *`), поэтому размер ctrl
  не растёт.
- Владелец — `BrdDoc` (встроенное поле рядом с `pool`): gap'ы
  принадлежат строкам документа, у каждого документа свой пул и своя
  жизнь; print-клон получает свой slab через `brd_doc_from_file`.
- `brd_gap_create`/`_parts`/`destroy` получают `BrdGapSlab *`. Буфер
  остаётся в `flo_pool`; ctrl по-прежнему не двигается, инварианты
  `insert_range` («ctrl stable across pool ops») не меняются.
- Страница выделяется `brd_malloc` — шов OOM (`brd_alloc_fail_at`)
  сохраняется, сайт отчёта `brd_gap.slab_page`. Взятие слота из
  freelist infallible; отказ страницы или буфера пула → `create`
  возвращает NULL, правка абортится как раньше.
- Страницы освобождаются целиком в `brd_doc_close` после обхода строк;
  страницы не возвращаются при опустошении (принято аудитом §4.2).

## 2. Точки правки

- `brd_gap.h/.c`: типы, init/release, доступ `brd_gap_slab_bytes`/
  `brd_gap_slab_live` для тестов и логов; сигнатуры create/destroy.
- `brd_doc.h`: поле `BrdGapSlab gap_slab`.
- `brd_doc.c`: init в `brd_doc_new` и `brd_doc_from_file`; release в
  `brd_doc_close`; `activate_line`, `split_line_prepare`,
  `split_line_abort`/`insert_range_abort` (получают `BrdDoc *`),
  `insert_range_prepare`, `merge_lines_commit`, `delete_range_commit`,
  `brd_doc_indent_range`.
- `brd_doc_block.c` (`apply_replace_block`), `brd_doc_series.c`
  (`apply_series_common`).
- Тесты: `test_brd_gap` (slab в фикстуре; standalone pool-failure —
  локальный slab), `probe_pool_prepare.c`.

## 3. Тесты

- reuse: 1000 циклов create/destroy → одна страница, `live == 0`,
  `bytes` не растёт;
- рост: `SLOTS + 1` одновременных gap → две страницы;
- release: после `brd_gap_slab_release` счётчики нулевые (страницы
  освобождены);
- OOM-шов: `brd_alloc_fail_at(1)` на первый `create` → NULL, slab
  пуст; существующие sweep-тесты (`test_brd_doc`, `test_edit_state`)
  ординал-агностичны и проверяют атомарность;
- существующие CRT-diff тесты (Windows) ловят утечку страниц при
  close.

## 4. Риски

- Двойной destroy теперь портит freelist (раньше — double free);
  контракт владения не меняется.
- Пик одновременных gap — prepared block replace (N строк): страницы
  живут до close, память ≈ N·24 Б. Принято.
- Правок API ~40 вызовов, механические; `BrdGap *` остаётся
  неподвижным, поэтому логика prepare/commit не трогается.

## 5. Гейты

Итерации: `./build.sh Debug` + `ctest -L fast`. Конец этапа: Debug
`-LE perf`, DebugAsan, UBSan, perf; Windows `gate.bat`; Release — по
указанию. Перф: активация строки не должна регрессировать
(`DocPerf*`/`test_perf_mac_strict`).

## 6. Статус (08.12)

Реализовано: `BrdGapSlab` (`brd_gap.h/.c`), поле в `BrdDoc`, init в
`brd_doc_new`/`brd_doc_from_file`, release в `brd_doc_close`, все
call-site'ы doc-слоя и тестов переведены на slab; `insert_range_abort`/
`split_line_abort` получают `BrdDoc *`. Новые кейсы `test_brd_gap`:
`slab_reuses_slots`, `slab_grows_when_all_slots_are_live`,
`slab_release_resets_state`; pool-failure проверяет `live == 0`.
Гейты macOS: Debug 68/68, DebugAsan 56/56, UBSan 56/56, perf 2/2.
Windows `gate.bat` — за приёмкой.
