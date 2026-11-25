# Handoff: core-хвосты поиска и замены — 25.11.2026

Для мак-линии. Два пункта win-backlog (`audit_backlog_2026-11-23.md`
§1.2/§1.3) оказались не win-задачами, а core: их одинаково платят win, tty
и mac. Автор предложил начать на mac, где есть сборка ядра, полный ctest и
бенчи. Win-линия на `5d738c5`; по этим пунктам кода не менялось.

Порядок, который предлагается: **сначала профиль** (A0) — вопрос «нужен ли
кеш» решается числами, а не спором; затем дешёвые фиксы (A1/A2, B0); кеш
(A3) — только если профиль покажет; multi-line replace (B1/B2) — отдельным
этапом, сначала только замена, потом паттерн.

## 1. Инвентарь

- **Поиск.** `brd_find_search` (`src/core/brd_search.c:389-444`) за один
  проход отдаёт хит + `BrdFindStats {total, rank}`; `search_sink`
  (`:355-375`) никогда не останавливается — total требует полного прохода.
  `scan_doc` (`:262-305`) уже умеет останавливаться по `false` от sink.
  `brd_find_collect`/`_capped` (`:476`, `brd_search.h:72-80`).
- **Состояние поиска.** `es_find_run` (`brd_edit_state.c:5606-5645`) —
  проход, при wrap ещё один (`:5628`); `brd_edit_find` (`:5647`),
  `brd_edit_find_live` (`:5677`); поля `find_hit/find_total/find_rank/
  find_hit_version` (`brd_edit_state.h:66-71`); `brd_edit_find_state`
  (`:5708`) — путь перерисовки, без скана, «fresh» по `content_version`.
- **Потребители.** win: `win_edit_find`/`_live`/`_count`
  (`win_edit_edit.c:560/598/628`), live-дебаунс 150 мс (`win_find.c:69`),
  Replace All — count-проход (`win_find.c:551`) + второй collect
  (`win_edit_edit.c:820`). tty: `tty_prompt.c:434/438/441`, replace-all
  собирает **один** массив (`:610`) и отдаёт в `:583`. mac:
  `FindController.swift:74/81/130/174`; replace-all —
  `EditState+Editing.swift:515`.
- **Замена.** `brd_doc_replace_matches` (`brd_doc_series.c:263`) и
  `apply_replace_series`/`apply_series_common` (`:110+`); payload —
  `u32 count, u32 rep_len`, quads `{row, col_before, old_len, new_len,
  col_after}`, rep, old-байты (`:14-27`); пересобираются gap'ы только
  затронутых строк, **число строк не меняется**; undo/redo живут в
  пространствах `col_before`/`col_after`. `brd_doc.h:415` требует «`rep`
  без EOL», но проверки нет. Bulk-механика для структурных правок уже
  есть: `brd_doc_delete_range` (`brd_doc.h:374`) и `brd_doc_insert_block`
  (`:382`, paste fast-path, один хвостовой copy); ops
  `BRD_OP_DELETE_RANGE`/`INSERT_RANGE` (`brd_history.h:91/94`).
- **Замеры.** `archive/memo-full-2026-10-31d.md:42` (Debug,
  `FLO_DEBUG_MODE=0`): `brd_find_search` 10 МБ / 455 903 совпадения —
  **92 мс**; replace-all 10 МБ / 455k + undo — **2.3 с**; memmem 2.3 МБ
  minified — 0.79 мс. Release не мерился; данные старше Q1-диапазона.
- **Бенч.** `bench_search` (`tests/bench_search.c`, CMake `:1033-1041`)
  собирается на всех платформах: `FindSearch10MB` (генератор 10 МБ),
  `Replace.All10MB`, memmem по `assets/perf/sample_minified.js` (2.3 МБ).
  Сборка Release — `./build.sh Release` → `build/Release/bench_search`.

## 2. A. Total/rank: профиль, затем дешёвые фиксы, кеш последним

### A0. Профилирование (обязательный go/no-go)

- Release, не Debug. Ассеты: 2.3 МБ minified, 10 МБ генератор, плюс
  синтетический лог 20 МБ (строки ~100 Б); типичный исходник ≤1 МБ — для
  масштаба.
- Сценарии по отдельности: набор 10 символов (10 проходов), F3 ×20
  вперёд, Shift+F3 ×20, wrap-переход, счётчик после правки, Replace All
  с 1k/100k/455k (count и collect отдельно), Q1-диапазон.
