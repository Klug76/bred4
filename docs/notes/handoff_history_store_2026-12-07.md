# Handoff: хранилище undo/redo (`BrdHistory`)

Дата: 2026-12-07. База: `main` после `881a0ef` (Windows: Debug/Release/
DebugAsan 64/64, тосты и trim+retry уже влиты). Документ самодостаточен:
его можно передать другой машине/сессии. Правлен по аудиту
`audit_plan_history_store_2026-12-07.md` (B1–B4, D1–D6, N1–N6).

Статус 2026-12-07: этапы A и B реализованы на mac (Debug 65/65,
DebugAsan 53/53, UBSan 53/53, perf 2/2); приёмка Windows — по
`win_accept_history_store_2026-12-07.md`.

## 1. Контекст

- A′ (fallible pool + prepare/commit) и тосты при отказе правок сделаны.
  `BrdHistory` — последняя неограниченная truth-аллокация вне пула.
- Аудит аллокаций:
  `docs/notes/audit_alloc_flo_2026-12-07.md` (§4.1 — история),
  `docs/notes/audit_plan_toasts_2026-12-07.md`.
- Обсуждение отдельного flo-пула для undo/redo: **монолитный массив
  `BrdUndoOp` в отдельный пул не переносим** — большой блок будет
  двигаться дефрагментацией целиком. Меняем форму хранения (cap +
  chunked); пул для чанков не нужен (§6).

## 2. Проблема в цифрах

- `sizeof(BrdUndoOp) = 200` Б (проверено на x86_64/arm64); 104 из них —
  два `BrdOpSelSnap` по 52 Б.
- `HIST_CAP_INIT = 64`, рост удвоением, `trim`/`discard_redo` capacity
  не уменьшают.
- 1 048 576 записей = **200 МиБ malloc**; payload'ы по 1 байту в пуле —
  ~64 МиБ (48 Б заголовок + 8 Б данные + 8 Б слот).
- `payload_bytes` считает только `text_len` (1 МиБ), массив записей не
  виден ни `doc_budget_pool`, ни `flo_avail`, ни `flo exit`.
- Trim до 10 000 записей оставляет capacity 1 048 576 → те же 200 МиБ.
  Undo до низа + новая правка сбрасывает redo-tail (`count = pos`) без
  trim — capacity остаётся и там.
- Saved baseline/open group могут запретить trim → рост продолжается до
  реального malloc-OOM (сейчас это graceful `false` + тост, но без
  внятного предела).
- **Открытый файл до первого сохранения в сессии не тримится вовсе**:
  `brd_doc_mark_loaded` ставит `saved_state_id = 0`, а
  `brd_doc_trim_history` при `saved_pos == 0` возвращает 0
  (`brd_doc.c:102–114`, тест `TrimHistoryKeepsPositionZeroSavedBaseline`).
  Сохранение в состоянии base даёт то же.
- Cross-reclaim: payload'ы лежат в пуле документа, поэтому trim истории
  освобождает место и помогает правке при давлении пула. Это поведение
  надо сохранить.

## 3. Принятые решения

1. **Payload'ы остаются в пуле документа.** Cross-reclaim важнее
   изоляции бюджетов; отдельный пул для payload'ов не делаем.
2. **Этап A — политика, не хранение (S): cap в байтах, учёт, отчёт,
   тост.** Массив остаётся монолитом; сжатие/down-realloc в A не делаем —
   это одноразовая механика, её заменяет этап B.
3. **Этап B — хранение (M): chunked store.** Убирает монолитный
   `realloc`/`memmove` и возвращает память по чанкам.
4. **Cap-trim не останавливается на saved baseline.** При cap режутся и
   группы до baseline: иначе для открытого несохранённого файла cap
   превращается в «только чтение». Dirty остаётся `true` сам — id
   состояний не повторяются, сохранённое состояние недостижимо. Отказ
   остаётся только там, где мешает открытая группа. Trim по давлению пула
   правило baseline сохраняет как было.
