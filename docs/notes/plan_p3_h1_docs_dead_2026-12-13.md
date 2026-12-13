# План: P3-гигиена, пакет H1 — документы/комментарии и мёртвый код (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (раздел P3, ≈130 находок), рабочие
заметки аудита `%TEMP%\bred4_audit\notes.md` (детали с file:line), решения
автора 2026-12-13 (направление — P3-гигиена). Ритм: план → независимый аудит
плана → реализация пакетами.

Этап делится на пакеты по характеру находок; этот документ детализирует **H1**
(самый дешёвый, без изменения поведения, кроме одной bounds-правки):

- **H1 (этот план):** комментарии/документы ↔ код, мёртвый код и API без
  владельцев.
- H2: утечки/жизненный цикл (popup'ы `win_find_init`/`build_menus`, `ensure_ole`
  sticky, `win_find_destroy` на ранних выходах, `chdir`/логи/уровни).
- H3: границы/усечение (`tty_render.c:317` underflow, 16-битные row/col diag,
  `swprintf` статусбара, float32 hit-test, int-сужения paste).
- H4: ошибка vs «молча ничего» (max_cells, soak collect, `ckpt_full`,
  FindController OOM).
- H5: POSIX/tty + mac-специфика (JSONC, CSI `...R`, kitty CSI-u, Alt+F, lock
  failures, lp stdin; mac CRC/путь case/BOM/INI/Recent/invisibles/recovery 64 МБ).
- H6: производительность (`brd_doc_line_len` O(строка), break-lists, scan_md,
  `g_font_families`, PrintPainter, clip_exec probe, scan_row).
- H7: CI/инструменты (`release.yml`, `build.bat Asan` vs `test.bat Asan`,
  timeout-minutes, плавающие actions, `profile.bat`, acceptance/replay).
