# План: P3-гигиена, пакет H3 — границы и усечение (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (раздел P3, «Границы/усечение»),
рабочие заметки аудита `%TEMP%\bred4_audit\notes.md` (E9-8, E13-5, E14-4,
E19-6), план этапа в шапке `plan_p3_h1_docs_dead_2026-12-13.md`, handoff
`handoff-2026-12-13-163043.md`. Независимый аудит плана —
`audit_plan_p3_h3_bounds_2026-12-13.md` (approve-with-changes; правки внесены:
`brd_doc_enter` вместо `insert_bytes`, шов «откуда restore», vspace/большой
`h_scroll` в hit-test, линия ≤ 8 КиБ в tty-кейсе, tty-guard перенесён на exec-
paste, `cont_row` остаётся `int`). Ритм: план → аудит → реализация.

## Принципы

- Каждое место — арифметическое сужение, дающее неверное значение **без
  падения**: правка делает поведение определённым на границе, а не меняет
  успешные пути.
- Где сужение недостижимо при текущих лимитах — ставится дешёвый guard с
  диагностикой, без теста на 4 ГиБ.
- Тесты — на реальном наблюдаемом эффекте; тест обязан падать на старом коде.
  Если проверка может «тихо» выродиться (fallback-путь, clamp), добавляется шов
  или вторая проверка, доказывающая, что нужный путь действительно выполнен.
- Формат diag-checkpoint'ов — **runtime-only** (arena в `BrdDiag`, на диск не
  пишется): расширение полей не требует версии/совместимости.

## H3A. `tty_render`: underflow `cols - x0` при gutter ≥ cols

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/platform/tty/tty_render.c:291-318` (`fill_row`) | `x0 = gutter ? tty_render_gutter_width(a) : 0;` (`:293`), в non-wrap ветке `win_span = (uint32_t)(cols - x0)` (`:317`) | при `x0 >= cols` (ширина gutter = `digits(line_count)+1`, минимум 3 — `:568-578`) `cols - x0` отрицателен, каст в `uint32_t` даёт ~4 Г·span: `win_last = win_first + span + MAP_FWD_MARGIN` (`brd_grid.c:160-161`) переполняется, `brd_grid_ensure_map` каждый кадр перестраивает окно карты; `win_end` (`tty_render.c:337`) тоже переполняется (рисует только клип `cell_put`) | после `blank_row` и вычисления `x0`: `if (x0 >= cols) return;` — текстовой области нет; гуттер/статус рисуются отдельными проходами с клипом |
| 2 | `tests/test_tty_app.c` | рендер с gutter тестируется, но не при `gutter >= cols` | нужен измеримый эффект: линия ≤ `BRD_GRID_LINE_LIMIT` (8000, `brd_deriv.h:19`) идёт через `build_whole` и на старом коде обходится целиком; линия > 8000 даёт окно всего ~254 кластера (span переполнен → `win_last` мал) и слабый дискриминатор | кейс `TtyApp.NarrowTerminalWithGutterSkipsTextMap`: `f.cols = 4`, `f.rows = 10`, doc: 2000 строк (line_count ≥ 1000 → gutter `digits+1` = 5 > 4), первая строка 7000 байт `'a'`; `gutter = true`; снять `brd_grid_debug_walk_stats` (`brd_grid.h:144-156`) до и после `tty_render_paint`; `ASSERT_LT(delta.rebuild_clusters_from_zero, 100)` — старый код обходит ~7000 кластеров, фикс — 0. Включить `core/brd_grid.h` в тест; `f.cols` до init достаточно (`tty_app_install` сам зовёт `tty_app_on_resize`), `tty_render_paint` публичен (`tty_render.h:16`) |

## H3B. diag: 16-битные row/off в checkpoint-блобах

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 3 | `src/core/diag/brd_diag_docker.c:290-311` (save), `:313-334` (restore) | `heredoc_row/off`, `first_row/off` пишутся по 2 байта | строки/offset ≥ 65536 обрезаются: после resume из checkpoint (`brd_diag.c:403-448`) `docker_eof` (`:263-280`) публикует `UNCLOSED_HEREDOC` в строке `row & 0xFFFF` (и `off` в младших 16 битах) | 32-битные LE (по 4 байта), blob +8; проверку restore поднять с `6 + delim_len + 8` до `+ 16` |
| 4 | `src/core/diag/brd_diag_ini.c:170-180` (save), `:182-193` (restore) | `cont_row` (int) и `cont_col` — по 2 байта | `ini_eof` (`:158-168`) публикует `CONTINUATION_EOF` в обрезанной строке/колонке | 32-битные LE, blob 6 → 10, `len < 10`; `cont_row` оставить `int`, писать `(uint32_t)s->cont_row` (значение `-1` при `cont == 0` не читается), читать `(int32_t)` — иначе `/W4 /WX` C4296/C4245 на `cont_row >= 0` и присваивании `-1` |
| 5 | `src/core/diag/brd_diag_md.c:95-105` (save), `:107-119` (restore) | `fence_row/fence_off` — по 2 байта | `md_eof` (`:84-93`) публикует `UNCLOSED_FENCE` в обрезанной строке (`fence_off` структурно ≤ 3 — `:61-64`, расширяется для единообразия) | 32-битные LE, blob 6 → 10, `len < 10` |
| 6 | `src/core/diag/brd_diag_internal.h`, `brd_diag.c:403-448` | нет способа узнать, откуда пришёл resume | `resume_pick` при отсутствии checkpoint'а молча откатывается к блоку 0; при полном рескане EOF-диагностика пересчитывается из живого состояния и тест пройдёт **на сломанном коде** | добавить в `BrdDiag` test-only поле `int debug_resume_block` (инициализировать `-1` при attach/init), заполнять выбранным блоком в block-ветке `resume_pick`; тест читает `doc->diag->debug_resume_block` (образец — тесты уже читают `doc->diag->scan_off`) |
| 7 | `tests/test_brd_diag.c` | resume из checkpoint'ов тестируется, но не на строках > 65535 | `brd_doc_insert_bytes` **не расщепляет строку**: `line_count` не меняется, `rows_changed` остаётся false, convergence по сохранённому blob'у (`brd_diag.c:1003-1027`) переиспользует старый EOF-tail — truncation не наблюдаема даже на сломанном коде | helper `resume_row_case(lang, marker_line, code)`: doc из 70000 строк, **строки-филлеры пустые** (для INI непустая строка сбрасывает `cont`, `brd_diag_ini.c:105-113`; для docker/md пустые допустимы), в строке 65600 — незакрытая конструкция (`RUN <<EOF` / `a = b\` / ```` ``` ````); `scan_all`; затем `brd_doc_enter(doc, 69000, 0, &ei, &nr, &nc)` (`brd_doc.c:2807-2864`) — меняет `line_count`, `rows_changed` true, tail/eof очищаются; `scan_all` снова; `ASSERT_EQ(68992, doc->diag->debug_resume_block)`, `ASSERT_GE(count_row(doc, 65600, code), 1)`, `ASSERT_EQ(0, count_row(doc, 64, code))` (65600 & 0xFFFF = 64). Три кейса — docker/ini/md. Проверять конкретный `code` (docker в строке 65600 может дать ещё `NO_FROM`/`FROM_NOT_FIRST`) |
| 8 | `tests/test_brd_diag.c` | offset-половина не покрыта | docker `heredoc_off` и ini `cont_col` могут быть > 65535 | один дополнительный docker-кейс: строка 65600 = 70000 байт `'x'` + `RUN <<EOF`, после того же `enter`+rescan проверить через `brd_diag_line_view`, что стартовая колонка `UNCLOSED_HEREDOC` ≥ 65536 (а не младшие 16 бит) |

