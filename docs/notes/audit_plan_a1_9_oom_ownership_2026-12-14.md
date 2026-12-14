# Аудит плана A1-9 (ownership OOM-журнала) (2026-12-14)

**Вход:** `docs/notes/plan_a1_9_oom_ownership_2026-12-14.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены
`src/core/brd_oom.c`/`.h`, потребители (`win_edit_edit.c`,
`tty_keys.c`→`tty_app.c`, `EditState.swift`), все вызовы
`brd_oom_report`/`brd_oom_mark`/`recover_since`/`unrecovered_since`,
печатные пути (`win_print.cpp`, `win_print_gdi_window.c`,
`brd_print_spans.c`, `brd_print_row.c`, `brd_print.c`), сборка
(`CMakeLists.txt`, `/std:c17`, `/experimental:c11atomics`), тестовый
образец потоков (`test_brd_doc.c:33-36`), `tests/utest.h`.
**Вердикт: approve-with-changes.**

## Блокеры

1. **Заявленного производителя отчётов у фона нет.** Журнал действительно
   процесс-глобальный (`brd_oom.c:22-37,65-82`), но
   `brd_doc_get_text_range` (отчёт `brd_doc.c:2929`) вызывается только из
   `brd_edit_clip.c:40` (UI-поток), а не из печати. Print-воркеры исполняют
   `brd_print_page_spans` (`brd_print_spans.c:73`; `realloc` на `:26-34`
   при отказе молча возвращает false), `brd_print_row_clusters` и
   read-only `brd_print_layout_line_bytes` (`brd_print.c:356`); layout
   маршалится на UI (`win_print.cpp:585-600,643-680`), GDI-поток только
   рисует (`win_print_gdi_window.c:435`, `win_print_gdi_job.c:11-33`). В
   `win_print*`, `brd_print*`, `src/core/lex` вызовов `brd_oom_report`
   нет; lexer защёлкивает `a_oom` молча. A1-9 — латентная дыра контракта,
   а не живой баг: план должен либо назвать реальную цепочку, либо
   переформулироваться как hardening. При этом `brd_oom.h:49-53`
   утверждает, что отчёт идёт «including the print worker inside a page
   span» — комментарий описывает несуществующую модель.
2. **Последовательность теста небезопасна.** `ASSERT_EQ` выходит из
   теста (`utest.h:951-953`). На старом коде первая же проверка завершит
   тест до сигнала/join, worker останется крутиться на мёртвых локальных
   переменных (ASan use-after-return, TSan thread leak/hang), а вторая
   точка отказа никогда не наблюдалась бы. Нужен handshake и assert'ы
   только после `thrd_join`; план этого не оговаривал.

## Мелкие

3. **Переносимость подтверждена:** `static _Thread_local`-массивы
   компилируются MSVC 14.51 с `/W4 /WX`; C-атомики уже идут с
   `/experimental:c11atomics` (`CMakeLists.txt:95`), `atomic_fetch_add_explicit`
   уже используется (`brd_doc.c:1052`); `<threads.h>` у MSVC есть; GCC и
   Apple clang — без проблем; TLS в статической библиотеке безопасен для
   этой компоновки.
4. **Глобальный seq при потоковых кольцах не нужен:** корректность с ним
   сохраняется, но прокрутка слота начинает зависеть от чужих потоков;
   per-thread seq проще. Cross-thread пар mark/запрос не найдено —
   все однопоточные (`win_edit_edit.c:220/222`, `tty_keys.c`→
   `tty_app.c:436`, `EditState.swift:67-69`).
5. Hook-порядок (TLS-запись, затем atomic-загрузка hook'а) сохраняется.
6. В плане не было TSan-прогона, хотя добавляется pthread-шим.
7. Нужно обновить `docs/ARCHITECTURE.md:326-328` и
   `memo/facts-common.md:183-184` (описывают одно кольцо), а также
   `brd_oom.h:49-53`; добавить запись в memo по завершении.
8. 640 байт на поток — незначимо; исчезновение отчётов завершившегося
   потока приемлемо и документируется.

## Внесено в план

- Проблема переформулирована как латентная дыра контракта с явной
  фиксацией, что живого производителя у фона сегодня нет.
- Принят per-thread seq (нет глобального `g_seq`, нет атомиков seq).
- Тест: результаты в locals, handshake, assert'ы только после join.
- Добавлены правки `ARCHITECTURE.md`/`facts-common.md` и TSan-покрытие
  через Linux CI/mac.
