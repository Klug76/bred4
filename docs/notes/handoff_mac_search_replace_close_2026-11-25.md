# Handoff: поиск/замена на mac закрыт — 25.11.2026

Состояние `main` — `c09527a`. Блок из
`handoff_mac_core_search_replace_2026-11-25.md` закрыт по mac-линии:
A0 (профиль), A2 (early-exit), A3 (закрыт числами), B0 (guard EOL),
B1 (multi-line замена) и дополнительно Q1 (Find in Selection).
A1 остался win-side; B2 (паттерн с `\n`) не начинался. Win-линия
получила `handoff_win_search_fastpath_2026-11-25.md`.

## 1. Коммиты блока

- `f857745` — профиль A0 в `bench_search` (одно действие на итерацию).
- `6b1c5fb` — mac: collect подсветки только при смене `content_version`,
  дебаунс набора 150 мс.
- `f897ed5` — ядро: `brd_find_next` / `brd_find_count`, общий
  `clamp_search_from`; mac переведён на fast-path.
- `ba929ef` — B0: `replace_matches`/`replace_spans` отвергают CR/LF.
- `d81b608` — handoff win-линии (API, A1, числа).
- `2f979ba` — mac: пересборка подсветки после серии правок — по паузе;
  убран дубль collect в Replace All.
- `6e4bcb4` — B1: `BRD_OP_REPLACE_BLOCK`, block-уведомление, mac UI.
- `eb0e0bd` — Cmd+Enter в панели поиска через `performKeyEquivalent`.
- `c09527a` — Q1: Find in Selection в mac-панели.

## 2. Ядро

- **`brd_find_next(doc, q, from_row, from_col, backward, hit, &rank)`** —
  хит и ранг как у `brd_find_search`, но document-wide total не считается:
  вперёд скан стоп на первом подходящем хите, назад — при выходе за
  `from_row`. `false` покрывает только просканированную часть; «нет
  совпадений» решает пара с wrap-проходом. Ранг точный, но требует
  префиксного скана до хита — early exit экономит только хвост.
- **`brd_find_count(doc, q, &total)`** — полный проход без массива.
- **`BRD_OP_REPLACE_BLOCK` + `brd_doc_replace_block`** — multi-line
  замена. Run = максимальная серия соседних строк, в каждой есть матч;
  строки между run'ами не трогаются. Payload: `u32 run_count`, квады
  `{row, old_count, new_count, first_col}`, затем старые и новые строки
  (`u32 len` + байты + `u8 eol`). Одна undo-запись, replay байт-в-байт.
  Forward всегда растёт (строка даёт ≥1 новую) ⇒ fill справа налево;
  undo сжимает ⇒ fill слева направо. CR в `rep` отвергается, LF режет
  строку: промежуточные куски получают `paste_eol`, последний — EOL
  исходной строки.
- **`BrdEditInfo.is_block`** (`block_undo`, `block_runs`,
  `block_run_count`): `brd_view` мапит точку (внутри run'а — начало run'а
  и `first_col`), wrap-слой и mac `applyWrapEdit` сбрасывают раскладку
  (пересборка ленивая), win `edit_step_rows` консервативно инвалидирует
  всё ниже первого run'а.
- **B0:** `brd_doc_replace_matches`/`_spans` возвращают false на CR/LF,
  документ и история не тронуты. Многострочная замена идёт только через
  block-путь.

## 3. mac GUI

- **`FindController`**: collect запоминает `content_version` и не
  пересобирается на навигации, пока версия та же. Навигация — на
  `brd_find_next`; total берётся из последнего collect, поэтому счётчик
  точен (ветка «N of ?» на mac не понадобилась).
- **Дебаунсы 150 мс**: набор в поле поиска (`controlTextDidChange` →
  `scheduleFindQuery`) и пересборка подсветки после правок документа
  (`paneEdited` → `scheduleFindRefresh`). Отложенный ввод досрочно
  применяется перед Find Next/Previous, Replace, Replace All, сменой
  Case/Whole Word и показом панели; отменяется на Esc/закрытии/смене
  панели. `replaceAllAction` больше не зовёт лишний `invalidate()` —
  `replaceAll` собирает список сам.
- **Q1**: чекбокс Selection снимает stream-выделение в `BrdFindRange`;
  все запросы и wrap идут внутри (вперёд — row0/col0, назад — row1/col1).
  Block/пустое выделение отвергаются beep'ом. Правка документа, смена
  панели, Esc/закрытие сбрасывают снимок и галочку. Панель — 4 строки
  (500×184): Find, Replace, Case/Whole Word/Selection, кнопки.
