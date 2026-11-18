# Handoff: состояние после Convert/Trim, paste-wrap и macOS-базы, 18.11.2026

Актуальный снимок после этого — `handoff_multicursor_axis_2026-11-18.md`
(мульти-каретка Т14 и focus-фикс); macOS-линия позже возобновлена другой
копией (M9-коммиты в remote).

Снимок на конец этапа. macOS-таргет с этого момента **заморожен**: линию не
развиваем и не трогаем (решение автора 18.11); Windows-разработка продолжается
как раньше. Предыдущие снимки: `handoff_t14_clipboard_2026-11-17.md`
(clipboard Т14), `handoff_after_paste_2026-11-17.md` (E6/paste), план Convert —
`plan_convert_indent_2026-11-17.md`.

## 0. Что готово и проверено

- **Т14 clipboard** — форматы MSDEV/`vscode-editor-data`, блочный copy/paste,
  колоночная вставка, Paste as Plain Text, overwrite-paste; детали и инварианты
  в `handoff_t14_clipboard_2026-11-17.md`.
- **Т14 мульти-каретка (ось, 18.11)** — `BLOCK` нулевой ширины как выровненная
  ось (VS box, без desync): ввод, Backspace/Delete, Tab/Shift+Tab, Enter,
  End/Home и paste на всех строках; склейки/разрывы сохраняют текст и схлопывают
  ось в одну каретку; отрисовка caret-bar на строку. Детали —
  `plan_multicursor_axis_2026-11-18.md`.
- **Convert Indentation** — Edit → Convert Indentation → To Spaces / To Tabs;
  флаг `include_ws_only` у примитива; scope и BLOCK-правила ниже; одна
  series-запись, нет изменений — нет записи. План и решения —
  `plan_convert_indent_2026-11-17.md`.
- **Trim Trailing Whitespace** — Edit → Trim Trailing Whitespace: удаляет
  хвостовые пробелы/табы, whitespace-only строка становится пустой, NBSP и
  Unicode-пробелы не трогаются, одно undo-действие.
- **Paste-wrap инвалидация** — конверсия отступов после paste проходит через
  `wrap_note_edit` до каретка-reveal; иначе кэш переносов оставался со старыми
  байтовыми смещениями, а следующий sync сбрасывал раскладку целиком.
- **Memo** — схема «файлы по машинам»: `memo.md` (вход) + `memo/facts-*.md` +
  `memo/log-*.md`; ротация только своего лога в `archive/`; конфликтов между
  Windows и macOS нет по построению.
- **macOS core-target (заморожен)** — CMake включает платформенный слой, GUI и
  Win32-тесты только при `WIN32`; на clang/gcc собираются ядро, core-тесты,
  policy и `test_render_glyphs`. `FLO_PAGE_SIZE` равен странице ОС (16 КиБ на
  Apple Silicon). CI `macos-core` (run 44168359536, arm64/16384) — 35 тестов
  зелёные. GUI не портирован; дальше линию не трогаем.
- **Верификация 18.11:** Windows `test.bat fast` — 51/51; `gate.bat` — 52/52 +
  perf 3/3; `test_brd_detect` 28/28, `test_brd_snapshot` 8/8; по указанию автора
  `gate.bat release` — Debug и Release по 52/52 + perf 3/3, `build.bat DebugAsan`
  + `test.bat full Asan` — 52/52 (54,73 с, известный флейк не проявился). Руки на
  GUI 18.11: Convert и Trim, серое меню на пустом документе, block copy/plain
  paste и bred4 ↔ VS Code — пройдено через Computer Use; overwrite-paste,
  BLOCK+plain full-дубль и interop с Visual Studio автор проверил вручную —
  замечаний нет. Мульти-каретка 18.11: `test_edit_win32` 320/320,
  `test_render_win32` 66/66, block-monkey seeds 1–4, `gate.bat` 52/52 + perf 3/3;
  ручная UI-приёмка оси — за автором.

## 1. Инварианты

- **Line-команды (Convert/Trim)** используют общий пролог
  `line_command_rows`: строки BLOCK; строки stream-выделения (строка, где
  выделение кончается в col 0, не входит); без выделения — весь документ.
- **Line-эпилог** — `line_series_commit`: `wrap_note_edit`, маппинг каретки и
  обоих углов stream-выделения через series EI, переустановка каретки
  (`set_caret_cell` при `caret_cell >= 0`, иначе `set_caret`), `finish_caret`,
  post-snapshot, одна нотификация. BLOCK-прямоугольник сохраняется: клеточные
  координаты валидны и после правки (у Trim правый край может оказаться за
  новым EOL — это допустимо).
- **Undo:** `sel_snap_of` + `brd_doc_begin_group_pre` вокруг вызова примитива,
  одна запись `BRD_OP_REPLACE_SPANS`; `!ei.is_series` — нет записи и нет
  нотификации, `group_post_sel` не вызывается.
- **Convert:** ведущий прогон от col 0, ширина по `doc->tab_size`; to tabs —
  полные табы + остаток пробелами; whitespace-only строки конвертируются
  (`include_ws_only = true`), пустые пропускаются; trailing whitespace не
  трогается (для него Trim). Paste передаёт `include_ws_only = false`.
- **Trim:** только пробелы и табы в хвосте; whitespace-only → пустая строка;
  виртуальная каретка сохраняет `caret_cell`/`caret_voff`; NBSP — текст.
