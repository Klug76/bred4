# Handoff: TTY-линия после T3 — приложение `br4` — 21.11.2026

Снапшот 21.11: **T3.1 и T3.2 выполнены** — консольный редактор `br4`
работает целиком (shell/цикл/файлы/рендер/клавиши → сканы с бюджетами,
палитра, клипборд OSC 52+exec, evict, диаг). **Приёмка в Terminal.app
(гейт T3.2) пока не проведена** — по явному разрешению автора (чек-лист
в §6). Предыдущие снимки: `handoff_tty_t2_2026-11-20.md` (T2-примитивы,
решения линии §0 — в силе), `handoff_tty_t1_3_2026-11-20.md`
(T1.1–T1.3), mac-линия — `handoff_mac_m9_12_2026-11-20.md`.

## 0. Принятые решения (20–21.11)

- **T3 делится**: T3.1 — скелет приложения (всё headless через fake-ops),
  T3.2 — сканы/палитра/клипборд/приёмка. После T3 — T4 (меню, мышь,
  settings, find, гуттер, split), T5 (миграции win/mac), T6 (CI).
- **ops.ud принадлежит реализации сейма** (не приложению): швы
  клипборда берут ud из `BrdEditEnv.ud` (= приложение), а не из
  `BrdTtyOps.ud`. Фейк тестов кладёт в ops.ud свой FakeOps.
- **Клетка несёт кластер целиком** (`BrdTtyCell.seq/seq_hash`, T2-
  поправка по прецеденту BrdTtyPaintState): NFD/ZWJ эммитятся сырыми
  байтами по явному CUP; prev-копии хранят висячий указатель — diff
  сравнивает hash+len, не разыменовывает. W≥3-кластер = base width 2 +
  continuation + филлеры-пробелы (стирание хвостов, advance терминала
  не доверяется).
- **Палитра — только fg** (bg терминала остаётся default всюду,
  kakoune-подход); dark-таблица = RGB-конверсия win `k_dark` (VS Code
  Dark+); **слоты = kind−1** (win-конвенция: style=kind+1, слот
  style−2); selection — REVERSE (не sel-цвет); truecolor по умолчанию,
  256 — env `BR4_TTY_COLOR=256` (Terminal.app COLORTERM не выставляет,
  но 24 бит умеет); квантователь — чистая функция.
- **Диаг в рендере** — UNDERLINE + error fg (без SGR 58); скобки —
  языковые (`brd_lang_brackets`): на plain-тексте пар нет. Прогресс
  скана — `scan NN%` в статуслайне (win-бар справа не переносится).
- **Клипборд**: copy всегда эммитит OSC 52; paste с пустым store →
  query `?` + `paste_pending` (300 мс) → EV_OSC52 (decode → store+paste)
  или exec-фолбэк; `osc52_available` кэшит «терминал отвечает»; проба
  exec-инструментов — **по read-стороне** (write-проба pbcopy очистила
  бы буфер), порядок pbpaste→xclip→xsel; policy: `popen(` разрешён
  только в `tty_clip_exec.c` (фиксированные argv).
- **Бюджеты сканов меряет платформа** через `ops.now_us` — core время
  не меряет; тесты управляют часами (tick_us — шаг на каждый вызов
  now_us).
- **Выход**: dirty-промпт `Save? (y/n/Esc)` inline в статусстроке
  (win-модальный диалог → промпт); EOF → quit без промпта; SIGINT/
  SIGTERM/SIGHUP → флаг → штатный выход (raw_leave/rmcup выполняются).
- **ESC-alone** разрешается флашем по таймауту wait_ms; ESC-цепь:
  выделение → (dirty?) промпт → quit.
- **Меню — T4** (решение 21.11): mcedit-стиль — menubar + dropdown,
  F9/F10, буквы-хоткеи, клики мышью (SGR 1006), Open/Save As через
  **минибуфер** с Tab completion (LCP + цикл кандидатов) и подсказками
  MRU/find-истории (`brd_mru`/`brd_find_prefs` в core; перечисление
  каталогов — будущий шов `tty_file_list_dir` в tty_file_io.c — policy
  не меняется).
