# Handoff: fast-path поиска и guard замены — 25.11.2026

Для win-линии. Продолжение `handoff_mac_core_search_replace_2026-11-25.md`:
на mac закрыты A0 (профиль), mac-фиксы обвязки, A2 (early-exit) и B0
(guard EOL). A3 закрыт числами. A1 остался win-side. B1/B2 не начинались.

## 1. Что появилось в ядре

- **`brd_find_next(doc, q, from_row, from_col, backward, hit, &rank)`** —
  тот же хит и ранг, что у `brd_find_search`, но document-wide total НЕ
  считается: вперёд скан останавливается на первом подходящем хите, назад —
  как только вышел за `from_row`. `false` покрывает только просканированную
  часть: «совпадений нет» решает пара с wrap-проходом (вперёд: от каретки до
  конца + с начала; назад: от начала до каретки + с конца). Ранг точный
  всегда — он считается от начала диапазона, поэтому префикс до хита скан
  не пропускает; выигрыш — только пропущенный хвост.
- **`brd_find_count(doc, q, &total)`** — полный проход без массива. Для
  отложенного счётчика (idle-проход после `find_next`) и для «сколько
  всего» без malloc'а: по времени столько же, сколько collect, но без
  массива (5.5 МБ на 455k).
- **B0:** `brd_doc_replace_matches` и `brd_doc_replace_spans` отвергают
  CR/LF в `rep`/`new_bytes` (false, документ и история не тронуты).
  Контракт в `brd_doc.h` был и раньше — теперь он проверяется.
- **B1 (multi-line замена, mac-линия):** `brd_doc_replace_block(doc,
  matches, count, rep, rep_len, caret_row, caret_col, &ei)` — `rep` может
  содержать `\n` (CR отвергается). Соседние матч-строки собираются в run и
  пересобираются одним bulk'ом; строки между run'ами не трогаются; одна
  undo-запись. Новый op `BRD_OP_REPLACE_BLOCK` (payload — run-квады +
  старые/новые строки, см. `brd_series.h`). Уведомление —
  `BrdEditInfo.is_block/block_undo/block_runs/block_run_count`;
  `brd_view` уже мапит точки, wrap-слой сбрасывает раскладку. Win этот
  путь пока не вызывает: `\n` в его поле не проходит, но при появлении
  ввода он готов на уровне ядра (`edit_step_rows` в win учитывает
  `is_block` консервативной инвалидацией).
- Внутренний `clamp_search_from` общий для `find_search`/`find_next`:
  если правите зажим якоря, правьте в одном месте, иначе хит и ранг
  разъедутся.

## 2. A1 — что осталось win-side

`do_replace_all` (`win_find.c:545+`) делает `win_edit_find_count` (это
`brd_find_collect` + free) ради числа для диалога подтверждения, а затем
`win_edit_replace_all` (`win_edit_edit.c:803`) коллектит второй раз и
заменяет. Достаточно одного collect: массив переживает модальный диалог
(документ не меняется), `count` берётся из него же и передаётся в
`brd_doc_replace_matches`. Правка только win-обвязки.

Цена второго прохода по числам: ~4% Replace All (24 мс из 573 на 455k),
то есть это память и чистота, а не спасение от лага. Для чистого count
без массива теперь есть `brd_find_count`.

## 3. Числа (Release, Apple M2, `bench_search`)

Ассеты: 2.3 МБ minified, 10 МБ генератор (455 903 строки/матча), лог 20 МБ.

- **Один полный проход:** 10 МБ — 24.5 мс (вперёд = назад), лог 20 МБ —
  46.6 мс, диапазон 1/10 — 2.44 мс; wrap-пара — 88.9 мс.
- **Набор, 1 символ:** 4.8 мс (2.3 МБ), 24.4 мс search / 24.9 collect на
  10 МБ, 47.1 мс на 20 МБ.
- **`find_next`, старт из середины:** 12.3 мс вперёд и 12.2 назад на
  10 МБ, 23.4 мс на 20 МБ; редкий шаблон за кареткой (`boot:` в 20 МБ) —
  44.5 мс (хвост сканируется до конца).
