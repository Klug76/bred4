# План: SV-диагностики порт-листа и single-slash, WARN-рендер — 2026-12-22

**Цель:** добавить в SystemVerilog-валидатор две недостающие диагностики
(`missing comma` в ANSI-порт-листе и подозрительный одиночный `/`), включить
реальную поддержку `BRD_DIAG_SEV_WARN` в ядре и на всех платформах
(жёлтая волна с приоритетом красной, жёлтый фон номера строки), а также
перевести в WARN те существующие диагностики, где ошибка была завышена.

**Вне объёма (backlog):** угадывание точного места потерянной скобки и
подсветка возможного интервала, fix-by-AI, новые проверки, отложенные в
`plan_diag_manual_2026-12-07.md` (табы рецептов Makefile, дубликаты меток
BAT, `setlocal`/`pushd`), любые изменения в `E:\cpp\work\lex_probe1`.

## 1. Текущее состояние (проверено по коду)

- `src/core/diag/brd_diag_sv.c`:
  - list-автомат включается только на `#(`: `pending_param` ставится на `#`,
    `param_open = pending_param && c == '('`, затем `list_start()` с
    `list_depth = depth` после push (`:842`, `:894-900`). Обычный порт-лист
    `module m ( ... );` в list-режим не попадает; вложенные скобки внутри
    list отсекаются условием `depth == list_depth`.
  - `list_ident()` (`:606-647`) не считает `input`/`output`/`inout`/`ref`
    разделителями: после `output sck` фаза остаётся `SV_ELEM_NAME`,
    следующий `input` проходит как продолжение элемента, поэтому
    `output sck\n input sd` не диагностируется даже в list-режиме.
  - `list_missing_comma()` (`:597-604`) ставит спан на текущий токен,
    обнаруживший ошибку (для `parameter` — на второй `parameter`), а не на
    конец предыдущего элемента; `stmt_missing_semi()` уже использует
    `stmt_last_row/off/len`.
  - одиночный `/` в `sv_scan()` (`:844-861`) обрабатывает только `//`, `/*`
    и отложенный `/` в конце чанка; иначе падает в `stmt_op()` и
    трактуется как деление. Левый операнд не проверяется.
  - `SvState` (`:45-79`) не хранит класс последнего значимого токена,
    признак заголовка модуля и позицию последнего токена list-элемента.
    Чекпоинт SV — ровно `SV_CKPT_HDR (64) + SV_CKPT_OPEN_MAX (80) * 12 =
    1024` байта (`BRD_DIAG_CKPT_BLOB_MAX`), свободных байт в заголовке
    33-35 и 44-47.
- `src/core/diag/brd_diag.c`, `brd_diag.h`, `brd_diag_internal.h`:
  - `BrdDiagSpan.severity` есть в публичной структуре, но
    `brd_diag_add_ex()` (`brd_diag.c:240`) всегда ставит
    `BRD_DIAG_SEV_ERROR`; `brd_diag_add()` — обёртка над ним. Вызовов
    `BRD_DIAG_SEV_WARN` в коде нет.
  - `span_adjacent()`, `span_cmp()`, `tail_normalize()` не учитывают
    `severity` при слиянии/сортировке/дедупликации.
  - Публичный API умеет только `brd_diag_count()` (общее число) и
    `brd_diag_line_view()`/`brd_diag_next()`; отдельного счёта ошибок и
    предупреждений нет.