- Порог: клавиша/навигация ≤ ~16–30 мс. Если 10 МБ в Release даёт
  10–20 мс — кеш не нужен, закрываем пункт числами в memo. Если 50+
  мс — действуем.
- Числа записать в `memo/log-macos.md` + `memo/facts-common.md`
  (порог/ассеты), чтобы win-линия не мерила заново.

### A1. Дешёвые фиксы (S, не зависят от A0)

- **Win-side, не для мака:** `Replace All` сейчас делает count-проход и
  второй collect. Достаточно собрать массив один раз, взять `count` из
  него для подтверждения и передать тот же массив в
  `brd_doc_replace_matches`. Это правка win-обвязки, ядро не трогается.
- Для tty/mac при желании: `brd_find_count` без массива (счётчик без
  malloc'а всего списка) — тривиальная обёртка над `collect_impl` с
  `out_matches = NULL`; но это всё равно полный проход, выигрыш только
  по памяти.

### A2. Early-exit без total (S/M)

- `search_sink` возвращает `false` после первого подходящего хита
  (вперёд) / после хита (назад, если total не нужен); `scan_doc` уже
  чтит `false`.
- API: либо `brd_find_next(doc, q, from, backward, hit)` без stats,
  либо флаг `want_total` в `BrdFindQuery`/`brd_edit_find`. Второй вариант
  затрагивает всех потребителей; предпочтительнее отдельная функция,
  чтобы старый контракт не поехал.
- Счётчик: если total не считался, UI показывает «N of ?» до отдельного
  idle-прохода (или до нажатия Enter). Это UX-решение автора (§6).
- Backward всё равно сканирует до хита (обычно от каретки), но не после;
  rank известен из индекса.
- Q1-диапазон — тот же путь.

### A3. Кеш совпадений (M) — только если A0 оправдал

- Ключ: `(pattern bytes+len, flags, range.active/row0/col0/row1/col1,
  content_version)`. Значение: `total` + массив `BrdFindMatch`
  (сортированный, не перекрывающийся — как выдаёт `collect`).
- Ранг = позиция первого матча ≥ (from_row, from_col) (lower_bound по
  (row,col)); total = длина массива. Навигация/счётчик/replace-all
  переиспользуют массив, прохода нет.
- Где хранить: отдельный `BrdFindCache` в ядре, которым владеет
  платформа/сессия; **не** встраивать в `BrdDoc` (layout-чурн для
  Swift/бриджей). Разделять между панелями split'а: кеш на документ, а
  не на `BrdEditState`, иначе 455k матчей × 12 Б ≈ 5.5 МБ на панель.
- Инвалидация: `content_version`, смена документа, смена
  pattern/flags/range. OOM и cap: матчи сверх лимита (например, 100k)
  не хранить — total сохранить, навигацию откатить на скан; лимит
  зафиксировать в facts.
- Кеш **не** помогает live-набору (паттерн меняется на каждое нажатие).
  Если болит именно набор на 10+ МБ — это A2 (deferred total) или
  бюджетный инкрементальный скан по таймеру, а не кеш.
- Тест на эквивалентность: результаты с кешем и без — байт-в-байт
  (хиты, total, rank) на одном документе, включая правку между
  запросами.

## 3. B. Multi-line replace

### B0. Guard (S, сделать независимо)

`brd_doc_replace_matches` не проверяет «`rep` без EOL», а
`brd_sesc_sanitize_external` сохраняет `\n` (`brd_sesc.c:206-246`).
Сегодня спасает только однострочное поле ввода; вызов из кода вставит
`\n` внутрь gap строки. Добавить `memchr(rep, '\n', rep_len)` → false
(и такой же guard в `brd_doc_replace_spans`, если он принимает
произвольные байты).

### B1. Замена с переводами строк при однострочном паттерне (M)

- `Replace One` уже умеет multi-line `rep`: win идёт через
  `brd_doc_delete_fwd` + `brd_doc_insert_external_bytes`
  (`win_edit_edit.c:730-770`), вставка с `\n` режет строки. Дыра —
  только `Replace All`.
- Требование M1 (`PLAN.md:296/321`): не N × delete+insert (каждый
  вставляет хвост), а один bulk: собрать все матчи → пересобрать
  затронутый диапазон строк в новом блоке пула → swap `BrdLine[]`.
  Ориентир по цене swap — 11/29/59 мс на 1M/2.5M/5M строк.
- Новый op (рабочее имя `BRD_OP_REPLACE_BLOCK`): payload хранит старые
  и новые строки диапазона в piece-формате `DELETE_RANGE`/`INSERT_RANGE`
  (u32 piece count, per piece u32 len + bytes + u8 Eol), либо два
  piece-блоба; undo восстанавливает строки байт-в-байт, redo —
  применяет новые. `series_validate`-аналог: сверить старые байты
  перед применением.
- Матчи отсортированы и не перекрываются: матчи одной/соседних строк
  собираются в один run; для run считается новый набор строк (возможны
  и склейка, и разделение); строки вне run не трогаются.
- Не забыть при swap: `escapes_sub/add` (счётчики escape'ов),
  `brd_doc_touch_content_range`, `cells_bump`, `deriv_forget`/grid
  invalidation, `BRD_LF_ACTIVE|CELLS_STALE|DERIV_STALE`, один
  `content_version`, одна undo-запись.
- Каретка/выделение: у серии это quads `col_after`; для multi-line нужен
  явный ремап (каретка после замены — по первому матчу/по концу run).
  Решение и тест обязательны: win ждёт `BrdEditInfo` для `after_edit`.
- `BRD_OP_REPLACE_SPANS` делит payload с `REPLACE_SERIES` — его не
  ломать; проще новый op, чем расширять существующий.

### B2. Паттерн с переводами строк (M/L, отдельно)

- `scan_doc`/`line_next` построчные: паттерн с `\n` не найдётся никогда.
  До реализации — guard в `matcher_init`: `\n` в pattern → false
  (виджет скажет «no results» осознанно, а не молча).
- Реализация: потоковый матчер по последовательным строкам (внутренние
  байты + `\n`), с Q1-диапазоном, `whole_word` через границы строк,
  total/rank. Семантика EOL — только `\n` (внутренняя форма уже
  нормализована).
- UI: win/tty — однострочные поля; mac — `NSTextField`. Ввод
  многострочного паттерна/замены — решение автора (§6): Ctrl+Enter в
  поле, всплывающий мини-редактор или escape-соглашение.

## 4. Тесты

- `test_brd_search`: эквивалентность early-exit/кеша полному проходу
  (хиты, total, rank), инвалидация по `content_version`, Q1-диапазон,
  cap/OOM.
- `test_edit_state`: `find_total` неизвестен до idle-прохода; freshness
  `brd_edit_find_state` не врёт после правки.
- `test_brd_doc`: `REPLACE_BLOCK` — undo/redo байт-в-байт (одна
  undo-запись), multi-line rep, склейка/разделение строк, escape'ы,
  каретка; guard B0.
- `test_brd_doc_stress` (slow): замена с `\n` на мега-строках — один
  swap, без N × memmove; прогнать вручную.
- Hermetic: без ФС, без окон; `test_hermetic` зелёный. Perf-числа — в
  memo, не в ctest.

## 5. Гейты и порядок

1. A0: `./build.sh Release` → `build/Release/bench_search` (+ сценарии);
   числа в memo; решение по A3.
2. A1/A2 (если берём) + тесты: `cmake --build build` → `ctest -LE perf`
   (база 55/55), отдельно `test_brd_search`, `test_edit_state`,
   `fs_policy`, `test_hermetic`.
3. B0: одна правка + тест; можно вместе с A1.
4. B1/B2: отдельный этап, после core-гейта; `test_brd_doc`,
   `test_brd_doc_stress` (slow, вручную).
5. После мержа в win: pull → `build.bat Debug` → `test.bat fast` →
   `gate.bat`; при core-правках — ещё `build.bat DebugAsan` +
   `test.bat full Asan`; Release — по указанию.

## 6. Решения автора

1. Счётчик на больших документах: точный сразу (тогда early-exit не
   спасает набор) или «N of ?» до idle-прохода?
2. Кеш: лимит матчей/память; общий на документ для двух панелей — ок?
3. Multi-line: сначала только замена при однострочном паттерне (B1),
   паттерн позже (B2)? Или обе части сразу?
4. Ввод multi-line замены: Ctrl+Enter, мини-редактор, `\n`-соглашение?
5. Undo Replace All с multi-line: одна запись (требование M1) —
   подтверждаем?

## 7. Что вернуть win-линии

- Короткий handoff: какие API появились/изменились, как считается total
  при early-exit, что с кешем (владение, лимиты), новый op и его
  ограничения.
- Win-обвязка после этого: reuse collect в Replace All (A1, можно
  сделать сразу — правка только win); `want_total` для F3; кеш в
  `win_edit_find/_live/_count`; UI multi-line замены; тесты
  `test_edit_win32`/`test_find_win32` (+ perf `Edit.Mega*`).