- **Multi-line замена в UI**: поле замены принимает `\n` (Cmd+Enter
  вставляет видимые два символа, реальный LF тоже проходит), `\\` даёт
  один `\`, CR отвергается. `FindController` выбирает block-путь по
  наличию LF; Replace One тоже умеет. Cmd+Enter перехватывается в
  `FindPanel.performKeyEquivalent`: AppKit мапит аккорд в
  `insertNewlineIgnoringFieldEditor:`, делегат поля его не видит.

## 4. Числа (Release, Apple M2, `bench_search`)

Ассеты: 2.3 МБ minified, 10 МБ генератор (455 903 строки/матча), лог 20 МБ.

- Полный проход: 10 МБ — 24.5 мс (вперёд = назад), лог 20 МБ — 46.6 мс,
  диапазон 1/10 — 2.44 мс; wrap-пара — 88.9 мс.
- `find_next`, старт из середины: 12.3 мс вперёд и 12.2 назад на 10 МБ,
  23.4 мс на 20 МБ; редкий шаблон за кареткой — 44.5 мс (хвост
  сканируется до конца).
- Набор: 4.8 мс/символ на 2.3 МБ, 24.4 мс на 10 МБ, 47.1 мс на 20 МБ.
- Replace All: count и collect одинаковы — 54 мкс / 5.34 мс / 24.4 мс на
  1k/100k/455k; применение — 1.30 мс / 126 мс / 573 мс (≈1.2 мкс/матч).
- Multi-line Replace All: 100k матчей → 200k строк + undo — 140 мс;
  payload истории ≈ old+new байт.

## 5. Проверки и как повторять

- `./build.sh Debug` → `ctest --test-dir build -LE perf` — 55/55;
  `test_brd_search` — 33 кейса; `test_find_mac` — зелёный.
- ASan на mac (опция `BRED4_ASAN` только для MSVC): отдельное дерево
  `cmake -S . -B build/Asan -G Ninja -DCMAKE_BUILD_TYPE=Debug
  "-DCMAKE_C_FLAGS=-fsanitize=address -fno-omit-frame-pointer"
  -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address`, затем
  `cmake --build build/Asan --target test_brd_search` и
  `ASAN_OPTIONS=detect_leaks=0 ./build/Asan/test_brd_search`. Так поймали
  use-after-free в undo block-операции (неверное направление обхода).
- `bench_search --filter='Search.*'`, `'Replace.*'`,
  `'Replace.AllMultiline*'`; Release-дерево — `build/Release`.
- Живая GUI-приёмка блока пройдена (B1: split на 6 строк, undo, Cmd+Q;
  Q1: 4→3 совпадения, wrap внутри, Replace All только в выделении).
  Запуск `bred4.app` — только с явного разрешения автора.

## 6. Инварианты и ловушки

- **Направление fill в `apply_replace_block`**: forward всегда растёт и
  идёт справа налево, undo — слева направо. Если появится payload, где
  forward-замена уменьшает число строк, логику надо пересмотреть.
- **`is_block`**: `block_undo` для обратного направления; точка внутри
  run'а садится на `(начало run'а, first_col)`; wrap-раскладка
  сбрасывается целиком.
- **Память block-payload**: хранит старые И новые строки; на больших
  документах это ~old+new байт пула. 455k многострочных замен не мерили.
- **Ранг `find_next`** требует скан префикса; не обещать «мгновенную»
  навигацию на больших документах — выигрыш только за счёт хвоста.
- **Cmd+Enter** в панели — только через `performKeyEquivalent`.
- **Снимок range** (Q1) инвалидируется любой правкой; не переиспользовать
  байтовые колонки после edit.
- **Swift-объекты после изменения layout C-заголовков** не пересобираются:
  после правок `BrdEditInfo` удалять `build/CMakeFiles/**/*.swift.o`
  (в этом блоке делалось) и только потом собирать.
- **B2**: паттерн с `\n` сейчас молча не находится (поиск построчный);
  перед реализацией — guard в `matcher_init`.

## 7. Что дальше

B2 закрыт 25.11 — `handoff_multiline_pattern_2026-11-25.md`; пункт 1
ниже оставлен историческим, замена многострочного шаблона — backlog.

1. **B2 — паттерн с `\n`** (M/L). Порядок: guard в `matcher_init`;
   потоковый матчер по последовательным строкам (внутренние байты +
   `\n`), `whole_word` через границы строк, Q1-диапазон, total/rank;
   ввод многострочного паттерна в mac — тем же соглашением `\n` через
   Cmd+Enter (сейчас `sanitize` для query отвергает LF). Решения автора:
   UX ввода, нужен ли точный total, бюджет по времени.
2. **A1 на win-линии**: один collect на Replace All вместо count+collect,
   при желании — `brd_find_count` для счётчика; затем `gate.bat` и
   DebugAsan. Ждём их handoff после pull.
3. **Отложено**: install-правило `bred4_mac` (до стабилизации Release),
   триггеры macOS CI (сейчас только `workflow_dispatch`),
   Dock-симлинк `~/Applications/bred4.app`.

## 8. Файлы

- Ядро: `src/core/brd_search.{c,h}`, `brd_doc_block.c` (новый),
  `brd_series.h`, `brd_doc.{c,h}`, `brd_doc_internal.h`,
  `brd_doc_series.c`, `brd_doc_undo.c`, `brd_history.{c,h}`,
  `brd_view.{c,h}`, `brd_edit_state.c`, `CMakeLists.txt`.
- mac: `src/platform/mac/edit/FindController.swift`,
  `EditState+Editing.swift`, `EditState+Persist.swift`,
  `src/platform/mac/app/AppController.swift`.
- win: `src/platform/win32/win_edit_edit.c` (`is_block` в
  `edit_step_rows`; блок-путь win пока не вызывает).
- Тесты: `tests/test_brd_search.c` (33), `tests/test_find_mac.swift`,
  `tests/bench_search.c`.
- Memo: `memo/facts-common.md` (числа, A3/B1, API),
  `memo/facts-macos.md` (mac-путь), `memo/log-macos.md` (хронология).
- Win-handoff: `docs/notes/handoff_win_search_fastpath_2026-11-25.md`.
