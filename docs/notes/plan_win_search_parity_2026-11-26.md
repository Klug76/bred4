# План W9: win-паритет поиска и замены с новым ядром — 26.11.2026

Состояние `main` — `f40cc05` (fast-forward `5d12e23..1aad0f1` от
mac-линии + адаптация win-теста к новому контракту wrap-записи).
Решения автора: multi-line поиск и замена в win-панели — полный
паритет с mac; F3 переводится на `brd_find_next` с отложенным
total; `Alt+Shift+PgUp/PgDn` (block-page) добавляем.

## 1. Что уже дало ядро

- `BrdFindMatch` — спан: `row`, `col`, `len`, `end_row`, `end_col`
  (exclusive). Однострочный матч: `end_row == row`,
  `end_col == col + len`.
- `brd_find_next` — навигация с ранним выходом, ранг точный, total
  не считается; `brd_find_count` — total без массива.
- `brd_doc_replace_block` + `BRD_OP_REPLACE_BLOCK`: замена с LF
  (CR отвергается), run'ы соседних матч-строк, одна undo-запись;
  `BrdEditInfo.is_block/block_runs`; `brd_view` мапит точки;
  wrap-раскладка сбрасывается.
- `brd_edit_block_insert`, `brd_edit_sel_snap/restore`,
  `BRD_EDIT_MOVE_BLOCK_PAGE_UP/DOWN`.
- В `BrdEditNote` точный маппинг точек — цепочка `steps`;
  `wrap` — подсказка раскладке, для многорядковых undo/redo групп
  несёт консервативный span. Win-тест B3 уже читает `steps`.

## 2. W9.1 — A1: один collect в Replace All

`do_replace_all` (`win_find.c:537`) сейчас делает
`win_edit_find_count` (collect + free) ради числа для диалога, затем
`win_edit_replace_all` коллектит второй раз.

- Добавить `win_edit_find_collect(hwnd, pattern, len, flags, &matches,
  &count)` — санитизация паттерна, `q.range = st->find_range`,
  `brd_find_collect`.
- Добавить `win_edit_replace_matches(hwnd, matches, count, rep,
  rlen, &replaced)` — единая точка применения.
- `do_replace_all`: один collect → число для TaskDialog → тот же
  массив в замену (диалог документ не меняет).
- `win_edit_replace_all` оставить тонкой обёрткой над collect+apply
  для существующих тестов либо убрать вместе с `win_edit_find_count`,
  если других вызовов не останется (аудит перед правкой).
- Тесты: подтверждение/отмена/пустой результат, `test_edit_win32`
  replace-all.

## 3. W9.2 — escape-конвенция, multi-line поиск, F3 fast path

### 3.1. Escape-конвенция