## H3C. `win_statusbar`: unchecked `swprintf`

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 9 | `src/platform/win32/win_statusbar.c:63-87` | `used += (size_t)swprintf(hex + used, 32 - used, ...)` | при `-1` (ошибка/усечение) `used` астрономический, `32 - used` underflow'ит — запись за буфер. Единственный накопительный unchecked-вызов в файле (`:56,:64,:118,:124,:135` отбрасывают ограниченные результаты) | `int w = swprintf(...); if (w < 0 \|\| (size_t)w >= 32 - used) { hex[used] = 0; break; } used += (size_t)w;` — NUL перед выходом, т.к. усекающий вызов MSVC может оставить недописанный хвост |

## H3D. win32 hit-test: float32 cell за 2²⁴

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 10 | `src/platform/win32/win_edit_view.c:313-319` (`cell_of_client_x`), callers `win_edit_input.c:89,765`, объявление `win_edit_internal.h:186` | `float`: `(client_x - pl) / cw + (float)h_scroll`, результат кастуется в `int32_t` | при `h_scroll > 2^24` float32 теряет чётность: BLOCK-выделение и vspace-каретка получают cell на 1–2 меньше/больше | вернуть `double`; внутри явный `float cx = (float)client_x;` для `text_area_x` (иначе C4244 под `/W4 /WX`), затем `(cx - (double)pl) / (double)cw + (double)h_scroll`; callers: `(int32_t)cell_of_client_x(st, (double)x)`. `text_area_x` остаётся float — клик-координата целая и ограничена окном |
| 11 | `tests/test_edit_win32.c` | hit-test покрыт на обычных прокрутках; `hit.cell` потребляется только в vspace/BLOCK (`brd_edit_core.c:954-966,984`) | `win_edit_debug_set_selection` **не** делает reveal (`win_edit_ctl.c:591-624`), а обычный click использует `hit.col`, не `hit.cell` — тест из первой версии плана прошёл бы и на сломанном коде | кейс `Edit.HitTestKeepsCellPastFloatPrecision`: doc из одной короткой строки `"aa"`; `win_edit_set_vspace(g_edit, true)`; выставить `g_doc->max_cells = 20000000` (тестовая фабрикация, как `test_render_win32.c:1971-2004`; `max_cells` читают и другие тесты), отправить `WM_HSCROLL`/`SB_RIGHT` (`win_edit_input.c:1214-1217`) — `h_scroll` встанет у `max_cells - vp + margin`; прочитать `win_edit_debug_view(...).h_scroll`, `win_edit_debug_geometry` → `pl`, `cw`; `k = (h_scroll & 1) ? 0 : 1`; `win_edit_debug_click(edit, (int)(pl + (k + 0.5f) * cw), pad_top + 2, false, false)`; `ASSERT_EQ(h_scroll + k, view.caret_cell)`. Ожидаемое нечётное > 2²⁴; float-путь даёт чётное. Клик в пол-клетки — не на границе кластера. Много-мегабайтная строка не нужна — нет walk'ов, кейс остаётся в fast-бюджете |

