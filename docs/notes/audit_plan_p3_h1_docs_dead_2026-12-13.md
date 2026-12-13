# Аудит плана P3-H1: документы/комментарии и мёртвый код (2026-12-13)

**Вход:** `docs/notes/plan_p3_h1_docs_dead_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом; каждая строка плана
сверена с деревом, история/ссылки проверены `git grep`, для tty-шрифта разобрана
структура cmap-субтаблицы и фикстура. Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — блокеров нет; 6 major-поправок, иначе план
заменит один неверный комментарий другим или оставит новый bound без теста.

## Major

1. **#4: строка ARCHITECTURE и «все вызывающие 512» неверны.**
   «резерв 1 ГБ» — `docs/ARCHITECTURE.md:263` (не 253); `:365` уже говорит 512.
   512 МБ — у редакторов/CLI (`win_main.c:61,1726`, `win_dlg_open.c:297`,
   `tty_app.c:25,136`, `tty_cli.c:16,182`, mac `DocLoader.swift:74,92`,
   `RecoveryStore.swift:93`), но печать считает свой пул
   (`brd_print.c:94-97`: line-array bytes / 1 МиБ + 2), smoke — 4 МБ
   (`smoke/main.swift:4`), bench — 1024 МБ (`bench_enter.c:233`).
   **Правка:** «редактор/CLI резервируют 512 МБ; print-снапшот считает пул от
   line-array; smoke/bench/тесты — свои размеры».

2. **#6: факт про UTF-16-детект неполон/неверен.** `detect_binary_utf16`
   (`brd_file.c:55`) вызывает `detect_binary(BRD_ENC_UTF8, text, scan)` на
   декодированных байтах, т.е. NUL-скан остаётся; пропускается только сырой
   NUL-скан для UTF-16. Плюс absolute floor 8 (`:45,61`), а знаменатель escape —
   весь декодированный текст, не 8 КиБ.
   **Правка:** «Non-UTF-16: NUL в первых 8 КиБ. UTF-16: текст сначала
   декодируется, затем тот же NUL-скан по декодированным байтам; controls вне
   TAB/CR/LF ≥1/5 скана; byte-escapes ≥8 и ≥1/30 всего декодированного тела».

3. **#7: утверждение про `span_kind_at` — обратное реальности.**
   `brd_lex.c:305` отсекает `row >= doc->lex_valid_to` до `lexa_line_spans`
   (`:309`), а `a_version_guard` не понижает watermark; on-demand-ветка
   `lexa_line_spans_impl` (`brd_lex_a.c:603-616`) из этого API недостижима.
   API может оценить span'ы запрошенной строки и при `row == a_next_row`
   расширить watermark на строку (`:645-658`), но скан не запускает.
   **Правка:** «never starts a scan» оставить; обновить только устаревшую фразу
   про tier A; при желании добавить «evaluates the requested row, never starts
   the on-demand/background scan». «Far jump may initiate a scan» относится к
   `brd_lex_line_spans`/tier-B fallback, не к этому API.

4. **#11: проверка по `f->len` памяти безопасна, но слаба и может переполниться.**
   `tty_print_font.c:185`: `range + 2*lo + ro + 2*(cp-first)`; `ro` 16-бит,
   `cp-first` до 65535, сумма может уйти в uint32-wrap. `cmap_pick`
   (`:79-92`) валидирует массивы против `cmap+cmap_len`, но не glyphIdArray;
   граница должна быть концом cmap-субтаблицы (или `cmap+cmap_len`), не `len`:
   иначе битый offset читает соседнюю таблицу (hmtx).
   **Правка:** хранить `cmap_end`/end format-4-субтаблицы в `TtyPrintFont`,
   провалидировать `length`-поле по `o+2` при init; в `gid4` —
   `uint64_t off = (uint64_t)range + 2*lo + ro + 2*(cp-first); if (off + 2 >
   sub_end) return 0;`. Format 12 не трогать: `gid12` уже ограничен
   group-count-валидацией (`:70-77`).

5. **#11: тест как описан вакуумный и не проверяет cmap-границу.**
   Фикстура 444 байта (`test_print_tty_font_data.c:6,36`), `range_off` в
   генераторе нулевые (`tools/gen_test_font.py:63`), патч возможен. Но
   `idRangeOffset=0xFFFF` уводит чтение на ~65 КиБ — без ASan старый код может
   прочитать замапленную память и вернуть 0, тест пройдёт до фикса; реализация
   с `len`-границей тоже пройдёт.
   **Правка:** дискриминирующий кейс для сегмента 1 (`'A'`): `cmap_sub=0x7C`,
   `range=0xC8`, патч `idRangeOffset=126` → чтение попадает в `0x148` (первый
   advance в hmtx, 1233), старый и len-only вернут 1170, корректная
   subtable-граница — 0. Кейс `0xFFFF` — под ASan или heap-буфер с отравленным
   хвостом. `test_print_tty` собирается только при `NOT WIN32`
   (`CMakeLists.txt:829-874`), гонять на mac/Linux через `build.sh`/`ctest`, не
   `test.bat`.

6. **#12: «64 MiB» в контексте было бы неверно.** Комментарий
   `test_brd_wrap.c:354-355` говорит «64 KiB default budget», но тест сам
   ставит 64 КиБ (`:382,:454`) через `brd_wrap_debug_set_byte_budget`; дефолт —
   64 МиБ (`brd_wrap.h:30`, `brd_wrap.c:662,793-795`). Ошибка — слово
   «default», а не число.
   **Правка:** «above the 64 KiB budget this test installs»; дефолт 64 МиБ —
   отдельной фразой.

7. **#17: пропущен `flo_try_recalloc`.** Объявлен `flo_pool.h:162`, реализован
   `flo_pool.c:928-933`, единственный вызывающий — `flo_recalloc` (`:942`).
   **Правка:** удалять `flo_recalloc` и `flo_try_recalloc` вместе (или оставить
   оба как намеренный fallible API); `flo_check_magic` — тоже публичное
   объявление в заголовке, риск-заметку расширить.

8. **#18: `FLO_CALLOC*` — не test/bench seams, а ноль ссылок.**
   `FLO_ALLOC`/`FLO_ALLOC_RESERVE` используются тестами/бенчами/probe;
   `FLO_CALLOC`/`FLO_CALLOC_RESERVE` (`flo_pool.h:222,230`) не упоминаются
   нигде вне заголовка. **Правка:** удалить оба calloc-макроса по правилу
   нулевых ссылок (или пометить как unused convenience, но не как seam).
   `flo_report` используется bench/probe — это верно.

## Minor

9. **#2 покрывает не всё:** `brd_doc.c:1141-1144` тоже говорит «pool contract
   makes exhaustion fatal», а `:1151` использует `flo_try_alloc_kind`; guard'ы
   есть в `win_main.c:595`, `win_recovery.c:617`; `flo_alloc_static` возвращает
   NULL при исчерпании слотов (`flo_pool.c:864-867`), `flo_pool_create` — NULL
   (`:702`). **Правка:** включить `brd_doc.c` в #2; писать «allocation entry
   points», а guard'ы — примерами, не «исключением».

10. **#1: «abort through OOM policy» неточно.** Политики нет: try-путь зовёт
    `brd_oom_report`, затем `flo_realloc`/`flo_alloc`/`flo_alloc_dynamic` →
    `pool_fatal_alloc` (`flo_pool.c:807-811`) печатает и abort'ит.
    **Правка:** «после OOM-отчёта fatal-обёртка abort'ит» (ср.
    `brd_oom.h:19-22`).

11. **Сдвиг цитат:** `ARCHITECTURE.md:263`; `brd_gap.h:105-107`;
    `flo_pool.c:10-20`; `tests/posix_vmem.h:4-13`; `brd_history.h:183-188`
    (ссылка на memo — `:187`); `test_edit_win32.c:2839-2842`; дефолт бюджета —
    `brd_wrap.h:30`.

12. **#14: memo — не «внешнее» знание.** `memo/facts-windows.md` есть в репо;
    инлайн факта безвреден, но обоснование «внешнее» неверно. Формулировка
    «Windows коммитит/обнуляет чанк, POSIX лениво» согласуется с
    `brd_history.c:91` (`brd_calloc`).

## Без находок

- #3 `brd_gap`: комментарий неверен, `brd_gap.c:196-210` abort'ит при missed
  reserve; prepare→commit-формулировка точна.
- #5 `posix_vmem.h`: claim про shipped `win_vmem.c` действительно устарел
  (`tty_vmem.h:4-10`, `mac_vmem.h:5-7`).
- #8 `brd_diag`: `:192-193` противоречит `brd_diag.c:546`; правка верна.
- #9 `win_edit`: Ctrl+8/9, Shift не участвует; правка верна.
- #10 `emptyPasteNoop`: stream selection очищается; правка верна.
- #13 autoscroll: тест на виртуальных часах; правка верна.
- #15 `last_row`/`last_type`: только записи/объявления, чтений нет; удаление
  безопасно (`last_col_end` читается в `:369,:522`).
- #16 `emit_line`: возвращает только счётчики; проверки `-1` недостижимы.
- #19 `brd_sesc_source_len`: только тест; оставить как test-covered helper.
- #20 `tmparse.py`: `CENSUS` используется в `main()`; не мёртвый.
- #21 `release.yml`: корректно отложено в H7.
- Удаления не ломают ABI: `BrdHistory` не сериализуется как raw struct, Swift
  держит `BrdDoc*`.
