# Аудит плана M8: уборка, диагностика, гейты (macOS) — 26.11.2026

Проверка `plan_macos_t5_3_m8_2026-11-26.md` против кода 26.11 и против
фактических прогонов базовых гейтов на `HEAD` (до правок M8). Метод:
каждый пункт плана сверен с источником (`brd_view.c`, `brd_edit_state.c`,
`MacSession.swift`, `check_fs_policy_mac.cmake`, `check_test_hermetic.cmake`,
`CMakeLists.txt`), гейты запущены на чистом дереве. Blocker'ов нет;
major-замечания учтены в плане (список в §3).

## 1. Итог

Границы среза верны: чистка не меняет поведение, диагностика добавляет
только логирование, гейты — измерения. Требовали правки порядок шагов
M8a, момент установки маркера сохранения, критерий для утечки пула,
безопасность OOM-хука и объём работы с `facts-macos.md`. Отдельно
зафиксирован Windows-риск, который эта машина не закрывает.

## 2. Находки

### M8-A (info, подтверждено прогонами) — базовая линия зелёная

На `HEAD` до правок M8: Release-сборка без ошибок, `ctest --test-dir
build/Release -LE perf` 55/55, `test_perf_mac_strict` (Release) — typing
1.64 мс (бюджет 30), paste_64k 3.25, lex 57.4, render hscroll 3.10;
ASan-набор из 10 C-таргетов (`test_edit_state`, `test_tty_app`, doc,
history, view, view_persist, wrap, save, search, sesc) — 10/10 без
находок; `leaks --atExit` — 0 утечек у `test_edit_mac`, `test_session_mac`,
`test_view_mac`, `test_render_mac`, `test_monkey_mac`. Любое срабатывание
после M8a/M8b — регрессия среза. Числа внесены в план.

### M8-B (major, план исправлен) — порядок внутри M8a

Реформа dirty меняет инициализатор `EditState` (≈12 тестовых фикстур,
monkey-риг, `AppController` ×2, `MacSession`) — это самый широкий
механический шаг. Он идёт первым, со сборкой и полным прогоном, и только
затем `setVspace`, `clampToDocument`, алиасы/мёртвое, шапки. Один коммит
на подсрез, но гейт после каждого шага.

### M8-C (major, план исправлен) — момент установки маркера

Сейчас `noteSaved()` вызывается в `MacSession.save` **после** успешной
записи и обновления path/encoding/bom. `brd_doc_mark_saved(doc)` обязан
остаться в той же точке: поставленный раньше, он снимет dirty при
неудачной записи. Добавляется тест «неудачный save оставляет dirty»
(запись в несуществующий каталог → `nil`, `dirty` не меняется).

### M8-D (major, принято) — OOM-хук best-effort

Строка в Swift формируется с аллокацией; при настоящем исчерпании кучи
(`source == "malloc"`) хук может не отработать. Для `source == "flo"` пул
сам завершает процесс сразу после отчёта. У win (`win_log`) и tty
(`fprintf`) то же ограничение. Правило реализации: хук не зовёт ядро и не
бросает; сначала `fputs` готовой строки в stderr, затем `Logger`.
Принято и документируется в `MacLog`.

### M8-E (major, план исправлен) — отчёт пула: ненулевой результат

Ожидается 0 живых блоков после закрытия сессии (tty/win отчитываются
`flo exit: 0`). Если тест покажет иное — это находка, а не фон: сначала
сузить операцию (typing, undo/redo, paste, wrap, split, composition,
replace), потом исправлять в core/mac. Тест строится ступенчато
(отдельная сессия на операцию), а не одним сценарием.

### M8-F (minor, план исправлен) — глобальность хука в тестах

`brd_oom_set_hook` — глобальный. Тест обязан в `defer` снять хук
(`brd_oom_set_hook(nil)`) и вернуть sink по умолчанию, иначе хук
останется для остальных тестов бинаря.

### M8-G (minor, план исправлен) — состав ASan-набора

Зафиксирован фактический набор из 10 целей с анкором `test_brd_doc$`
(иначе `-R` захватит `test_brd_doc_stress`), `ASAN_OPTIONS=detect_leaks=0`
(LeakSanitizer на macOS arm64 недоступен). Дерево `build/Asan` валидно
(`CMAKE_C_FLAGS=-fsanitize=address -fno-omit-frame-pointer`).

### M8-H (minor, план исправлен) — критерий `leaks`

Предупреждение «Process … is not debuggable… restricted processes» штатное.
Критерий — строка `0 leaks for 0 total leaked bytes`. Набор: edit,
find, session, view, render, monkey (база — 0 у всех).