5. Отдельного flo-пула для чанков (бывший этап C) не делаем (§6).
6. Новый отчёт об отказе: source `"history"`, kind
   `BRD_OOM_KIND_HISTORY`, текст «Undo history limit reached; the edit
   was not applied.» (Win/TTY/mac). После решения 4 отказ — защитительный
   путь; отдельный kind оставлен для честности (решение 07.12: пока
   оставляем; экономия — мапить `history` в `MEMORY`).

## 4. Этап A (S): cap + учёт + отчёт

### 4.1 Модель

- Новая константа `BRD_HIST_BYTES_MAX` (стартово **32 МиБ**); в
  `BrdHistory` — `uint64_t max_bytes`. **Дефолт ставит
  `brd_history_init`**: автономный `BrdHistory` (`HistFixture`) не
  проходит через `brd_doc_new`. Debug-переопределение —
  `brd_doc_debug_set_history_cap(doc, bytes)`, без нового параметра у
  `brd_doc_debug_set_budget` (9 тестовых сайтов).
- Хранилище само отвечает, влезают ли записи, геометрия в `brd_doc` не
  утечёт: `bool brd_history_fits(const BrdHistory *h, int extra)` — в A
  `pos + extra <= max_bytes / sizeof(BrdUndoOp)`, в B переопределяется по
  чанкам.
- `uint64_t brd_history_heap_bytes(const BrdHistory *h)` — в A
  `capacity * sizeof(BrdUndoOp)`, в B чанки + таблица. Тесты и критерии
  утверждают байты, а не `capacity`.
- `hist_grow_min` — страховка cap: `need > max_bytes / sizeof(BrdUndoOp)`
  → `brd_oom_report("history", "brd_history.grow_ops.cap", ...)` и false
  (отказ без отчёта — молчаливый отказ). Рост — циклом, старт не выше
  cap (иначе debug cap ниже 12.8 КБ нарушается первым же ростом):
  `nc = capacity ? capacity : min(HIST_CAP_INIT, cap_entries);
  while (nc < need) nc = min(nc * 2, cap_entries);` (`brd_history_reserve`
  публичен с любым `n`).

### 4.2 Бюджет перед prepare

- Helper `hist_cut_limit(BrdDoc *doc, bool respect_saved)` — граница
  реза: открытая группа, при `respect_saved` ещё и saved baseline
  (`brd_doc.c:95–121`). `brd_doc_trim_history` зовёт его с `true`.
- Новый `doc_hist_budget(BrdDoc *doc, int n)`:
  1. `brd_history_fits(h, n)` — ok;
  2. иначе граница группы `cut >= pos + n - cap_entries`, не дальше
     `hist_cut_limit(doc, false)`;
  3. такого `cut` нет — отчёт
     `brd_oom_report("history", "brd_doc.history.cap", ...)` и false
     **без trim**; иначе `brd_history_trim_to(pool, h, cut)`.
- Вызывать в `doc_hist_prepare_plan` до `brd_history_prepare_plan` — одна
  обёртка закрывает всех 13 вызывающих. К этому моменту может быть
  сделана активация строки — содержимое не меняется, это допустимо.
- Preflight рядом с `doc_budget_pool` не нужен: после решения 4 отказ
  достижим только при открытой группе размером с cap.

### 4.3 Commit-путь и мёртвый API

- Production ходит только через `doc_hist_prepare_plan` →
  `brd_history_push_plan`. Неподготовленный API после A′ в проде мёртв:
  `brd_history_push` — около 70 вызовов, все в `test_brd_history.c`;
  `push_merge`/`push_enter` — только тесты;
  `brd_history_push_prefix`, `push_replace_series`, `push_replace_spans`,
  `push_replace_block` не имеют ни одной ссылки — удалить.
- В `hist_push_commit` для план-пути (`prep != NULL`) рост массива —
  нарушение инварианта: `brd_oom_report("api",
  "brd_history.push_plan.unreserved", ...)` + `abort()` (как
  `hist_prep_mismatch`), вместо `hist_grow_or_abort`. `hist_grow_or_abort`
  остаётся только у unprepared-push и описан в `brd_history.h` как
  test-only: при cap он завершает процесс, тесты истории не пушат за cap
  без `brd_history_reserve`.
