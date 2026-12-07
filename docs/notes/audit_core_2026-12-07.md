# Аудит core — 2026-12-07

**Область.** `src/core` целиком: 38,7 тыс. строк рукописного C17
(20,7 тыс. — верхний уровень, 8,0 тыс. — `lex/`, 6,3 тыс. — `diag/`)
плюс 210 тыс. строк сгенерированных лексерных таблиц. Код не менялся.

**Метод.** Карта модулей и include-графа (fan-in/fan-out, циклы,
заголовочный граф), чтение центральных типов и публичных API, разбор
инвариантов мутаций и undo, проверка путей ошибок/OOM, сверка
платформенных вызовов core, история churn, прогон метрик сложности
(длина/ветвление функций), тестовые гейты и прошлые аудиты
(`audit_2026-11-04`, `audit_2026-11-14`, `pool_budget.md`).

**Коротко.** Ядро остаётся чистым C17 и очень хорошо покрыто тестами;
слои в заголовках ацикличны, контракты подробно задокументированы.
Главные проблемы — не крупные решения, а три вещи:

1. **Арифметическая хрупкость путей Replace All** — 32-битные суммы
   результата могут переполниться раньше, чем пул успеет отказать;
   это не «теоретический» overflow, а перезапись кучи на достижимом
   пользовательском сценарии.
