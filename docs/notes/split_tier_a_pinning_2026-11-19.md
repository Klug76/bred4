# Split-вид и tier-A pinning: анализ (19.11.2026)

Разбор ограничения «split имеет один range пиннинга tier-A»: что это,
как ведёт себя на macOS и Windows, чем грозит и как чинить.

## 1. Термины

- **Tier A** — достоверная подсветка: TextMate-грамматика, скомпилированная
  в таблицы Pike-VM (`src/core/lex/brd_lex_vm*`, `tools/grammars/`).
  Фоновый скан идёт по документу, переносит cross-line состояние
  (блок-комментарии, многострочные строки) и публикует точные спаны
  **по строкам** в row-хранилище.
- **Tier B** — упрощённый построчный сканер (`brd_lex_scan_b.c`,
  `tools/lexdefs.py`): строки, комментарии, числа, ключевые слова, без
  lookaround/backrefs и без полноценного cross-line состояния. Им
  красится строка, пока tier-A спаны недоступны. Приблизителен.
- **Row-хранилище tier-A** — direct-mapped кэш на 1024 слота
  (индекс `row & 1023`) + арена спанов (1 МиБ). Публикация строки даёт
  `brd_lex_row_span_gen`; `RowCache` ключуется этим поколением.
  Две строки с одинаковым остатком по модулю 1024 претендуют на один
  слот: публикация новой строки может вытеснить старую.

## 2. Пиннинг в core

Платформа сообщает core текущий видимый диапазон:

```c
brd_lex_pin_rows(doc, first, last);   /* brd_lex.h:169, brd_lex_a.c:210 */
```

В `BrdLex` это **одна пара** полей:

```c
int a_pin_first;   /* brd_lex_internal.h:61 */
int a_pin_last;
```

`a_span_store_put` (`brd_lex_a.c:145-156`) отказывается вытеснять
строку, попавшую в пин, если публикуется строка **вне** него. Так
видимая полоса остаётся точной, а скан может вытеснять только то, что
за пределами экрана.

Если строку всё же вытеснило (коллизия слотов, смена позиции и т.п.),
`brd_lex_republish_rows(doc, first, last, max_rows)` пересчитывает
видимые строки через VM — платформа зовёт её из фонового тика
(на mac — до 128 строк за тик, на Windows — `lex_repair_visible` с
бюджетом).

## 3. macOS

- Split — два `EditView` в `NSSplitView`, у каждого свой `EditState`,
  но **один** `BrdDoc`/`BrdLex` (`AppController` создаёт вторую панель
  на ту же сессию).
- У каждой панели свой 15-мс scan-таймер; в `EditView.stepScans`
  каждая панель зовёт `brd_lex_pin_rows(doc, свои lines.0…lines.1)`.
- Пин один → последний тик перезаписывает диапазон. Панель, чей пин
  перетёрли, может потерять видимые tier-A строки из-за коллизий
  direct-mapped слотов и на кадр-два уйти в tier B, пока
  `brd_lex_republish_rows` не восстановит строки.
- При выключении split вторая панель отсоединяется от сессии
  (`detachSession`), скрытых `EditView` с таймерами не остаётся.

**Итог mac:** редкие кратковременные «мигания» приблизительной
подсветки в непиненной панели и лишняя работа VM на перепубликацию.
Текст, каретка, выделения и undo не страдают.

## 4. Windows

- Split — два независимых edit-контрола `g_panes[0]`/`g_panes[1]`
  на **одном** `BrdDoc` (`win_main.c:1528-1529`, `panes_set_doc`).
- У каждой панели свой `TIMER_SCAN` (`scan_timer_sync`,
  `win_edit_input.c:686-696`) и свой `lex_step`, который пиннит
  **свой** viewport:
  `brd_lex_pin_rows(doc, vtop, vbot + 1)`
  (`win_edit_input.c:595/602/644`).
- Core тот же → **та же проблема одного диапазона**: последний тик
  выигрывает; вторая панель может временно откатиться в tier B.
- Каждый тик каждая панель зовёт `lex_repair_visible` и чинит свои
  вытесненные строки (self-healing, как на mac).

**Windows-специфика.** При выключении split вторая панель не
уничтожается: `ShowWindow(g_panes[1], SW_HIDE)`
(`win_main.c:1282`), документ и таймеры у неё остаются. Проверки
`IsWindowVisible` в `scan_step_timer`/`lex_step` нет. Пока идёт
активный скан, `brd_lex_scan_pending(doc)` истинен для обеих панелей;
скрытая панель продолжает тикать, пиннить свой **старый off-screen
viewport** и перепубликовывать его строки — то есть может отбирать пин
у видимой панели и жечь VM впустую. Когда глобальной работы нет и её
видимые строки на месте, `scan_pending` становится false и таймер
скрытой панели останавливается.