- **Любая series-правка, меняющая байты строк, обязана пройти через
  `wrap_note_edit` до `finish_caret`.** Иначе `brd_wrap_content_version`
  отстаёт, и `wrap_sync_layout` сбрасывает всю раскладку.
- **Paste-конверсия:** целевой стиль фиксируется до вставки; вставка и
  конверсия — две undo-записи; series-нотификация конверсии идёт через
  `wrap_note_edit`.

## 2. Точки в дереве

- **Ядро:** `brd_doc_replace_spans` (`brd_doc_series.c:359`),
  `brd_doc_convert_indent` (`:464`), `brd_doc_trim_trailing_ws` (`:531`);
  объявления — `brd_doc.h:387` и `:397`. `FLO_PAGE_SIZE` по странице ОС —
  `flo_pool.c:27`.
- **Платформа:** `win_edit_edit.c` — `line_command_rows` (`:748`),
  `line_series_commit` (`:767`), `convert_indent_lines` (`:794`),
  `trim_trailing_ws` (`:823`); dispatch в `edit_exec` —
  `BRED4CMD_CONVERT_SPACES/TABS` (`:1581`), `BRED4CMD_TRIM_TRAILING` (`:1587`).
  Clipboard: `wrap_note_edit(st, &cei)` в `win_edit_clipboard.c:1259`.
- **Меню/команды:** `win_edit.h` (`BRED4CMD_*`), `win_main_internal.h:83-86`
  (`IDM_EDIT_CONVERT_*`, `IDM_EDIT_TRIM_TRAILING`), `win_main_menu.c:102,112,145`
  (подменю, пункт, грей), `win_main.c:928,934` (`WM_COMMAND`).
- **Тесты:** `test_edit_win32.c` — `PasteConversionInvalidatesWrap` (`:1916`),
  `ConvertIndent*` (`:8868-9075`), `TrimTrailing*` (`:9087-9199`),
  `MegaConvertIndentCost`, `MegaTrimTrailingCost` (`:9265`); core —
  `ConvertIndentWhitespaceOnlyRows`, `TrimTrailingWhitespaceRows`.
- **Доки:** ARCHITECTURE §10 (Convert/Trim/paste) и §11 (портативная сборка),
  PLAN (backlog-пункты закрыты), keys.md (меню), `plan_convert_indent_2026-11-17.md`.
- **macOS (заморожено):** `CMakeLists.txt` (WIN32-секции), `src/core/flo_pool.c`
  (page size), README.md/README_RU.md (раздел macOS), `.github/workflows/macos-core.yml`,
  `memo/facts-macos.md`.
- **Memo:** `memo.md` (вход), `memo/facts-common.md`, `memo/facts-windows.md`,
  `memo/facts-macos.md`, `memo/log-windows.md`, `memo/log-macos.md`,
  `archive/README.md`, `archive/dezhurnoe-history-2026-11-17.md`.

## 3. Зафиксированные решения

- Convert — подменю Edit (To Spaces / To Tabs), в главном и контекстном меню;
  scope — выделение/BLOCK/документ; BLOCK остаётся; whitespace-only строки
  конвертируются; trailing whitespace — отдельная команда.
- Trim Trailing Whitespace — отдельный пункт Edit; NBSP не трогается;
  whitespace-only → пустая строка.
- Paste-конверсия не меняет поведение (`include_ws_only = false`).
- Memo — файлы по машинам, без общего горячего файла и без ротации общего лога.
- macOS — только ядро и портативные тесты; GUI-порт не делался; линия
  **заморожена 18.11**. Workflow `macos-core` остаётся как есть; его падение не
  блокирует Windows-работу и не требует правок без нового решения.

## 4. Что осталось

1. **Ручная UI-приёмка** — выполнена 18.11 (Computer Use + ручной прогон
   автора: overwrite-paste, BLOCK+plain full-дубль, VS-interop); замечаний нет.
   Открытых пунктов приёмки нет.
2. **Backlog Т14:** выровненная ось и все операции сделаны 18.11 (см. §0).
   Осталось: опция Classic для N≠M, независимые каретки (Alt+click,
   Ctrl+Alt+↑/↓, Ctrl+D/next occurrence), меню Multiple Carets и copy с
   нулевой оси.
3. **Тёмная тема UI:** меню/тулбар/статус-бар/диалоги/заголовок
   (`DWMWA_USE_IMMERSIVE_DARK_MODE`), режимы Auto/Light/Dark.
4. **Release/ASan** — прогон 18.11 выполнен и зелёный (см. §0); повторные
   запуски — только по явному указанию автора (`gate.bat release`,
   `build.bat DebugAsan` + `test.bat full Asan`).
5. **macOS** — не трогать. Если линия возобновится: включить `-Werror` на clang
   после чистки предупреждений, затем обсуждать GUI-порт отдельно.

## 5. Верификация

Из корня Windows:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Release/ASan — по указанию. macOS (не для текущей работы, для истории):

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

## 6. Git

Ветка `main`, HEAD `c96a0db Log the macOS core target`, рабочее дерево на
момент снимка чистое. Этот handoff-файл — новый. Последний macOS-прогон CI на
идентичном коде — run 44168359536 (arm64, 16 КиБ); следующий docs-only коммит
(`c96a0db`) ставит только запись в журнал и кода не меняет.
