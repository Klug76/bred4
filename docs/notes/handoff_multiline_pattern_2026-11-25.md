# Handoff: многострочный шаблон поиска (B2) — 25.11.2026

B2 закрыт на mac-линии: ядро, mac-панель, tty-защита. Шаблон с `\n`
ищется; замена многострочного шаблона не поддерживается и отвергается
явно. Всё ниже приезжает win/tty-линиям pull'ом.

## 1. API и семантика

- **`BrdFindMatch { row, col, len, end_row, end_col }`** — теперь спан.
  Однострочный матч: `end_row == row`, `end_col == col + len`, `len` —
  длина. Многострочный: `len = line_len(row) - col` (остаток строки
  старта), конец — `(end_row, end_col)`. `end_col` — эксклюзивный
  байтовый столбец.
- **Шаблон**: `BrdFindQuery.bytes` может содержать `\n`. CR отвергается в
  `matcher_init` (все входы возвращают false, документ/история не
  трогаются). Ручной `BrdFindMatch` без полей спана теперь отвергается
  `brd_doc_replace_matches`/`_block` (проверка
  `end_row == row && end_col == col + len`); tty уже исправлен, win
  проверить при сборке.
- **Сегменты**: паттерн режется по LF. Нулевой сегмент пришпилен к концу
  строки старта, средние обязаны совпасть с целыми строками (fold —
  по кодпоинтам), последний — префикс строки конца. Поэтому на строку
  старта не больше одного кандидата, скан O(строк × сегментов), без
  буфера-окна и копирования документа.
- **Пустые сегменты легальны**: `"a\n"` кончается на начале следующей
  строки, `"\nb"` начинается на разрыве, `"a\n\nb"` требует пустую
  строку в середине, `"\n"` = любой разрыв строки.
- **Флаги**: case fold по кодпоинтам (байтовые длины могут различаться:
  U+212A → `k`); whole word проверяет границы только первой и последней
  строк (разрыв — non-word); `BrdFindRange` (Q1) требует, чтобы весь
  спан лежал внутри `[row0/col0 .. row1/col1)`; перечисление
  не-перекрывающееся, в порядке строк, ранг и total как раньше.
- **Навигация**: `brd_find_next` сравнивает старт (вперёд) и конец
  (назад) спана; backward ранний выход `start row > from_row` остаётся
  корректным. Ранг по-прежнему требует префиксного скана — выигрыша
  «мгновенно» нет.
- **Замена**: только однострочные матчи. Multi-row спан отвергается
  `brd_doc_replace_matches`/`brd_doc_replace_block`; win
  `win_edit_replace_one` выходит на `end_row != row`.

## 2. Платформы

