## 2026-12-07 — Trim+retry после отказа prepare и Windows-гейт

**Windows pull.** `68aed31..8aa630d` (fast-forward): фикс утечки `BrdFile` в OOM-хелпере `tests/test_brd_doc.c` (`FreshDoc` + `fresh_doc_close`) и запись в `memo/log-windows.md`. По логу Windows: `build.bat Debug` под `/WX` чисто (vendored C4028), `gate.bat` — Debug 63/63 + perf 3/3, `test_brd_doc` 141/141 без CRT-дампа; Release/Asan не запускались. После pull mac-дерево пересобрано, Debug `ctest -LE perf` 64/64.

**Trim+retry.** Реализован единственный отложенный пункт плана. `doc_pool_retry(doc, need)` отрезает историю до `pool_floor + need` и возвращает true только если снята хотя бы одна группа; `need` — реальный размер упавшей аллокации, а не исходная бюджетная оценка. Обёртки: `doc_activate_line` (длина строки + `BRD_GAP_INITIAL`), `doc_gap_reserve` (точный рост через новый `brd_gap_grow_bytes`), `doc_hist_prepare_plan` (payload + ops). В публичных правках повторяется только упавший prepare-шаг — структурный prepare (`split/merge/range`), history prepare или `apply_replace_*`; уже подготовленные ресурсы сохраняются. Trim с нулём групп не даёт повтора. Undo/redo retry не получили: trim во время применения op сдвигает индексы и освобождает payload, на который смотрит `apply_op`.

**Тест и гейты.** `DocPoolPressure.TrimRetryCompletesEdit`: файл с чистой строкой 64 КиБ, история 128 КиБ, балласт из пула оставляет <64 КиБ; активация строки не влезает, trim снимает историю, правка проходит. `test_brd_doc` 141/141; Debug 64/64; DebugAsan 52/52; UBSan 52/52. План §10 и `memo/facts-common.md` обновлены.
## 2026-12-07 — Интеграция LaTeX: сдвиг TTY-меню языков

**Rebase.** Перед push обнаружился `697c782` (LaTeX A-тир) из Windows; локальный коммит trim+retry перебазирован без конфликтов. По логу Windows: `gate.bat` Debug 63/63 + perf 3/3, генераторы `--check` чистые; Release/GUI не запускались.

**Mac-проверка.** Полная пересборка после интеграции: `test_tty_app` упал на `SyntaxMenuScrollsAndOff` — плоское меню языков получило строку LaTeX перед группой build, и жёсткий счётчик PgUp ×4 останавливался на индексе 1 вместо Auto (0). Исправлено одним дополнительным PgUp (коммит `cebf065`), после чего Debug `ctest -LE perf` 64/64. Вывод: новые языки ломают тесты с фиксированными счётчиками навигации — надёжнее выбирать по имени.
## 2026-12-07 — План тостов при отказе правок

**План.** `docs/notes/plan_toasts_2026-12-07.md`: неблокирующее сообщение, когда правка отклонена из-за памяти или лимита документа. Решение — журнал в `brd_oom`: `brd_oom_mark`/`brd_oom_kind_since`, источник `pressure` для `pool_floor`, классификация `MEMORY`/`DOC_LIMIT`/`INTERNAL`. Тост только если команда вернула `false` **и** после mark был отчёт: это молчит на no-op (`false` без отчёта) и на успешном trim+retry. Поверхности: Win32 `win_toast_show`, TTY `session_message` (экспорт), macOS — поле `notice` в `StatusBarView` вместо модального NSAlert. Этапы: core-журнал → Win32 → TTY → macOS → доки/гейты; тесты через `brd_doc_debug_set_budget` и платформенные seam'ы. Код не менялся.
## 2026-12-07 — Тосты при отказе правок: аудит и реализация

**Аудит.** `docs/notes/audit_plan_toasts_2026-12-07.md`: план «false + отчёт» неверен. `es_paste_ex` возвращает `true` после неудачной вставки (частичная правка), а trim+retry даёт отчёт при успехе. Решение — кольцевой журнал в `brd_oom` (8 записей: seq/kind/recovered), `brd_oom_mark`/`unrecovered_since`/`recover_since`: тост по самому раннему невосстановленному отчёту, независимо от bool команды. Дополнительно: mac проверять на уровне вызовов ядра (методы скрывают частичный отказ), TTY — свой `tty_app_notice`, Win — приоритет OOM над «Cannot paste»/clipboard.

**Core.** `brd_oom` получил классификацию `MEMORY`/`DOC_LIMIT`/`INTERNAL`; `calloc` (4 отчёта) добавлен в `MEMORY`; `pool_floor` теперь source `pressure`. Recovery вызывают обёртки `doc_activate_line`/`doc_gap_reserve`/`doc_hist_prepare_plan` и все инлайновые trim+retry. Новый `test_brd_oom` (4 кейса: mark/recovery/ring/hook); `DocPoolPressure.TrimRetryCompletesEdit` проверяет `unrecovered_since == NONE`; doc-тесты классификации MEMORY/DOC_LIMIT и no-op.

