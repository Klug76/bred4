# Handoff: хранилище undo/redo (`BrdHistory`)

Дата: 2026-12-07. База: `main` после `881a0ef` (Windows: Debug/Release/
DebugAsan 64/64, тосты и trim+retry уже влиты). Документ самодостаточен:
его можно передать другой машине/сессии.

## 1. Контекст

- A′ (fallible pool + prepare/commit) и тосты при отказе правок сделаны.
  `BrdHistory` — последняя неограниченная truth-аллокация вне пула.
- Аудит аллокаций:
  `docs/notes/audit_alloc_flo_2026-12-07.md` (§4.1 — история),
  `docs/notes/audit_plan_toasts_2026-12-07.md`.
- Обсуждение отдельного flo-пула для undo/redo: **монолитный массив
  `BrdUndoOp` в отдельный пул не переносим** — 200-МиБ блок будет
  двигаться дефрагментацией целиком. Сначала меняем форму хранения
  (cap + chunked), пул для чанков — опциональный третий этап.

## 2. Проблема в цифрах

- `sizeof(BrdUndoOp) = 200` Б (проверено на x86_64/arm64).
- `HIST_CAP_INIT = 64`, рост удвоением, `trim`/`discard_redo` capacity
  не уменьшают.
- 1 048 576 записей = **200 МиБ malloc**; payload'ы по 1 байту в пуле —
  ~64 МиБ (48 Б заголовок + 8 Б данные + 8 Б слот).
- `payload_bytes` считает только `text_len` (1 МиБ), массив записей не
  виден ни `doc_budget_pool`, ни `flo_avail`, ни `flo exit`.
- Trim до 10 000 записей оставляет capacity 1 048 576 → те же 200 МиБ.
- Saved baseline/open group могут запретить trim → рост продолжается до
  реального malloc-OOM (сейчас это graceful `false` + тост, но без
  внятного предела).
- Cross-reclaim: payload'ы лежат в пуле документа, поэтому trim истории
  освобождает место и помогает правке при давлении пула. Это поведение
  надо сохранить.

## 3. Принятые решения

1. **Payload'ы остаются в пуле документа.** Cross-reclaim важнее
   изоляции бюджетов; отдельный пул для payload'ов не делаем.
2. **Сначала cap + shrink для текущего массива (этап A).** Закрывает
   неограниченный рост и невидимость; S.
3. **Затем chunked store (этап B).** Убирает монолитный 200-МиБ
   `realloc`/`memmove` и даёт возврат памяти по чанкам; M.
4. **Отдельный flo-пул (этап C) — только если после B нужен Release-
   census/скорость.** И только для чанков; payload'ы остаются в doc pool.
   Это M+ из-за жизненного цикла пула и тестовых фикстур.
5. Новый отчёт об отказе: source `"history"`, kind
   `BRD_OOM_KIND_HISTORY`, текст «Undo history limit reached; the edit
   was not applied.» (Win/TTY/mac). Если решено не расширять kind —
   временно мапить `history` в `MEMORY`, но это менее честно.

## 4. Этап A (S): cap + shrink + учёт

### 4.1 Модель

- Новая константа `BRD_HIST_BYTES_MAX` (стартово **32 МиБ**;
  debug-переопределение для тестов). Вместимость:
  `max_capacity = BRD_HIST_BYTES_MAX / sizeof(BrdUndoOp)`.
- В `BrdHistory` добавить `int max_capacity`; `doc` выставляет его в
  `brd_doc_new/from_file` и в debug-сеттере.
- `hist_grow_min` не растит capacity выше `max_capacity`: если
  `need > max_capacity` — false; иначе `nc = min(capacity*2, max_capacity)`
  (capacity больше не обязана быть степенью двойки).
- Публичный счётчик для тестов/лога:
  `uint64_t brd_history_heap_bytes(const BrdHistory *h)` =
  `capacity * sizeof(BrdUndoOp)`.

### 4.2 Проверка перед prepare

- Вынести из `brd_doc_trim_history` расчёт допустимой границы
  (`max_cut`: open group + saved baseline) в helper.
