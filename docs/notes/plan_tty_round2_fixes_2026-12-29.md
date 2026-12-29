# План фиксов по раунду 2 слепой приёмки `tty-audit` (2026-12-29)

Источник — `docs/notes/audit_tty_skill_acceptance_2026-12-29/round2/report.md`
(21 уникальный подтверждённый класс: 1 P1, 7 P2 + 1 E3-кандидат, 12 P3;
прогоны A/B/C). План составлен до правок; код не менялся. Доработка skill
`tty-audit` и раунд 3 — после фиксов, отдельным этапом (R13).

## Дефекты и идентификаторы

| ID | Приоритет | Класс | A | B | C |
|---|---|---|---|---|---|
| D01 | P1 | TTY-save выбрасывает `BrdSaveStats` (`?`-замена / UTF-16 odd-tail без предупреждения, clean + recovery drop, включая elevated) | TTY-1 | F01 | — |
| D02 | P2 | Cut удаляет выделение без проверенной внешней публикации | TTY-2 | F02 | — |
| D03 | P2 | Незакрытый/переполненный OSC и DCS/APC/PM/SOS глушат ввод; overflow по raw `0x9C` оставляет `osc_skip` | TTY-3 | F04 | S-01 |
| D04 | P2 | Непрошеный/поздний OSC 52 ответ пишется в store и сбрасывает `paste_pending`/`osc52_blocked` | TTY-4 | F05 | — |
| D05 | P3 | Clipboard/print helper'ы ищутся через унаследованный `PATH` (`execvp`) | TTY-5 | F07 | — |
| D06 | P3 | Крошечная геометрия: `vp.cells` floor 4 / `rows=1` дают CUP за экраном; status перекрывает pane и кликается | TTY-6 | F09 | F-09 |
| D07 | P3 | Atomic save: ошибки `fchown`/xattr игнорируются молча | TTY-7 | — | — |
| D08 | P2 | 2-с paste-expiry завершает вставку, хвост разбирается обычным декодером как клавиши/команды | — | F03 | — |
| D09 | P3 | `?`-отказ OSC 52 хранится как пустой clipboard (`has=true`) и отключает exec-фолбэк | — | F06 | — |
| D10 | P3 | Exec-путь clipboard без лимита payload и с неограниченным ростом read-буфера | — | F08 | S-02 |
| D11 | P3 | Колесо над menubar/статусом/разделителем скроллит активную панель | — | F10 | — |
| D12 | P2 | Elevated save запускает путь `/proc/self/exe` через sudo без привязки к текущему образу | — | F11 | F-04 |
| D13 | P2 | Dirty-confirm save (`y`) обходит проверку конфликта с диском | — | — | F-01 |
| D14 | P2 | Replace/Replace All обходит `env_on_doc_note`: `rec_dirty` и соседняя панель не обновляются | — | — | F-02 |
| D15 | P2/E3 | Полный repaint шлёт `2J` под оставшимся SGR reverse без `0m` | — | — | F-03 |
| D16 | P3 | Клавишный переключатель панели `pane ^= 1` обходит `tty_app_focus_pane` | — | — | F-05 |
| D17 | P3 | Модальные оверлеи игнорируют CSI-u/modifyOtherKeys inline TEXT | — | — | F-06 |
| D18 | P3 | Completion не листит текущий каталог для голого имени/`~` | — | — | F-07 |
| D19 | P3 | Live-find cache не видит смену `find_range`; `live_clear` без repaint при ошибке unescape | — | — | F-08 |
| D20 | P3 | Print-to-file на `NOT_DURABLE` рапортует «cannot write the file» | — | — | F-10 |
| D21 | P3 | Пустой OSC 52 ответ с BEL (8 байт) отвергается `len < 9` | — | — | F-11 |

## Принципы

- P1 — первым отдельным коммитом; P2 — следующими; P3 — тематическими
  срезами. Каждый срез заканчивается regression-тестом и прогоном tty-набора
  (WSL Debug), ASan — в конце блока P1/P2 и в конце всего прохода.
- `src/core/**` не меняется без необходимости; если срез всё же трогает
  публичный core-заголовок, обязательны Windows `gate.bat` (Debug) и
  `test.bat full Asan` (общий C-код собирается и на Win32/mac). Пока план
  рассчитан на правки только `src/platform/tty/**`.
- `fs_policy_tty`: любые FS-вызовы (stat/access/open/...) — только в
  `tty_file_io.c`; новые обёртки и их call sites добавляются в
  `tests/check_fs_policy_tty.cmake`. Тесты герметичны: без реального tty,
  фокуса, `Sleep`; новые швы — санкционированный способ.
- Контракты в заголовках обновляются честно (`tty_clip.h`, `tty_session.h`,
  `tty_file_io.h`, `tty_decode.h`, `tty_elevate.h`/`tty_elevate.c` wire).
- Комментарии в коде — только английский и только там, где код не говорит сам.

## Карта находок → срезы

