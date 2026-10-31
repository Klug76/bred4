## 2026-10-31 — длинные строки: whole-map и raw_len (P1 3.8)

**3.8. whole-map.** `brd_grid_ensure_map_whole` больше не притворяется whole-картой для длинной строки: сначала сравнивает текущую длину (`brd_doc_line_len`, active-aware) с `BRD_GRID_LINE_LIMIT` и для строк длиннее возвращает NULL до создания/перестройки deriv — иначе запрос статус-бара сбрасывал бы существующее окно рендерера на начало строки. Для короткой строки результат дополнительно проверяется по `d->whole`. `brd_grid_char_col` на оконной карте теперь отдаёт `UINT32_MAX` вместо номера кластера в окне (контракт в `brd_grid.h`).

**raw_len.** `win_edit_get_caret` больше не гейтит по `BrdLine.raw_len` (длина чистой строки, не обновляется при правках): единственный критерий — NULL от `ensure_map_whole`. Для длинной строки статус-бар показывает байтовую колонку (принятый fallback из аудита), для короткой — character column. Ушли оба обмана: выросшая вставкой строка (`raw_len == 0`) не получает номер кластера в 256-клеточном окне, а сжатая после загрузки длинная строка (`raw_len > 8000`) снова получает точную колонку.

**Тесты.** `test_brd_grid`: `whole_map_only_within_line_limit` (ровно 8000 байт — whole-карта), `long_line_whole_map_is_refused` (20000 байт — NULL; окно рендерера не сброшено; `char_col` на окне = `UINT32_MAX`). `test_edit_win32`: `GetCaretByteColOnLoadedLongLine` (загруженная 10000-байтная строка, каретка 9000 → колонка 9001), `GetCaretByteColOnPastedLongLine` (вставка 10000 байт в пустую строку, `raw_len == 0` → 10001), `GetCaretCharColAfterLongLineShrinks` (после замены длинной строки на «αβγ» `raw_len` остался 10000 → char col 3, не байтовая 6).

**Проверки.** Debug `/W4`: новых предупреждений нет (прежние C4996/C4100 в `test_brd_doc.c`, C4457 в `win_edit_renderer_d2d.c`). Целевые: `test_brd_grid` 25/25, `test_edit_win32` 116/116, `test_edit_matrix_win32` 9/9. Полный `ctest --output-on-failure -j1` — 30/30, 49.27 s. В `docs/notes/audit_2026-10-30.md` §3.8 получил «Fix (сделан…)», обновлены §5.4/§9/§10; `handoff_p1_3_8_long_lines.md` помечен закрытым (следующая — 3.6). `memo.md` ротирован (было 53.6 КБ > порога): старый лог — `archive/memo-full-2026-10-31.md`, в шапке добавлена ссылка. SVN не трогался.

## 2026-10-31 — recovery: карантин снимков, liveness claim'ов, один handle (P1 3.6)

**Не удалять работу.** `win_recovery_cleanup` больше не удаляет нечитаемые `.brd`: переименовывает в `<name>.brd.bad` (при занятом имени — `.bad.N`). Файл с нашим magic, но чужим `REC_VERSION`, не трогается вовсе (WARN): его должен разобрать формат, который его написал. `.tmp` старше суток по-прежнему удаляется — это недописанный файл.

**Liveness claim'ов.** pid парсится из `<base>.<pid>.claim`; перед reclaim — `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)` + `GetExitCodeProcess == STILL_ACTIVE`. Живой владелец сохраняет claim и после 24 ч; мёртвый/неоткрываемый pid → unclaim в `.brd`. Оставшийся claim с нашим pid (pid переиспользован прошлым процессом) больше не удаляется, а уходит в `.claim.orphan`: снимок сохранён. Ограничение: если pid переиспользован живым чужим процессом, reclaim отложится до его выхода (потери данных нет).

**TOCTOU.** `win_recovery_load` читает заголовок и тело из одного `CreateFileW`: парсер вынесен в `read_header_handle`, указатель остаётся на начале блоба, второе открытие убрано.

**Oversize.** `win_recovery_load_ex` различает `WIN_RECOVERY_LOAD_INVALID` и `NO_POOL` (по `brd_snapshot_line_count` + `brd_doc_line_array_bytes`/`flo_avail`; новый core-хелпер в `brd_snapshot.h`). `win_main` на неудачном restore больше не вызывает `win_recovery_delete`: claim возвращается в `.brd`, затем `win_recovery_quarantine` переименовывает в `.brd.oversize` (пул) или `.brd.bad` (прочее) — рядом с исходным файлом в `%LOCALAPPDATA%\Bred4\Recovery` (или `BRED4_RECOVERY_DIR`). Явные удаления остались только там, где пользователь выбрал диск/сохранение.

**Тесты.** `test_recovery_win32` 15/15 (+4): `CleanupQuarantinesInvalidAndDropsStaleTmp`, `CleanupKeepsForeignVersion`, `CleanupKeepsLiveClaimReclaimsDead`, `QuarantineKeepsEveryCopy`, `LoadReportsPoolBudget` (200k строк в 64-МБ пуле → снимок; загрузка в 4-МБ пул → `NO_POOL`). `test_brd_snapshot` зелёный. Полный `ctest --output-on-failure -j1` — 30/30, 47.49 s. Debug `/W4`: новых предупреждений нет. В `docs/notes/audit_2026-10-30.md` §3.6 получил «Fix (сделан…)», §9 обновлён; handoff помечен закрытым (следующие — тестовые P1-пункты). SVN не трогался.

## 2026-10-31 — тестовый P1: таймауты, block-boundary wrap, wrap в monkey