**Платформы.** Win32: `win_edit_note_failure` (дедуп 7 с по виртуальным часам, поля в `EditState`), обёрнуты `edit_core_cmd`, ввод, debug-tab, cut/paste, replace-one/all; тесты `EditOomToast.*` (на Windows). TTY: `tty_app_notice`/`tty_app_note_edit_failure`, обёрнуты cmd/text/tab/cut, все paste-пути, replace-all; тест `OomNoticeOnTypingAndSilenceOnNoop`. macOS: `EditState.coreEdit` вокруг вызовов ядра, notice в слоте `pending` (`EditView`, 7 с, generation-таймер), тест `testEditFailureNotice` (MEMORY и DOC_LIMIT после частичной вставки).

**Гейты.** Debug `ctest -LE perf` 65/65, DebugAsan 53/53, UBSan 53/53; `test_brd_doc` 143, `test_tty_app` 145, `test_edit_mac` все кейсы. Win32 на mac не компилируется — нужен `gate.bat` на Windows; `bred4.exe` не запускался.
## 2026-12-07 — Handoff: хранилище undo/redo

**Документ.** `docs/notes/handoff_history_store_2026-12-07.md` — самодостаточный план по `BrdHistory`: контекст A′/тостов, цифры (200 Б/запись, 1M записей = 200 МиБ malloc, trim не сжимает capacity), принятые решения и этапы. Решено: payload'ы остаются в пуле документа ради cross-reclaim; монолитный массив в отдельный flo-пул не переносить; сначала cap+shrink (A, S), затем chunked store с `head`-смещением и чанками 4096 записей (B, M), отдельный пул под чанки — только по триггеру (C, M+). Добавлен будущий kind `HISTORY` и тест-план (границы чанков, saved baseline, cap, shrink, cross-reclaim). Код не менялся.

**Windows-гейт.** Пришёл после pull: Debug 64/64, Release 64/64, DebugAsan 64/64; `test_edit_win32` 347 (+11 `EditOomToast.*`), утечек CRT нет.

## 2026-12-07 — Аудит плана: хранилище undo/redo

**Аудит.** `docs/notes/audit_plan_history_store_2026-12-07.md` против кода (`brd_history`, `brd_doc`, `brd_doc_undo`, `brd_edit_core`, `brd_oom`, `flo_pool`, тосты, тесты, доки; `sizeof` проверен компиляцией заголовка). Направление верное, четыре блокера. B1: «честный отказ» на saved baseline — основной сценарий, а не крайний случай: у открытого файла до первого сохранения `saved_state_id == 0`, `brd_doc_trim_history` возвращает 0, cap даёт «только чтение». B2: отказ по cap не атомарен — шаг 2 режет историю, шаг 3 отказывает. B3: `max_capacity` назначает только doc, автономный `BrdHistory` в `HistFixture` получает 0 и `abort()` на первом push. B4: «тесты `h->ops` не трогают — проверено» неверно — 49 строк в `test_brd_history.c`. Число прямых обращений в core — 37, а не ~90 (в счёт попали `a->ops` TTY).

**Решения по архитектуре аллокаций.** План перегруппирован: A — политика (cap в байтах `BRD_HIST_BYTES_MAX`, дефолт в `brd_history_init`, `brd_history_fits`/`brd_history_heap_bytes`, `doc_hist_budget`, отчёт `history`), B — хранение (чанки; возврат памяти только освобождением: головные чанки в trim, пустые хвостовые при дропе redo-tail — `free` легален в commit). Shrink монолита из A убран: `max(HIST_CAP_INIT, count)` даёт нулевой запас ровно после trim по давлению пула и не видит путь «undo → новая правка». Cap-trim разрешено пересекать saved baseline — dirty остаётся `true` сам, id состояний не повторяются; отказ только при открытой группе и без trim. `hist_grow_or_abort` при cap стал бы abort'ом от лимита: 4 мёртвые обёртки (`push_prefix`, `push_replace_*`) удалить, в план-пути рост массива — инвариант. Этап C (flo-пул чанков) — не делать. На cap этап A делает `memmove` ~33 МБ на новую запись — добавлен перф-сэмпл.

**План обновлён на месте.** `docs/notes/handoff_history_store_2026-12-07.md`: §2 дополнен (baseline), §3–§11 переписаны под A-политика/B-хранение, добавлены тесты (pathful-документ, атомарность отказа, дефолт фикстуры). Возможности вне плана: компактная запись (104 из 200 Б — два снапшота выделения), бинарный поиск saved-позиции, inline payload малых записей. Код не менялся; сборки и тесты не запускались.

## 2026-12-07 — Решения по аудиту хранилища undo/redo; приёмка для Windows

**Решения автора.** (1) Cap-trim пересекает saved baseline — «ограничение undo не должно останавливать печать»; отказ остаётся только при открытой группе. (2) Этап B (chunked store) идёт сразу за A — промежуточная заплатка «резать с запасом 7/8» не делается. (3) Размер первого чанка (800 КиБ против 12.8 КБ) проверяется на Windows при приёмке. (4) Отдельный kind `HISTORY` пока оставляем.

