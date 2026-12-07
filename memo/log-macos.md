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