- Рендер и UI:
  - Win32 (`win_edit_renderer_d2d.c`): красная волна по всем спанам
    (`draw_diag_underlines`, `:1212-1246`), красный бейдж в gutter
    (`draw_gutter_diag_badge`, `:1356-1367`), один цвет `BrdTheme.error`
    (`win_theme.h:28`, `win_theme.c` light/dark/system). Тестовый шов
    `BrdDiagRun`/`BrdGutterMark` (`win_edit_renderer_types.h`) не содержит
    severity. PNG-путь держит отдельный набор кистей с ручным
    save/swap/restore/release (`win_edit_renderer_d2d.c:2040-2105`).
  - Mac (`RowPainter.swift`): свой `RowPainter.Theme` (не `BrdTheme`),
    `DiagMark` только `cell0/cell1`, `PaintRow.hasDiag` — bool;
    `drawDiags()` рисует все метки `theme.error`, `drawGutter()` — красный
    бейдж по `hasDiag`. `EditView.diagnostics()` (`:1117-1144`) отдаёт
    `marks` + `any`; tooltip (`:1295+`) берёт первый спан строки/первый
    перекрывающий.
  - TTY (`tty_render.c`): все спаны подчёркиваются `theme.error`
    (`:385-392`), номер строки красный при любом диаге (`:634-641`),
    статус — `N err` (`:536-539`); `BrdTtyTheme` только foreground-цвета,
    фона клетки нет.
  - Статусбары (`win_statusbar.c:136`, `EditView.swift:1174`,
    `tty_render.c:536`) считают `brd_diag_count()` и пишут `err`;
    включение меню/навигации (`win_main_menu.c:209`,
    `EditView.swift:1917`) проверяет `count > 0`; F8/Shift+F8 идут по всем
    спанам через `brd_diag_next()`.

## 2. Решение

### 2.1. Severity в ядре

1. В `brd_diag_internal.h` добавить API эмиссии с явной важностью, не ломая
   существующие вызовы:
   - `brd_diag_add_ex_sev(d, row, start, end, code, flags, severity)`;
   - `brd_diag_add_warn(d, row, start, end, code)`;
   - `brd_diag_add_ex_warn(d, row, start, end, code, flags)` (для EOF-warning,
     например Markdown fence).
   `brd_diag_add()` и `brd_diag_add_ex()` продолжают ставить `ERROR`.
2. Учитывать `severity` в `span_adjacent()`, `span_cmp()` и проверке
   дубликатов `tail_normalize()`; иначе соседние спаны одного кода разных
   важностей склеятся или потеряют важность при EOF-слиянии.
3. Публичный API в `brd_diag.h`:
   `void brd_diag_counts(const BrdDoc *doc, uint32_t *errors, uint32_t *warnings);`
   (NULL-указатели допустимы; один проход по опубликованным спанам).
   `brd_diag_count()` остаётся общим числом для меню/F8/лимита.
4. Статусбары: показывать `N err` и `M warn` (раздельно, при наличии);
   при `brd_diag_truncated()` добавлять `+` к ненулевому счётчику.
   Существующий формат `1 err`/`2+ err` сохраняется для документов только с
   ошибками. F8/Shift+F8 и включение меню остаются по общему числу
   (предупреждения тоже навигируются). Тултип: при перекрытии в одной
   клетке/строке gutter выбирать error-спан, иначе warning.

### 2.2. SystemVerilog: missing comma в порт-листе

1. **Заголовок модуля.** Добавить в `SvState` байтовые флаги
   `port_list_pending` и `header_import`:
   - при идентификаторе `module`/`macromodule`/`interface`/`program`/
     `checker` (вне комментариев/строк/директив) выставлять
     `port_list_pending = 1`;
   - `import` при `port_list_pending` выставляет `header_import = 1`, чтобы
     `;` после `import pkg::*;` не сбрасывал ожидание порт-листа;
   - `;` при `br_depth == 0`: если `header_import` — сбросить только его,
     иначе сбросить `port_list_pending` (модуль без портов, конец заголовка);
   - `(` при `br_depth == 0` и `port_list_pending` (и не `param_open`) —
     открыть list-режим: `push_frame`, `list_start()`, сбросить
     `port_list_pending`, `continue` (как для `#(`). Параметр-лист `#(...)`
     идёт прежним путём и `port_list_pending` не сбрасывает.
   - Вложенные `(`/`[`/`{` внутри порт-листа уже отсекаются
     `depth == list_depth`; `;`/`)` закрывают list как раньше.
2. **Правило разделителя.** В `list_ident()` добавить
   `list_direction_word()` (`input`, `output`, `inout`, `ref`):
   - если `elem_phase == SV_ELEM_NAME || elem_phase == SV_ELEM_EXPR` и
     `last_tok == SV_TOK_VALUE` — `SV_MISSING_COMMA`, затем
     `elem_phase = START`, `last_tok = OP`, `sel_active = 0`;
   - если `elem_phase == START` — вести себя как `list_type_word`
     (`last_tok = OP`, фаза не меняется);
   - это зарезервированные слова SV, поэтому ложных срабатываний на
     «тип + имя» (`parameter my_type P`) нет. Не-ANSI список
     `module m(a b);` по-прежнему не диагностируется (неоднозначно).