**Приёмка Windows.** `docs/notes/win_accept_history_store_2026-12-07.md` — краткая инструкция для Windows-машины: реализация идёт на mac, Windows только принимает (`gate.bat`, кейс `EditOomToast` для `HISTORY`, замер первого чанка, перф «правка на cap», отчёт в `memo/log-windows.md`), в конце — пауза до указаний автора. Ссылка добавлена в §9 и §10.7 плана; §10.6 и §3.6 фиксируют решения 2 и 4. Код не менялся; сборки не запускались.

## 2026-12-07 — История undo: cap и чанковое хранение (этапы A и B)

**A — политика.** `BrdHistory.max_bytes` = `BRD_HIST_BYTES_MAX` (32 МиБ, дефолт ставит `brd_history_init`), debug — `brd_doc_debug_set_history_cap`; `brd_history_fits`/`brd_history_trim_need`/`brd_history_heap_bytes` (геометрия не утекает в `brd_doc`). `doc_hist_budget` в `doc_hist_prepare_plan`: на cap режет старейшие группы, в том числе за saved baseline — dirty sticky по id состояний; отказ без trim только при открытой группе, отчёт `history`. `hist_grow_min` при cap пишет `history`; план-путь в commit не растёт (инвариант `api`). Удалены 4 мёртвые обёртки (`push_prefix`, `push_replace_*`). Kind `BRD_OOM_KIND_HISTORY` + тосты Win/TTY/mac. Тесты: pathful-документ с `saved_state_id == 0`, атомарность отказа, дефолт фикстуры.

**B — хранение.** Записи в чанках `HIST_CHUNK_OPS` (4096×200 Б) за таблицей указателей; accessor'ы `brd_history_op`/`_const`/`_top` (37 строк core и 49 строк `test_brd_history` переведены). Бюджет — `(max_chunks−1)*CHUNK`: один чанк остаётся запасом, потому что обрезка записей сама число чанков не меняет (без запаса trim на cap не освобождает ёмкость). Trim — сдвиг `head` и освобождение головных чанков, без memmove; пустые хвостовые чанки освобождаются после дропа redo-tail (сначала было до вставки — освобождался чанк под новую запись, поймано тестом). Аллокации через шов `brd_alloc` (чанк `brd_calloc`, таблица `brd_realloc`), частичный отказ оставляет историю рабочей. Тесты границ 4095/4096/4097, коалесинг в предыдущий чанк, дроп redo-tail, освобождение всего.

**Перф и гейты (mac).** `DocPerf.HistoryCapEditCost` (`test_brd_doc_perf`, label perf, `BRED4_STRICT_TIMING`): shallow 0.0009 мс, на cap 0.0016 мс — memmove истории нет. Debug 65/65, DebugAsan 53/53, UBSan 53/53, perf 2/2; `test_brd_history` 54, `test_brd_doc` 147 (включая DocPerf).

**Доки.** ARCHITECTURE §3 (чанки, бюджет, sticky dirty, HISTORY), facts-common (пункт «Открыто» без `BrdHistory.ops` + новый факт), PLAN.md:1161, статус в handoff. Windows-приёмка — `docs/notes/win_accept_history_store_2026-12-07.md`.

## 2026-12-08 — Приёмка Windows истории undo: чанк 1024

**Приёмка.** Windows-сессия прошла бриф `win_accept_history_store_2026-12-07.md`: `gate.bat` Debug **64/64** + perf **4/4**, `test.bat fast` 62/62, `/WX`-чисто; кейс `EditOomToast.HistoryCapShowsTheHistoryText` PASS (точный текст тоста); `test_brd_history`/`test_brd_doc` зелёные, прямых `h->ops`/`h->capacity` нет; GUI-смоук на `sample.tex` — ввод/undo/redo на чанках, заголовок вернулся в clean, закрытие по PID `flo exit: 0`, новых ERR/OOM нет. Блокеров нет.

**Замер §2.2.** `calloc(1, 819200)` и `HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 819200)` дают **+804 КиБ** private и working set — на Windows чанк коммитится и обнуляется целиком при первом push.

**Правка.** `HIST_CHUNK_OPS` 4096 → **1024** (204 800 Б): окно с историей получает ~200 КиБ вместо ~800; при 32 МиБ это 163 чанка, бюджет `(max_chunks−1)*CHUNK` = 165 888 записей, таблица ≤ 1.3 КиБ. `brd_history_heap_bytes` теперь считает только чанки — это ровно единица бюджета, поэтому тест `heap_bytes <= max_bytes` совпадает с проверкой cap (таблица — O(чанков), вне кап). Тесты бюджета выводят `hist_budget_for()` из `sizeof(BrdHistChunk)` и не зависят от константы; перф-сэмпл — из того же бюджета (N < budget).

**Гейты (mac, 1024).** Debug **65/65**, perf **2/2** (shallow 0.0005 мс, at cap 0.0009 мс), DebugAsan **53/53**, UBSan **53/53**. Доки: ARCHITECTURE §3, facts-common, handoff §5.1–§5.3/§10.7, итог в брифе приёмки.
