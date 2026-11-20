# Handoff: TTY-линия после T2 — примитивы терминала — 20.11.2026

Снимок вечера 20.11: **T1 закрыт целиком** (T1.4 — wrap-менеджмент,
SCROLL_*, persist, диагностика) и **T2 выполнен** (примитивы
`src/platform/tty/`). Предыдущие снимки: `handoff_tty_t1_3_2026-11-20.md`
(машина состояний T1.1–T1.3, решения линии §0, детали T1.1–T1.3 — там и
остаются в силе), mac-линия — `handoff_mac_m9_12_2026-11-20.md`.

## 0. Принятые решения (20.11, вечер)

- **T1.4 закрыл машину состояний**: blockPage (mac-only) и
  replace-wrap-сайты (`win_edit_replace_one/all`) осознанно не
  переносились — при T5 и find-срезе T4 соответственно.
- **OSC 52 text-only**: маркер колонки живёт в in-session store швов
  `BrdEditEnv.clip_get/clip_set`; кросс-приложенческий column-paste
  деградирует в plain (реестр расхождений design §6 дополнен;
  OS-каналы win/mac не задеты — T5).
- **Декодер**: ESC-alone разрешается только `tty_decode_flush`
  (таймаут чтения — забота T3); bracketed paste — флаг
  `paste_bracketed` (T3 ставит при записи CSI ?2004h/l); OSC 52-ответы
  — событие-владелец `BRD_TTY_EV_OSC52` (bytes malloc'd, потребитель
  освобождает; коллектор растится до 8 МиБ).
- **Painter**: `BrdTtyPaintState` (курсор+SGR терминала) — публичная
  структура у платформы; порядок эмита фиксирован (CUP, SGR, текст) —
  детерминизм снапшот-тестов; EL — только когда хвост до конца строки
  полностью default, с защитным reset цветного фона.
- **Policy**: `check_fs_policy_tty.cmake` сканирует только .c (заголовок
  с «rename(2)» в комментарии ловился токеном); open-класс токенов
  только в `tty_file_io.c`, fd-уровень read/write свободен (fd приходит
  только из policy-guarded open).
- **CMake**: `bred4_tty_test_objs` под `NOT WIN32` (tty не собирается на
  Windows), `bred4_add_tty_test` (label `tty` — T6-фильтр), policy-тест
  `fs_policy_tty` (`fast;policy`). Таргет приложения — T3.

## 1. Что готово

- **T1.4** (`7cd26b2`; план+аудит `bfa959b`): wrap-менеджмент —
  `es_wrap_ensure_layout/sync/measure`, anchor clear/reseat/apply,
  `brd_edit_set_wrap` (toggle; без now_us — seal не переставляется,
  win-оракул), `brd_edit_scan_step` (один квант: max_cells-шаг +
  один `brd_wrap_scan_step`(64 строк/8192 кластеров), done → idle →
  anchor release), anchor-floor в `max_scroll_v`; `es_wrap_note_edit(+_one)`
  (series/line_prefix/range/split/merge/same-line + line_count
  reconcile) с проводкой во все edit-пути: delete_selection,
  txn note_delete/finish (+`EsTxn.wrap_note`, ent_wrap в обоих
  enter-путях), backspace/delete_fwd/delete_word/delete_line,
  undo/redo (NET-нота перед notify), `es_line_series_commit`
  (первым оператором), `brd_edit_apply_foreign`; SCROLL_* (6 команд) и
  NEXT/PREV_ERROR (`brd_diag_next`, span → stream-селекция) в
  `brd_edit_cmd`; `brd_edit_capture_persist`/`brd_edit_restore_persist`
  (source → cell → bytes; restore не армит seal и не нотифицирует).
  has_focus-гейт CARET_VISIBLE не портирован (фокус только у
  платформы) — флаг считается всегда.