3. **Атрибуты `(* ... *)`.** В `sv_scan()` в ветке `(` при
   `list_active && depth == list_depth` распознавать `(*` (следующий байт
   `*`) как селекторную группу наравне с `[`: при фазе `START`/`NAME`
   ставить `sel_active = 1`, `sel_depth = depth + 1`. Тогда закрытие
   атрибута не переводит `elem_phase` в `EXPR` и не даёт ложный
   missing-comma перед следующим `input`/`output`.
4. **Позиция спана.** Добавить в `SvState` `list_last_row/off/len` и
   обновлять их на каждом значимом токене list-режима (идентификатор,
   число, строка, закрывающая скобка, оператор/разделитель). Изменить
   `list_missing_comma()`: если `list_last_len != 0`, ставить спан на
   последний токен предыдущего элемента (`sck` в строке 9 для
   `нет запятой.sv`), иначе fallback на текущий токен. Это меняет
   ожидаемую строку в существующем тесте `sv_parameter_missing_comma`
   (было row 2 → станет row 1, на `)`/конец предыдущего параметра);
   `sv_localparam_missing_separator` (stmt-путь) не меняется.
5. **Чекпоинты.** Новые поля (`port_list_pending`, `header_import`,
   `last_sig`, `list_last_row/off/len`, при необходимости `slash_row/off`)
   сериализовать в `sv_state_save()`/`sv_state_restore()`.
   Текущий SV-заголовок 64 байта + 80 кадров × 12 = 1024 байта впритык:
   расширить `SV_CKPT_HDR` до 72 (или 80) и соответственно уменьшить
   `SV_CKPT_OPEN_MAX` (72 + 79×12 = 1020 ≤ 1024; 80 + 78×12 = 1016),
   либо упаковать новые поля в свободные байты; решение зафиксировать в
   коде и проверить budget-тестами.
6. **Тесты** (`tests/test_brd_diag.c`):
   - точное содержимое `нет запятой.sv`: один `SV_MISSING_COMMA` на
     row 8 (строка 9), спан на `sck`; без ложных на `#(...)`;
   - валидный ANSI-порт-лист (`input`, `output logic`, `[3:0]`, default
     value, `(* attr *)`, `import pkg::*;` перед `#(...)`);
   - missing comma между `input a`/`output b`, между `input logic a` и
     `input logic b`, после default value; trailing comma в порт-листе
     по-прежнему `SV_TRAILING_COMMA`;
   - не-ANSI `module m(a, b);` — 0 ошибок; `module m;` — 0;
   - budget-детерминизм (1 байт ≡ 4096) для port-list comma.

### 2.3. SystemVerilog: одиночный `/` (possible comment)

1. В `SvState` добавить `last_sig` (`SV_SIG_NONE`, `SV_SIG_OP`,
   `SV_SIG_VALUE`) и обновлять его вне комментариев/строк/директив:
   - `VALUE`: обычный идентификатор, число, строка (с открывающей `"`),
     закрывающая `)`, `]`, `}`, escaped identifier (`\...`);
   - `OP`: ключевые слова/типы/блочные слова/направления/операторы,
     открывающие скобки, `;`, `,`, `:`, `#`, `=`, `.`, `::` и прочие
     разделители; `$` перед системной функцией не должен ломать итог
     (`$display` → `VALUE` после идентификатора).
   Классификацию идентификатора делать через существующие
   `block_is_close`/`block_open_id`/`stmt_is_block`/`stmt_is_start`/
   `list_type_word`/`list_direction_word`/`list_operator_word`; иначе —
   `VALUE`.
2. В `sv_scan()` при `c == '/'` в обычной фазе:
   - `//` и `/*` — существующая обработка комментариев, без warning;
   - `/=`: считать оператором (`last_sig = OP`), не warning;
   - иначе, если `last_sig != SV_SIG_VALUE`: эмитить
     `BRD_DIAG_SV_POSSIBLE_COMMENT` со `severity = BRD_DIAG_SEV_WARN` на
     байт `/` и переводить остаток строки в `SV_LINE_COMMENT` (подавить
     каскад скобок/строк в тексте комментария; `sv_row_end` вернёт
     `NORMAL`);
   - если `last_sig == SV_SIG_VALUE`: это формальное деление
     (`a / b`, `a\n / b`, `(a) / b`), поставить `last_sig = OP` и
     продолжить как оператор;
   - `/` в конце чанка/строки: сохранить позицию (`slash_row/slash_off`);
     при следующем байте того же ряда решить по `//`/`/*`; в `sv_row_end`
     при оставшемся `pending_slash` и `last_sig != VALUE` эмитить warning
     на сохранённый `/` (деление без левого операнда невозможно).
