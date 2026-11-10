## 2026-11-10 — C# lookbehind и captures.*.patterns

**Что сделано.** Генератор: unbounded lookbehind больше не skip — компилируется как line-bounded (`BrdLexVmIns.mask = 0xFFFF`); в `BrdLexVmProg` добавлен `last_mask_plus1` (last-byte prefilter по NFA: `\.\s*` → `{'.', пробелы}`, `using` → `{'g'}`, backref-тело — без фильтра). VM `lookbehind_ok` ограничивает ширину началом строки, отсекает кандидатов по last-/first-mask и прокидывает `init` в sub-program (это закрыло MD `(?<=_\1)`). `skip_patterns` больше не режется до 80 символов и печатается при `LEX_VM_DUMP_SKIP=1`.

**captures.*.patterns.** `capture_entries` собирает для capture с `patterns` вложенное состояние (resolve includes, кэш по `id(pats)`, защита от рекурсии); `BrdLexVmCapMap.sub_state` + флаг `SUBSTATE`; `scan_capture` перетокенизирует подстроку через `scan_one_line` (локальный стек 8 кадров, параметры `root_state`/`max_depth`, `cap_depth < 8`). Дополнительно `captures` на begin/end-правилах теперь fallback к `beginCaptures`/`endCaptures`/`whileCaptures`. Zero-width push'и (nested `\G`-begin) ретраятся на той же позиции до 8 раз — без этого `type-pattern` терял первый символ.

**Golden (Debug).** C# 95.49/96.9 (FN 112) → **100.00/100.0, FN 0**; JS 99.50 (FN 9) → 100.00; TS 99.69 (FN 2) → 100.00; MD 98.99 (FN 17) → 100.00, class 91.5→95.8; HTML 99.9→100.0 class; PHP 98.34→98.51 (FN 0, FP 9 — прежние); XML class 82.7→100.0; JSON/INI class →100.0. Batch 2 FN и PHP 9 FP — предсуществующие.

**Таблицы.** C# ins 33321→34895 (+4.7%); MD 161653→191612 (+18.5%, вложенные fence-грамматики); PHP 79713→106598 (+33.7%); `gen_lex_vm --all --check`, `make_lex_a_golden --check`, `gen_lang_table --check` сходятся.

**Проверки.** `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3; `test_brd_lex_a` 44/44. Perf: adversarial-строка 32 КБ «пробелы + токен» — предсуществующая квадратика (старый Release ~19 с, Debug ~100 с; вклад lookbehind <1%); `--slice sample_minified` 2 МБ — 0.75 мс (B-тир). Release-гейт не запускался (нужно явное разрешение).

**Остаток.** PHP 9 FP и batch 2 FN — старые приближения, не регресс. Отчёт: `docs/notes/lex_cs_lookbehind.md`; план — `docs/notes/plan_cs_lookbehind_2026-11-10.md`.
## 2026-11-10 — Release-гейт

**Результат.** `gate.bat release`: Release `/WX` собрался без предупреждений, 48/48 + perf 3/3. C# golden в Release — **100.00/100.0** (5.1 мс). `--slice sample_minified` 2 МБ — 0.28 мс (Debug 0.75). Adversarial 32-КБ «пробелы + токен»: старый Release 18.8–19.1 с → новый 21.7–22.7 с (+15–19%): квадратика предсуществующая, строка без `await` ведёт себя так же, поэтому это не lookbehind (вероятно, zero-width retry/рост таблиц). Строка `a`×32 КБ: 51→22 мс. Отчёт `lex_cs_lookbehind.md` обновлён.