- **Реестр отличий br4 от GUI** — roadmap §3.1 (ширины кластеров, один
  курсор при сплите, промпты едят строку, OSC 52 text-only, IME,
  перехваты хоткеев, alt-screen без скроллбэка, suspend/обрыв).

## 1. Что готово

- **T3.1** (`c77b084`; план+аудит `55cd883`): `src/platform/tty/`:
  `tty_app.{c,h}` (цикл: winch→resize, drain→decode→dispatch, seal
  tick, кадр по needs_paint, wait 16 мс → флаш ESC-alone, EOF→quit),
  `tty_main.c` (argv[1]→load; ошибки до alt-screen → stderr+1),
  `tty_session.{c,h}` (open: tty_file_read_bytes→brd_file_from_mem→
  brd_doc_from_file→prime→install→lang/diag attach→stat→flo_squeeze;
  save: brd_doc_serialize→write_atomic→stat→saved_once; diag-маппинг —
  копия win_session без schema-слоя), `tty_render.{c,h}` (кадр из
  cluster-карты: map_entry_at по first_cell, tab→пробелы/→, ESCAPE→×,
  W=2 base+continuation, W≥3 + филлеры; selection/block REVERSE;
  статуслайн cell-first Col — win-паритет), `tty_keys.{c,h}` (binds
  KEY/TEXT-cp, два прохода shift-blind, invisibles Ctrl+8+Alt+8,
  Ctrl+Q/Esc-цепь, bracketed paste — grow-буфер 256 МиБ → один
  paste_bytes). Alt-screen: raw_enter→1049h→2004h; выход 2004l→1049l→
  raw_leave→`flo exit: %zu …` в stderr (формат win_main.c:1442-1448).
  CMake: прод-пары `bred4_tty_objs`/`bred4_tty_app_objs` (конфиг-гейт
  FLO_DEBUG_MODE как у core) + тест-пары, exe `bred4_tty` (OUTPUT_NAME
  `br4`), `bred4_add_tty_app_test`.