- Новый `doc_hist_budget(BrdDoc *doc, int n)`:
  1. если `pos + n <= max_capacity` — ok;
  2. иначе искать group-boundary `cut >= pos + n - max_capacity`
     (не дальше `max_cut`) и вызвать `brd_history_trim_to(pool, h, cut)`;
  3. если после trim `pos + n > max_capacity` — отчёт
     `brd_oom_report("history", "brd_doc.history.cap", ...)` и false.
- Вызывать в `doc_hist_prepare_plan` до `brd_history_prepare_plan`.
  Отказ приходит до commit; возможна уже сделанная активация строки —
  содержимое не меняется, это допустимо.
- Для раннего отказа без активации можно позже добавить preflight
  `doc_hist_budget(doc, 1)` рядом с `doc_budget_pool` в публичных API
  (overwrite — n=2). В этап A не обязательно.

### 4.3 Shrink

- В `brd_history_trim_to` после `memmove`:
  если `capacity > HIST_CAP_INIT && count <= capacity/4` —
  `brd_realloc` вниз до `max(HIST_CAP_INIT, count)`; ошибка down-realloc
  игнорируется (capacity остаётся прежней, корректность не страдает).
- `discard_redo` вызывается в commit-фазе — там не аллоцируем и не
  сжимаем; память вернёт ближайший trim.
- Down-realloc безопасен: `BrdUndoOp *` в `apply_op` — локальная копия,
  массив не двигают во время undo/redo.

### 4.4 Тост

- `brd_oom.c`: `oom_classify("history")` → `BRD_OOM_KIND_HISTORY`.
- Win `win_edit_note_failure`, TTY `tty_app_note_edit_failure`,
  mac `showEditFailure` — добавить текст.
- Тесты: `test_brd_oom` (kind), платформенные по одному кейсу.

### 4.5 Тесты A

- `test_brd_history`: cap: 1000 sealed pushes при cap 64 КиБ —
  `brd_history_heap_bytes <= cap`, лишние правки отказываются или
  тримятся; shrink: после trim до 10 записей capacity уменьшилась.
- `test_brd_doc`: debug cap; sealed-вставки; отказ атомарен (нет
  изменения содержимого/истории), `unrecovered_since` = HISTORY.
- `DocPoolPressure.TrimRetryCompletesEdit` должен остаться зелёным:
  payload'ы по-прежнему в doc pool, cross-reclaim не сломан.
- Saved baseline: trim не может резать → правка отказывается, а не
  растит capacity.

## 5. Этап B (M): chunked store

### 5.1 Форма

