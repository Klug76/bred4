## 2026-12-07 — Trim+retry после отказа prepare и Windows-гейт

**Windows pull.** `68aed31..8aa630d` (fast-forward): фикс утечки `BrdFile` в OOM-хелпере `tests/test_brd_doc.c` (`FreshDoc` + `fresh_doc_close`) и запись в `memo/log-windows.md`. По логу Windows: `build.bat Debug` под `/WX` чисто (vendored C4028), `gate.bat` — Debug 63/63 + perf 3/3, `test_brd_doc` 141/141 без CRT-дампа; Release/Asan не запускались. После pull mac-дерево пересобрано, Debug `ctest -LE perf` 64/64.

**Trim+retry.** Реализован единственный отложенный пункт плана. `doc_pool_retry(doc, need)` отрезает историю до `pool_floor + need` и возвращает true только если снята хотя бы одна группа; `need` — реальный размер упавшей аллокации, а не исходная бюджетная оценка. Обёртки: `doc_activate_line` (длина строки + `BRD_GAP_INITIAL`), `doc_gap_reserve` (точный рост через новый `brd_gap_grow_bytes`), `doc_hist_prepare_plan` (payload + ops). В публичных правках повторяется только упавший prepare-шаг — структурный prepare (`split/merge/range`), history prepare или `apply_replace_*`; уже подготовленные ресурсы сохраняются. Trim с нулём групп не даёт повтора. Undo/redo retry не получили: trim во время применения op сдвигает индексы и освобождает payload, на который смотрит `apply_op`.

**Тест и гейты.** `DocPoolPressure.TrimRetryCompletesEdit`: файл с чистой строкой 64 КиБ, история 128 КиБ, балласт из пула оставляет <64 КиБ; активация строки не влезает, trim снимает историю, правка проходит. `test_brd_doc` 141/141; Debug 64/64; DebugAsan 52/52; UBSan 52/52. План §10 и `memo/facts-common.md` обновлены.
## 2026-12-07 — Интеграция LaTeX: сдвиг TTY-меню языков

**Rebase.** Перед push обнаружился `697c782` (LaTeX A-тир) из Windows; локальный коммит trim+retry перебазирован без конфликтов. По логу Windows: `gate.bat` Debug 63/63 + perf 3/3, генераторы `--check` чистые; Release/GUI не запускались.

**Mac-проверка.** Полная пересборка после интеграции: `test_tty_app` упал на `SyntaxMenuScrollsAndOff` — плоское меню языков получило строку LaTeX перед группой build, и жёсткий счётчик PgUp ×4 останавливался на индексе 1 вместо Auto (0). Исправлено одним дополнительным PgUp (коммит `cebf065`), после чего Debug `ctest -LE perf` 64/64. Вывод: новые языки ломают тесты с фиксированными счётчиками навигации — надёжнее выбирать по имени.