- Массив в commit-фазе не двигается и не аллоцируется — как сейчас.

### 4.4 Тост

- `brd_oom.c`: `oom_classify("history")` → `BRD_OOM_KIND_HISTORY`.
- Win `win_edit_note_failure` (тернарник), TTY `tty_app_note_edit_failure`
  и mac `showEditFailure` (`else if`) — добавить ветку: без неё Win
  покажет «Not enough memory», TTY и mac — ничего. Контракт `brd_oom.h`
  обновить.
- Тесты: `test_brd_oom` (kind), платформенные по одному кейсу (через
  debug cap).

### 4.5 Тесты A

- `test_brd_history`: фикстура без правок остаётся зелёной (дефолт cap в
  `brd_history_init`); cap 64 КиБ: `brd_history_reserve` за cap → false,
  отчёт `history`, `pos` не меняется, `brd_history_heap_bytes <= cap`;
  OOM-инъекция роста (`ReserveRefusesGrowthAtCapacity`) остаётся.
- `test_brd_doc`: debug cap; sealed-вставки до cap → старшие группы
  срезаются, `heap_bytes <= cap`, правка проходит.
- **Pathful-документ** (`brd_doc_mark_loaded`, `saved_state_id == 0`):
  cap-trim режет, правка проходит, после полного undo `brd_edit_dirty`
  остаётся `true`.
- **Отказ атомарен**: открытая группа во весь cap → правка отклонена,
  содержимое и история не изменились, `unrecovered_since` = `HISTORY`.
- `DocPoolPressure.TrimRetryCompletesEdit`,
  `TrimHistoryStopsAtSavedBaseline`,
  `TrimHistoryKeepsPositionZeroSavedBaseline` остаются зелёными: правило
  baseline для trim по давлению пула не менялось.

## 5. Этап B (M): chunked store

### 5.1 Форма

```c
#define HIST_CHUNK_OPS 1024          /* 1024 * 200 = 204 800 Б */

typedef struct {
    BrdUndoOp op[HIST_CHUNK_OPS];
} BrdHistChunk;

typedef struct {
    BrdHistChunk **chunks;   /* malloc'd table of pointers */
    int chunk_count;
    int head;                /* logical 0 = chunks[0].op[head] */
    /* count, pos, state_seq, payload_bytes, group_* — как сейчас */
} BrdHistory;
```

- Физический индекс: `chunk = (head + i) / HIST_CHUNK_OPS`,
  `slot = (head + i) % HIST_CHUNK_OPS`.
- Accessor `BrdUndoOp *brd_history_op(BrdHistory *h, int i)` и
  `brd_history_top(h)` (запись на `pos - 1`). Прямых обращений в core 37
  строк: `brd_history.c` 24, `brd_doc.c` 9, `brd_doc_undo.c` 1,
  `brd_doc_series.c` 2, `brd_doc_block.c` 1; `top` закрывает 8 сайтов
  «запись на `pos - 1`» — 7 post-push фиксапов в commit-фазах и
  `brd_doc_state_id`.
- **Тесты:** `tests/test_brd_history.c` — 49 строк с `h->ops[…]`
  (429–1007) и 2 с `h->capacity` (74, 84); перевести на accessor,
  проверки capacity — на `brd_history_heap_bytes`. Остальные тесты
  трогают только `hist.count/pos/payload_bytes`, платформа `hist.ops` не
  читает.
- `brd_history_op` возвращает указатель; он стабилен, пока жив чанк.
  Чанки не двигаются, двигается только таблица указателей.

### 5.2 Рост/trim/возврат памяти

- Ёмкость: `chunk_count * HIST_CHUNK_OPS - head`. `brd_history_fits(h,
  extra)`: чанков на `head + pos + extra` не больше
  `BRD_HIST_BYTES_MAX / sizeof(BrdHistChunk)` — при 32 МиБ это 163 чанка,
  165 888 записей минус `head` (167 772 этапа A не сохраняется, поэтому
  cap выражен в байтах).