2. **Два «божественных» узла** — `BrdEditState` (6,5 тыс. строк,
   43 поля, 34 секции в одном TU) и в меньшей степени `BrdDoc`
   (39 полей, в нём же шесть фоновых state machine'ов). Это уже
   замедляет правки и делает инварианты неявными.
3. **Протокол `BrdEditInfo` без тега** — одна и та же 96-байтная
   структура интерпретируется шестью модулями; набор bool-флагов
   может быть противоречивым, и каждый потребитель решает это по-своему.

Ниже — доказательства, приоритеты и предложения. P1 — стоит чинить
до следующего крупного этапа; P2 — архитектурный долг; P3 — гигиена.

---

## 1. Карта и метрики

| Модуль | LOC | Роль | Замечание |
|---|---:|---|---|
| `brd_edit_state.c` + `.h` | 6486 + 564 | машина правки: каретка, движение, block/axis, clipboard/paste, find, wrap, persist | god object; ≈239 определений функций, 34 секции, 43 поля состояния |
| `brd_doc.c` + `brd_doc_{series,block,undo}.c` | 2180 + 476 + 579 + 553 | хранение строк, примитивы правки, series/block replace, undo | после разреза 11-04 стал лучше, но `BrdDoc` остался хабом из 39 полей |
| `brd_grid.c` + `brd_deriv.c` | 612 + 300 | кластерная карта, cell↔byte, bounded-обходы | cohesive |
| `brd_wrap.c` | 1533 | Fenwick-раскладка wrap, фон-скан | cohesive, сложная |
| `brd_search.c` | 897 | Two-Way поиск, Unicode fold, collect | cohesive |
| `brd_lex/*` (рукописно) | ~8 000 | Pike-VM, B-сканер, row-store | сложность изолирована, golden-тесты сильные |
| `lex/types/*` | 210 654 | сгенерированные таблицы/блобы | не читать, не править руками |
| `diag/*` | 6 263 | JSON/HTML/XML/CSS/CSV/SV/Tcl-валидаторы | complexity islands, не god API |
| `brd_print*` | 658 | снимок + пагинация + строки печати | контракт потоков задокументирован |
| persist/IO (`file`, `save`, `snapshot`, `mru`, `ini`, `sesc`, `clip`, `gap`, `flo_pool`) | ~4 300 | кодеки, форматы, пул | зрелые, с сильными round-trip-тестами |

Публичный API: ~550 объявлений в заголовках, из них 76 —
`brd_edit_state.h`, 58 — `brd_doc.h`. Для «notepad» это много, но
большая часть — модульные сервисы (`ini`, `mru`, `schema`, `lex_vm`).

**Зависимости.** `brd_edit_state.c` включает 14 модулей, `brd_doc.c` —
13. Заголовочный граф ацикличен, но в реализациях есть двусторонние
связи: `brd_doc.c` включает `brd_grid.h`/`brd_lex.h`/`brd_diag.h`,
а `brd_grid.h`/`brd_lex.h` включают `brd_doc.h`. Это не ошибка
линковки, но признак отсутствия формального направления слоёв.

---

## 2. God-объекты

### 2.1. `BrdEditState` — главный god object

`src/core/brd_edit_state.h:44-97` — 43 поля: view, wrap-раскладка,
goal, stream/block-якоря, drag, bracket-кэш, wrap-anchor, undo-seal,
find-hit/total/rank, reload-anchor, clipboard-EOL, флаги фокуса и env.
`src/core/brd_edit_state.c` — 6486 строк, ≈239 определений, 34 секции:

```
block selection 3430-4925   clipboard 4926-5320   paste 5321-5577
find            5578-6006   movement   956-1398  wrap    95-300/729-955
transactions    1753-2234   mouse     2355-2800  deletes 2801-3019
undo            3020-3201   commands  3256-3380  persist 6051-6306
```

Это не «одна функция делает всё»: секции внутри cohesive. Проблема —
**единый TU и единая разделяемая структура**: любая подсистема читает
и пишет любые поля, границ нет. Файл вырос с ~3100 строк при T1
(20.11) до 6486 за две с половиной недели — темп говорит сам за себя.
`brd_edit_move` — 320 строк/81 ветвление, `es_paste_ex` — 221/34,
`es_block_paste_rows` — 168/30.

**Рекомендация.** Разрезать TU по доменам, как уже сделано с
`brd_doc` (механический шаг, без смены API):
`brd_edit_move.c`, `brd_edit_block.c`, `brd_edit_clip.c`,
`brd_edit_find.c`, `brd_edit_persist.c`, `brd_edit_wrap.c`,
`brd_edit_core.c` (typing/txn/commands/lifecycle) + приватный
`brd_edit_state_internal.h`. Структуру можно оставить, но поля
сгруппировать в именованные подструктуры (`BrdEditFindState`,
`BrdEditPersistAnchor`, `BrdEditWrapAnchor`) — тогда владение полями
видно по типу. Полная декомпозиция состояния — уже этап L, после
стабилизации фич.

### 2.2. `BrdDoc` — центральный хаб, а не «бог» в чистом виде

`src/core/brd_doc.h:160-212` — 39 полей. В одном типе:

- идентичность/хранилище: `doc_id`, `file`, `pool`, `lines_handle`,
  `line_count`;
- версии/dirty: `content_version`, `saved_state_id`, `has_saved`;
- метрики/escape: `escape_count`, `tab_size`, `indent_mode`;
- фон max-cells: `max_cells`, `max_cells_row`, `max_scan_*` (6 полей);
- deriv-эвикция: `deriv_count`, `deriv_evict_row`;
- история: `hist` (по значению);
- EOL/paste: `paste_eol`, `is_mixed_eol`;
- scratch-кэш: 6 полей;
- lex: `lex`, `lex_gen`, `lex_valid_to`, `lex_scan_*`, `lex_off` (8);
- diag: `diag`;
- кэш размера текста: 2 поля.

Сам документ — естественно центральный объект; но шесть фоновых
процессов (max-cells, deriv-эвикция, lex-скан, scratch, text_bytes,
diag) живут прямо в нём. Кроме того, `BrdDoc` полностью публичен:
платформы пишут `doc->paste_eol` напрямую
(`win_session.c:360,422,439`, `tty_app.c:190`, `MacSession.swift:88`),
хотя для `tab_size`/`indent_mode` сеттеры есть. `content_version`
по комментарию `brd_doc.h:32-36` «bumped only by
brd_doc_touch_content()», но реально пишут ещё `_at`/`_range` и
`brd_print.c:94`; комментарий врёт.

**Рекомендация.** Сгруппировать поля: `BrdCellsScan`, `BrdScratch`,
`BrdLexState`, `BrdDocSizes` и перенести их машины в `brd_grid.c`/
`brd_lex.c` (они уже реализуют поведение). `paste_eol` — через
`brd_doc_set_paste_eol()` с валидацией. Полная непрозрачность
`BrdDoc` (pimpl) слишком инвазивна: платформы читают `line_count`,
`content_version`, `tab_size`, `max_cells` в 18 файлах.

### 2.3. Complexity islands, не god-объекты

`BrdDiag` (~40 внутренних полей, 991 + 1473 строк) и `BrdLex`
(~30 полей, 8 тыс. рукописных строк) — «острова сложности».
`markup_scan` — 606 строк/138 ветвлений, `scan_base` —
390/89, `brd_diag_message` — 114/55. Это не публичные god-объекты
(структуры непрозрачны), но точки, где цена правки высока.
Golden-тесты и property-тесты сильные; дробить стоит только при
реальной правке соответствующего валидатора.

### 2.4. `BrdEditInfo` — «union без тега»

`brd_doc.h:104-151` — 96 байт, 20 полей, из которых одновременно
смысл имеют разные наборы:

- `is_range` + `delta_rows`/`delta_cols`/`split_col`;
- `is_line_prefix` + `line_deltas`;
- `is_series` + `series`/`series_count`/`series_undo`;
- `is_block` + `block_runs`/`block_run_count`/`block_undo`;
- `range_len_known` + `range_old_len`/`range_new_len`;
- `next` — цепочка шагов.

Структуру интерпретируют шесть модулей: `brd_view.c` (mapping точки),
`brd_edit_state.c` (wrap-note), `brd_doc.c`, `brd_doc_undo.c`,
`brd_doc_series.c`, `brd_doc_block.c`. Тегов нет, валидатора нет:
комбинация `is_block && is_series` или `is_range` без `split_col`
компилируется и в каждом потребителе трактуется по-своему (порядок
веток в `es_wrap_note_edit_one` отличается от порядка в
`apply_edit_point`). Это идеальная среда для «тихой» рассинхронизации
каретки/wrap между панелями.

**Рекомендация.** Ввести явный `BrdEditKind` (или C-union с тегом),
конструкторы `brd_ei_single/range/series/block/prefix` и
debug-валидатор `brd_ei_validate` перед `on_doc_note`. Это также
даст место для проверки `line_deltas/series/block_runs` на границы
(сейчас это сырые указатели в пул, живущие только до конца callback).

---

## 3. Хрупкость

### P1-1. Replace All: 32-битное переполнение результата → перезапись кучи

**Где.** `src/core/brd_doc_series.c:157` (`uint32_t removed, added`),
`:165` (`out_len = cur_len - removed + added`), `:167`
(`brd_malloc(out_len)`), `:199-203` (копирование `new_len` каждого
спана). Валидация `:61-108` считает `new_total` в `uint32_t` и для
REPLACE_SERIES (общая строка замены) не сверяет его ни с чем.
`brd_doc_replace_matches` (`:263-360`) проверяет только размер
payload'а, но не размер **результата**.

**Сценарий.** Одна строка ~1,1 МБ из `a`; Find `a` → ~1,1 млн
совпадений; Replace All с 4-килобайтной заменой (Win-поле замены
ограничено `FIND_TEXT_MAX 1024` WCHAR, 4-байтовые UTF-8 символы дают
~4,09 КБ; у mac лимита нет). `added ≈ 1,1·10^6 · 4092 ≈ 4,5 ГБ`,
`uint32_t` переполняется; `out_len` становится маленьким;
`brd_malloc` выделяет мало; цикл копирует ~4,5 ГБ в этот буфер.
Пул сюда ещё не пришёл — падение происходит в `memcpy` до
`brd_gap_create`. На ASan это heap-buffer-overflow; в Release —
порча кучи.

Тот же класс арифметики есть в `row_delta`
(`brd_doc_series.c:320,425`, `int32_t`) — при результате >2 ГБ
`col_after` для undo станет неверным; в `brd_doc_replace_block`
аналогичная сумма защищена проверкой `need > UINT32_MAX`
(`brd_doc_block.c:434-437`), в series — нет.

**Что делать.**
1. В `brd_doc_replace_matches`/`replace_spans` считать результат
   в `uint64_t` (`doc_text_bytes - Σold + count·rep_len`) и
   отклонять до мутации при превышении явного `BRD_MAX_DOC_SIZE`
   (например, 256 МБ, как `BRD_MAX_FILE_SIZE`, либо бюджет пула).
2. В `apply_series_common` — `uint64_t removed/added/out_len`,
   проверка `out_len <= UINT32_MAX` перед `brd_malloc`.
3. Проверить `payload_len <= UINT32_MAX` в `replace_matches`
   (сейчас есть только в `replace_spans`).
4. Тест: 50 тыс. совпадений × 100 КБ замены (логический результат
   ~5 ГБ, payload ~1 МБ) должен вернуть `false`, не трогая документ.
5. Тот же предел — для `brd_doc_insert_block`/paste, если редактор
   не должен расти выше `BRD_MAX_FILE_SIZE`.

Оценка: S–M (0,5–1 день с тестами).

### P1-2. Пул: фатальное исчерпание + неограниченный undo

**Где.** `src/core/flo_pool.h:73-76` — исчерпание пула фатально
(`abort()` после `brd_oom_report`, `flo_pool.c:410-417`). Загрузка
документа проверяет `flo_avail` (`brd_doc.c:754-761`,
`win_main.c:593`), но **правки — нет**. История undo растёт без
тримминга (`brd_history.c:99-134`), payload'ы живут в пуле до
закрытия документа/потери redo-хвоста. `docs/notes/pool_budget.md`
§3.2/§3.4 фиксирует это как открытую проблему; с 20.10 закрыты
только OOM-лог и мега-строчные аллокации.

**Сценарий.** Файл ~100 МБ (около 1 млн строк): массив строк ~40 МБ, активированные
строки/гэпы — ещё десятки МБ; каждое «выделить всё → удалить»
оставляет payload ~100 МБ в пуле. Несколько таких операций на
512-МБ пуле — и процесс падает; несохранённые правки теряются
(восстановление — только последний debounce-снимок). Это не
«экзотика»: replace-all и большие удаления — штатные команды.

**Что делать.**
1. Тримминг старейших undo-групп по водяной марке
   `flo_avail(pool)` (оценка `pool_budget.md` — 1–2 дня) + тост
   «старое undo потеряно».
2. Пост-правовой лимит размера документа с тостом вместо `abort`.
3. При исчерпании — детерминированный лог + recovery-снимок перед
   `abort` (по возможности).
4. Расширить OOM-инъекции на wrap/grid/edit_state (сейчас
   `brd_alloc_fail_at` покрывает только `brd_doc`/`gap`/`history`).

Оценка: M (1,5–2,5 дня).

### P2-1. Публичное мутабельное состояние обходится платформами

`BrdView`/`BrdEditState`/`BrdDoc` полностью определены в публичных
заголовках. Win/mac используют core-команды, но TTY пишет поля
напрямую: `tty_keys.c:263-292` копирует `show_invisibles`,
`overwrite`, `vspace`, `sel_*`, `blk_*`, `anchor_row/col` вручную;
`:653-692` реализует word/line-выделение мыши **в обход**
`brd_edit_click(WORD/LINE)`; `brd_view_set_stream` вызывается из
платформы. Следствие — вторая, непроверенная реализация тех же
жестов; правка семантики в core (affinity, banchor, goal,
wrap-поведение) в TTY не доедет. Win тоже дублирует кодек
selection snapshot: `win_edit_view.c:482-537` повторяет
`brd_edit_state.c:1409-1465`, хотя есть `brd_edit_sel_snap`
(`brd_edit_state.h:357`).

**Что делать.** Перевести TTY на `brd_edit_click`/`drag_to` и
`brd_edit_copy_view_from`; win — на `brd_edit_sel_snap`. Поля
`anchor_*`/`banchor_*`/`drag_mode`/`find_*`/`reload_*` убрать из
публичного заголовка (приватный internal header + accessors).
Оценка: M (1–2 дня, после P1).

### P2-2. Двойная конвенция viewport (`cells` vs `cells + 1`)

`BrdEditViewport.cells` по контракту — «visible cells (win
visible_cells = floor+1)» (`brd_edit_state.h:20-23`); reveal/clamp
используют `cells-1` (`brd_edit_state.c:601-604,672-677`), а ширина
wrap — `max(16, cells)` (`:103`). Win и mac заводят **два**
viewport'а (`win_edit_internal.h:139-143`, `EditState.swift:259-268`)
и передают floor в wrap, floor+1 в reveal. TTY передаёт один и тот
же `a->vp[i]` (`tty_app.c:241-244`) и в `brd_edit_wrap_sync`, и в
`finish_caret`/`move`/`clamp`; `vp.cells = cols - gutter` — это floor.
По контракту reveal ждёт floor+1: каретка в последней видимой клетке
считается «за краем» и горизонтальный скролл срабатывает на клетку
раньше. Тестами правый край редактора в TTY не покрыт (единственный
`MinibufferScrollsLongInput` — про минибуфер).

**Что делать.** Либо `BrdEditViewport` получает два явных поля
(`view_cells`/`layout_cells`) и named-конструкторы, либо
`brd_edit_set_wrap`/`wrap_sync` принимают ширину отдельным
параметром. Заодно добавить TTY-тест «каретка в последней колонке не
скроллит». Оценка: S (0,5–1 день).

### P2-3. `BrdLineBytes` — заимствование на один вызов, 82 места

`brd_doc.h:252-258`: вид умирает от любого `brd_doc_*`/`flo_pool`
вызова; scratch один на документ. В core 82 вызова
`brd_doc_line_bytes`, 71 сохранение в локальную `BrdLineBytes`.
Опасен не только use-after-move (его ловит ASan), но и тихая
подмена: два вида на разные строки в одном scope — второй вызов
перезаписывает scratch первого, память валидна, данные чужие.
Компилятор не помогает; контракт держится комментарием. Плюс
`brd_doc_validate(const BrdDoc*)`/`recount_escapes` кастуют const и
меняют scratch/паркуют gap (`brd_doc.c:943-965`) — «константный»
аудит на деле мутирует документ.

Уже есть неиспользуемый `flo_is_ptr_in_area` (`flo_pool.h:134`) —
готовый шов для debug-проверки «src не указывает в пул» в
`brd_doc_insert_bytes`/`insert_block`/`history_push`.

**Что делать.** (а) debug-assert на pool-диапазон в точках вставки;
(б) `BrdLineBytes` с generation/borrow-токеном или явный
`brd_doc_line_copy`; (в) убрать const-обман: `brd_doc_validate`
принимает `BrdDoc*` либо получает внутренний mutable-путь.
Оценка: S (0,5–1 день) для (а)+(в); (б) — M.

### P2-4. Глобальное состояние при печати вне UI-потока

`brd_print.h:21-25` разрешает создание/уничтожение layout'а на
разных потоках. Создание вызывает `brd_doc_from_snapshot` →
`brd_doc_from_file` → `++g_doc_id` (`brd_doc.c:691`), а также
`brd_lex_attach_ex` → `brd_lex_vm_grammar` с ленивым глобальным
кэшем `g_state[BRD_LANG_COUNT]`/`g_grammar[]`
(`brd_lex_vm_blob.c:82-83,659-676`) без атомиков. Покраска страниц
на пуле читает/пишет глобальные счётчики fast-path'ов
(`brd_lex_vm.c:32-42`, только Debug) и может идти одновременно с
отрисовкой UI. Сейчас win создаёт layout на UI-потоке
(`win_print.cpp`, `ensure_layout`), поэтому активной гонки нет, но
API этого не требует; при переносе создания в пул — UB и возможные
коллизии `doc_id` (кэши видов ключуются по нему).

**Что делать.** `g_doc_id` — `_Atomic uint32_t`; кэш грамматик —
`call_once`/мьютекс; счётчики — per-`BrdLex` или выключить в
production; в `brd_print.h` явно записать «создание сериализуется с
UI-документами» либо сделать его потокобезопасным. Оценка: S
(0,5–1 день).

### P2-5. Неоднородная модель ошибок

Два контракта: пул — фатальный (`flo_pool.h:73`), malloc —
graceful `false` (`brd_doc.h:338-345`). Между ними:

- `brd_wrap_*` при OOM оставляет оценку/старую раскладку и
  возвращает `bool`; `es_wrap_note_edit` игнорирует результаты
  `brd_wrap_lines_inserted/removed/split/merge/reset`
  (`brd_edit_state.c:1559,1584,1590,1605,1609,1651,1653`).
  Финальный diff по `line_count` лечит счётчик, но брейки строк
  могут остаться чужими до фонового скана;
- OOM-инъекции покрывают doc/gap/history (28 вхождений
  `brd_alloc_fail_at`), но не wrap/grid/edit_state/clipboard;
- `brd_search` смешивает «нет совпадений», «плохой паттерн» и OOM
  в одном `false`.

**Что делать.** Таблица «модуль → политика (fatal / NULL / статус)»
в `ARCHITECTURE.md`; для wrap — pre-reserve до мутации либо явный
`layout_invalid` + повтор из таймера; расширить инъекции на
layout-кэши. Оценка: M.

### P2-6. Нет формального контроля слоёв

`core_pure` (`tests/check_core_pure.cmake`) ищет только
`windows.h`/`winbase.h`/`intrin.h`. Направление зависимостей не
проверяется: `brd_doc.c` знает grid/lex/diag, `brd_lex.h` включает
`brd_doc.h`, `brd_view.h` — `brd_wrap.h`/`brd_series.h`. Заголовки
ацикличны, но новая связь «сервис → ядро» пройдёт молча.

**Что делать.** Policy-тест по образцу `fs_policy`: allowlist рёбер
между модулями (с текущим графом как baseline) + запрет новых
циклов в `.c` include'ах. Дёшево и ловит дрейф. Оценка: S (0,5 дня).

### P3 (гигиена и наблюдаемость)

- **Static asserts.** `BrdLine` = 32 Б, `BrdOpSelSnap` = 52,
  `BrdEditInfo` = 96, header снимка = 32 — всё держится
  комментариями; единственный `_Static_assert` в core —
  `flo_pool.c:90`. Добавить проверки размера/offsetof.
- **Find-кэши.** `find_hit`/`find_total` проверяют только
  `content_version`, а `BrdFindCountCache` — ещё и `doc_id`
  (`brd_edit_state.c:5580-5590`). Добавить `doc_id` и в hit/total
  (дешёвая защита от смены документа в обход `swap_doc`).
- **`brd_edit_text` и undo-гранулярность.** Mac оборачивает
  многосимвольный chunk в `brd_doc_begin_group_range`
  (`EditState+Editing.swift:28-45`), win получает WM_CHAR по
  символу; новая платформа, вызвав `brd_edit_text` на строке,
  получит N undo-записей. Нужен grouped-вариант или явный контракт.
- **`BrdView` shallow copy.** `wrap_state` — borrowed; копия по
  значению несёт этот указатель. `win_edit_get_view` вручную
  обнуляет его после конверсии вида (`win_edit_ctl.c:563-581`),
  но тип этого не требует — новый snapshot-потребитель может
  унести указатель на чужую раскладку. `BrdViewPersist` —
  правильный тип для снимка; стоит запретить копирование
  live-view или явно обнулять borrowed-поля.
- **Процессные глобалы-настройки.** `brd_width_set_ambiwidth`
  (`brd_width.c:15`), `brd_lex_set_doc_max` (`brd_lex.c:16`),
  `brd_deriv_debug_set_watermark` (`brd_deriv.c:37`) — на процесс,
  не на документ; `brd_width_set_ambiwidth` зовёт TTY в рантайме.
  Для будущих mixed-target сценариев — `BrdCoreConfig` или
  явный test-only заголовок.
- **Документация.** `brd_doc.h:32-36` («bumped only by
  brd_doc_touch_content»), `brd_print.c:48-55` («doc_close frees
  it» — не освобождает), `ARCHITECTURE.md` §11 (55 тестов против
  63 в дереве) — примеры расхождений; после аудита стоит пройтись.
- **Тест-гейты.** 63 записи ctest, `test_edit_state` — 173 кейса,
  replay-корпус 54 тыс. строк; это сильная база. Но нет UBSan
  (только ASan), нет fuzz/soak decode→edit→save→reload (P3.6c),
  CI-триггеры выключены (workflow_dispatch), Release-приложение
  собирается с `FLO_DEBUG_MODE=0` (проверки инвариантов — no-op).
  Дешёвый шаг: `-fsanitize=undefined` рядом с ASan.

---

## 4. Архитектурные наблюдения

1. **Сознательный перф-долг.** `content_version` — единый грубый
   ключ: любая правка инвалидирует все row-кэши и `BrdDeriv`-карты
   (`brd_doc.h:32-36`, `brd_deriv.h:58`). Для v1 это принято
   (архитектура §5), но на больших файлах per-line epoch — главный
   рычаг. Не дефект, но важно помнить при профилировании.
2. **Три конвертера byte↔cell.** `brd_doc_snap_col`/
   `brd_doc_col_step` (doc), `brd_grid_cell_of_col`/
   `brd_grid_col_step` (grid, windowed) и
   `brd_wrap_byte_cell`/`cell_col`/`snap_byte` (wrap). Правило
   середины кластера одно, но вызывающий обязан выбрать конвертер;
   тесты `byte_cell_matches_grid`/`wrap_snap_matches_grid` есть —
   это смягчает риск, но API можно сузить.
3. **Дублирование платформенных реализаций.** Кроме TTY-выделения
   и win-снапшота: mac `insertText` вручную группирует chunk,
   tty `mouse_select_words` — своя логика; `brd_edit_click` уже
   умеет WORD/LINE. Это не «мертвый код», а расходящиеся семантики;
   при правке core-жестов нужно чинить два-три места.
4. **Один TU — одна политика.** `brd_edit_state.c` смешивает
   policy-решения (что считать жестом, как группировать undo,
   когда seal'ить) и механику; вынос policy в таблицы/команды
   уменьшил бы ветвление `brd_edit_move` (81 ветка) и
   `es_paste_ex` (34).
5. **Хорошая новость.** Разрез `brd_doc` (11-04) сработал:
   `apply_op` теперь один на undo/redo, series/block атомарны
   (все аллокации до первой мутации), payload'ы проходят
   validate. Это правильный образец для разреза
   `brd_edit_state`.

---

## 5. Что сделано хорошо

- **Чистое ядро.** C17 без `windows.h`; `core_pure` и `fs_policy` —
  ctest'ы; платформенные обёртки тонкие.
- **Кодек.** UTF-8 + surrogateescape, byte-exact round-trip,
  UTF-16 orphan handling, аудит; тесты codec/codepage сильные.
- **Пул.** Двойные указатели, `back_ptr` до memmove, debug-режимы,
  self-test, leak report; предупреждение «не отдавать `*handle` в
  ОС» и аккуратное перечитывание handle почти везде.
- **Модель строк.** Один `BrdLine[]`, ленивая активация gap,
  per-line EOL, zero-copy чистых строк, инкрементальные cells.
- **Wrap.** Fenwick/блочная структура, EST→EXACT, realignment по
  старым брейкам, property-тесты random edits/split/merge.
- **Undo.** Range-аннотации, selection snapshots, state id для
  dirty, OOM-атомарность, replay-корпус из реальной истории.
- **Наблюдаемость.** OOM-хук, `flo exit`, QPC-проф, crash-стек,
  walk-stats — редкая по качеству база.
- **Документация.** ARCHITECTURE/PLAN/memo/handoff фиксируют не
  только «как», но и отвергнутые альтернативы.

---

## 6. Порядок работ

| # | Работа | Приоритет | Оценка |
|---|---|---|---|
| 1 | Guard результата Replace All (uint64 + `BRD_MAX_DOC_SIZE`) + тест | P1 | S |
| 2 | Тримминг undo по водяной марке пула + тост; пост-правовой лимит | P1 | M |
| 3 | TTY viewport: floor+1 для reveal/clamp + тест правого края | P2 | S |
| 4 | `brd_edit_state.c` разрезать по доменам + private header | P2 | M |
| 5 | `BrdEditInfo` — тег/конструкторы/debug-валидатор | P2 | M |
| 6 | TTY/win на core-жесты и `brd_edit_sel_snap`; скрыть поля состояния | P2 | M |
| 7 | `BrdDoc`: подструктуры сканов/scratch/lex; `set_paste_eol` | P2 | M |
| 8 | Атомики для `g_doc_id`/grammar-кэша; per-lex счётчики | P2 | S |
| 9 | Debug-проверка pool-pointer в insert; const-честный аудит | P2 | S |
| 10 | Policy-тест слоёв; `_Static_assert` на размеры | P3 | S |
| 11 | UBSan-гейт + soak/fuzz decode→edit→save→reload | P3 | M |
| 12 | Документация: контракты `content_version`, `BrdDoc`, счётчики тестов | P3 | S |

**Граница «не делать сейчас».** Полная декомпозиция
`BrdEditState` на подструктуры и pimpl для `BrdDoc` — это L-работы
с высоким churn; сначала P1-фиксы и механический разрез TU. Если
темп роста `brd_edit_state.c` сохранится (≈1,3 тыс. строк в неделю),
подструктуры станут обязательными до v1.