## 5. Последствия

- Не порча данных: текст, каретка, выделение, undo/redo не зависят от
  пиннинга.
- Временный откат подсветки на tier B в непиненной панели (цвета
  «прыгают»), лишние VM-проходы `republish`.
- На Windows дополнительно — паразитная работа скрытой панели во время
  активного скана и возможное вытеснение подсветки видимой панели.

## 6. Как чинить

1. **Core: несколько пин-диапазонов.** Заменить `a_pin_first/last` на
   массив 2–4 диапазонов (или owner-id → диапазон). `a_span_store_put`
   проверяет попадание вытесняемой строки в **любой** диапазон.
   API: `brd_lex_pin_add(owner, first, last)` /
   `brd_lex_pin_clear(owner)` (или `brd_lex_pin_rows` с owner).
2. **macOS:** панель добавляет пин своего viewport при attach/скролле и
   снимает при `detachSession`/закрытии split. Пин обновляется в
   `stepScans`, как сейчас.
3. **Windows:** то же для каждого HWND; дополнительно гасить
   scan/pin у скрытой панели при `SW_HIDE` (gate по `IsWindowVisible`
   или снятие пин/`win_edit_set_doc(NULL)`), чтобы скрытый viewport не
   отбирал пин.
4. **Тесты:** core — две далёкие полосы, публикация строки вне обеих не
   вытесняет ни одну; снятие пина возвращает обычное вытеснение;
   платформенные — split с двумя позициями и скрытая панель после
   unsplit.

## 7. Ссылки

- `src/core/lex/brd_lex.h:169` — контракт `brd_lex_pin_rows`.
- `src/core/lex/brd_lex_internal.h:61-62` — поля пина.
- `src/core/lex/brd_lex_a.c:84-200` — row-хранилище и eviction.
- `src/core/lex/brd_lex_a.c:210-220` — установка пина.
- `tests/test_brd_lex_a_doc.c:1843` — единственный тест пина (один
  диапазон).
- `docs/ARCHITECTURE.md` (раздел про лексику) — row-хранилище, пин,
  republish.
- macOS: `EditView.stepScans`, `brd_lex_republish_rows`.
- Windows: `win_edit_input.c` (`lex_step`, `lex_repair_visible`,
  `scan_timer_sync`), `win_main.c` (`BRED4WM_TOGGLE_SPLIT`).

## 8. Статус

**Core и macOS — сделаны 19.11.** Core: до 4 пин-диапазонов с owner-ключом
(`BrdLexPin a_pins[]`, `brd_lex_pin_rows_for`/`brd_lex_pin_clear`; legacy
`brd_lex_pin_rows` = owner 0), guard в `a_span_store_put`: пиннутая строка
вытесняется только публикацией другой пиннутой. mac: `EditView.pinOwner`
(первая панель 0, вторая 1), пин в `stepScans` больше не снимается по
idle-тику (иначе защита второй панели исчезает между тиками), снимается в
`detachSession`. Тесты: `pin_two_ranges_protect_both`,
`pin_clear_restores_eviction` (core), `test_view_mac.testSplitPins`
(две панели на одной сессии; проверено, что с общим owner тест падает).

**Windows — остаётся.** Core-API готов (legacy-вызов совместим); Windows-линии
нужно перейти на per-HWND owner и загасить scan/pin скрытой панели
(`IsWindowVisible`-гейт при `SW_HIDE`) — разделы 4 и 6.3.

**Windows — сделано 19.11.** `win_edit_input.c`: все три вызова пиннинга
(`lex_prime` ×2, `lex_step`) переведены на `brd_lex_pin_rows_for(doc,
(uintptr_t)st->pane, …)` — панель 0 = owner 0 (эквивалент legacy), панель
1 = owner 1, как на mac; `st->pane` из «индекса для лога» стал owner-ключом.
Гейт скрытой панели в `scan_step_timer`: не-headless панель с
`!IsWindowVisible` снимает свой пин (`brd_lex_pin_clear`), глушит
`TIMER_SCAN` и не делает ни lex/diag/max/wrap-работы (pane 0 всегда видим
и берёт глобальную работу на себя). `WM_SHOWWINDOW` в `edit_proc`: при
скрытии — немедленно снять пин и заглушить таймер (до первого тика гейта),
при показе — `scan_timer_sync` перезапускает таймер. Гейт обходит
headless-панели: hermetic-тесты (скрытые родительские окна) ведут себя как
раньше. Платформенного теста на совместное удержание двух пинов нет —
механизм покрыт core-тестами (`pin_two_ranges_protect_both`); проводка
owner'а гоняется всей split-батареей (`ScanMarkHoldBothPanes` и др.).
Проверка: сборка чистая, `test.bat full` 52/52, `gate.bat` perf 3/3.
