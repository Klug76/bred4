# Аудит плана: SV-диагностики порт-листа и single-slash, WARN-рендер — 2026-12-22

**Вход:** `docs/notes/plan_sv_diag_warn_2026-12-22.md`.
**Метод:** read-only сверка плана с `brd_diag_sv.c`, `brd_diag.c/h`,
`brd_diag_internal.h`, бэкендами `brd_diag_{csv,markup,md,ini}.c`,
рендерами `win_edit_renderer_d2d.c`, `RowPainter.swift`, `tty_render.c`,
статусбарами/меню/тултипами и тестами `test_brd_diag.c`,
`test_render_win32.c`, `test_edit_win32.c`, `test_render_mac.swift`,
`test_tty_scan.c`.

**Вердикт:** approve-with-clarifications. Направление и разбиение верны,
блокирующих дефектов в плане нет, но перечисленные ниже границы нужно
держать явно при реализации — иначе чекпоинты SV потеряют состояние,
порт-лист даст ложные срабатывания на атрибутах, а WARN-рендер разойдётся
с тестовым швом и PNG-путём.

## P1 — держать явно

1. **Ёмкость SV-чекпоинта.** `SV_CKPT_HDR (64) + SV_CKPT_OPEN_MAX (80) *
   12 = 1024` — ровно `BRD_DIAG_CKPT_BLOB_MAX`, свободных байт в
   заголовке только 33-35 и 44-47. Новые `port_list_pending`,
   `header_import`, `last_sig`, `list_last_row/off/len` в них не
   помещаются. План (§2.2.5) предлагает `SV_CKPT_HDR` 72 +
   `SV_CKPT_OPEN_MAX` 79 (72 + 79×12 = 1020) или 80 + 78×12 = 1016;
   при реализации обязательно обновить и `state_save`, и `state_restore`
   (включая ветку `i >= stored` с аппроксимацией), иначе budget-тесты
   (`sv_budget_deterministic`, `sv_parameter_missing_comma_budget_matches`,
   новый port-list/single-slash budget) разойдутся между budget 1 и 4096.
   `slash_row/off` можно не сериализовать, только если `state_clean`
   по-прежнему запрещает чекпоинт при `pending_slash` (сейчас так);
   проверить, что `sv_row_end` не сохраняет незавершённый `/`.

2. **Атрибуты `(* ... *)` в порт-листе.** Без обработки `(*` как
   селекторной группы (план §2.2.3) закрытие `)` переводит
   `elem_phase` из `START` в `EXPR` (`sv_scan:932-948`), после чего
   следующий `input`/`output` попадёт под новое правило `EXPR + VALUE` и
   даст ложный `SV_MISSING_COMMA`. План это закрывает; в тесты обязательно
   включить `(* keep *) input logic a, (* mark *) output logic b` и
   missing comma после атрибута. Проверить, что `(*` в выражении default
   value (`phase == EXPR`) не принимается за атрибут.

3. **Severity при слиянии/сортировке.** `brd_diag_add_ex` жёстко ставит
   `ERROR` (`brd_diag.c:240`); `span_adjacent` (`:216-220`),
   `span_cmp` (`:259-266`), `tail_normalize` (`:334-340`) не смотрят на
   `severity`. Нужен `brd_diag_add_ex_sev`/`brd_diag_add_warn`/
   `brd_diag_add_ex_warn`, и `severity` должен входить в условие слияния,
   сортировки и дедупликации. Иначе соседние warning/error одного кода
   склеятся, а `tail_normalize` потеряет важность. `BRD_DIAG_SPAN_EOF`
   и `severity` — независимые поля; MD `UNCLOSED_FENCE` должен идти через
   warn+EOF.

4. **Приоритет красного и тестовый шов Win32.** `draw_diag_underlines`
   сейчас рисует каждый спан независимо (`:1212-1246`), а
   `diag_runs_for_row` (`:1176-1204`) отдаёт спаны без разбиения. Для
   правила «жёлтый только где нет красного» нужно вычитание error-интервалов
   из warning-интервалов и в painter, и в `record_diag_runs`; иначе тест
   увидит перекрытие, а картинка зависит от порядка отрисовки. В
   `BrdDiagRun`/`BrdGutterMark` (`win_edit_renderer_types.h`) добавить
   `severity`; `record_gutter_marks` должен выбирать error-бейдж при
   наличии error на строке, иначе warning. Проверить early-return
   `if (!view->doc || !r->brush_error) return;` — warning не должен
   пропадать/падать при отсутствии error-кисти.

