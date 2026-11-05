# Handoff: тулбар на Win7 и monkey-сиды

Дата: 2026-11-05. Раунд закрывает баг тулбара под Windows 7 (значки «поплыли»)
и серию падений monkey-тестов на не-дефолтных сидах. SVN не трогался,
`bred4.exe` не запускался; приёмка тулбара на Win7 — за автором.

## Тулбар Windows 7

### Симптом

На Win7 (системный DPI 120) значки кнопок сдвинуты/смешаны: каждая кнопка
показывает хвост предыдущей иконки, снизу обрез. На Win10 при 96 dpi всё
корректно.

### Причина

`load_toolbar_bitmap()` (`src/platform/win32/win_toolbar.c`) растягивает
исходную полосу 24 px `StretchBlt` до `scaled = MulDiv(24, dpi, 96)` (30 px
при 120 dpi) и возвращает растянутый HBITMAP, но в `out_icon` писала
**исходный** размер 24. `TB_SETBITMAPSIZE`/`TB_ADDBITMAP` затем резали 660×30
битмап с шагом 24 по 30-пиксельным иконкам. При 96 dpi `scaled == icon`,
растяжения нет — потому Win10 и не воспроизводил.

### Фикс

`*out_icon = scaled` (и `*out_count = count`) после расчёта масштаба, до
раннего возврата `src`. Комментарий в коде фиксирует контракт: размер,
которым нарезается битмап, обязан описывать растянутую полосу.

## Monkey: падения по сидам

Дефолтный сид проходил, поэтому это не флейк. Прогон 200 сидов
`test_monkey_split_win32` дал 54 падения; `test_monkey_win32` падал на
нескольких десятках из 120. Найдено и исправлено:

1. **`is_range` для undo/redo range-операций** (`brd_doc_undo.c`).
   `apply_op` для `BRD_OP_DELETE_RANGE`/`INSERT_RANGE` возвращал
   `delta_rows != 0` без `is_range`/`split_col`. Соседняя панель трактовала
   это как merge с `split_col=0` и уводила каретку в середину UTF-8; затем
   Del/Backspace рвал символ (`bad continuation`) и расходился undo/redo.
   Теперь все четыре ветки заполняют `split_col` и `is_range`.
   (Пункт M8 аудита 2026-10-30 ровно про эту API-ловушку.)

2. **Суммарный эффект группы undo/redo.** Уведомление группы описывало
   только последний шаг (overwrite = delete + insert), из-за чего каретка
   соседа сдвигалась не на полный дельта. В `BrdEditInfo` добавлено поле
   `const struct BrdEditInfo *next`; undo/redo собирает цепочку eis по
   фактическим шагам, `brd_view_apply_edit*` проводит точку через всю цепочку
   и климпит против документа один раз в конце.

3. **Транзакция «удалить выделение + вставить».** `edit_txn_finish` слал два
   уведомления (del_note, ins_note) уже после того, как документ получил оба
   изменения; промежуточный `clamp` обрезал колонку по строке финального
   документа. Теперь уходит одно сообщение с цепочкой
   `del_note → ins_note` (и wrap получает ту же цепочку).

4. **Длина кластера для Del/Backspace.** `delete_fwd`/`delete_back`
   (`win_edit_edit.c`) брали шаг у рендерера, чья карта — только окно
   вьюпорта. Вне окна `col_step` возвращал «нет шага», и молчаливый
   `count = 1` удалял один байт из многобайтового кластера. Быстрый путь
   через `st->vt->col_step` сохранён; при промахе — ядерный
   `brd_doc_col_step()` (обход кластеров от документа, не от окна).
   Замена `count = 1` — ранний выход.

5. **Прилипающие влево кодпоинты.** Merge или вставка перед Extend/ZWJ/RI
   делает позицию не-границей кластера. Правило вынесено в
   `brd_doc_join_col()`; применяется и в `set_caret` (там оно было локально),
   и в коррекции каретки/краёв выделения соседа (`brd_view_apply_edit*`).

6. **Shift+стрелка из BLOCK-селекции** (`win_edit_move.c`) использовала
   устаревший stream-якорь `st->anchor_*` (мог быть за EOL/вне кластера).
   Теперь блок сбрасывается, новый stream-спан начинается от каретки.

7. **Устаревший чекпоинт сетки** (`brd_grid_known_cell`) мог указывать внутрь
   многобайтовой последовательности: `brd_doc_snap_col` сеялся в середине
   кластера и мог вернуть сам `col`, маскируя невалидную каретку. Чекпоинт,
   указывающий на байт-продолжение (`0x80..0xBF`), отбрасывается.

8. **Undo пасты без выделения.** Net-нота строилась эвристикой
   `applied_group_ei(..., split_col=0)` — неверно, если последняя вставленная
   строка непустая. Введён `BrdEditNote { steps, wrap }`:
   - `steps` — цепочка фактических шагов, по ней сосед двигает каретку;
   - `wrap` — net-ei для wrap-раскладки. Шаги к wrap применять нельзя:
     промежуточных строк в конечном документе уже нет (ASan поймал AV
     в `brd_cells_publish` через `brd_wrap_line_edited`).

## Контракт уведомления

`BRED4WM_DOC_CHANGED`/`BRED4WM_DOC_APPLY`: `lParam` — указатель на стек
`BrdEditNote` (синхронный `SendMessage`; `PostMessage` = use-after-free):