| Срез | ID | Итог |
|---|---|---|
| R1 | D01 | TTY-save показывает предупреждения `BrdSaveStats` (обычный и elevated) |
| R2 | D13 | Save из dirty-confirm проходит проверку конфликта с диском и возобновляет goal |
| R3 | D14 | Replace/Replace All уведомляет recovery и соседнюю панель |
| R4 | D02, D04, D09, D21 | Clipboard: Cut только после проверенной публикации; OSC 52 ответы/отказ/пустой BEL/непрошеные |
| R5 | D05, D10, D20 | Helper'ы: фиксированные пути/env без PATH; лимит payload/чтения; print NOT_DURABLE |
| R6 | D03, D08 | Parser resync: незакрытые OSC/DCS/APC/PM/SOS и paste-expiry хвост |
| R7 | D12 | Elevated-save: привязка исполняемого образа к текущему `/proc/self/exe` |
| R8 | D15 | Полный repaint сбрасывает SGR до `2J` (E3 — live-проверка) |
| R9 | D06 | Крошечная геометрия: layout, CUP, status-row/hit-testing |
| R10 | D11, D16, D17, D18, D19 | UI/локальные состояния: wheel, focus, modal inline text, completion, live-find |
| R11 | D07 | Метаданные atomic save (`fchown`/xattr) — по решению автора (см. §Открытые решения) |
| R12 | — | Итоговые гейты, live-проверки, документы, память |
| R13 | — | После фиксов: доработка skill `tty-audit` + раунд 3 приёмки (отдельно) |

## Порядок и зависимости

1. R1 (P1) → коммит, tty-прогон; конец блока P1 — Debug + ASan tty.
2. R2 → коммит, tty-прогон (меняет save-flow и confirm-состояние; R1 уже
   принял `BrdSaveStats` в `session_handle_write`).
3. R3 → коммит, tty-прогон (только `tty_prompt.c`/`tty_app.c`).
4. R4 → коммит, tty-прогон (clipboard/OSC 52; вводит общий результат
   публикации и статусы декодера; нужен R5).
5. R6 → коммит, tty-прогон (декодер/таймауты; OSC-состояния пересекаются с
   R4 — идти после R4; paste-решение D08 — см. открытые вопросы).