- Reserve: если `pos + n > ёмкость` — добавить чанки; пустая таблица при
  первом reserve. Чанк — `brd_calloc`, таблица — `brd_realloc` (шов
  `brd_alloc`: иначе OOM-sweep и отказ роста перестают существовать);
  отказ → false + отчёт `malloc`.
- Trim (`cut`): `head += cut; count -= cut; pos -= cut;` — **данные не
  двигаются**. Пока `head >= HIST_CHUNK_OPS`: освободить `chunks[0]`,
  сдвинуть таблицу (при cap ≤ 163 указателя), `head -= HIST_CHUNK_OPS`.
- Возврат памяти — только освобождением, без аллокаций, поэтому легален
  и в commit-фазе: головные чанки — в trim; пустые хвостовые — в момент
  дропа redo-tail (`hist_push_commit`, `discard_redo`), это единственный
  путь, которым хвост пустеет. При `count == 0` освободить всё и сбросить
  `head`. Политики «`count <= capacity/4`» нет.
- `discard_redo` / coalescing / push — через accessor, без изменений
  логики.
- `brd_history_free` освобождает все чанки и таблицу.

### 5.3 Почему так лучше

- Trim не копирует массив; максимум — сдвиг таблицы указателей.
- Указатели на оставшиеся записи не инвалидируются trim'ом (удаляются
  только целые головные чанки).
- Бюджет точный: `chunk_count * 204 800`, без capacity-хвоста (таблица — O(чанков), в бюджет не входит).
- Монолитный `realloc` на десятки МиБ исчезает.
- Чанк фиксированного размера и не растёт — дефрагментация не нужна,
  поэтому и отдельный пул не нужен.
- Крупные блоки malloc возвращает ОС при освобождении (200 КиБ выше
  mmap-threshold glibc 128 КиБ).

### 5.4 Тесты B

- Границы (на уровне `brd_history`, дешево): записи 1023/1024/1025; trim
  через границу чанка; повторный рост после trim (head > 0); coalescing в
  предыдущий чанк; undo/redo через чанки; redo tail; free без утечек
  (`brd_history_heap_bytes == 0` после `brd_history_free`,
  `flo_live_state` doc pool).
- Возврат памяти: после trim и после undo до низа + правки
  `heap_bytes` падает.
- Все тесты A сохраняются; добавить проверку, что после trim оставшиеся
  записи читаются корректно.

## 6. Отдельный flo-пул для чанков (бывший этап C) — не делать

- Чанки фиксированного размера, не растут и освобождаются с концов:
  дефрагментация и компакция пула им ничего не дают, а жёсткий предел
  даёт учёт по байтам (§4.1).
- Цена: второй жизненный цикл пула на документ (ленивое создание, destroy
  в `brd_doc_close`, `flo_pool_create_like`, 163 тестовых сайта создания
  документов), ~11 МиБ VA static-слотов на 64 МиБ.
- Ценз вместо пула: `brd_history_heap_bytes == 0` после
  `brd_history_free` в тестах закрытия. Триггер на пересмотр — профиль,
  показывающий заметный malloc-трафик чанков.

## 7. Что не делать

- Не переносить монолитный `BrdHistory.ops` в отдельный/общий flo-пул:
  дефрагментация большого блока дороже, чем malloc.
- Не переносить payload'ы в отдельный пул: теряется cross-reclaim при
  давлении doc pool.
- Не делать down-realloc монолита в A: `max(HIST_CAP_INIT, count)` даёт
  нулевой запас ровно после trim по давлению пула, путь «undo → правка»
  не видит, а в B код выбрасывается.