- **T2** (`b058106`; план+аудит `3beec38`): `src/platform/tty/`
  (~1450 строк):
  - `tty_vmem` — прод-POSIX VMemOps (mmap/mprotect/madvise, обтяжка
    диапазонов до страниц; тестовый `tests/posix_vmem.c` не тронут);
  - `tty_decode` (501) — байты → события: xterm-легенда CSI/SS3,
    тильда-клавиши (1~/7~ Home, 2~ Ins, 3~ Del, 4~/8~ End, 5~/6~ PgUp/
    PgDn, 11–24~ F1–F12), модификаторы xterm-кодировкой (shift=1,
    alt=2, ctrl=4, meta=8, параметр −1), kitty CSI u (13→ENTER, 9→TAB,
    27→ESC, 127→BACKSPACE, остальное TEXT+mods), modifyOtherKeys
    CSI 27;m;c~, alt-префикс ESC+char, C0-нормализация ctrl+букв,
    bracketed paste (begin/чанки-заём/end; закрыватель CSI 201~ через
    границу фидов — копия префикса до 5 байт), resize CSI 8;r;c t,
    OSC 52-ответы → EV_OSC52 (владелец); ESC-alone — через flush;
    события валидны до следующего feed (кроме owned);
  - `tty_paint` (324) — cell {cp UCS-4, fg/bg 24-бит RGB|default,
    flags bold/dim/italic/underline/reverse, width 1/2/0} + diff →
    CUP/SGR(truecolor)/EL; `BrdTtyPaintState` у платформы; полный
    repaint при resize; continuation-клетки не выводятся, пара
    широкого глифа не рвётся;
  - `tty_clip` (199) — base64 (строгий decode) + OSC 52 encode/query/
    decode (ST и BEL); in-session store = швы `BrdEditEnv`
    (get false = не хранилось, true+len 0 = пустой клип);
  - `tty_term` — ops-сейм (raw_enter/raw_leave/read_bytes/get_size/
    winch_pop) + POSIX: cfmakeraw+VMIN=0/VTIME=0, TIOCGWINSZ,
    SIGWINCH — хендлер только volatile sig_atomic_t;
  - `tty_file_io` (156) — read (2-NUL паддинг, BRD_MAX_FILE_SIZE,
    fstat из того же хендла), write_atomic (mkstemp+fsync+rename,
    отказ не трогает оригинал), write_direct, stat_ex/stat_equal
    (mtime в нс).
- **Тесты**: `test_edit_state` 101→**120 кейсов** (wrap on/off/sync/
  anchor-скан/max_cells/typing-enter-merge-indent-undo под wrap/
  sibling-wrap/SCROLL_*/persist round-trip+source+at-EOL+wrap-пин/
  diag next-prev-none); tty-бинари: `test_tty_decode` (15: фикстуры +
  инвариант «фид по 1 байту == целиком» после merge-нормализации
  TEXT/PASTE-ранов), `test_tty_paint` (8: снапшоты первого кадра,
  точечный дифф, EL, EL-с-reset цветного фона, пара широкого глифа,
  атрибуты, resize), `test_tty_clip` (5), `test_tty_term` (3: fake-ops
  контракт + smoke), `test_tty_file_io` (7: mkdtemp-каталоги). Полный
  блокирующий набор — **51/51** ctest (45 старых + 5 tty +
  fs_policy_tty), метки `tty`/`policy` на месте.

## 2. Находки, о которых надо знать

- **Wrap-тесты — относительные инварианты**: `brd_wrap_visual_to_row`
  (и reveal) меряют проходимые строки — абсолютные v_scroll-ожидания
  до скана неустойчивы; проверять «контент топа сохраняется» и
  «v_scroll == точный `brd_wrap_line_first_row` строки» после
  конвергенции.
- **Тесты не собирать через `cmake --build -q`** — молча тестируется
  старый бинарь (дважды словил на T1.4).
- **base64**: pads==1 выбрасывает ПОСЛЕДНИЙ байт тройки, не средний —
  поймано round-trip'ом на n=2; строгий decode (pad только хвостом).
- **OSC-коллектор** несёт полный ран с префиксом `ESC]52;` (первая
  версия собирала без префикса — decode не видел заголовка); SS3 —
  финальный байт `seq[2]`, complete при len==3.
- **utest-макросы не работают в хелперах** (нет `utest_result`) —
  паттерн `test_edit_state` (es_fail-счётчик) обязателен; в tty-тестах
  либо fail-счётчик, либо тихие guard'ы в put-хелперах.
- **Painter без состояния между вызовами** переизлучает SGR каждый кадр
  и рисует EL неизвестным фоном — `BrdTtyPaintState` обязателен.
- **Restore (persist) — не правка**: seal не армится, on_caret не
  зовётся (win-паритет `win_edit_restore_view`).
- **`es_txn_finish`**: del-нота реалайнится в `es_txn_note_delete`
  (только путь ошибки/ошибки сборки), ins/wrap_note — в finish; двойное
  применение одной ноты недопустимо (сдвинет breaks).