### M8-I (major, план исправлен) — объём правки `facts-macos.md`

Блок «M9.x — выполнено» (строки 67–131) — порядка 45 КБ длинных
строк-булитов. Переписывается построчно в M8d после чтения каждого;
критерий приёмки — `grep` по списку снесённых символов
(`wrapLayout`/`wrapDocId`/`wrapScanDone`, `forceCell`, `axisApply`,
`EditState+Axis`, `blockStarted`, `onEdit`, `wrapNoteEdit`,
`DocumentDirty`) возвращает 0 вне абзаца «снесено в T5.3». Живые факты
(гуттер, статус-бар, IME-контракт, язык/диагностика, bundle/меню, стенд,
TCC, Serena/CRLF) сохраняются.

### M8-J (major, принято) — Windows-риск вне этой машины

T5.3 менял общее ядро; `test_edit_win32`/`test_monkey_win32` здесь не
запускаются. Для автора в итоговом handoff: 7 изменений ядра (план §0),
подозреваемые тесты (`test_edit_win32`: `Block*`, `Axis*`,
`Wrap*Undo*`; `test_monkey_win32` block/split) и команда
`MSYS_NO_PATHCONV=1 cmd /c gate.bat`. Выборочная проверка:
`BlockDeleteTabSplitShortRowsOneUndo`, `BlockTypingReplacesRowsOneUndo`,
`BlockTypingSplitsTabAtEdges` ассертят текст и выделение, не позицию
каретки — прямой коллизии с изменением «каретка на активной строке» не
найдено, но остальные block/axis-кейсы не проверены.

### M8-K (minor, план исправлен) — EOL-политика файлов

`CMakeLists.txt` и `docs/ARCHITECTURE.md` — CRLF; `memo/*`, Swift, handoff'ы
— LF. CRLF-файлы правятся только Serena `replace_content` (regex с
`\r?\n`) либо построчным `sed`; после правки — `git ls-files --eol` и
`git diff --numstat` на переворот EOL.

### M8-L (minor, план исправлен) — повторные `close()`

`MacSession.close()` идемпотентен (`closed`); отчёт формируется один раз
под этим флагом, `exitReport` — `private(set)`.

### M8-M (info, проверено) — политики не нарушаются

`MacLog` не использует токены `check_fs_policy_mac` (`FileHandle(`,
`FileManager.`, `.write(to:`) и `check_test_hermetic` (`NSPasteboard`,
`NSApp.`, …); `os.Logger` доступен с macOS 11, минимум проекта 14.0.
`brd_oom.h` пока не в umbrella `bred4core.h` — добавляется, `*.swift.o`
чистятся перед сборкой.

### M8-N (info, проверено) — вывод «clampToDocument лишний»

`brd_view_apply_edit` (`brd_view.c:314-388`): клампит caret/selection по
документу, снапит `join_col`, ведёт vspace-клетку (виртуальная каретка,
нетронутая строка), снимает BLOCK, гасит съеденное выделение. Ветка BLOCK
в `clampToDocument` недостижима. Единственная разница — при vspace и
нетронутой строке Swift мог урезать клетку EOL до `cells-1` (ошибка, не
контракт). Правка безопасна; страховка — тесты replace-all (vspace,
многострочная замена, BLOCK-в-соседней-панели).

### M8-O (info) — осознанно не включено

P7 (`setCaretCell` в core), P3 (общий clipboard-хелпер), `BRED4_ASAN` для
не-MSVC, зависимость Swift-`.o` от core-заголовков, `canCopy` в core,
переименование `EditState+Persist.swift`, строка tty в разделе раскладки
как отдельная работа — T5.4/сборка. Строку tty в `ARCHITECTURE.md`
правлю попутно, т. к. раздел пересматривается целиком.

## 3. Правки, внесённые в план

1. §0: цифры базовых гейтов (Release/ASan/leaks) — M8-A.
2. §1.1: маркер в `MacSession.save` строго после записи + тест неудачного
   save — M8-C.
3. §1.5: правило хука (`fputs` → `Logger`, без вызова ядра), best-effort —
   M8-D.
4. §1.6/§2 M8b: ступенчатый тест пула, критерий «ненулевой = находка» —
   M8-E; `defer` со снятием хука — M8-F; идемпотентность — M8-L.
5. §2 M8a: порядок шагов с гейтом после каждого — M8-B.
6. §2 M8c/§5: точный ASan-набор и критерий `leaks` — M8-G/H.
7. §2 M8d: критерий приёмки фактов и EOL-политика — M8-I/K.
8. §0/§2 M8d: Windows-список в итоговом handoff — M8-J.