- **Replace All:** count и collect одинаковы — 54 мкс / 5.34 мс / 24.4 мс
  на 1k/100k/455k; применение доминирует — 1.30 мс / 126 мс / 573 мс,
  ≈1.2 мкс на матч.
- **Multi-line Replace All (B1):** 100k матчей → 200k строк + undo —
  140 мс; payload истории — примерно old+new байт.

## 4. Что проверить на Windows

- `build.bat Debug` → `test.bat fast` → `gate.bat`; после core-правок
  ещё `build.bat DebugAsan` + `test.bat full Asan`.
- `test_brd_search` — 33 кейса; новые: `FindNextMatchesFullSearch`,
  `FindNextMatchesFullSearchInRange`, `CountMatchesCollect`,
  `ReplaceRejectsEolBytes`, `ReplaceBlockMultiLine`,
  `ReplaceBlockKeepsGapRowsAndMapsPoints`, `ReplaceBlockSplitEols`.
  `test_find_win32`/`test_edit_win32` должны остаться зелёными: их пути
  не менялись.
- Живая приёмка: F3/Shift+F3, счётчик, Replace All с подтверждением,
  замена пустой строкой, отказ на `\n`/`\r` в замене.
- `bench_search` собирается и на win; сценарии A0/A2 платформенно
  нейтральны. Снять `--filter=Search.Find*Fast*` и `Replace.*` для
  win-чисел.

## 5. Решения и границы

- **A3 (кеш матчей) закрыт числами:** набору не помогает (шаблон меняется
  каждый символ), для ≤2–3 МБ не нужен; на 20 МБ остаток — линейный скан,
  типичная навигация 23.4 мс.
- **«N of ?»:** на mac не понадобился — total берётся из collect подсветки,
  который всё равно выполняется после набора и каждой правки. Для win
  имеет смысл только если F3 переводится на `find_next` без collect:
  тогда total не считается до `brd_find_count` (idle-проход) — решение
  автора.
- **mac-фиксы для справки:** collect только при смене `content_version`;
  поле поиска дебаунсится 150 мс (аналог `FIND_LIVE_MS`); отложенный ввод
  применяется досрочно перед командами. Не копировать вслепую, но логика
  переносится.
- **B1 сделан на mac-линии** (core + mac): новый op, block-уведомление,
  multi-line Replace All и Replace One; win продолжает вызывать только
  `brd_doc_replace_matches` (его ввод однострочный).
- **B2 сделан на mac-линии 25.11** (core + mac), приезжает pull'ом:
  шаблон с `\n` ищется (сегменты: конец строки старта / целые средние
  строки / префикс последней), CR в шаблоне отвергается. `BrdFindMatch`
  стал спаном — добавлены `end_row`/`end_col` (однострочный матч:
  `end_row == row`, `end_col == col + len`); ручной `BrdFindMatch` без
  полей спана (win/tty строят такие) теперь отвергается
  `brd_doc_replace_matches`/`_block` — tty уже исправлен, win проверить
  при сборке. Замена спана через строки не поддерживается: API
  возвращает false, win `win_edit_replace_one` отдельно выходит на
  `end_row != row`. Подсветка win (`win_find_hl`) для multi-row матча
  покажет только первый ряд — достижимо лишь если в однострочный combo
  попадёт LF; при желании добавить сегменты как в mac
  (`EditView.matchRects`). Числа — в `memo/facts-common.md`.

## 6. Файлы

- `src/core/brd_search.{c,h}` — `brd_find_next`, `brd_find_count`,
  `clamp_search_from`.
- `src/core/brd_doc_block.c` (новый), `src/core/brd_series.h`,
  `src/core/brd_doc.h`, `brd_history.{c,h}`, `brd_doc_undo.c` — B1.
- `src/core/brd_doc_series.c` — guard EOL (B0).
- `src/core/brd_view.{c,h}`, `brd_edit_state.c` — маппинг `is_block`.
- `tests/test_brd_search.c` — 7 новых кейсов (33 всего).
- `tests/bench_search.c` — сценарии A0/A2 и `Replace.AllMultiline100k`.
- `memo/facts-common.md` — числа, порог, A3/B1.