## H3E. paste: сужения длины

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 12 | `src/platform/win32/win_edit_clipboard.c:495-527` (`paste_source_bytes`) | `uint32_t n` накапливает UTF-8 длину всего клипа (`:505`); источник — UTF-16 из `CF_UNICODETEXT` | клип > 2 ГиБ (UTF-16) даёт UTF-8 > 4 ГиБ → `n` переполняется; буферный лимит документа тут не защищает (клип не ограничен `BRD_MAX_DOC_BYTES`), guard'а нет | **до** malloc: `if (wlen > (size_t)UINT32_MAX / 4u) { win_log(WIN_LOG_ERROR, "clipboard: paste too large (%Iu chars)", wlen); free(text); return false; }` — `brd_sesc_put_cp` даёт ≤ 4 байта на UTF-16 unit |
| 13 | `src/platform/tty/tty_keys.c:200-222` (`tty_keys_paste_via_exec`) | `size_t len` кастуется в `uint32_t` в трёх местах (`:211,214,219`); `run_read` растит буфер без cap'а (`tty_clip_exec.c:94-170`) | достижимое сужение: внешний clipboard-инструмент может отдать > 4 ГиБ; OSC52-путь **не** сужается — декодер ограничен `BRD_TTY_OSC_MAX = 8 MiB` (`tty_decode.c:26,377-385`), его guard не нужен | после `tty_clip_exec_read`: `if (len > UINT32_MAX) { snprintf(a->msg, sizeof a->msg, "paste: too large"); a->needs_paint = true; free(bytes); return; }` (образец сообщения — `:1011-1012`) |

## Тесты и гейты

- `build.bat Debug`, `test.bat fast`; `gate.bat` (Debug 74/74 + skip-check +
  perf 4/4).
- #2 — только POSIX: WSL
  (`cmake -S /mnt/e/cpp/work/bred4 -B /tmp/<dir> -G "Unix Makefiles"`,
  `--target test_tty_app`).
- #7/#8 — `test_brd_diag` (fast/core), 70000 строк укладываются в 4 МБ пул
  теста; три/четыре кейса — доли секунды.
- #11 — `test_edit_win32` (fast/win32) без мега-строки, без walk'ов.
- #9/#12/#13 — code-only (форматы/размеры за пределами достижимого), проверка
  разбором кода; Asan/Release не нужны. Release — только по указанию автора.

## Риски

- #7: без `brd_doc_enter` (или иной смены `line_count`) тест вакуумный:
  convergence переиспользует EOF-tail. Поле `debug_resume_block` обязательно —
  положительный `count_row` сам по себе не доказывает restore из checkpoint'а
  (fallback на блок 0 пересчитывает состояние с нуля).
- #11: `h_scroll` после `SB_RIGHT` зависит от `visible_cells` и
  `ES_H_SCROLL_MARGIN_CELLS` — паритет не фиксирован, `k` выбирается по факту;
  `caret_cell` в vspace может превышать длину строки — это и есть проверяемый
  путь. Фабрикация `max_cells` не влияет на другие кейсы: значение живёт до
  конца теста, `open_text` в следующем тесте создаёт новый doc.
- #2: глобальные walk-счётчики; между замерами только один `tty_render_paint`
  без wrap, других потребителей карты нет; порог 100 отделяет 0 от ~7000.
- #3–#5: arena переиспользует слот, если новый blob не длиннее старого; при
  росте 6→10/14 слот выделяется заново — запаса `BRD_DIAG_CKPT_BLOB_MAX` и
  арены достаточно. Convergence сравнивает байты одного нового формата.
- #8: строка 70 КБ > 8000 — карта окном, но диагностика heredoc не зависит от
  карты; проверяется только колонка span'а.