- **T3.2** (`29c9059`; план+аудит `1591bb6`): `tty_scan.{c,h}` — тик по
  win-порядку (бюджетный `brd_edit_scan_step` 2 мс → quiet-gate 120 мс
  → `lex_step` (пин owner=1, адаптивный чанк 64 Б…64 КиБ вокруг цели
  2 мс, бюджет 5 мс; repair ≤3 мс; триггеры repaint: repaired, ватермарк
  пересёк полосу, pending-переход, троттл 50 мс) + diag (2 мс,
  gen-change) → evict 1 с (band viewport, 4096); prime при открытии
  (пин + 40 мс + diag 16 мс + repair); `scan_pending`/`progress` для
  статуслайна. `tty_theme.{c,h}` + painter-режим 256. Рендер: спаны
  строки (assign_styles — бинарный поиск, innermost wins), diag-
  подчёркивания, скобки, статуслайн `×esc / bin / N err[+] / scan NN%`.
  `tty_clip_exec.{c,h}` + paste-flow (см. §0). F8/Shift+F8 →
  NEXT/PREV_ERROR. Сигналы → штатный выход.
- **Тесты**: `test_tty_app` (20 кейсов: bootstrap-последовательность,
  рендер/статуслайн, печать/undo-merge, Shift-выделение, клипборд
  round trip, bracketed paste = один undo-шаг, wide/escape/таб-клетки,
  byte-identical save, промпт y/n/Esc, Esc-цепь, wrap/invis, resize
  winch+CSI 8;t, byte-feed инвариант, EOF, write-fail, **OSC 52 emit/
  query/ответ, exec-фолбэк (stub-бэкенд), скобки JSON**),
  `test_tty_scan` (4: quiet-window, prime/пины/цвета CONST, diag
  публикация + статуслайн, bounded ticks), `test_tty_theme` (3:
  значения палитры, квантователь, painter 256-снапшот),
  test_tty_clip (+BackendSeam), test_tty_paint (+SeqBytes,
  +Color256Mode). Полный блокирующий набор — **54/54** ctest (52→54:
  test_tty_scan, test_tty_theme; label `tty`).

## 2. Находки, о которых надо знать

- **ops.ud — сейма**: фейк, кастивший ud к FakeOps при ud=приложение,
  писал в поля BrdTtyApp → segfault в flo_live_state («DIRTY»-байтами).
  Швы клипборда — env.ud, не ops.ud.
- **fill_row обязан бланкировать строку** перед заполнением: без этого
  undo/скролл оставляли клетки прошлого кадра.
- **Палитра: слоты = kind−1** — поймано -Werror array-bounds на
  `syntax[BRD_LEX_K_INVALID=15]` при `SYNTAX_COUNT=15`; win-конвенция
  style=kind+1, brush slot=style−2 (win_d2d_wrap.cpp:199).
- **JSON красит true/false как CONST (0x4FC1FF)**, не KEYWORD.
- **Скобки — языковые**: `brd_lang_brackets(NONE)` = пар нет; тест
  скобок — на JSON-файле.
- **tty_file_write_direct с неверной длиной** (хвостовые NUL) → файл
  «бинарный» (0x00 в первых 8 КиБ) → lang NONE → нет лекс/diag
  (count==0 в тестах).
- **Paste поверх активного выделения замещает его** (win-паритет) —
  ожидания тестов с Ctrl+A+Ctrl+V переписаны.
- **utest ASSERT прерывает тест-функцию**: проверки после последнего
  ASSERT никогда не выполнялись — так нашлось, что декодер T2 отдавал
  paste-контент как TEXT при тестах, «проверяющих» PASTE (ASSERT стоял
  до REEXPECT; между блоками rec_run сбрасывает fail). Декодер и тест
  исправлены.
- **`tty_app_open(`** ловился fs_policy токеном `open(` → функция
  названа `tty_app_load`.
- **`tty_app_install` не трогает paste_eol загруженного дока** (CRLF —
  только для нового; у загрузки — первый EOL, brd_doc.c:731).
- **Статуслайн**: хвост читался за концом snprintf-строки (мусор);
  «…» = 3 байта на 1 клетку — tail = room−3.
- **fill_row бланкирует строку** — см. выше; **assign_styles** с капом
  TTY_STYLE_CAP 1024 (сверх — plain).
- Тестовые фейки: `app_feed` — очередь чанков (один chunk за read),
  `app_step` — одна итерация; `tick_us` — шаг часов на вызов now_us
  (бюджеты); ESC-alone разрешается флашем — ESC-последовательности в
  byte-feed инвариантах исключать.

## 3. Проверка

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error  # 54/54
```

Полные пути: `/Users/gladiator/.local/bin/cmake`, ninja. `br4` — симлинк
`~/.local/bin/br4` → `build/br4` (переживает пересборки; Debug-конфиг
несёт FLO_DEBUG_MODE=2). Ритм срезов: план → аудит (grep-вёрка) → код+
тесты; debug-печати удалять после зелёного; `-q` не использовать.

## 4. Инварианты

- Унаследованные (handoff T2 §4 + T1.3 §4): события декодера — заём до
  следующего feed (EV_OSC52 — владелец); painter не касается терминала,
  порядок эмита CUP→SGR→текст фиксирован; SIGWINCH — один volatile
  store; tty собирается только на NOT WIN32; FS в src/platform/tty —
  только tty_file_io.c (+popen — tty_clip_exec.c); `BrdEditMove`/
  `BrdEditCmd` только дополняются в конец; сеймы BrdEditEnv; время —
  `now_us` параметром; 52-байт снапшот-кодек — T5; clip_eol CRLF
  (win-паритет); core_pure; OOM-контракт.
- **Новые (T3.1)**: ops.ud принадлежит сейму; кадр строится с нуля
  (fill_row бланкирует); BrdTtyCell.seq — заём кадра, prev-копии не
  разыменовываются; ls/eol_policy paste_eol — CRLF только для нового
  дока; policy: FS-токены — tty_file_io.c, popen — tty_clip_exec.c.
- **Новые (T3.2)**: бюджеты — через ops.now_us; quiet-touch на
  TEXT/KEY/PASTE_* (RESIZE исключён); слоты палитры = kind−1; рендер
  только fg (bg default); paste_pending — единственный, повторный
  Ctrl+V при pending перезапускает дедлайн; exec-проба — read-сторона;
  сигналы — только volatile store → штатный выход.

## 5. Точки в дереве

- `src/platform/tty/` — tty_vmem/decode/paint/clip/term/file_io (T2) +
  tty_app/session/render/keys/main (T3.1) + tty_scan/theme/clip_exec
  (T3.2); заголовки рядом.
- `tests/` — test_tty_app (20), test_tty_scan (4), test_tty_theme (3),
  test_tty_decode/paint/clip/term/file_io (расширены);
  `check_fs_policy_tty.cmake` (владельцы: tty_file_io.c + popen в
  tty_clip_exec.c).
- `CMakeLists.txt` — BRED4_TTY_SOURCES (9 файлов), прод/тест-пары objs,
  exe `bred4_tty` (OUTPUT_NAME br4), `bred4_add_tty_test`/
  `bred4_add_tty_app_test`, `fs_policy_tty`.
- `docs/notes/` — roadmap `plan_tty_2026-11-20.md` (+§3.1 реестр
  отличий, меню в T4), планы/аудиты T3.1/T3.2, дизайн
  `design_edit_state_core_2026-11-20.md` (§6 — реестр расхождений),
  handoff'ы линии.
- `memo/facts-common.md` — «TTY-линия» (T1/T2/T3.1/T3.2 выполнены,
  что осталось); `memo/facts-macos.md` — TCC-промпт Documents;
  `memo/log-macos.md` — записи срезов.

## 6. Остаток backlog

- **Приёмка T3 в Terminal.app** (гейт T3.2, по явному разрешению
  автора): открыть/править/сохранить → `cmp` byte-identical; цвета
  синтаксиса .c/.json; diag-подчёркивания + `N err`; F8; скобки;
  copy→pbpaste (OSC 52 в iTerm2, фолбэк pbpaste в Terminal.app);
  paste из pbcopy; Ctrl+Q-выход; `flo exit: 0` в stderr. Записи —
  `memo/log-macos.md`.
- **T4 — паритет**: меню (menubar + dropdown, F9/F10, минибуфер с Tab
  completion/MRU — решение 21.11, core-модули brd_mru/brd_find_prefs
  готовы; шов tty_file_list_dir), мышь (SGR 1006 — декодер держит
  мусор-сейф), find-prompt (движок brd_find_search/collect готов),
  гуттер, settings.ini (`brd_ini`), persist вида, split (core готов:
  apply_foreign, owner-пины, evict-bands; TTY: два viewport, каретка
  неактивной панели рисуется клеткой). Детальный план — в ритме.
- **T5 — миграции win/mac на core** (оракул test_edit_matrix_win32;
  закрытие реестра расхождений: blockPage, copy-EOL LF, column-
  маркеры), **T6 — CI/Linux** (ubuntu: core+policy+TTY, label `tty`).

## 7. Git

Ветка `main`; push после каждого коммита; параллельная Windows-линия
активна — перед push всегда `git fetch`/`pull --rebase`. Коммиты
сессии: T3.1: `55cd883` (план+аудит) / `c77b084` (код) / `9e90ca3`
(лог) / `d0bea30` (факты); T3.2: `1591bb6` (план+аудит) / `29c9059`
(код) / `a7bc80d` (лог) / `2d6738e` (факты); попутно: `2a06986` (меню
в T4 + реестр отличий §3.1), `d1a7bb0` (реестр: сплит-курсор, промпт-
строка), `4279aa1` (минибуфер: Tab completion/MRU), `93538e5` (TCC-
факт mac). Тегов нет. Serena EOL: CRLF-файлы править Edit-инструментом,
memo/notes — LF; после чужих push проверять `git diff --numstat` на
перевороты.