```c
typedef struct {
    const BrdEditInfo *steps;   /* цепочка для карты каретки/выделения */
    const BrdEditInfo *wrap;    /* цепочка для wrap-раскладки           */
} BrdEditNote;
```

- `notify_doc_changed(st, ei)` (один шаг) собирает `{ei, ei}`.
- `edit_txn_finish` шлёт `{del→ins, del→ins}`.
- `undo_redo` шлёт `{цепочка шагов, net-ei}`; net-ei считается прежней
  эвристикой (`range_ei`/`applied_group_ei`/накопленные длины), она нужна
  только wrap-слою.
- Родительское окно обязано пересылать `lp` как есть (`win_main.c`;
  тестовые parent-proc делают то же).

## Проверка

- `gate.bat`: Debug ctest **36/36**, Release **33/33 + 3/3 perf**, `/WX` чисто.
- ASan (`build.bat DebugAsan`): бывшие падающие сиды 683218/208078/89293/
  73455/81374, `test_edit_win32`, `test_monkey_win32` — чисто.
- Свипы с `BRED4_MONKEY_VALIDATE=1` (fail-fast): split 250 + 150 сидов,
  single-pane 250 + 150 — все прошли.
- `memo.md` ротирован (>40 KB) в `archive/memo-full-2026-11-05.md`.

## Изменённые тесты

- `monkey_common.{h,c}`: общий `monkey_doc_snapshot()` — пустой однострочный
  документ даёт выделенный буфер длины 0, а не `NULL` (раньше тест падал на
  `snap != NULL`). Локальные `doc_snapshot` из обоих monkey-тестов удалены.
- `test_monkey_win32.c`, `test_monkey_split_win32.c`: фаза 0 может закончиться
  на `hist.pos < hist.count`; redo после undo идёт до записанного `snap_pos`
  (прежний `redo_all` до `count` давал ложное расхождение снапшота).
  Диагностика падения печатает 32 байта вокруг `bad_off`, а не первые 24.
- `test_edit_win32.c`: parent-proc читает `BrdEditNote`; `g_last_ei` — это
  `note->wrap` (net-нота), как и ожидают проверки «дельта == фактическое
  число строк».

## Грабли для продолжения

- `BrdEditInfo.next` обязан быть нулевым у всех одиночных eis: все
  конструкции — designated initializers, `apply_op` пишет `(BrdEditInfo){0}`.
  Если появится сборка структуры по полям, обнулять `next` явно.
- Цепочка и `line_deltas`/`series` живут только до конца синхронного
  `SendMessage`: не сохранять `BrdEditNote*`/`BrdEditInfo*` в панели.
- В `undo_redo` **не** кормить `wrap_note_edit` пошаговую цепочку — только
  net-ei (`wrap_ei`), иначе можно получить строку вне финального документа.
- При OOM `NoteChain` откатывается на «последний шаг»; карта соседа в этом
  случае приблизительная (wrap-нота при этом остаётся net).
- В `delete_fwd`/`delete_back` не возвращать молчаливый `count = 1`: при
  неудачном шаге нужен ранний выход, иначе снова рвётся UTF-8.
- `brd_doc_join_col` использует эвристику `brd_cluster_cp_joins_left` (шире
  правил кластеризации для ZWJ — как и прежний код `set_caret`). Если
  понадобится точная семантика, менять обе точки сразу.
- Чекпоинт сетки проверяется лениво (один байт); отброшенный чекпоинт даёт
  обход от начала строки — на мега-строке это разовая цена, дальше чекпоинт
  ставится заново.
- Движение стрелками (`CHAR_LEFT/RIGHT`, word-move) по-прежнему использует
  оконный `col_step` рендерера; при каретке вне вьюпорта шаг может не
  сработать (порчи текста нет, но поведение стоит проверить отдельным
  раундом — по аналогии с Del/Backspace).
- Ручная приёмка тулбара на Win7 не выполнена (нужна машина/VM).

## Карта файлов

Основные изменённые:
- `src/platform/win32/win_toolbar.c` — размер растянутой иконки
- `src/core/brd_doc.c`, `brd_doc.h` — `brd_doc_col_step`, `brd_doc_join_col`,
  `BrdEditInfo.next`, `BrdEditNote`
- `src/core/brd_doc_undo.c` — `is_range`/`split_col` при replay range-операций
- `src/core/brd_view.c` — цепочка шагов, единый clamp, join-снап
- `src/core/brd_grid.c` — отбраковка чекпоинта внутри UTF-8
- `src/platform/win32/win_edit_edit.c` — `NoteChain`, `notify_doc_note`,
  цепочка в `edit_txn_finish`, быстрый/ядерный шаг в Del/Backspace,
  `wrap_ei` для undo/redo
- `src/platform/win32/win_edit_input.c` — DOC_APPLY по `BrdEditNote`
- `src/platform/win32/win_edit_move.c` — BLOCK → stream при shift-extend
- `src/platform/win32/win_edit_view.c` — `set_caret` через `brd_doc_join_col`
- `src/platform/win32/win_edit.h`, `win_main.c` — контракт `BrdEditNote`
- `tests/monkey_common.{h,c}`, `test_monkey_win32.c`,
  `test_monkey_split_win32.c`, `test_edit_win32.c`
- `docs/ARCHITECTURE.md` (раздел Split), `memo.md`,
  `archive/memo-full-2026-11-05.md`