5. **PNG-путь и жизненный цикл кистей Win32.** В `d2d_render_png`
   (`:2040-2105`) отдельный набор кистей с ручным save/swap/restore/release;
   `brush_warn`/`brush_warn_badge` нужно добавить и в
   `create_standard_brushes`/`release_brushes`, и в локальный PNG-набор
   (включая release после сохранения). Пропуск даст утечку или чёрный
   бейдж в PNG. Также `init_system_colors` (`win_theme.c:99-118`) обязан
   задать `theme->warn`, иначе High Contrast получит нулевой цвет.

6. **Mac/TTY-паритет и статусбары.** План (§2.4) покрывает Mac и TTY, но
   проверить при реализации:
   - `RowPainter.Theme` — отдельная палитра (не `BrdTheme`), light/dark
     `warn` задать в обоих; `DiagMark`/`PaintRow.hasDiag` меняются, поэтому
     поправить все конструкторы в `test_render_mac.swift` (`DiagMark(...)`,
     `row.hasDiag = true`) и `EditView.diagnostics()` — сейчас возвращает
     `any: Bool`, а для wrapped-строки gutter нужна severity всей
     логической строки, не только видимого visual row;
   - `drawDiags` принимает один `color`; передавать оба цвета/тему и
     вычитать error-клетки;
   - тултип Mac (`EditView.swift:1295+`) и Win (`diag_span_at`/
     `diag_span_first`) при перекрытии должны предпочитать error;
   - TTY: `highlight_cells` пишет клетку последним вызовом — два прохода
     (warning, затем error) дают красный приоритет; в gutter только
     foreground-цвет (`theme.warn`), фона клетки в tty нет — это отражено
     в плане; статусная строка `N err`/`M warn` должна помещаться в
     `tail[128]`;
   - `win_statusbar.c` использует `WCHAR diag[32]` (`:130`): `×N bin
     100+ err 100+ warn` может не поместиться — увеличить буфер и
     проверить точные строки `1 err`, `1 warn`, `1 err 1 warn`,
     `2+ err` (существующие тесты `Statusbar.ShowsDiagnosticCount` /
     `ShowsTruncatedDiagnosticCount` ждут точного совпадения).

## P2 — уточнения реализации

7. **Позиция missing comma.** Переход `list_missing_comma()` на
   `list_last_*` меняет ожидание `sv_parameter_missing_comma` (сейчас
   `count_row(doc, 2, ...)`, станет row 1 — предыдущий токен `)`/конец
   элемента). Это нужно явно поправить в тесте и проверить
   `sv_parameter_missing_comma_budget_matches`; `stmt_missing_sep` для
   `localparam` остаётся на текущем токене. `list_last_*` обновлять не
   только на идентификаторах, но и на числах, строках, закрывающих
   скобках (иначе `input int a = 1 output ...` подсветит не тот токен);
   при отсутствии `list_last_len` оставить fallback на текущий токен.

8. **Заголовок модуля и импорт.** `module`/`macromodule`/`interface`/
   `program`/`checker` — не все имеют block-кадр в `SvState` (в
   `block_open_id` нет `interface`/`program`), поэтому `port_list_pending`
   не должен зависеть от наличия block-кадра. Проверить сценарии:
   `module m;` (сброс на `;`), `module m #(...);`, `module m #(...) (...);`,
   `module m import pkg::*; #(...) (...);` (импорт не должен сбрасывать
   ожидание), `extern module`, вложенный `(` в default value, не-ANSI
   `module m(a, b);` (без ложных). Отдельно зафиксировать, что `#` и `(`
   на разных строках сейчас не входят в list-режим (`sv_row_end` чистит
   `pending_param`); ассет `нет запятой.sv` имеет `# (` в одной строке,
   так что это не блокер, но стоит записать как известное ограничение
   или поправить отдельно.

9. **Эвристика single-slash.** `last_sig` должен классифицировать
   ключевые слова (`block_is_close`/`block_open_id`/`stmt_is_block`/
   `stmt_is_start`/`list_type_word`/`list_direction_word`/
   `list_operator_word`) как `OP`, обычные идентификаторы/числа/строки/
   закрывающие скобки/escaped id — как `VALUE`. Учесть `$` (`$display`
   → `VALUE` после идентификатора), `1'b0` (число + `'` + `b0`),
   `::`/`.`/`#`/`,`/`;`, `//`/`/*`/`/=`, строки, комментарии,
   preprocessor. Явно закрепить в тестах: `/` после `)` control-заголовка
   (`if (a)\n/ comment`) даёт false negative (принято), `/` в конце
   строки решается в `sv_row_end` по сохранённой позиции, после warning
   остаток строки становится `SV_LINE_COMMENT` (не плодит скобочный
   каскад, но и не должен сбрасывать `stmt`/`list`). Проверить, что
   warning не эмитится в `pp_skip`/`SV_ESCAPED_ID`/строке/блок-комментарии.