```c
#define HIST_CHUNK_OPS 4096          /* 4096 * 200 = 819 200 Б */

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
- Accessor `BrdUndoOp *brd_history_op(BrdHistory *h, int i)`; заменить
  ~90 прямых `h->ops[i]` в core (тесты `h->ops` напрямую не трогают —
  проверено).
- `brd_history_op` возвращает указатель; он стабилен, пока чанк жив.
  Чанки не двигаются; двигается только таблица указателей.

### 5.2 Рост/trim

- Ёмкость: `chunk_count * HIST_CHUNK_OPS - head`.
- Reserve: если `pos + n > ёмкость` — добавить чанки
  (`chunks = realloc(...)`, новый чанк `calloc`); пустой chunk table
  при первом reserve.
- Trim (`cut`): `head += cut; count -= cut; pos -= cut;` — **данные не
  двигаются**. Пока `head >= HIST_CHUNK_OPS`: освободить `chunks[0]`,
  сдвинуть таблицу (≤ 244 указателей), `head -= HIST_CHUNK_OPS`.
  Затем применить shrink-политику A: лишние пустые чанки в хвосте
  освободить.
- `discard_redo` / coalescing / push — через accessor, без изменений
  логики.
- `brd_history_free` освобождает все чанки и таблицу.

### 5.3 Почему так лучше

- Trim не копирует 200 МиБ; максимум — сдвиг таблицы указателей.
- Указатели на оставшиеся записи не инвалидируются trim'ом (удаляются
  только целые головные чанки).
- Бюджет точный: `chunk_count * 819 200 + table`, без capacity-хвоста
  на весь массив.
- Монолитный `realloc` на 200 МиБ исчезает.

### 5.4 Тесты B

- Границы: записи 4095/4096/4097; trim через границу чанка; повторный
  рост после trim (head > 0); coalescing в предыдущий чанк; undo/redo
  через чанки; redo tail; free без утечек (`flo_live_state` doc pool).
- Все тесты A сохраняются.
- `test_brd_history` — добавить проверку, что после trim оставшиеся
  записи читаются корректно и capacity/bytes уменьшились.

## 6. Этап C (опция, M+): flo-пул для чанков

- Чанки аллоцируются из отдельного пула (`FloPool *hist_pool`), таблица
  указателей — malloc. Payload'ы остаются в doc pool.
- Пул создаётся лениво при первом чанке и принадлежит `BrdDoc`
  (destroy в `brd_doc_close`). Нужен `flo_pool_create_like(const
  FloPool *like, size_t mb)` (FloPool opaque; взять `like->vmem`), либо
  новый параметр в создании документа — второй вариант трогает 160+
  тестовых сайтов, не recommended.
- Размер: 32–64 МиБ; static-слоты ~11 МиБ VA на 64 МиБ пула (commit
  ленивый).
- Закрытие: `flo_live_state(hist_pool)` должен быть 0; лог
  `hist exit: N blocks` рядом с `flo exit`.
- Тест: открыть/закрыть документ с историей, census 0; ошибок ASan нет.
- Триггер: после B нужен Release-census или профиль показывает
  malloc-трафик чанков. Иначе не делать.

## 7. Что не делать

- Не переносить монолитный `BrdHistory.ops` в отдельный/общий flo-пул:
  дефрагментация 200-МиБ блока дороже, чем malloc.
- Не переносить payload'ы в отдельный пул: теряется cross-reclaim при
  давлении doc pool.
- Не менять `payload_bytes` семантику (это только payload'ы); новые
  байты — отдельный счётчик.

## 8. Документация и факты

- `docs/ARCHITECTURE.md` §3: абзац о бюджете истории и chunked store.
- `memo/facts-common.md`: убрать `BrdHistory.ops` из «Открыто», описать
  cap/chunked.
- `docs/notes/plan_toasts...` не трогать.
- Новый план/хендофф — этот файл.

## 9. Гейты

Итерации: `./build.sh Debug`; `build.bat Debug`; быстрый набор.
Конец этапа:
- mac: `./build.sh Debug` + `ctest --test-dir build -LE perf`
  (Debug), `./build.sh DebugAsan` + ctest, `./build.sh UBSan` + ctest;
- Windows: `gate.bat` (Debug + perf); Release — только по указанию;
- `test_hermetic` обязателен; `bred4.exe` не запускать без разрешения.

## 10. Риски и открытые вопросы

1. **Saved baseline.** Если trim запрещён, cap превращается в отказ
   правки. Нужно решить: это ожидаемо (сообщение «undo history limit»)
   или разрешить force-trim старых групп с потерей «undo до сохранения».
   Сейчас план — честный отказ.
2. **Текст тоста.** `HISTORY` kind добавляет платформенные ветки;
   альтернатива — мапить в MEMORY. Решение: отдельный kind.
3. **Cap 32 МиБ** — стартовая величина. После этапа A замерить
   типичные сценарии (100k sealed ops) и при необходимости вынести в
   настройку.
4. **Chunked memmove отсутствует**, но `BrdUndoOp *` может стать
   невалидным при освобождении чанка. Правило: не держать указатель на
   запись через `trim`/`free`; в текущем коде такого нет.
5. **Тесты с прямым `h->ops`** — при B их надо перевести на accessor
   (в репозитории сейчас не найдено).
6. **Отдельный пул C** и 163 тестовых сайта создания документов:
   ленивое создание обязательно, иначе VA/память тестов вырастут.

## 11. Порядок и критерии готовности

1. A: cap+shrink+счётчик+HISTORY kind; тесты; гейты. Коммит.
2. B: chunked store; замена accessor'ов; тесты границ; гейты. Коммит.
3. C (по триггеру): пул чанков, census, тест закрытия.
4. Обновить факты/архитектуру, закрыть пункт в аудите.

Готово для A, когда:
- `brd_history_heap_bytes` никогда не превышает cap в тесте с тысячами
  sealed-правок;
- trim уменьшает capacity и возвращает память;
- отказ при cap атомарен и показывает HISTORY-тост;
- cross-reclaim (`DocPoolPressure`) зелёный;
- Debug/ASan/UBSan и Windows `gate.bat` зелёные.