- **mac**: поле поиска принимает `\n` по соглашению поля замены
  (`\n` → LF, `\\` → `\`, CR отвергается); Cmd+Enter вставляет видимые
  два символа в оба поля (`FindPanel.cmdReturnFields`).
  `FindController` выбирает спан, `state.selectMatch(row:col:endRow:
  endCol:backward:)` выделяет все строки, `EditView.matchRects` режет
  спан на сегменты по строкам (wrap и no-wrap). Replace/Replace All
  многострочного матча дают beep и статус «Multi-line: search only»
  (`FindController.ReplaceFailure.multiLineMatch`, `replaceAll` → `-2`).
- **tty**: минибуфер при вставке выбрасывает управляющие байты
  (LF/CR/DEL), tab сохраняется — иначе шаблон стал бы многострочным, а
  tty-выделение/highlight однострочные. Тест
  `TtyApp.FindPromptPasteDropsLineBreaks`.
- **win**: подсветка `win_find_hl` для multi-row матча покажет только
  первый ряд (остаток строки старта) — достижимо лишь если в
  однострочный combo попадёт LF; при желании повторить сегментный подход
  mac. Ввод `\n` в win-панели не делался: решение автора.

## 3. Числа (Release, Apple M2, 10 МБ генератор, 455 902 стыка)

- `Search.MultilineCollect10MB` (capped 20000, total 455 902) — 13.9 мс;
- `Search.MultilineMiss10MB` (`delta\nzzz`, полный прогон, 0 матчей) —
  8.9 мс;
- `Search.MultilineFoldCollect10MB` (caseless, полный прогон) — 13.7 мс;
- `Search.MultilineNextFast10MB` (старт из середины) — 6.9 мс: ранг
  точный, поэтому префикс сканируется (как A2), выигрыша «мгновенно»
  нет.

## 4. Проверки

- `./build.sh Debug` → `ctest --test-dir build -LE perf` — 55/55.
- `test_brd_search` — 46 кейсов (13 новых: сегменты, пустые сегменты,
  fold и разная байтовая длина, whole word, escapes, Q1-range,
  next-эквивалентность на сетке, count/capped, CR-отказ,
  replace-отказ).
- `test_find_mac` — `testMultiLinePattern` (literal `\n`, реальный LF,
  спан-выделение, wrap, отказ Replace/Replace All без правки документа).
- `test_edit_state` — `FindSelectsMultiLineSpan` (прямой/обратный ход,
  выделение и caret по спану, stale hit).
- `test_tty_app` — фильтр вставки в минибуфер.
- ASan на mac (дерево `build/Asan`): `ASAN_OPTIONS=detect_leaks=0
  ./build/Asan/test_brd_search` — 46/46 чисто.
- Бенчи: `./build/Release/bench_search --filter='Search.Multiline*'`.
- Живая приёмка Release-бандла 25.11: Cmd+Enter в поле поиска → `foo\nbar`,
  `0 of 2` → 1 → 2 → wrap, выделение и подсветка на обеих строках спана,
  Replace/Replace All — «Multi-line: search only» без правки документа,
  Esc/Cmd+Q чистые.

## 5. Инварианты и ловушки

- **Scratch-буфер строк**: `brd_doc_line_bytes` для «сплющенной» строки
  отдаёт общий scratch; в `scan_doc_multiline` указатель строки старта
  используется (суффикс + word-boundary) до выборки следующих строк,
  дальше — только `len`. Не переставлять эти обращения.
- **Один кандидат на строку старта**: старт однозначно пинуется к концу
  строки; не-перекрытие фильтруется по последнему принятому концу
  (`prev_end_row/col`), а не по «следующей строке».
- **`brd_edit_select_match`**: anchor для backward — `(end_row, end_col)`,
  не `(row, end_col)`; иначе выделение схлопывается на первой строке.
- **Fold**: длина матча в байтах текста может не совпадать с длиной
  паттерна; `end_col` всегда из текста.
- **Cmd+Enter** в панели — только через `FindPanel.performKeyEquivalent`.
- **Swift-объекты после правок C-структур**: после изменения
  `BrdFindMatch` удалять `build/CMakeFiles/**/*.swift.o` перед сборкой,
  если Swift не видит новые поля.
- **tty-минибуфер**: фильтр управляющих байт в `mb_insert` — общий для
  всех промптов; tab оставлен как текст.

## 6. Что осталось

1. **Замена многострочного шаблона** (спан через строки): нужен новый
   core-op (сжатие/расщепление спана в run'е, undo byte-exact), в UI —
   снять отказ `ReplaceFailure.multiLineMatch`. Отдельный этап.
2. **win-подсветка сегментов** multi-row спана (если LF попадёт в combo)
   и, при желании автора, ввод `\n` в win-панели.
3. Отложенное из прошлого блока: install-правило `bred4_mac`, триггеры
   macOS CI, Dock-симлинк.

## 7. Файлы

- Ядро: `src/core/brd_doc.h` (`BrdFindMatch`),
  `src/core/brd_search.{c,h}` (сегменты, `scan_doc_multiline`,
  `pos_ge/pos_le`, guard CR), `brd_doc_series.c`, `brd_doc_block.c`
  (проверка спана), `brd_edit_state.c` (`select_match`, containment).
- mac: `FindController.swift`, `EditState+Editing.swift`,
  `EditView.swift`, `AppController.swift`.
- tty: `tty_prompt.c` (`mb_insert`, ручной матч replace-one).
- win: `win_edit_edit.c` (guard `end_row != row`).
- Тесты: `test_brd_search.c` (46), `test_edit_state.c`,
  `test_find_mac.swift`, `test_tty_app.c`, `bench_search.c`.
- Memo: `memo/facts-common.md` (B2, числа), `memo/facts-macos.md`
  (mac-обвязка), `docs/PLAN.md`, `docs/REQUIREMENTS.md` (T11).