6. R7 → коммит, tty-прогон (wire elevated save; R1 уже проверил его save-stats).
7. R8 → коммит, tty-прогон (paint; E3 live-пункт).
8. R5 → коммит, tty-прогон (helper'ы/лимиты; использует константы R4).
9. R9 → коммит, tty-прогон (layout/geometry; общие файлы `tty_keys.c` с R10
   — идти первым).
10. R10 → коммит(ы), tty-прогон (UI-мелочи; можно несколько коммитов внутри
    среза).
11. R11 → по решению автора; коммит, tty-прогон.
12. R12 → полный Debug + ASan tty + policy/hermetic + live-проверки + docs/memo.
13. R13 → отдельный этап после фиксов.

---

## R1 — TTY-save показывает `BrdSaveStats` (D01, P1)

### Изменения

1. `session_serialize_write` (`tty_session.c`) принимает
   `BrdSaveStats *out_stats`; инициализирует `BrdSaveStats stats = {
   .unrepr_row0 = -1 };`, передаёт в `brd_doc_serialize` и возвращает stats
   на успешном пути (в обоих вызовах: `tty_session_save` и elevated-путь
   `tty_session_elevate_answer`).
2. Новый чистый помощник `tty_session_save_warning_text(const BrdSaveStats *,
   BrdEncoding, char *out, size_t cap)` (объявление в `tty_session.h`):
   собирает одно сообщение (Win/mac-паритет по смыслу):
   - `unrepr_count > 0`: `N character(s) do not exist in <enc> and were saved
     as '?'.`;
   - `escape_count > 0`: `M undecodable byte(s) from the original encoding
     were saved as '?'.`;
   - `odd_tail_shifted`: `The saved file has an undecodable byte inside a
     UTF-16 unit; text after it will change when reopened.`;
   - пустые stats → пустая строка; запись не переполняет буфер.
3. `session_handle_write` получает `const BrdSaveStats *stats`; после
   успешной записи (OK или NOT_DURABLE) и до/после `session_saved_commit`
   выставляет предупреждение через `tty_app_notice_err` (один вызов, чтобы
   не затирать его сообщением об успехе; для NOT_DURABLE — объединить с
   `Saved but directory sync failed...` или показать предупреждение после).
   `session_saved_commit` по-прежнему помечает документ clean и сбрасывает
   recovery (паритет с Win/mac: файл записан, но пользователь предупреждён).
4. Elevated-путь (`tty_session_elevate_answer`): после `committed` (OK /
   UNVERIFIED / UNVERIFIED_NO_STAT) и `session_saved_commit` показывать
   предупреждение stats; при NOT_DURABLE — объединить с существующим
   сообщением; при отказе/отмене/неудаче предупреждения нет.
5. Тесты `test_tty_app.c`/`test_tty_session`:
   - `SaveWarnsOnUnrepresentableCharacters` — документ с кириллицей/эмодзи,
     Save As в 1-байтовую кодировку → notice содержит число и кодировку,
     документ помечен clean; чистая запись без замен notice не выставляет;
   - `SaveWarnsOnEscapeReplacement` — escape-байт при смене кодировки;
   - `SaveWarnsOnOddUtf16Tail` — фикстура/форма с raw escape на нечётном
     UTF-16-хвосте; `odd_tail_shifted` → warning;
   - `ElevateSaveWarnsOnStats` — фейковый elevate backend возвращает OK,
     stats с заменой → warning после resume;
   - unit-тест `tty_session_save_warning_text` на все комбинации и
     переполнение буфера.

### Гейт

Debug + `ctest -L tty`, `fs_policy_tty`; после R1 — Debug + ASan tty.
Оценка: S–M.

---

## R2 — Save из dirty-confirm проходит проверку конфликта с диском (D13, P2)

### Проблема

`confirm_answer` (`tty_keys.c:688-711`) для `y` вызывает `tty_session_save`
напрямую; `tty_session_disk_changed` есть только в `tty_session_save_flow`.
Промпт конфликта (`TTY_CONFIRM_OVERWRITE`, `tty_keys.c:641-659`) теряет
исходный `confirm_goal` (QUIT/OPEN/NEW/OPEN_RECENT/RECOVERY_OPEN) и не
возобновляет его после `y`/elevated; `save_resume` — голый bool без goal.

### Изменения

1. Заменить/расширить состояние возобновления в `BrdTtyApp`: хранить
   `TtyConfirmGoal save_resume_goal` + `bool has_save_resume_goal` (или
   эквивалент; `save_resume` использовать только как флаг, но goal —
   отдельным полем). Инвариант: перед переходом в `TTY_CONFIRM_OVERWRITE` /
   `TTY_CONFIRM_ELEVATE` исходный goal сохраняется; после успешного
   сохранения (`OK`/`NOT_DURABLE` по правилам) `confirm_goal` восстанавливается
   и вызывается `tty_keys_confirm_resume`.
2. Dirty-confirm `y`:
   - без пути → Save As (существующий `confirm_save_as`), с тем же
     сохранением goal;
   - с путём: если `tty_session_disk_changed(a)` → войти в
     `TTY_CONFIRM_OVERWRITE` с сохранённым goal и `save_resume` (без
     прямой записи); иначе — существующий save.
3. `TTY_CONFIRM_OVERWRITE`:
   - `y`: `tty_session_save`; на `OK` — восстановить goal и
     `tty_keys_confirm_resume`; на `NEED_ELEVATE` — восстановить goal,
     `tty_session_elevate_enter(a, true, false)`; на `FAILED` — сбросить
     resume (документ остаётся грязным).
   - `n`/`Esc` в контексте dirty-confirm: не перезагружать файл и не терять
     правки — отменить сохранение, вернуться в обычный режим (документ
     dirty). Для обычного Ctrl+S сохранить прежнюю семантику `n=Reload`.
     Текст confirm-строки для dirty-confirm-контекста: `File changed on
     disk: y=Save Over, Esc=Cancel` (без `n=Reload`).
4. Save As → same path / target conflict + dirty-confirm: `save_as_commit` /
   `save_opts_commit` / `target confirm` должны использовать тот же
   `save_resume_goal`; после `OK` возобновлять QUIT/OPEN/... с сохранённым
   `pending_open_path`, как сейчас для non-conflict пути.
5. Тесты `test_tty_app.c`:
   - `DirtyConfirmQuitHonorsDiskConflict` — внешняя правка файла, Ctrl+Q →
     `y` → ожидается conflict-confirm; `y` → Save Over + выход;
   - `DirtyConfirmOpenHonorsDiskConflict` — аналогично для Open/Open Recent,
     после overwrite открывается целевой файл;
   - `DirtyConfirmConflictCancelKeepsDirty` — `n`/Esc не перезагружает и не
     выходит;
   - `CtrlSSaveConflictReloadStillWorks` — регресс обычного Ctrl+S (n=Reload);
   - `DirtyConflictElevateResumesGoal` — conflict `y` → `NEED_ELEVATE` →
     фейковый elevate OK → исходный goal (quit) выполняется.

### Гейт

Debug + `ctest -L tty`. Оценка: M.

---

## R3 — Replace/Replace All уведомляет recovery и соседнюю панель (D14, P2)

### Изменения

1. В `tty_prompt.c` `mb_replace_spans` после успешного
   `brd_doc_replace_matches`/`_block` получает `BrdEditInfo ei`; вместо
   ручного молчаливого обхода:
   - построить `BrdEditNote note = { &ei, &ei }` и вызвать
     `tty_app_note_replaced(a, pane_idx, &ei)` (новый helper в
     `tty_app.c`/`tty_app.h`), который:
     - `tty_recovery_note_edit(a)` (ставит `rec_dirty`/due, как обычная правка);
     - `a->mark_latch = false`;
     - применяет note к соседней панели через `brd_edit_apply_foreign` с её
       `vp_reveal` (как `env_on_doc_note`);
     - для активной панели обеспечивает согласованность wrap/якорей/
       скобок (применить note к активному state до/вокруг remap каретки;
       сохранить текущую семантику очистки selection и позиции каретки);
       `needs_paint`, при `is_block` — relayout.
2. Убедиться, что `rec_dirty` выставляется и при Replace All из clean
   документа (сейчас `tty_recovery_tick` выходит по `!rec_dirty`).
3. Тесты `test_tty_app.c`:
   - `ReplaceAllMarksRecoveryDirty` — clean файл → Replace All → `rec_dirty`
     true, после `now_us` сдвига тик пишет восстановимый контейнер с новым
     текстом (fake recovery dir/temp);
   - `ReplaceAllUpdatesSiblingPane` — split, замена меняет длины строк /
     число строк; каретка/wrap/selection неактивной панели
     пересчитаны (сверка с обычной правкой через `env_on_doc_note`);
   - регресс undo/redo после replace.

### Гейт

Debug + `ctest -L tty`. Оценка: M.

---

## R4 — Clipboard truth и OSC 52 (D02 P2, D04 P2, D09 P3, D21 P3)

### Изменения

1. **Контракт результата публикации** (`tty_clip.h`/`tty_app.c`):
   - `tty_clip_osc52_decode` возвращает статус:
     `TTY_CLIP_OSC52_OK`, `_EMPTY` (валидный пустой payload),
     `_REFUSED` (`?`), `_INVALID`; `out_sel` проверяется. Разбор сначала
     проверяет terminator (`BEL` 1 байт или `ESC \` 2 байта) и только потом
     минимальную длину: 8-байтный `ESC]52;c;BEL` и `ESC]52;c;?BEL` валидны.
   - `clip_publish` возвращает структуру/два бита: `osc_sent` (успешный
     `write_out`, с учётом `TTY_CLIP_OSC52_MAX_BYTES`) и `exec_ok`
     (helper завершился с exit 0). Проверять результат `write_out`.
   - `env_clip_set` всегда кладёт текст в in-session store (если OOM —
     false), публикует наружу и возвращает `exec_ok` (проверенное внешнее
     подтверждение). Это сохраняет контракт ядра: `brd_edit_cut` при `false`
     не удаляет выделение; Copy с `out_bytes` продолжает работать.
   - Cut в `tty_keys.c`: если до вызова было выделение, а `brd_edit_cut`
     вернул false — notice (`clipboard: text not published; selection
     kept` / различать «нет helper» и «слишком большой payload»); при
     успешной только OSC-отправке без helper'а (copy) store остаётся
     in-session.
   - Решение: Cut требует подтверждённой внешней публикации (exit 0
     helper'а); чистый OSC 52 — best-effort для Copy. Терминалы с OSC 52
     без helper'а Cut не удаляют (safe default).
2. **OSC 52 событие** (`tty_keys.c:1256-1287`):
   - принимать `BRD_TTY_EV_OSC52` только при `a->paste_pending &&
     tty_app_paste_target_alive(a)` и `sel == 'c'`;
   - непрошеный/поздний ответ (нет pending, цель сменилась, sel другой) —
     освободить payload и ничего не менять (store, `osc52_blocked`,
     `paste_pending` не трогать);
   - `_OK`/`_EMPTY`: обновить store; вставка только при живой цели (как
     сейчас); пустой ответ — `clip.has=true, len=0`;
   - `_REFUSED`: не писать в store, выставить `osc52_blocked=true`,
     `paste_pending=false`; если цель жива — сразу `tty_keys_paste_via_exec`;
     если helper недоступен — notice `clipboard is unavailable` (или
     `clipboard: terminal refused and no helper`).
3. Тесты `test_tty_clip.c`/`test_tty_app.c`:
   - `Osc52DecodeEmptyBelAndSt`, `Osc52DecodeRefusedBelAndSt` (8-байтные
     формы, статусы);
   - `UnsolicitedOsc52Ignored` — ответ без pending не меняет store/latches;
     `LateOsc52AfterTimeoutIgnored`; `Osc52WrongSelectorIgnored`;
   - `Osc52RefusalFallsBackToExec` — `?` → exec-helper вызван, store не
     пустой; при отсутствии helper — notice;
   - `CutKeepsSelectionWithoutVerifiedPublication` — fake exec write false,
     OSC 52 «отправлен»: выделение осталось, notice; `CutDeletesWithVerified
     Helper` (регресс); `CopyStillStoresInSessionWithoutHelper`;
   - обновить существующие тесты, где Cut раньше ожидал удаление при
     OSC-only.

### Гейт

Debug + `ctest -L tty`. Оценка: M–L.

---

## R5 — Helper'ы, лимиты clipboard и print NOT_DURABLE (D05, D10, D20, P3)

### Изменения

1. **D05 — без PATH-подмены**:
   - В `tty_file_io.c` (FS-владелец) добавить резолвер
     `tty_file_find_helper(const char *const *candidates, char *out, size_t
     cap, uint32_t *err)`: проверяет кандидатов по абсолютным путям
     (`stat`/`access`), только регулярный файл, исполняемый, не
     group/other-writable; возвращает первый подходящий. Кандидаты —
     фиксированные списки в стиле `elev_find_sudo`:
     - mac: `/usr/bin/pbpaste`, `/usr/bin/pbcopy` (и `xclip`/`xsel` при
       желании — только `/usr/bin`, `/usr/local/bin`);
     - Linux: `/usr/bin/xclip`, `/bin/xclip`, `/usr/local/bin/xclip`,
       аналогично `xsel`;
     - print: `/usr/bin/lp`, `/bin/lp`, `/usr/local/bin/lp`, `lpstat`.
     Списки и вызовы добавить в `tests/check_fs_policy_tty.cmake` (обёртка
     `tty_file_find_helper` в `tty_wrappers`).
   - `tty_clip_exec.c`/`tty_print_exec.c`: `spawn`/`run_fork` перевести с
     `execvp` на `execve` с разрешённым абсолютным путём и минимальным
     окружением (`envp`: фиксированный `PATH=/usr/sbin:/usr/bin:/sbin:/bin`,
     `HOME`, `DISPLAY`, `WAYLAND_DISPLAY`, `XAUTHORITY`, `XDG_RUNTIME_DIR`,
     `TMPDIR`, `LANG`/`LC_*`, `CUPS_SERVER` — только присутствующие);
     `tty_exec` получает общий хелпер запуска с `execve`.
   - Тесты: резолвер (временный каталог с фиктивными файлами, проверка
     режимов/владельца/отсутствия), сборка envp, отсутствие `execvp` в
     `tty_clip_exec.c`/`tty_print_exec.c` (или policy-токен).
2. **D10 — лимиты payload/чтения**:
   - Ввести общий предел `TTY_CLIP_MAX_BYTES` (значение обсудить: например,
     16 МиБ для внешнего clipboard; `TTY_CLIP_OSC52_MAX_BYTES` 256 КиБ
     остаётся порогом OSC 52 внутри общего предела) в `tty_clip.h`.
   - `tty_clip_exec_write`: при `len > TTY_CLIP_MAX_BYTES` — отказ с
     notice, helper не запускается; `run_write` пишет частями bounded.
   - `run_read_until`: остановить чтение и убить ребёнка при превышении
     `TTY_CLIP_MAX_BYTES` (или отдельный read-cap), вернуть false/notice;
     до `UINT32_MAX` не доходит.
   - Тесты: граница `len == max`/`max+1` через fake backend; fake helper
     (или шим) с избыточным выводом; проверка notice и отсутствия роста
     буфера (seam счётчика).
3. **D20 — print NOT_DURABLE**:
   - `tty_print_to_file` использует `tty_file_write_atomic_ex`; при
     `TTY_FILE_WRITE_NOT_DURABLE` — статус «сохранено, но не durable»
     (новый `TTY_PRINT_NOT_DURABLE` или `TTY_PRINT_OK` + предупреждение,
     решение по коду: CLI exit 0, сообщение с warning; меню печати
     показывает предупреждение, файл не считается несохранённым).
   - Тест с seam `tty_file_debug_set_dir_sync_fail`: PDF на месте, статус
     и сообщение корректны, CLI не возвращает ошибку записи.

### Гейт

Debug + `ctest -L tty`, `fs_policy_tty`. Оценка: M–L.

---

## R6 — Parser resync: незакрытые string-состояния и paste-expiry (D03, D08, P2)

### D03 — OSC/DCS/APC/PM/SOS не глушат ввод навсегда

1. В `tty_decode` ввести ограниченное время жизни незакрытых string-состояний:
   - хранить `uint64_t seq_started_us`/`str_started_us` (или общий
     `ctrl_started_us`), обновляемый при входе в `seq_osc`, `osc_skip`,
     `str_skip`;
   - вызывать из `tty_app_iterate` метод `tty_decode_idle(&a->dec,
     a->now_us)` (или расширить `tty_decode_flush` параметром времени;
     сигнатура/тест `FlushKeepsPartialSequence` должны остаться явными):
     при превышении порога незакрытый OSC/DCS-буфер **сбрасывается**
     (payload не эмитится, состояние → ground), чтобы следующие клавиши
     работали; порог — константа (например, 300 мс или 2 с; выбрать и
     зафиксировать в `tty_decode.h`).
   - `osc_skip`/`str_skip`: тот же timestamp сбрасывает skip после
     таймаута без ввода (payload так и не пришёл) — иначе `osc_skip`
     после overflow навсегда ест клавиатуру; raw `0x9C` в overflow-ветке
     обработать как terminator до выставления `osc_skip` (и BEL/ESC `\`).
2. Дополнительно (желательно, если не ломает split-invariance): для
   `ESC ]` проверять, что следующий байт выглядит как OSC-команда
   (цифра/`?`); иначе считать `ESC ]` Alt+`]` и не входить в `seq_osc`.
   Аналогично `ESC P` — если реализуемо без ложных отказов (см. открытый
   вопрос Q3); минимум — таймаут.
3. Тесты `test_tty_decode.c`/`test_tty_app.c`:
   - `UnterminatedOscRecoversOnIdle` — `ESC]52;c;AAAA` без terminator,
     idle → состояние ground, следующие клавиши обрабатываются, payload
     не попал в документ/события;
   - `UnterminatedDcsRecoversOnIdle`, `AltBracketRecovers` (`ESC ]` + idle +
     текст);
   - `OversizedOscRawStTerminator` — 8 МиБ + `0x9C` + `X`: `X` доходит;
   - `OverflowSkipExpiresOnIdle` — после overflow без terminator ввод
     восстанавливается по idle.

### D08 — paste-expiry хвост не исполняется как команды

**Требуется решение автора (Q1).** Варианты:

- **A (строгий I5, рекомендуется):** после idle-expiry накопленная вставка
  финализируется, но декодер остаётся в `paste_tail`-карантине: байты до
  `ESC[201~` (или до следующего idle-окна/явного сброса) идут как
  paste-содержимое (литерально, без команд), а не через key-routing.
  Печать/команды в этом окне могут быть отложены; поведение и notice
  документируются; старый live-сценарий «Ctrl+S после 2 с» меняется.
- **B (принятый риск):** оставить текущую семантику (2 с → finalize,
  обычный ввод), задокументировать как accepted limitation в
  `docs/ARCHITECTURE.md`/skill и не считать находкой; тогда D08
  превращается в документ + regression-тест, фиксирующий границу.
- **C (иное):** описать в обсуждении; например, другой порог/явный abort.

После решения — тест: `ExpiredPasteTailNeverExecutesCommands`: вставка
`ESC[200~`, пауза >2 с, затем хвост с `ESC[A`/`0x13`/`0x18`/`0x11`; документ
получает литеральный текст (A) либо поведение B явно зафиксировано тестом;
проверить, что нет command-действий.

### Гейт

Debug + `ctest -L tty`; live WSL/tmux-проверка незакрытых OSC/DCS и paste.
Оценка: M–L.

---

## R7 — Elevated save: привязка образа к `/proc/self/exe` (D12, P2)

### Изменения

1. Заменить доверие к строке `readlink("/proc/self/exe")`:
   - в родителе перед `fork`/`sudo`: открыть `/proc/self/exe`
     (`O_RDONLY|O_CLOEXEC|O_NOFOLLOW` в FS-владельце `tty_file_io.c`),
     посчитать SHA-256 содержимого (существующий `tty_sha256`) и запомнить
     `dev/ino/size` из `fstat`; проверить, что путь не `(deleted)`;
     `tty_file_self_exe` возвращает path + digest/identity (или отдельный
     `tty_file_self_exe_ident`), с seams для тестов.
   - расширить request-заголовок `tty_elevate` ожидаемым digest образа
     (например, `exe_sha256[32]`; поднять версию протокола/проверить
     magic/flags; contract в `tty_elevate.c`/тестах). Родитель передаёт
     digest; root-ребёнок **до любых привилегированных операций** открывает
     свой `/proc/self/exe`, считает SHA-256 и сравнивает; несовпадение →
     отказ `TTY_ELEV_EXIT_BAD_REQUEST` (или отдельный код), без записи
     файла и без ответа-успеха.
   - Проверять также, что путь/файл не group/other-writable? Достаточно
     digest-привязки к реально исполняемому образу; при желании —
     дополнительный `stat`/владелец, но не полагаться только на него.
   - Убедиться, что проверка выполняется до `open_target`/temp/rename и что
     при несовпадении root-ребёнок ничего не создаёт/не удаляет.
2. Тесты `test_tty_elevate`:
   - wire encode/decode с новым полем, неверная длина/версия;
   - `ChildRefusesOnExeDigestMismatch` — seam подменяет digest собственного
     `/proc/self/exe` (или helper `elev_verify_self_exe` с инъекцией) →
     отказ, файл-цель не тронут;
   - `ChildAcceptsMatchingDigest` (регресс happy path через fake backend);
   - `ParentSelfExeDigestStable` — два вызова дают одинаковый digest для
     текущего бинаря; `(deleted)`/ошибка открытия → preflight-отказ.

### Гейт

Debug + `ctest -L tty`, ASan; live WSL sudo happy path + подмена бинаря
(regression: elevated save не проходит, цель цела). Оценка: M–L.

---

## R8 — Полный repaint сбрасывает SGR (D15, P2/E3)

### Изменения

1. `tty_paint_diff` (ветка `full`): перед `\x1b[2J` вывести `\x1b[0m`
   (reset), обнулить `st->fg/bg/flags`, `have_attr`; в `tty_app_enter_screen`
   включить `\x1b[0m` в последовательность входа до `2J` (и/или при
   leave_screen перед выходом из alt-screen — решение по коду; проверить
   Terminal.app/WT).
2. Обновить ожидания `tests/test_tty_paint.c`/`test_tty_app.c`: полный
   кадр теперь `\x1b[0m\x1b[2J...`; добавить `FullRepaintResetsSgrAfterReverse`
   (сначала нарисовать reverse статус, затем вызвать diff с `prev=NULL`/
   размером → первый байт reset, состояние paint сброшено; после
   resize/suspend-resume кадр корректен).
3. Live-проверка (E3): реальный терминал/ WT: resize, смена color mode,
   suspend/resume — фон не остаётся reverse-цветом. Оценка: S.

---

## R9 — Крошечная геометрия и hit-testing (D06, P3)

### Изменения

1. `app_layout` (`tty_app.c`):
   - `text_rows = max(0, rows - (TTY_MENU_BAR_ROWS + 1))` (menu+status);
     при split `body = max(0, text_rows - 1)`; панели могут иметь 0 строк;
     `vp.cells = max(1, cols - gutter)` (без floor 4); `vp_reveal.cells`
     согласован.
   - `tty_app_on_resize` не раздувает значения; rows>=1, cols>=4 остаются
     границей входа, но layout корректен для любых.
2. `tty_render_paint`/`caret_screen`:
   - не рисовать status/menu/панели, выходящие за `cur.rows`;
   - CUP всегда в пределах `[0, rows-1] × [0, cols-1]`; при 0 строк
     текста каретка в допустимую клетку (или скрыть/не выводить CUP);
   - `fill_row`/`render_gutter` уважают `vp.rows==0` и `cols` меньше
     гуттера.
3. `tty_mouse_hit` (`tty_keys.c`): базовый/диапазон с учётом фактического
   `vp.rows` и занятых строк; status-row, menubar, separator никогда не
   возвращают hit (клик по статусу инертен); split с 0 строк не
   арифметизирует отрицательные.
4. Тесты `test_tty_app.c`:
   - `TinyGeometryClampsCupAndLayout` — `rows` 1/2/3/4, `cols` 4..10,
     split/non-split; проверка `vp` сумм, отсутствия CUP вне экрана
     (разбор выходного буфера fake ops);
   - `StatusRowClickIsInertTiny` — клик по строке статуса не двигает
     каретку; `NarrowTerminalWithGutterSkipsTextMap` остаётся зелёным или
     адаптирован под новое `vp.cells`.

### Гейт

Debug + `ctest -L tty`. Оценка: M.

---

## R10 — UI/локальные состояния (D11, D16, D17, D18, D19, P3)

Каждый пункт — небольшой отдельный коммит/тест в рамках среза:

1. **D11 wheel over chrome** (`tty_keys.c:1017-1029`): `pane_at_row < 0`
   → игнорировать событие (не скроллить активную панель); тест: колесо над
   menubar/status/разделителем не меняет `v_scroll`/каретку; внутри панели
   скроллит (регресс).
2. **D16 keyboard focus** (`tty_keys.c:571-577`): в split-ветке
   `TTY_ACT_FOCUS` вызывать `tty_app_focus_pane(a, a->pane ^ 1)`; тест:
   после F6/Ctrl+W `find_range` сброшен, `brd_edit_set_focus` обоих панелей
   обновлён, bracket/focus-состояние совпадает с mouse-переключением.
3. **D17 modal inline text** (`tty_settings.c`, `tty_prompt.c`,
   `tty_recovery.c`): ввести общий helper `tty_ev_text_cp/byte` (учитывает
   `utf8_len ? utf8 : bytes`, модификаторы) и заменить проверки
   `ev->len == 1 && ev->bytes[0]` в Settings (Space), Save options (Space),
   Recovery prompt (Space/Enter), Recovery list (`d`) на него; тесты с
   CSI-u/modifyOtherKeys событиями (`CSI 32u`, `CSI 100u`, `CSI 27;1;32~`)
   для Settings/Save Opts/Recovery.
4. **D18 completion bare cwd** (`tty_prompt.c:327-341`): пустой `dir` при
   `seg_start==0` трактовать как `"."` для `tty_file_list_dir`, сохраняя
   написание кандидатов; `~` без `/` раскрывать в `$HOME` для листинга;
   тест: временный cwd с файлом `foo.txt`, ввод `fo` + Tab → кандидат;
   `~` + Tab.
5. **D19 live-find cache** (`tty_prompt.c:589-639,1458-1466`): включить
   `find_range`/`find_range_ver` в `live_sig` (или явно сбрасывать
   `find_hl_sig`/ставить pending при Alt+S); в ветке `!qbytes` после
   `live_clear` выставлять `needs_paint`; тесты: live-highlights
   пересобираются при range toggle; невалидный escape снимает подсветку
   и ставит repaint.

### Гейт

Debug + `ctest -L tty` после каждого коммита/в конце. Оценка: M.

---

## R11 — Метаданные atomic save (D07, P3) — по решению автора

Текущее поведение — осознанный компромисс прошлого плана (25.12, T7/P3-9:
`fchown` + xattr best-effort, ошибки `EACCES`/`EPERM`/`ENOTSUP`
игнорируются). Раунд 2 снова зафиксировал его как P3. Варианты:

- **A (оставить как есть):** закрепить в `tty_file_io.h`/архитектуре как
  accepted limitation (best-effort метаданных при atomic replace), добавить
  явную запись в skill/отчёте, не менять код.
- **B (ужесточить, рекомендуется для owner/group):** если `fchown` нужен
  (uid/gid отличаются от нового inode) и не удался — считать запись
  неуспешной (`TTY_FILE_WRITE_FAILED`/`EPERM`, temp удаляется, старый файл
  цел); xattr-копию вернуть `bool`/errno; как минимум сделать видимым
  предупреждением/ошибкой потери `user.*`/ACL. Нужны швы отказа
  `fchown`/`fsetxattr` и тесты «цель не тронута/старая остаётся»; отдельно
  проверить SELinux/default ACL на VM/стенде, чтобы не сломать легитимные
  сохранения.
- **C (гибрид):** owner/group — fail save; xattr — fail для пользовательских
  имён (`user.*`/ACL), security-метки best-effort с предупреждением.

Оценка: S–M (после выбора).

---

## R12 — Итоговые гейты, live-проверки, документация

1. **Гейты WSL** (вне дерева, `/home/admin/...` или `/tmp`):
   - Debug: `ctest -L tty` (13/13 целей + новые тесты), `ctest -R
     fs_policy_tty`, `ctest -R test_hermetic` (или `ctest -LE perf` для
     полного блока, если время);
   - ASan (`-DBRED4_ASAN=ON`): `ctest -L tty` — зелёный; после R1, R4/R6,
     R7 и в конце;
   - если затронут core/публичные заголовки — Windows `gate.bat` + при
     необходимости `test.bat full Asan`.
2. **Live-проверки (PTY WSL/tmux/реальный терминал; ручные или скриптом):**
   - lossy Save As → notice с количеством/кодировкой; elevated lossy save;
   - dirty-confirm Ctrl+Q при внешней правке → conflict → Save Over/отмена;
   - Cut без helper'а (или с `xclip`/без) → выделение сохраняется/notice;
   - непрошеный/поздний OSC 52, `?`-отказ, пустой BEL;
   - незакрытый OSC/DCS/Alt+`]`/`]` и возврат ввода;
   - paste-expiry сценарий по решению Q1;
   - SGR после resize/resume/color mode в реальном терминале (E3);
   - elevated save happy path и отказ при подмене образа (если R7 в объёме).
3. **Документы/память:** обновить `memo/log-windows.md` (запись на фикс),
   `memo/facts-common.md` (закрыть открытые дефекты/статус TTY-слоя),
   `docs/notes/audit_tty_skill_acceptance_2026-12-29/round2/report.md`
   ссылкой на фиксы/отчёт (не переписывая историю), контракты заголовков и
   `docs/ARCHITECTURE.md` при изменении поведения; `tty-audit/SKILL.md` —
   в R13.

---

## R13 — После фиксов: skill `tty-audit` (отдельный этап)

Не входит в правки кода; выполняется после R12 и отдельного go:

- Внести в `.agents/skills/tty-audit/SKILL.md` найденные слепым прогоном
  пробелы: проверка второго пути save (dirty-confirm/Save As/Open/Recent),
  Replace-уведомлений, публикации clipboard/Cut, OSC 52 ответов/отказов/
  пустого BEL, PATH/лимитов helper'ов, SGR-reset полного repaint,
  self-exe elevated, крошечной геометрии/status hit-test, paste-expiry и
  незакрытых string-состояний; уточнить остаточный проход по швам.
- Повторить слепую приёмку (раунд 3) на свежем коммите по методике
  `round2/report.md`/`report.md` с явным token- и time-бюджетом; цель —
  precision 100%, P1 100%, P2 ≥75% repeatability; сравнить с раундом 2.

---

## Открытые решения (нужны до соответствующих срезов)

- **Q1 (D08, paste-expiry):** вариант A (строгий карантин после expiry,
  меняет live-поведение «обычный ввод через 2 с») vs B (принять риск и
  задокументировать) vs C. Рекомендация: A, если готовы изменить
  live-сценарий; иначе B с явной записью в `ARCHITECTURE.md`/skill.
- **Q2 (D07, метаданные):** A (оставить best-effort и задокументировать) vs
  B/C (fail save при потере owner/group/xattr). Рекомендация: B для
  owner/group, xattr — по результатам проверки на SELinux/ACL.
- **Q3 (D03, Alt+`]`/Alt+P):** достаточно idle-таймаута или добавить
  эвристику «OSC-команда начинается с цифры/`?`» (может откатить
  экзотические OSC)? Рекомендация: таймаут + эвристика для `ESC ]`.
- **Q4 (R4, Cut на OSC 52-only терминале):** подтверждаем строгое правило
  «Cut требует helper с exit 0; OSC 52-only = Copy»? Иначе можно считать
  OSC 52 отправку достаточной для cut, но это оставляет D02 частично.
- **Q5 (R5, значения лимитов):** `TTY_CLIP_MAX_BYTES` (например 16 МиБ) и
  порог таймаута string-состояний (300 мс/2 с) — зафиксировать числа.
- **Q6 (R7, протокол elevated):** согласна ли смена wire-формата (digest
  образа в request, поднять версию) — совместимость старого родителя/нового
  ребёнка не нужна в ранней разработке? Рекомендация: да, digest в
  header.