10. **Переклассификация WARN.** Список §2.5 обоснован, но проверить
    семантику и тесты: `CSV_COLUMN_MISMATCH` — CSV допускает ragged-строки;
    `MARKUP_UNEXPECTED_TAG` эмитится только для HTML (`check_content`
    вызывается под `if (html)`); `MD_UNCLOSED_FENCE` — EOF-спан, нужен
    `brd_diag_add_ex_warn`; `INI_INVALID_LINE` — `.gitconfig` входит в
    `BRD_LANG_INI` (`s_ini_files`), bare key там легален; `SV_MISSING_BACKTICK`
    — `ifdef` не зарезервирован, эвристика может быть идентификатором.
    `YAML_TAB_INDENT` (запрет спецификации), `JSON_TRAILING_COMMA`/
    `JSON_INVALID_COMMENT` (strict JSON), `SV_TRAILING_COMMA` (нелегален в
    SV), `REG_MISSING_HEADER` (решение аудита 07.12) оставить ERROR.
    Существующие тесты проверяют только код/строку, поэтому смена
    severity их не ломает; добавить проверки `span.severity` и
    `brd_diag_counts`.

11. **Статус/меню/F8.** `brd_diag_counts` — O(n) по опубликованным спанам
    (cap 100 по умолчанию), приемлемо; `brd_diag_count` остаётся общим,
    поэтому меню/F8/`No errors found.` работают и при одних warning.
    Решить, нужен ли текст тоста «No errors found.» при только
    предупреждениях (не блокер); `brd_diag_next` ходит по всем спанам —
    предупреждения навигируются, это соответствует плану.

12. **Документация и внешний ассет.** `lex_probe1/verilog/assets/нет
    запятой.sv` — вне репозитория bred4; в тест зашить содержимое inline
    (или добавить фикстуру в `tests/assets`), не создавать зависимость от
    `lex_probe1`. В `docs/ARCHITECTURE.md` отразить: severity/warn-цвета,
    приоритет error, счётчики, ограничения (не-ANSI порт-лист; `/` после
    `)` control-заголовка; `#`/`(` на разных строках).

## P3 — покрытие и проверки

- Win32: `test_render_win32` (`BRED4_RENDER_DIAGNOSTICS`) — добавить
  warning-runs/бейджи, перекрытие (`<p><li>x` или эквивалент), 96/192 DPI,
  `record_gutter_marks` severity; `test_render_d3d_win32` тот же бинарник.
  PNG-путь проверить существующим/новым тестом, чтобы не потерять кисти.
- `test_edit_win32`: статусбар (`1 err`, `1 warn`, смешанный, truncated),
  тултип warning и приоритет error при перекрытии; `test_hermetic` — без
  `Sleep`/реального фокуса.
- Mac (`test_render_mac.swift`, Swift-компиляция) и TTY (`test_tty_scan.c`)
  на Windows-гейте не проверяются; нужен прогон на mac/POSIX (или WSL для
  tty-части), это отметить в журнале после реализации.
- Release-сборка в обычный гейт не входит (по правилам проекта); после
  реализации — `build.bat Debug`, `test.bat fast`, `gate.bat`; при
  необходимости отдельно `test.bat full`/Release по указанию.
- Ручная GUI-приёмка не требуется для парсера; визуал warn покрывается
  render-тестами, VM-скриншот — опционально.

**Что проверено и чисто:** расчёт ёмкости чекпоинта; наличие
`BrdDiagSpan.severity`; точки эмиссии/слияния спанов; точки рендера
Win/Mac/TTY и статусбаров; фактические коды-кандидаты WARN и их
модификаторы; формат существующих статусбар-тестов; отсутствие
зависимостей плана от `lex_probe1`.
**Не просмотрено:** фактический Swift-рантайм и вёрстка мака после
изменений, реальный TTY-терминал, производительность `brd_diag_counts` на
документах с лимитом, GUI-приёмка warn-цветов в VM.
