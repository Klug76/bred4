# План: классы блоков + `flo_free_handle` — 2026-12-08

Источник: `audit_alloc_flo_2026-12-07.md` §5.1–5.2, §7 п.1. Цель: пул
сам говорит, что утекло (классы блоков), хэндл становится полноценным
аргументом free, теги проставляются в трёх точках.

## 1. Решение

- `FloBlockKind` (`OTHER`, `LINES`, `GAP`, `UNDO`, `COUNT`) в
  `flo_pool.h`; `uint16_t kind` в `FloHeader` на месте паддинга —
  `sizeof(FloHeader)` остаётся 48, `_Static_assert` уже стережёт
  кратность.
- API: `flo_try_alloc_kind`/`flo_alloc_kind`; старые `flo_try_alloc`/
  `flo_alloc` — обёртки с `OTHER`. `flo_live_state_kind(pool, blocks,
  bytes)` — census по классам; `flo_live_state` остаётся (сумма).
- `flo_free_handle(pool, slot)`: принимает `void **`, проверяет слот и
  делегирует `flo_free(pool, *slot)`; слот обнуляется существующим
  `pool_free_slot`.
- `kind` переживает `flo_realloc` и дефрагментацию: поле в заголовке,
  при move `pool_make_flo_header` получает `hdr->kind`, дефрагментация
  переносит заголовки целиком.
- Теги: `LINES` — массив строк документа (2 сайта alloc в
  `brd_doc_new`/`brd_doc_from_file`), `GAP` — буферы `BrdGap` (2 сайта),
  `UNDO` — payload'ы истории (prepared `flo_try_alloc` и unprepared
  `FLO_ALLOC`).
- Ядро переводится на `flo_free_handle` там, где уже есть `void **`:
  строки, gap-буфер, payload'ы истории.
- `flo_report` печатает разбивку по классам. Exit-census win/mac/tty при
  `live_blocks > 0` добавляет суффикс `(lines X, gap Y, undo Z, other W)`;
  чистая строка `flo exit: 0 live blocks, 0 bytes` не меняется.

## 2. Тесты

- `test_flo_pool`: census по классам (три аллокации, счётчики и байты,
  суммы сходятся с `flo_live_state`), realloc с перемещением сохраняет
  класс, `flo_free_handle` обнуляет слот и уменьшает census.
- `test_brd_doc`: интеграция — новый документ = один `LINES`; активация
  строки добавляет `GAP` и не меняет `LINES`; правка с undo добавляет
  `UNDO`.
- `test_flo_pool_silent` (mode 0) и `test_flo_abort_*` должны собираться:
  новый код без debug-зависимостей.

## 3. Риски

- Смена `FloHeader`: пул создаётся заново в каждом процессе, старых
  блоков с чужим layout нет.
- `flo_free_handle` с NULL/пустым слотом — `FLO_CHECK` в `flo_free`,
  поведение как у misuse (abort).
- Swift-мост: `flo_live_state_kind` принимает два массива `size_t`; в
  `MacSession` — `withUnsafeMutableBufferPointer`.

## 4. Гейты

Итерации: `./build.sh Debug` + `ctest -L fast`. Конец этапа: Debug
`-LE perf`, DebugAsan, UBSan, perf; Windows `gate.bat`; Release — по
указанию.

## 5. Статус (08.12)

Реализовано: `FloBlockKind` + `kind` в `FloHeader`, `flo_try_alloc_kind`/
`flo_alloc_kind`, `flo_live_state_kind`, `flo_free_handle`, разбивка в
`flo_report`, теги LINES/GAP/UNDO, core-сайты переведены на
`flo_free_handle`, exit-census win/mac/tty печатает классы при утечке.
Тесты: `test_flo_pool` (`KindsCensusByClass`, `KindSurvivesReallocMove`,
`FreeHandleClearsSlot`), `test_brd_doc` (`PoolKindsFollowDocumentState`),
Swift-формат — `test_session_mac`. Гейты macOS: Debug 68/68, DebugAsan
56/56, UBSan 56/56, perf 2/2. Windows `gate.bat` — за приёмкой.
