# Аудит docs/notes/plan_t5_2_win32_w8_2026-11-23.md — 23.11.2026

Метод: read-only пробы по `src/platform/win32` (`dead_*.sh` в `%TEMP%`:
static-функции без ссылок в своём TU, макросы `internal.h`, поля
`EditState`/`EditProf`, внешние декларации `internal.h`), grep-таблица
использования core-символов по TU, сверка `win_edit_internal.h` и
`win_edit.h`, проверка `gate.bat`/`test.bat` на Release. Код не менялся.

**Вердикт.** W8 — гигиенический срез: мёртвого кода после W1–W7 нет;
остались `internal.h` (транзитные core-заголовки, дубль `pos_suffix`,
склейка `get_geo`/`text_area_x`, мёртвый `<math.h>`) и Release-гейт.
Правки механические, риск закрывается `/WX`-сборкой обеих конфигураций.

## Подтверждённые факты

1. **Static-функции.** Проба по каждому TU (ссылки только в своём файле
   — static не виден снаружи): 0 неиспользуемых в
   `win_edit_{input,view,edit,ctl,clipboard}.c`, `win_session.c`,
   `win_find.c`, `win_toast.c`, `win_main_split.c`.
2. **Макросы.** Все `#define` из `win_edit_internal.h` имеют >= 2
   вхождения в `src`; мёртвых нет.
3. **Поля.** `EditState`/`EditProf`: у каждого поля есть запись и
   чтение; `EditProf` читается через `.` внутри `prof_begin`/`prof_end`
   (`view.c:19-70`), поэтому `->`-проба давала ложный ноль. Мёртвых
   полей нет.
4. **Внешние декларации.** Все функции `internal.h` имеют вызовы;
   минимум — `restart_seal_timer` (env-хук), `win_edit_state_init`
   (WM_NCCREATE-путь), `win_edit_cmd_paste` (`edit.c:362`),
   `range_ei` (replace-путь).
5. **Транзитные include.** `internal.h` тянет `brd_lex.h`,
   `brd_cluster.h`, `brd_sesc.h`, `brd_word.h`, `brd_oom.h`,
   `win_toast.h`, `math.h`; по TU-таблице символы этих заголовков нужны
   только части файлов (input — lex; edit — sesc/word/toast; ctl —
   cluster/sesc; clipboard — sesc/oom/toast), причём `math.h` не нужен
   никому.
6. **`brd_grid.h`/`brd_wrap.h`** нужны самому `internal.h`:
   `EditProf` содержит `BrdGridWalkStats`/`BrdWrapWalkStats`.
7. **`<stdio.h>`** нужен `clipboard.c` (`snprintf`) и
   `test_edit_win32.c` (`printf`); `<stdlib.h>/<string.h>` —
   malloc/free/memset/memcpy по всем TU.
8. **Дефекты форматирования.** `internal.h:162` — `get_geo(...);float
   text_area_x(...);` в одной строке; `pos_suffix` объявлен дважды
   (`:149` и `:194`).
9. **Release-механика.** `gate.bat release` = Debug-гейт + Release-
   сборка (`build\Release`) + `test.bat full Release` + perf; тесты с
   `_DEBUG`-кодом не регистрируются в Release (правило проекта).
10. **GUI-приёмка** после W0–W7 не делалась; W8 её не покрывает —
    отдельный шаг автора (перезапуск ZCode).

## Находки

### P1 (внесено в план)

1. **Транзитные include.** Убрать из `internal.h` шесть core/UI-
   заголовков и `<math.h>`, добавить прямые include в TU-потребители;
   `/WX`-сборка Debug и Release ловит пропуски.
2. **Формат/дубль декларации.** Склейка `get_geo`/`text_area_x` и
   повторный `pos_suffix` — починить.
3. **Release-гейт.** `gate.bat release` обязателен (разрешён автором);
   сверить счётчики Release-набора с Debug (отличия только за счёт
   `_DEBUG`-кейсов), `/WX`-чистоту и perf.

### P2 (учтено)

4. **Мёртвый код.** Не удаляем ничего сверх найденного; движки уже
   вычищены W1–W7, повторная «охота» на public API `win_edit.h` не
   входит в срез (шов используется win_main/виджетом/тестами).
5. **`win_edit_get_view`** остаётся публичным (снимки win_main).
6. **`<stdio.h>`/`<stdlib.h>`/`<string.h>`** остаются в `internal.h`
   как общие платформенные (stdio нужен тестам через заголовок).
7. **ARCHITECTURE** уже содержит фразы о владении W0–W7 — W8 их не
   меняет.

### P3 (учтено)

8. **Счётчики** без новых кейсов: `test_edit_win32` 336, matrix 225,
   `test_edit_state` 159, session/find/monkey — как в Debug.
9. **grep-гейт:** в `win_edit_internal.h` не остаётся
   `brd_lex.h`/`brd_cluster.h`/`brd_sesc.h`/`brd_word.h`/`brd_oom.h`/
   `win_toast.h`/`math.h`; `pos_suffix` — одно объявление.
10. **GUI-приёмка** — за автором после перезапуска ZCode; в handoff
    фиксируется как единственный незакрытый пункт T5.2.