- H8: пул и тестовая инфраструктура (decommit page size, `brd_oom` ring,
  тайминговые assert'ы, monkey opt-in, вакуумные тесты).

## H1: принципы

- Комментарий/документ приводится к **фактическому поведению**; поведение в H1
  не меняется, кроме bounds-check в `tty_print_font.c` (ложное обещание «all
  reads are bounds-checked» иначе остаётся дырой).
- Мёртвый код удаляется только при **нулевых ссылках** (grep по `src/`, `tests/`,
  `tools/`); публичные API, которые используют только тесты/бенчи, не удаляются,
  а помечаются в заголовке как test/bench seams (не хотим терять покрытие пула).
- Детали, которые нельзя проверить кодом (tty/mac), проверяются на mac/tty
  машине после pull; на Windows компилируется только core/win32.

## H1A. Контракты пула и памяти

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/core/flo_pool.h:42-55` | «misuse aborts … a size request that would wrap» | `flo_pool.c:658-661,821-824,878-881`: size overflow → `brd_oom_report("flo","size_overflow")` + NULL/false у try-вызовов | убрать size-wrap из «misuse/abort»; описать как OOM-класс: try возвращает NULL/false, после OOM-отчёта fatal-обёртка abort'ит |
| 2 | `src/core/flo_pool.c:10-20` | «Pool exhaustion is FATAL … aborts in every configuration» | try-call'ы возвращают NULL/false, пул остаётся валидным; abort'ят fatal-обёртки; `flo_alloc_static` возвращает NULL при исчерпании слотов (`:864-867`), `flo_pool_create` — NULL (`:702`); guard'ы есть в `brd_doc.c:1141-1144` (сам комментарий тоже говорит «exhaustion fatal», хотя `:1151` — `flo_try_alloc_kind`), `win_main.c:595`, `win_recovery.c:617` | переписать: allocation entry points; try — отказ+OOM-отчёт; fatal-обёртки — abort; guard'ы — примеры, не «исключение»; поправить и комментарий `brd_doc.c` |
| 3 | `src/core/brd_gap.h:105-107` | «Growth happens in the pool, whose exhaustion is fatal: the insert always completes» | `brd_gap.c:196-210`: рост только в `brd_gap_reserve`; при missed reserve — `brd_oom_report("api","brd_gap.insert.capacity")` + abort | описать контракт prepare→commit: insert требует reserve; missed reserve — нарушение API, не OOM |
| 4 | `docs/ARCHITECTURE.md:263` | «резерв 1 ГБ» | редакторы/CLI — 512 МБ (`win_main.c:61,1726`, `win_dlg_open.c:297`, `tty_app.c:25,136`, `tty_cli.c:16,182`, mac `DocLoader.swift:74,92`, `RecoveryStore.swift:93`); print-снапшот считает пул от line-array (`brd_print.c:94-97`); smoke — 4 МБ (`smoke/main.swift:4`), bench — 1024 МБ (`bench_enter.c:233`) | заменить на «редактор/CLI резервируют 512 МБ; print-снапшот — от line-array; smoke/bench/тесты — свои размеры» (учесть `:365`, где уже 512) |
| 5 | `tests/posix_vmem.h:4-13` | «shipped product always uses win_vmem.c» | tty — `tty_vmem.c`, mac — `mac_vmem.c`; posix_vmem — только тесты | переписать: test-only VMemOps; shipped-реализации по платформам |

## H1B. Комментарии модулей

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 6 | `src/core/brd_file.h:22-23` | бинарность: NUL в первых 8 КБ, для UTF-16 пропускается | `brd_file.c:46-66`: для не-UTF-16 — NUL-скан первых 8 КБ; для UTF-16 текст декодируется, затем тот же `detect_binary` по декодированным байтам, плюс controls вне TAB/CR/LF ≥1/5 скана и byte-escapes ≥8 и ≥1/30 всего декодированного тела | описать фактическую эвристику с absolute floor 8 и знаменателем «весь декод», не 8 КБ |
| 7 | `src/core/lex/brd_lex.h:8-25,214-216` | tier A «not part of this layer yet»; `span_kind_at` «never starts a scan» | tier A существует (`lexa_line_spans`); `brd_lex_span_kind_at` (`brd_lex.c:301-312`) отсекает `row >= lex_valid_to` до вызова и скан не запускает; может оценить span'ы запрошенной строки и при `row == a_next_row` расширить watermark на строку (`brd_lex_a.c:645-658`) | обновить только устаревшую фразу про tier A; «never starts a scan» оставить, при желании уточнить «evaluates the requested row, never starts the on-demand/background scan» |
| 8 | `src/core/diag/brd_diag.h:192-193` | «unknown key attaches without schema checks» | `brd_diag.c:546`: unknown key → `return false` (fail loudly) | заменить на «unknown key rejected; previous pass kept» |
| 9 | `src/platform/win32/win_edit.h:122-123` | `Ctrl+Shift+8/9` | акселератор-таблица `win_edit_edit.c:444-445` — `Ctrl+8/9`; меню `win_main_menu.c:356` — `Ctrl+8` | заменить на `Ctrl+8`/`Ctrl+9` (Shift не участвует) |
| 10 | `src/platform/mac/edit/EditState+Clipboard.swift:128-129` | «empty clip changes nothing unless it covers a rectangle; bare caret and zero-width axis are no-ops» | `emptyPasteNoop`: stream selection → false → paste с пустым клипом очищает выделение | добавить в комментарий: stream selection очищается, rectangle/axis — особые случаи |
| 11 | `src/platform/tty/tty_print_font.h:11` | «All reads are bounds-checked» | `tty_print_font.c:185`: `range + 2*lo + ro + 2*(cp-first)` не проверяется; `ro` 16-бит, `cp-first` до 65535, возможен uint32-wrap; `cmap_pick` валидирует массивы против `cmap+cmap_len`, но не glyphIdArray | **код:** хранить конец format-4-субтаблицы (`cmap_end`) в `TtyPrintFont`, валидировать `length`-поле (`o+2`) при init; в `gid4` — `uint64_t off = (uint64_t)range + 2*lo + ro + 2*(cp-first); if (off + 2 > sub_end) return 0;`; format 12 не трогать (уже ограничен group-count). Комментарий уточнить; тест — см. гейты |
| 12 | `tests/test_brd_wrap.c:354-355` | «above the 64 KiB default budget» | тест сам ставит 64 КиБ (`:382,:454`), дефолт — 64 МиБ (`brd_wrap.h:30`, `brd_wrap.c:662,793-795`); ошибка — слово «default» | «above the 64 KiB budget this test installs»; дефолт 64 МиБ — отдельной фразой |
| 13 | `tests/test_edit_win32.c:2839-2842` | «Timings are real-time based; sleep overshoots…» | тест гоняет `win_edit_debug_advance_ms` (виртуальные часы), `Sleep` нет | заменить на «virtual clock; WM_TIMER advances by debug_advance_ms» |
| 14 | `src/core/brd_history.h:183-188` | ссылка на `memo/facts-windows.md` в комментарии о чанках | файл есть в репо (не «внешнее» знание), но комментарий должен быть самодостаточным; факт согласуется с `brd_history.c:91` (`brd_calloc`) | переписать без ссылки: первый push коммитит/обнуляет чанк на Windows, POSIX — лениво |

## H1C. Мёртвый код и API без владельцев

| # | Место | Факт | Правка |
|---|---|---|---|
| 15 | `brd_history.h:206,208`, `brd_history.c:478-479` | поля `last_row`/`last_type` только пишутся; читается только `last_col_end` | удалить поля и записи; `last_col_end` оставить |
| 16 | `brd_save.c:187-190,220-226` | `emit_line` никогда не возвращает `(size_t)-1`; обе проверки мёртвые | удалить проверки и ветки `free/return NULL` |
| 17 | `flo_pool.c:940` (`flo_recalloc`), `flo_pool.c:928-933` (`flo_try_recalloc`), `flo_pool.h:162,191`, `flo_pool.c` (`flo_check_magic`) | нет вызовов ни в `src/`, ни в `tests/`, ни в `tools/`; `flo_try_recalloc` вызывается только `flo_recalloc` | удалить пару `flo_recalloc` + `flo_try_recalloc` (объявление/реализация), а также `flo_check_magic`; риск-заметку расширить на оба публичных объявления в заголовке |
| 18 | `flo_pool.h` `flo_alloc_static`/`flo_alloc_dynamic`/`flo_try_alloc_dynamic`/`FLO_ALLOC*`/`flo_report` | `FLO_ALLOC`/`FLO_ALLOC_RESERVE` — тесты/бенчи/probe; `flo_alloc_*`/`flo_try_alloc_dynamic` — тесты; `flo_report` — bench/probe; `FLO_CALLOC`/`FLO_CALLOC_RESERVE` (`:222,230`) — ноль ссылок вне заголовка | `FLO_ALLOC*`/`flo_alloc_*`/`flo_report` **не удалять**: пометить как test/bench/probe seams; `FLO_CALLOC`/`FLO_CALLOC_RESERVE` удалить по правилу нулевых ссылок |
| 19 | `brd_sesc_source_len` (`brd_sesc.h:67`, `.c:686`) | вызывает только `test_brd_sesc.c:472`; пара к `source_to_text` | **не удалять**: публичный helper с regression-тестом; при желании пометить «test-covered helper», но это не мёртвый код |
| 20 | `tools/tmparse.py:29-30,1333` | `PROBE`/`CENSUS` используются `main()`; файл `r1_census/census.json` внешний | не мёртвый код; не трогать в H1 |
| 21 | `release.yml:151-157` | захардкоженные release notes | вне H1: перенести в H7 (notes-файл/`body_path`) — требует решения по процессу релиза |

Проверено и **не** входит в H1 (ложные/устаревшие претензии аудита):
`brd_file.c` escape-комментарий уже совпадает с кодом (1/30);
`brd_ini.h` про section-строки корректен (заголовки потребляются);
`brd_alloc.h` корректен; `brd_grid.c:179-183` — комментарий под вопросом, но
инвариант не подтверждён (H3/H4 при касании); `brd_sesc_source_len` — см. #19.

## Тесты и гейты

- Комментарии/документы: сборка не меняется; `build.bat Debug` + `test.bat fast`.
- #11 (tty font): новый кейс в `test_print_tty.c` — копия `test_font_fmt4`,
  парсинг format-4 через `cmap_sub` (`seg2`/`end`/`start`/`delta`/`range`).
  Дискриминирующий кейс для сегмента 1 (`'A'`): `cmap_sub=0x7C`, `range=0xC8`,
  патч `idRangeOffset=126` → чтение попадает в `0x148` (первый advance в hmtx,
  1233); старый и len-only варианты вернут 1170, корректная subtable-граница —
  0. Дополнительно `0xFFFF`-кейс — под ASan или heap-буфер с отравленным хвостом.
  `test_print_tty` собирается только при `NOT WIN32` (`CMakeLists.txt:829-874`),
  гонять на mac/Linux через `build.sh`/`ctest`, не `test.bat`; на Windows
  отметить в memo.
- #15/#16/#17: grep на отсутствие символов; `build.bat Debug`, fast, `gate.bat`.
- Asan/Release не нужны: изменения — комментарии, удаление мёртвого кода и один
  bounds-check (tty), покрываемый тестом на mac/tty.

## Риски

- Удаление `last_row`/`last_type` может задеть невидимые использования —
  проверка grep по всем `.c/.h/.swift/.py`; при сомнении оставить с
  комментарием.
- `flo_recalloc`/`flo_try_recalloc`/`flo_check_magic` могут быть частью
  внешнего API (проект solo, но проверить историю/README); удалять парой, при
  сомнении оставить и пометить.
- #11 меняет поведение только на битом шрифте (gid 0 вместо чтения соседней
  таблицы); валидные шрифты не затронуты; проверка обязана быть по концу
  cmap-субтаблицы, не по `len`, и в 64-битной арифметике.
- Комментарии в tty/mac не компилируются на Windows; окончательная проверка —
  на mac/tty после pull; `test_print_tty` там обязателен для #11.
- `test_brd_wrap.c` #12: исправить не только «64 KiB → 64 MiB», но и смысл
  абзаца (тестовый бюджет ниже дефолта); проверить константы в тесте.