3. Код и сообщение: `BRD_DIAG_SV_POSSIBLE_COMMENT` в `BrdDiagCode`,
   `brd_diag_message()` → `"Possible comment: use '//'"`.
4. Сериализация `last_sig`, `slash_row/off` в чекпоинт SV (см. 2.2.5);
   `state_clean` по-прежнему не сохраняет незавершённый `pending_slash`.
5. **Тесты:** warning в начале файла, после `;`, после `begin`/`end`,
   после `(`, после `,`, `= / b`; **нет** warning для `a / b`,
   `(a + b) / 2`, `a\n / b`, `a /= b`, `//`, `/* */`, строки,
   escaped-id, `define`-строк, `$display(a) / b`; warning + подавление
   скобочного каскада для `/ (note`; budget 1 ≡ 4096; `severity == WARN`.

### 2.4. WARN-рендер и UI

Цвета: Win light `warn = #BF8803` (0.749, 0.533, 0.012), dark
`#CCA700` (0.800, 0.655, 0.000); Mac light/dark — те же значения;
TTY dark `0xCCA700`; системная/High Contrast тема Win —
`warn = from_sys(COLOR_WINDOWTEXT, 1.0f)` (как `error`, чтобы сохранить
контраст; различие цветов в HC не гарантируется). Бейдж — тот же цвет с
alpha 0.22, что и error.

1. **Win32 D2D** (`win_theme.{h,c}`, `win_edit_renderer_d2d.c`,
   `win_edit_renderer_types.h`):
   - добавить `BrdTheme.warn`, `brush_warn`, `brush_warn_badge` во все
     точки жизненного цикла: `create_standard_brushes`, `release_brushes`,
     `d2d_set_theme`, и отдельный набор в `d2d_render_png` (save/swap/
     restore/release — иначе утечка/чёрный бейдж в PNG);
   - `draw_diag_underlines`: рисовать error-спаны красным; warning-спаны —
     жёлтым только на участках, не покрытых error-спанами той же строки
     (вычитание интервалов по клеткам/пикселям, не просто порядок
     отрисовки); на одной клетке красный всегда приоритетнее;
   - `draw_gutter_diag_badge`: если на строке есть error — красный бейдж,
     иначе если есть warning — жёлтый; `gutter_badge_rect` без изменений
     (скрытый gutter по-прежнему не рисует);
   - в `BrdDiagRun` добавить `severity` (и warning-runs уже разбиты вокруг
     error), в `BrdGutterMark` — `severity` строки; тесты проверяют
     96/192 DPI, перекрытие (например HTML `<p><li>x`: warning
     `UNEXPECTED_TAG` и error `UNCLOSED_TAG` на одном спане), бейджи
     error/warn/оба, PNG-путь;
   - тултип (`win_edit_input.c`): `diag_span_at`/`diag_span_first` при
     выборе из перекрывающихся спанов отдают error.
2. **Mac** (`RowPainter.swift`, `RowSource.swift`, `EditView.swift`,
   `MacSession.swift`):
   - `RowPainter.Theme.warn` (light/dark); `DiagMark` получает
     `severity`; `PaintRow` — `hasError`/`hasWarn` (или severity строки)
     вместо одного `hasDiag`;
   - `EditView.diagnostics()` мапит `span.severity`, считает severity
     всей логической строки (для gutter на wrapped-строках);
     `drawDiags()` рисует warning-сегменты жёлтым вне error-сегментов;
     `drawGutter()` — красный/жёлтый бейдж; тултип предпочитает error;
   - статусбар `N err` + `M warn`; `MacSession` отдаёт оба счётчика.