- Не держать политику trim в `brd_history`: она в `brd_doc`.
- Не менять `payload_bytes` семантику (это только payload'ы); новые
  байты — отдельный счётчик.

## 8. Документация и факты

- `docs/ARCHITECTURE.md` §3: абзац о бюджете истории и chunked store.
- `memo/facts-common.md`: убрать `BrdHistory.ops` из «Открыто», описать
  cap/chunked.
- `docs/PLAN.md:42` («undo без лимита») и `:1161` («Undo-история не
  тримится») устарели.
- `brd_history.h`: контракт `brd_history_push` (test-only), описание
  `brd_history_fits`/`brd_history_heap_bytes`.
- `docs/notes/plan_toasts...` не трогать.
- Новый план/хендофф — этот файл.

## 9. Гейты

Итерации: `./build.sh Debug`; `build.bat Debug`; быстрый набор.
Конец этапа:
- mac: `./build.sh Debug` + `ctest --test-dir build -LE perf` (Debug),
  `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf`,
  `./build.sh UBSan` + `ctest --test-dir build/UBSan -LE perf`;
- Windows: `gate.bat` (Debug + perf); Release — только по указанию;
- перф-сэмпл «правка на cap» (label `perf`, non-blocking) — доказательство
  A→B;
- приёмка на Windows после вливания mac-серии —
  `docs/notes/win_accept_history_store_2026-12-07.md` (gate.bat, тост
  HISTORY, замер первого чанка, перф, затем пауза);
- `test_hermetic` обязателен; `bred4.exe` не запускать без разрешения.

## 10. Риски и открытые вопросы

1. **Потеря «undo до сохранения».** После cap-трима за baseline вернуться
   к clean через undo нельзя до следующего сохранения; dirty честно
   остаётся `true`. Ожидаемо для редактора с ограниченной историей.
2. **Текст тоста / kind.** Отказ достижим только при открытой группе
   размером с cap → в проде практически не виден; тест — через debug cap.
3. **Cap 32 МиБ** — стартовая величина. После этапа A замерить типичные
   сценарии и при необходимости вынести в настройку.
4. **Указатели на записи.** В A массив двигают `hist_grow_min` и
   `trim_to`; в B чанки не двигаются, но освобождаются. Правило: не держать
   `BrdUndoOp *` через reserve/trim/free. В текущем коде такого нет:
   `apply_op` работает с копией, post-push фиксапы живут до следующего
   вызова пула.
5. **Тесты с прямым `h->ops`** — 49 строк в `test_brd_history.c`, на B
   перевести на accessor.
6. **A до B: `memmove` ~33 МБ на новую запись на cap.** Решение 07.12:
   A и B идут одной серией, заплатка «резать с запасом» не делается.
7. **Первый чанк — 200 КиБ.** Замер Windows (§2.2 приёмки): `calloc`
   819 200 Б даёт +804 КиБ private и working set — чанк коммитится и
   обнуляется целиком. Решение 08.12: `HIST_CHUNK_OPS` = 1024
   (204 800 Б, ~200 КиБ на окно с историей); на macOS/Linux страницы
   подключаются лениво.

## 11. Порядок и критерии готовности

1. A: cap в байтах + `fits`/`heap_bytes` + `doc_hist_budget` + отчёт
   `history` + инвариант commit-пути + удаление мёртвых обёрток + kind
   `HISTORY`; тесты; гейты.
2. B: chunked store; accessor'ы; перенос тестов; возврат памяти
   освобождением чанков; тесты границ; перф-сэмпл; гейты.
3. Обновить факты/архитектуру, закрыть пункт в аудите.

Готово для A, когда:
- `brd_history_heap_bytes` не превышает cap при тысячах sealed-правок;
- cap-trim режет историю у pathful-документа с `saved_state_id == 0`,
  правка проходит, dirty после полного undo остаётся `true`;
- отказ (открытая группа во весь cap) атомарен — не меняется ни
  содержимое, ни история — и даёт `HISTORY`;
- `test_brd_history` зелёный без правок фикстуры; `DocPoolPressure` и
  trim-тесты по пулу зелёные;
- Debug/ASan/UBSan и Windows `gate.bat` зелёные.

Готово для B, когда:
- trim не делает `memmove` записей; после trim и после undo до низа +
  правки `heap_bytes` падает;
- тесты границ чанка зелёные, ASan чист;
- перф-сэмпл «правка на cap» показывает разницу с A.