**Таймауты.** У всех 30 ctest-целей появился TIMEOUT (60 с обычным, 120 с оконным/monkey, 300 с `test_brd_doc`, 30 с recovery): зависший тест теперь падает по времени, а не блокирует ручной гейт.

**Block-boundary wrap.** `test_brd_wrap` +4: вставка в начало полного блока (600 строк), append при полном последнем блоке (512), очистка блока удалением (256 `drop_next_line` через линию 255 — блок освобождается, массив сдвигается), split/merge на границе блоков; после каждого шага раскладка сверяется с fresh-измерением.

**Wrap в monkey.** Op-таблица получила toggle wrap (~1%) и random resize (~1%); оба тестовых родителя обрабатывают `BRED4WM_SET_WRAP` (window-wide контракт). `monkey_invariants` при включённом wrap проверяет `wrap_rows >= line_count` и валидный `caret_vrow`. Новые швы: `BRED4_MONKEY_VALIDATE=1` (аудит текста всех строк, границ кластеров каретки/выделения и `brd_wrap_line_count` vs `doc->line_count` после каждой операции), `BRED4_MONKEY_TRACE=1` (op/roll/caret/sel/wrap + первые байты строки каретки); CRT-отчёты monkey идут в stderr, а не в диалог (иначе unattended-прогон виснет на abort-диалоге).

**Найдено и исправлено.** (1) Ctrl+Y: `delete_line` чистил строку и удалял EOL, но уведомлял wrap как same-line правку (`delta_rows 0`); group-range для undo тоже не учитывал EOL. Wrap рассинхронизировался на строку, следующий PageUp/Up брал `end_byte` устаревшего ряда и ставил каретку в середину UTF-8, после чего Delete рвал кластер. Фикс: range `[r0, r1+1]` (split 0) при наличии хвоста и сверка `line_count` в `wrap_note_edit` с добавлением/удалением недостающих оценок у места правки — страховка для групп, чей range описывает только часть изменения (paste поверх выделения). Регрессия: `test_edit_win32` / `CtrlYWithWrapKeepsLayoutLineCount` (delete + undo + redo + PageUp). (2) Каретка после overwrite перед joining-codepoint (Extend/ZWJ/эмодзи-модификатор) оставалась внутри слитого кластера; `set_caret` теперь O(1) проверяет следующий codepoint и при `brd_cluster_cp_joins_left` перескакивает слитый кластер (O(col) только в этом редком случае). Регрессия: `OverwriteBeforeJoiningMarkKeepsClusterBoundary`.

**Проверки.** Debug `/W4` чисто. `test_brd_wrap` 30/30, `test_edit_win32` 118/118, `test_recovery_win32` 15/15, оба monkey зелёные; валидированные стресс-циклы: split 120 прогонов, base 60 — чисто. Полный `ctest --output-on-failure -j1` — 30/30, 47.92 s. Аудит §5.8/§6.6/§9 обновлён; handoff: следующая очередь `/WX` и ASan. SVN не трогался.

## 2026-10-31 — /WX и ASan: warnings-as-errors и санитайзер-конфигурация

**/WX.** Все цели (core, glyphs, app, все тесты) собираются с `/WX`; `bred4_bench` исключён (vendored `ubench.h`, C4028). Убраны последние предупреждения: локальный `slot` в renderer переименован в `font_slot` (C4457), `test_brd_doc` получил `_CRT_SECURE_NO_WARNINGS` и `(void)utest_fixture` в трёх PasteStorm-тестах (C4996/C4100). Полная пересборка Debug проходит без единого предупреждения.

**ASan.** CMake `option(BRED4_ASAN)` + `build.bat DebugAsan` (CMAKE_BUILD_TYPE=Debug, каталог `build\DebugAsan`): `/fsanitize=address`, `/RTC1` вычищается из Debug-флагов (несовместим с инструментацией), `add_link_options(/fsanitize=address)`, рантайм `clang_rt.asan_*dynamic-x86_64.dll` копируется рядом с exe — ctest можно запускать из Git Bash без vcvars. Полный `ctest -j1` под ASan — 30/30 (67.26 s; `test_brd_doc` 49.9 s).

**Найдено ASan.** (1) `test_brd_grid` / `range_delete_frees_clean_line_deriv`: `memcpy(raw, "aaa\r\nbbb\r\nccc", 15)` читал на 1 байт за 14-байтный литерал — теперь копируется `sizeof` и второй NUL ставится явно. (2) `win_recovery_load_ex`: лог использовал `%ls` с узкой строкой («pool budget»/«invalid») — читал как UTF-16 за литерал; исправлено на `%s`. В обычном Debug оба дефекта были безвредны, ASan их поймал.

**Проверки.** Debug `/W4 /WX` — чисто; полный ctest 30/30 (47.68 s). ASan — 30/30 (67.26 s). Аудит §6.6/§7/§9 обновлён; handoff: следующая очередь — решение автора по рефакторингу (`DocSession`/`BrdFile`/`DocMeta`, разрез god objects). SVN не трогался.

## 2026-10-31 — handoff на P2 (DocSession и разрез win_edit.c)

**Документ.** Создан `docs/notes/handoff_p2_session_win_edit.md`: очередь P2 после закрытия P1; установленные факты по трём источникам состояния (`DocMeta`/`BrdFile`/`BrdDoc`), dirty-правило 24.10 и его ручные записи, кодировки/EOL/пути, владение doc/file и recovery; вариант A — `win_session.{h,c}` с тестируемым модулем (`test_session_win32`) и пошаговой миграцией; вариант B — карта разрезов `win_edit.c` (3733 строки, 131 определение, `EditState` 39 полей, `edit_proc` ~475 строк) с обновлением четырёх CMake-целей; решения для автора и проверки Debug/ASan. Код в этой задаче не менялся.