3. **TTY** (`tty_theme.{h,c}`, `tty_render.c`):
   - `BrdTtyTheme.warn = 0xCCA700`; подчёркивания: сначала warning
     (жёлтый underline), затем error (красный) — красный перекрывает
     жёлтый в клетке; номера строк: error → `theme.error`, только warning →
     `theme.warn`, иначе caret/dim (фона клетки в tty нет — это
     осознанное отличие от GUI);
   - статусная строка `N err` / `M warn`.
4. **Статусбары/меню:** `win_statusbar.c`, `EditView.swift`,
   `tty_render.c` используют `brd_diag_counts()`; существующие тексты
   `1 err`/`2+ err` сохраняются; добавить тесты `1 warn`, `1 err 1 warn`,
   truncated warn. Меню/F8 — по общему `brd_diag_count()`.

### 2.5. Аудит существующих кодов на WARN

Новый `SV_POSSIBLE_COMMENT` — WARN. Для существующих кодов предлагается
перевести в WARN только случаи, где формат/спецификация допускает
конструкцию или проверка эвристична:

| Код | Где | Почему WARN |
|---|---|---|
| `BRD_DIAG_CSV_COLUMN_MISMATCH` | `brd_diag_csv.c:52` | CSV допускает разное число полей; это эвристика единообразия |
| `BRD_DIAG_MARKUP_UNEXPECTED_TAG` | `brd_diag_markup.c:445` (только HTML) | content model — рекомендация; браузеры восстанавливают дерево |
| `BRD_DIAG_MD_UNCLOSED_FENCE` | `brd_diag_md.c:91` | CommonMark закрывает fence на EOF; вероятная опечатка, не отказ |
| `BRD_DIAG_INI_INVALID_LINE` | `brd_diag_ini.c:136` | диалекты INI различаются (например `.gitconfig` допускает bare key) |
| `BRD_DIAG_SV_MISSING_BACKTICK` | `brd_diag_sv.c:768` | `ifdef` не зарезервированное слово SV; эвристика может быть идентификатором |

Остальные коды остаются ERROR (в т.ч. `JSON_TRAILING_COMMA`/`JSON_INVALID_COMMENT`
в strict JSON, `SV_TRAILING_COMMA`, `YAML_TAB_INDENT`, `DOCKER_FROM_NOT_FIRST`,
`SSH_EMPTY_BLOCK`, `REG_MISSING_HEADER`). Отложенные проверки из
`plan_diag_manual_2026-12-07.md` (табы Makefile, дубликаты меток BAT,
`setlocal`/`pushd`) не включаются — backlog. Для `MD_UNCLOSED_FENCE`
использовать `brd_diag_add_ex_warn()` с `BRD_DIAG_SPAN_EOF`.

### 2.6. Документация и backlog

- `docs/ARCHITECTURE.md` (раздел диагностики): severity, жёлтая волна/
  бейдж, приоритет error, статусбары, новые SV-проверки и ограничения
  (не-ANSI порт-листы; `/` после `)` control-заголовка не диагностируется).
- `memo/facts-common.md` — дежурный факт о severity/warn-цветах и
  `brd_diag_counts` (in place, после реализации).
- `docs/PLAN.md` — в backlog: локализация потерянной скобки/интервал,
  fix-by-AI; отложенные warn-проверки.
- `memo/log-windows.md` — запись после реализации и проверок.

## 3. Verification

- `build.bat Debug`, `test.bat fast` (включает `test_brd_diag`,
  `test_render_win32`, `test_edit_win32`), затем `gate.bat` (Debug ctest +
  perf); Release — только по отдельному указанию.
- Проверить `test_render_win32` и `test_render_d3d_win32` (тот же бинарник),
  PNG-тест при наличии; `test_hermetic` не ломать (без `Sleep`/фокуса).
- Mac: `./build.sh Debug` + `ctest --test-dir build/Debug -LE perf`
  (`test_render_mac`, `test_brd_diag`); TTY/POSIX-тесты (`test_tty_scan`) —
  на POSIX-машине или WSL, Windows-гейт их не запускает.
- Проверить, что `lex_probe1/verilog/assets/нет запятой.sv` (внешний
  ассет) даёт ровно одну диагностику на строке 9 в GUI-прогоне по
  необходимости; в юнит-тест зашить то же содержимое inline.
- Ручная GUI-приёмка в VM не обязательна для парсера; визуал warn
  проверяется render-тестами (при желании — скриншот в VM).