Как на mac: `\n` → LF, `\\` → `\`, одиночный `\` — литерал, CR —
ошибка (документ не трогается). Литерал `\n` в запросе меняет смысл
(станет переводом строки) — это принято ради паритета, зафиксировать
в `docs/keys.md`/подсказке панели.

- Вынести декодер в ядро (`brd_sesc`), чтобы win/tty/mac не
  разъезжались; mac-парсер (`FindController.unescaped`) перевести
  на него отдельным handoff'ом, не в этом срезе.
- В win заменить `read_text_utf8` на чтение поля + декодер (все
  call sites — поиск, live, count, replace); история хранит сырой
  текст поля, декодирование — на действии.
- **Найденный латентный баг:** win не зовёт `brd_edit_find_clear`
  при смене query/flags/range. `find_fresh` ядра различает только
  версию документа, поэтому после смены запроса старт/ранг могут
  считаться от чужого хита (mac закрыл это в M7a). Вызывать
  `brd_edit_find_clear` из win-обёртки на `CBN_EDITCHANGE`, смену
  флагов, тоггл In selection, смену панели и `invalidate`.
- **Ctrl+Enter не свободен:** `IDOK` в `win_find.c:948` уже отдаёт
  Ctrl+Enter в `do_replace_one`; `Shift+Enter` — поиск назад.
  Отдельный аккорд не вводим: пользователь печатает `\n` руками;
  в подсказке/доках указать конвенцию.

### 3.2. Multi-line поиск

- Ядро уже ищет шаблон с LF; win получает LF после декодера.
- Текущий матч — STREAM-выделение по спану: `brd_edit_select_match`
  ставит анкор/каретку на края, все строки подсвечиваются
  существующим механизмом выделения.
- `win_edit_match_rect` (`win_edit_view.c:357`) сейчас только
  single-line (`match_cells` требует `sel_row0 == sel_row1`);
  для multi-row матча rect не строится, и виджет может накрыть
  матч. Расширить: x/y от начала спана до конца, промежуточные
  строки — на всю ширину (как wrap-случай).
- Replace One/All многострочного **шаблона** — явный отказ с
  сообщением «Multi-line: search only» (ядро отвергает); не
  оставлять молчаливый false.

### 3.3. F3 fast path и отложенный total

- Новый core API `brd_edit_find_next(st, q, backward, wrap, restart,
  now, vp, out)` — тот же хит/ранг, что `brd_edit_find`, но через
  `brd_find_next`; total не считается.
- `BrdEditState` хранит `find_total` и версию, для которой он
  посчитан. Полный поиск (`brd_edit_find`/`_live`) делает total
  валидным; `brd_edit_find_clear` и смена версии документа —
  невалидным. Fast path возвращает `total = -1` (unknown), если
  валидного total нет; если есть — отдаёт его (live-поиск после
  набора уже посчитал total, F3 не обязан его терять).
- Новый core API `brd_edit_find_total(st, q, out_total)` —
  `brd_find_count` + кэш в state, если текущий хит свеж.
- Win: `win_edit_find_next` (обёртка), `win_edit_find_total`; `do_search`
  идёт fast path'ом; `live_search_now` остаётся на полном
  `brd_edit_find_live` (счётчик точен после набора).
- Счётчик: `total < 0` → `rank of ?`; по таймеру (200 мс)
  `win_edit_find_total`, обновить счётчик и кэш; отменять таймер на
  смену query/flags/range/панели/документа/закрытие.
- Тесты: эквивалентность fast/полного поиска (core уже есть),
  `total = -1` до count и точный после, отмена таймера, `restart`,
  wrap, Q1-range, multi-line.

## 4. W9.3 — multi-line замена

- Тот же декодер для поля замены.
- `win_edit_replace_all`: если в `rep` есть LF → `brd_doc_replace_block`,
  иначе `brd_doc_replace_matches`; общий хвост
  `wrap_note_edit`/`brd_view_apply_edit_point`/`after_edit`/
  `notify_doc_changed`. `edit_step_rows` уже знает `is_block`.
- `win_edit_replace_one` с LF-заменой — один матч через
  `brd_doc_replace_block`. Блок-оп сам закрывает историю и меняет
  семантику группы: вместо «advance + group post-selection»
  сделать mac-поведение (clear + collect) либо расширить core-API
  группой; решение — после аудита, с тестом undo/selection.
- EOL: `brd_doc_replace_block` берёт `doc->paste_eol` (fallback LF),
  последняя строка сохраняет исходный EOL; тесты CRLF/LF/CR.
- Многострочный шаблон + замена по-прежнему отвергается (нет пути).
- Тесты: рост числа строк, byte-exact undo/redo, caret mapping,
  сброс wrap, выделение, OOM-путь (toast, документ не тронут).

## 5. W9.4 — block-page

- Команды `BRED4CMD_BLOCK_PAGE_UP/DOWN` → `BRD_EDIT_MOVE_BLOCK_PAGE_UP/
  DOWN` (core уже принимает `vp->rows`, clamp).
- Биндинги `Alt+Shift+PgUp/PgDn`, строка в hotkey-матрице и
  `docs/keys.md`; тесты `test_edit_win32` (кламп на границах,
  сохранение X-клетки оси).

## 6. W9.5 — проверки и доки

- `build.bat Debug` → `test.bat fast` → `gate.bat` (Debug 53/53 +
  perf 3/3).
- В конце среза: `gate.bat release`, `build.bat DebugAsan` +
  `test.bat full Asan` (core-правки есть).
- Живая GUI-приёмка (с разрешения автора): multi-line Find/Replace,
  `N of ?` → точный счётчик, Replace All с подтверждением, undo,
  Q1-тогл, block-page.
- Доки: T11/PLAN §M7 (win-паритет), `docs/keys.md`, handoff для
  mac/tty (escape-конвенция и core-helper), `memo/log-windows.md`,
  факты в `memo/facts-common.md` (steps vs wrap; fast-path total).

## 7. Риски

- `BrdFindMatch` — ABI: win не строит матчи руками, tty уже
  исправлен; после pull проверить все инициализаторы.
- `total = -1` в публичном `int32_t total` — задокументировать
  константой, не оставлять магическим числом.
- F3 fast path и `restart`: `brd_edit_find_next` должен повторять
  выбор старта `brd_edit_find` (хелпер вынести общий, чтобы хит и
  ранг не разъехались).
- Декодер не должен применяться дважды (win-парсер + core): он
  живёт только на платформе; в ядро уходит уже готовый LF.
- Таймер count и synchronous count на UI-потоке: 24 мс на 10 МБ
  после паузы; не запускать при закрытой панели без нужды.
- `brd_doc_replace_block` держит old+new строки в payload — память
  ≈ old+new байт; OOM обработать тостом, документ не трогать.

## 8. Вне среза

- Замена многострочного шаблона (спан через строки) — backlog.
- Подсветка всех совпадений, IME-позиционирование,
  `brd_edit_block_insert` на win, длинные пути, recovery/UAC.
- Кеш матчей A3 — закрыт числами.
