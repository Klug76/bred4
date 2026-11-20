# Аудит docs/notes/plan_tty_t3_2_2026-11-21.md (план T3.2)

Дата: 2026-11-21. Метод: вёрка адресов плана с кодом (чтение
определений + grep). Код не менялся.

**Вердикт.** Противоречий нет; все адреса подтверждены чтением,
поправки — примечания ниже.

## Подтверждено

1. **win_edit_internal.h:30-59** — константы 1:1: SCAN_INTERVAL_MS 15,
   SCAN_BUDGET_MS 2.0, SCAN_STEP_ROWS 64, LEX_SCAN_CHUNK_BYTES 64 KiB,
   LEX_SCAN_CHUNK_MIN 64, LEX_SCAN_CALL_TARGET_MS 2.0,
   LEX_SCAN_BUDGET_MS 5.0, LEX_PRIME_BUDGET_MS 40.0,
   LEX_REPAIR_BUDGET_MS 3.0, DIAG_SCAN_BUDGET_MS 2.0,
   DIAG_PRIME_BUDGET_MS 16.0, DIAG_SCAN_CHUNK_BYTES 16 KiB,
   LEX_INPUT_QUIET_MS 120.0, LEX_PROGRESS_REPAINT_MS 50.0,
   WRAP_SCAN_CLUSTER_CAP 8192.
2. **win_edit_input.c:698-802** scan_step_timer — порядок max_cells →
   quiet-gate (`!lex_quiet_active()` → lex_step + diag_run; иначе
   repair-only при `!brd_lex_scan_pending`) → wrap-цикл; тихая ветка
   (:744-752) — bounded repair без скана. **lex_target :502-511** —
   target = `valid_to < vbot ? vbot+rows : -1`. **lex_scan_budget
   :518-544** — адаптивный чанк (половить при dt > 2×цели, удвоить при
   dt < 0.5×цели, кап 64 КиБ, пол 64 Б). **lex_step :637-682** — пин,
   бюджетный скан, repair, репейнт-триггеры (repaired>0, ватермарк
   пересёк полосу, переход pending→done, mark_due троттл 50 мс).
   **lex_prime :588-610** — пин + скан до vbot+rows (40 мс) + repair;
   **diag_prime** = diag_run(16 мс). **scan_pending :452-461** —
   max_scan_active/lex/diag/visible_missing/wrap-idle.
3. **lex_visible_missing/lex_row_repairable :402-424** — repair-условия:
   `row < valid_to`, `!brd_lex_row_spans_ready`, `len <=
   BRD_LEX_LINE_MAX`, `brd_doc_line(doc,row)->pad != 0xFFFF`;
   `brd_doc_line` — public inline (brd_doc.h:198) — порт 1:1.
   republish: `brd_lex_republish_rows(doc, vtop, last, …)` до бюджета.
4. **win_theme.c:39-68** — k_dark: bg 0.118, text 0.831, dim 0.502,
   sel (0.450,0.300,0.620), bracket (0.220,0.420,0.620), error
   (0.957,0.278,0.278), syntax[15] — все значения прочитаны
   (comment…invalid), RGB-конверсия ×255 округлением. Системная тема
   (from_sys) в TTY не переносится — только dark-таблица.
5. **apply_lex_styles :760-777** — style = kind+1, бинарный поиск
   первого кластера по byte_off >= span.start, перекрытие «поздний
   спан побеждает», gaps сбрасываются в 0. Спаны line-абсолютные:
   win матчит их против map byte_off (line-absolute) на срезах —
   `brd_lex_line_view` (brd_lex.c:246-263) отдаёт спаны независимо от
   окна запроса.
6. **win_statusbar.c:118-137** — формат `×%u` (escape_count), ` bin`,
   `%u err` / `%u+ err` при `brd_diag_truncated` (brd_diag.h:125);
   `brd_diag_count` :122, `brd_diag_gen` :123 (смена → репейнт).
7. **brd_diag_line_view :131** — `const BrdDoc*, int row, const
   BrdDiagSpan **out, uint32_t *count`; BrdDiagSpan {row, start, end
   (внутри строки), code, severity, flags}.
8. **brd_view.h:45-49** — `brk_kind` 0 = нет пары (считается при
   движениях каретки, не в кадре); brk_row0/col0, brk_row1/col1,
   brk_len0/len1 — байтовые длины литералов.
9. **win_main.c:1397-1430** — EVICT_PERIOD_MS 1000, band от видимых
   панелей (`win_edit_visible_band`), `brd_doc_deriv_evict(doc, bands,
   n, 4096)`; лог evicted — win_log, TTY не логирует.
10. **quiet-touch вызовы** — 7 сайтов (:1054, 1262, 1294, 1376, 1389,
    1479, 1500) — ввод/скролл/мышь; TTY: touch на каждое событие
    TEXT/KEY/PASTE_* (не RESIZE — win ресайз окно не двигает).
11. **check_fs_policy_tty.cmake** — токены (fopen/open/openat/freopen/
    rename/renameat/unlink/remove/mkdir/mkdtemp/mkstemp/stat/lstat/
    opendir/truncate/tmpfile/pathconf), разрешён один файл
    (read_owner tty_file_io.c); `popen(` содержит подстроку `open(` →
    поправка обязательна; структура «один токен — один владелец»
    расширяется до второго владельца для popen.
12. **tty_clip.h** — osc52_encode(text, len, sel, query, &len) и
    osc52_decode(seq, len, &out, &out_len, &sel) — контракты совпадают
    с планом; сел 'c'.
13. **brd_lex_pin_rows_for(doc, uintptr_t owner, first, last)** /
    **pin_clear(owner)** — owner-ключ (brd_lex.h:175-177); TTY-владелец
    — константа 1.
14. **Сигналы**: tty_term.c держит только SIGWINCH (raw_enter ставит,
    raw_leave снимает); SIGINT/SIGTERM/SIGHUP не установлены — флаг в
    tty_app.c конфликтов не имеет; handler только volatile store.

## Примечания (принято)

- **Quiet-gate и скролл**: win двигает quiet_until на скролл/мышь тоже
  — TTY touch на все события ввода, RESIZE исключён (выше подтверждено).
- **Прогресс-бар win (4-px, scan_mark_progress :563-580) и MARK_HOLD
  220 мс** не переносятся: TTY — `scan NN%` в статуслайне, дедлайн-холд
  «полный кадр после завершения» опущен (косметика).
- **Repaint-триггер «ватермарк пересёк полосу»**: win-условие
  `after > before && before < vbot && after > vtop` — переносится
  буквально.
- **OSC 52 query-ответ**: сел из decode может быть 'c'/'p'/'s' —
  TTY принимает любой (терминалы отвечают тем же селом); вставка через
  store (column=false).
- **Exec-порядок**: на mac — pbpaste/pbcopy; linux — xclip → xsel; оба
  флага фиксированы (`-o -selection clipboard`, `-i -selection
  clipboard`; xsel: `-o --clipboard`, `-b`). Probe — первый вызов,
  кэш до конца сессии.
- **`brk_len0/len1`** — байтовые длины (скобка-сурогатная пара до 2 б).