## 3. Проверка

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error  # 51/51
```

Полные пути: `/Users/gladiator/.local/bin/cmake`, `ninja`. tty-модули
подхватываются `bred4_tty_test_objs` + `bred4_add_tty_test` (NOT WIN32).
Ритм срезов: план → аудит (grep-вёрка адресов/сигнатур) → код+тесты;
debug-печати удалять после зелёного; `-q` не использовать.

## 4. Инварианты

- Унаследованные (см. handoff T1.3 §4): `BrdEditMove`/`BrdEditCmd`
  только дополняются в конец; сеймы `BrdEditEnv` (on_caret, on_doc_note,
  clip_get/clip_set); время — `now_us` параметром; 52-байт снапшот-кодек
  единственный после T5; `clip_eol` default CRLF; core_pure; OOM-контракт.
- **Новые (T1.4)**: wrap-реалайн ДО set_caret/reveal; каждая нота
  применяется ровно один раз на путь; restore persist не армит seal.
- **Новые (T2)**: события декодера — заём до следующего feed
  (EV_OSC52 — владелец, потребитель `free`); painter не касается
  терминала и не владеет курсором; emit-порядок CUP→SGR→текст
  фиксирован; SIGWINCH-хендлер — один volatile store; tty собирается
  только на NOT WIN32; FS-вызовы в src/platform/tty — только в
  `tty_file_io.c` (policy-тест).

## 5. Точки в дереве

- `src/core/brd_edit_state.{c,h}` — ~5300+237 строк (машина состояний
  целиком: движение+правка+block+clipboard+wrap+persist+diag).
- `src/platform/tty/` — tty_vmem/decode/paint/clip/term/file_io
  (~1450 строк C + заголовки).
- `tests/test_edit_state.c` — 120 кейсов; `tests/test_tty_*.c` —
  5 бинарей, 38 кейсов; `tests/check_fs_policy_tty.cmake`.
- `CMakeLists.txt` — `bred4_tty_test_objs`, `bred4_add_tty_test`,
  `fs_policy_tty` (NOT WIN32).
- `docs/notes/plan_tty_2026-11-20.md` (roadmap),
  `plan_tty_t1_4_*.md`/`plan_tty_t2_*.md` + аудиты, дизайн
  `design_edit_state_core_*.md` (§6 — реестр расхождений, дополнен).
- `memo/facts-common.md` — «TTY-линия» (T1/T2 выполнены, что осталось);
  `memo/log-macos.md` — записи срезов.

## 6. Остаток backlog

Следующий шаг — **T3 `bred4_tty` (команда `br4`)**: главный цикл
(poll входа + idle-тики `brd_edit_scan_step`/lex/diag + пин видимой
полосы), открытие/сохранение (`brd_file`/`brd_save` через
`tty_file_io`), рендер пайплайном ядра в cell-буфер painter'а,
statusline, CUA-таблица клавиш (снимок `docs/keys.md` → события
декодера), width-policy крючок (ambiwidth), явный CUP, alt-screen
enter/leave, exec-fallback буфера (pbcopy/xclip — рантайм-решение по
ответу терминала). Приёмка: byte-identical round trip в Terminal.app;
запуск exe — по явному разрешению автора.

1. **T4 — паритет**: темы→SGR-палитра (фолбэк 256/16 уже учтён в
   painter), гуттер, find-prompt (`brd_find_search`; replace-wrap-сайты
   — сюда), мышь (SGR 1006 — декодер держит мусор-сейф), settings.ini
   (`brd_ini`), persist вида.
2. **T5 — миграции на своих машинах**: Windows `win_edit_*` → core
   (матрица — оракул); mac `EditState.swift` → фасад; перекодировка
   52-байт снапшота; закрытие реестра расхождений (mac delete-line,
   copy-EOL LF, column-маркеры, blockPage).
3. **T6 — CI/Linux**: ubuntu-workflow core+policy+TTY (tty-тесты уже
   помечены label `tty`).
4. **Параллельные линии** (не здесь): mac-бэклог в handoff_mac_m9_12
   §6; Windows — свои логи.

## 7. Git

Ветка `main`; push после каждого коммита; параллельная Windows-линия
активна — перед push всегда `git fetch`/`pull --rebase`. Коммиты
сессии: T1.4: `bfa959b` (план+аудит) / `7cd26b2` (код) / `3560e34`
(лог); T2: `3beec38` (план+аудит) / `b058106` (код) / `74af54e` (лог) /
`c65216f` (факты); этот handoff — следующий коммит. Тегов нет; Serena
EOL: CRLF-файлы править Edit-инструментом, memo/notes — LF; после
чужих push проверять `git diff --numstat` на перевороты.
