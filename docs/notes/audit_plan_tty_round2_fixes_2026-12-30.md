# Аудит плана: фиксы раунда 2 `tty-audit` (ред. 2)

**Предмет:** `docs/notes/plan_tty_round2_fixes_2026-12-29.md` (ред. 2,
2026-12-30).
**Входные материалы:** план ред. 2, внешнее ревью
`docs/notes/audit/audit30.12.26/br4-design-review.md`, отчёт приёмки
`docs/notes/audit_tty_skill_acceptance_2026-12-29/round2/report.md`,
код `src/platform/tty/**`, контракты `src/core/brd_*`, тесты
`tests/test_tty*`, `tests/check_fs_policy_tty.cmake`,
`tests/check_test_hermetic.cmake`, `CMakeLists.txt`,
`docs/ARCHITECTURE.md`, `docs/REQUIREMENTS.md`, `docs/keys.md`,
`memo/facts-common.md`.
**Метод:** статическая сверка утверждений плана с HEAD `a84d902d`
(Read/rg; сборка и тесты не запускались). Решения грилинга 30.12 не
переоткрывались; проверялись только их внутренняя согласованность с
кодом и реализуемость.
**Вердикт:** **approve-with-changes** (P1 — 1, P2 — 11, P3 — 8).
P1-блокер один: R6 (контракт времени/владения состоянием paste и
обработка Esc-жеста в декодере). Остальное — уточнения контрактов,
пропущенные call sites и существующие тесты, которые сломаются без
правки плана.

## Подтверждено

Проверено по коду; соответствующие утверждения плана верны:

- **D01 / R1.** `tty_session.c:607-621` (`session_serialize_write`) и
  `tty_session.c:749-750` (`tty_session_elevate_answer`) заполняют
  `BrdSaveStats`, но не читают; `session_handle_write`
  (`tty_session.c:643-666`) и `session_saved_commit` (`:573-584`) не
  показывают предупреждений и делают clean + recovery drop.
  `BrdSaveStats` — `src/core/brd_save.h:26-32`, инициализация
  `unrepr_row0=-1` уже есть в `brd_save.c:180`. Формулировки Win/mac —
  `win_main_save.c:406-427`, `AppController.swift:1544-1565`.
- **D02 / D04 / D09 / D21 / R7.** `clip_publish` — void и вызывает
  OSC 52 + exec внутри `env_clip_set` (`tty_app.c:66-89`);
  `brd_edit_cut` удаляет только при `clip_set != false`
  (`brd_edit_clip.c:81-104`). OSC 52 event безусловно пишет store и
  сбрасывает `paste_pending`/`osc52_blocked` (`tty_keys.c:1256-1283`);
  `?`-ответ декодируется как `true` с пустым результатом
  (`tty_clip.c:149-152`); проверка `len < 9` отбрасывает пустой BEL
  (`tty_clip.c:135`). Декодер пропускает 8-байтный `ESC]52;c;BEL`
  (`tty_decode.c:412`), поэтому фикс нужен именно в декодере ответа.
- **D03 / D08 / R6.** В `tty_decode.c` нет дедлайнов для `seq_osc` и
  `str_skip` (`:593-672`), overflow-ветка ставит `osc_skip` даже при
  raw `0x9C` (`:654-662`); `ESC ]` безусловно входит в OSC
  (`:625-631`). `tty_app.c:608-616` по 2 с вызывает
  `tty_decode_paste_expire` (`tty_decode.c:805-815`), который сбрасывает
  `in_paste` и далее хвост разбирается как клавиши. `paste_buf`,
  `paste_on`, `paste_last_us` — в приложении (`tty_app.h:218-221`,
  `tty_keys.c:1147-1194`), а `in_paste`/`paste_hold` — в декодере.
- **D05 / D10 / D20 / R8.** `execvp` — `tty_clip_exec.c:83` и
  `tty_print_exec.c:35`; `run_read_until` растёт без лимита
  (`tty_clip_exec.c:101-203`), `run_write` без лимита (`:211-277`);
  `tty_print_to_file` считает любой не-`OK` провалом записи
  (`tty_print.c:412-429`), bool-обёртка `tty_file_write_atomic` теряет
  `NOT_DURABLE` (`tty_file_io.c:459-464`), CLI возвращает 1
  (`tty_cli.c:235-248`).
- **D06 / D11 / D16 / D17 / D18 / D19 / R10 / R11.** Геометрия:
  `app_layout` (`tty_app.c:266-298`) имеет floor 1/2/4, `on_resize`
  клампит `cols<4` (`:316`), `caret_screen` при `vp.rows==0` даёт
  `-1` (`tty_render.c:450-452`), финальный CUP пишется безусловно
  (`:987-1002`), status рисуется только при `rows>1` (`:960-965`).
  Колесо при `pane<0` скроллит активную панель (`tty_keys.c:1017-1029`);
  `TTY_ACT_FOCUS` делает `pane ^= 1` (`:571-577`); модальные оверлеи
  проверяют `ev->len == 1` (`tty_settings.c:352`,
  `tty_prompt.c:974`, `tty_recovery.c:1177,1414`); completion не листит
  cwd при пустом `dir` (`tty_prompt.c:327-341`); `live_sig` не включает
  range (`tty_prompt.c:589-601`), а `!qbytes` возвращает без
  `needs_paint` (`:636-639`).
- **D07 / R5.** `copy_xattrs_best_effort` — void (`tty_file_io.c:270-372`),
  `fchown` игнорируется (`:432-437`); строгий end-state compare
  отсутствует, temp read-back/повторная проверка оригинала не делаются.
  `tty_file_write_atomic_ex` используется не только документом, но и
  `tty_print.c:421` и внутренними файлами состояния (`tty_session.c:985,
  1022,1123,1686,1719`).
- **D12 / R4.** `tty_file_self_exe` делает только `readlink` + отказ
  `" (deleted)"` (`tty_file_io.c:2133-2158`); `real_preflight`
  (`tty_elevate.c:618-643`) и `real_run` (`:789-947`) не проверяют
  владельца/цепочку бинаря; `execve(sudo, [--, exe, ...])` — `:935-946`.
  `tty_file_elev_preflight` уже проверяет root-owned цепочку **цели**
  (`tty_file_io.c:1428+`), но не бинаря. macOS-заглушки
  `NOT_ELIGIBLE`/`ENOSYS` уже есть (`tty_elevate.c:1608-1655`,
  `tty_file_io.c:2176-2310`). RPATH в CMake не задаётся
  (`CMakeLists.txt:415-423,1659-1661`).
- **D13 / D14 / R2 / R3.** Dirty-confirm `y` вызывает `tty_session_save`
  напрямую в обход `disk_changed` (`tty_keys.c:690-710`;
  `tty_session_save_flow` — `tty_session.c:853-876`).
  `mb_replace_spans` вызывает `brd_doc_replace_matches/_block` и сам
  делает selection clear/wrap/caret remap (`tty_prompt.c:683-721`),
  минуя `env_on_doc_note`/`tty_recovery_note_edit`
  (`tty_app.c:45-54`, `tty_recovery.c:643-651`).
- **D15 / R9.** Полный кадр `tty_paint_diff` шлёт `2J` без reset
  (`tty_paint.c:346-363`), `tty_app_enter_screen` — без reset
  (`tty_app.c:329`); ожидания точных строк — `tests/test_tty_paint.c:55,
  297,354,401,442,484,524,561`, `tests/test_tty_app.c:364`.
- **Политики и окружение.** `check_fs_policy_tty.cmake` действительно
  требует все raw FS-вызовы только в `tty_file_io.c` и отдельно
  перечисляет обёртки/allowlist (`:52-69,71-90,92-132`); новые обёртки
  и call sites обязаны быть туда добавлены. `check_test_hermetic.cmake`
  запрещает в тестах `execv` (включая `execve`), `system(`, `popen(`,
  `Sleep(`, `time(` и др. (`:22-62`); тестовые швы для новых сценариев
  обязательны. CMake-список `BRED4_TTY_SOURCES` и app-объектов —
  явный (`CMakeLists.txt:359-413`), tty-тесты регистрируются в
  `:895-939`, `fs_policy_tty` — `:1557-1566`. WSL-инструменты из плана
  (cmake 3.28, gcc 13) и существующий `build`/`ctest -L tty` совместимы.
- **Порядок и решения грилинга.** Порядок R1 → R2/R3 → R4 → R5 → R6 →
  R7/R8 → R9/R10/R11 → R12 → R13 соответствует зафиксированному;
  противоречий с внешним ревью, кроме перечисленных ниже пробелов
  контракта, не найдено. План не требует правок `src/core/**`.

## Поправки

**P1-1. R6: контракт времени, владения `PASTE_STALLED` и Esc-жеста
не сходится с декодером.**
`tty_decode_feed` не имеет времени (`tty_decode.h:114-125`,
`tty_decode.c:525`), а `tty_app_iterate` обновляет `now_us` один раз за
итерацию (`tty_app.c:578`) и `drain_and_dispatch` читает до пустого
цикла (`tty_app.c:406-425`). Поэтому `tty_decode_idle(dec, now_us)` не
может отсчитать «300 мс суммарно от входа в состояние»: момент входа
неизвестен, а непрерывный поток OSC/DCS в одном `drain_and_dispatch`
может вообще не дать вызвать idle. Кроме того, в R6b одиночный Esc,
пришедший в stalled, попадает в `paste_hold` как префикс `ESC[201~`
(`tty_decode.c:473-480`, `paste_hold_step :430-448`); предусмотренный
планом `tty_decode_paste_abort(d)`, который «флашит `paste_hold` как
PASTE», вставит сам жест Esc в документ. Нужно до кода:
- передавать `now_us` в декодер (или новый `tty_decode_feed_at`),
  выставлять дедлайн в момент входа в `seq_osc`/`osc_skip`/`str_skip` и
  проверять его внутри обработки feed/drain (а не только в `iterate`);
- явно выбрать владельца `PASTE_STALLED` (приложение владеет
  `paste_buf`/таймерами, декодер — `in_paste`/`paste_hold`), описать
  переходы PASTE→PASTE_STALLED и хранение времени последнего байта;
- в `paste_abort` отбрасывать именно удержанный одиночный Esc-жест, а не
  эмитить его как PASTE; при этом `paste_hold` с настоящим префиксом
  `201~`/partial UTF-8/CRLF должен переживать паузу и аборт;
- описать состояние «ожидание байта после `ESC]`» (иначе Alt+`]` в
  конце read зависает без flush/таймаута; `tty_decode_flush` сейчас
  чистит только одиночный ESC, `tty_decode.c:797-803`).

**P2-1. R1: предупреждения elevated-сохранения затрут статусы
UNVERIFIED.**
В `tty_session_elevate_answer` сообщения об успехе ставятся в
`:781-785`, а ветка `TTY_ELEV_RES_OK` вызывает `tty_app_msg_clear`
(`:787`). План комбинирует stats только с `NOT_DURABLE`; для
`UNVERIFIED`/`UNVERIFIED_NO_STAT` вызов `tty_app_notice_err` либо до,
либо после существующего `session_message` приведёт к потере одного из
сообщений. Нужно явно задать приоритет/склейку для всех committed-
исходов (`OK`, `UNVERIFIED`, `UNVERIFIED_NO_STAT`, `NOT_DURABLE`) и
порядок относительно `apply_language`/`tty_keys_confirm_resume`.

**P2-2. R2: `save_resume_goal` должен жить через все prompt-ветки, а
`elev.goal` снимается в момент входа.**
`tty_session_elevate_enter` запоминает текущий `a->confirm_goal`
(`tty_session.c:711-722`). Для overwrite→NEED_ELEVATE план должен
восстановить исходный goal **до** вызова `tty_session_elevate_enter`,
иначе `elev.goal` станет `TTY_CONFIRM_OVERWRITE`, а
`tty_keys_confirm_resume` не знает такого goal (`tty_keys.c:587-612`) и
resume не сработает. Также `save_resume_goal` должен проходить через
`TtySaveOptions.resume` (`tty_prompt.c:1090-1134`),
`confirm_target_resume`/`confirm_save_as`, `pending_open_path` и
очищаться при Esc/отмене Save As, FAILED/NOT_DURABLE, `tty_minibuf_close`
и `tty_app_install` (`tty_app.c:200-207`). В плане описаны только
установка и восстановление перед OK — нужны все точки сброса и
инвариант «goal + флаг».

**P2-3. R5: новые результаты `tty_file_write_atomic_ex` могут уйти в
успешную ветку.**
`session_handle_write` обрабатывает только `FAILED` и `NOT_DURABLE`, все
остальные значения ведут в `session_saved_commit` (`tty_session.c:648-
665`). План вводит `CHANGED`/`REFUSED`/причины (`TtyFileRefuseReason`),
но не фиксирует, что все не-OK/NOT_DURABLE исходы обязаны возвращать
`TTY_SAVE_FAILED`/`NEED_ELEVATE` до `session_saved_commit`. Нужно явно
перечислить обработку `CHANGED` (сообщение/предложение Save Over или
повтор Ctrl+S), `OWNER/GROUP/ACL/XATTR/MODE` → elevated при OK
preflight, `HARDLINK/SPECIAL/SECURITY/UNREADABLE/CHANGED` → отказ без
sudo, и проверить bool-обёртку `tty_file_write_atomic` у
`tty_print.c:421` и записей конфигов (`tty_session.c:985` и др.), где
новая причина сейчас станет просто `false`/общим errno.

**P2-4. R3: активная панель получит двойной remap каретки.**
`mb_replace_spans` уже вручную делает selection clear, wrap-пересчёт,
`brd_view_apply_edit_point`, `brd_edit_set_caret` и
`brd_edit_finish_caret` (`tty_prompt.c:710-718`). Если
`tty_app_note_replaced` дополнительно применит тот же `BrdEditNote` к
активной панели через `brd_edit_apply_foreign`
(`tty_app.c:45-54`, `brd_edit_core.c:2027-2038`), каретка/anchor
сдвинутся дважды. Нужно выбрать один путь: либо `apply_foreign` на
активную панель до/вместо ручного remap (с явным порядком selection
clear), либо сохранить ручной remap и отдельно обновить wrap/anchor/
скобки публичными API. Также зафиксировать, что `ei` (`series`/
`block_runs`) валиден только синхронно (`brd_doc_series.c:388-392`,
`brd_doc_block.c`), и что `is_block` требует relayout после
`apply_foreign`.

**P2-5. R4: точки проверки self-exe, CMake-регистрация RPATH-теста и
fs-policy allowlist.**
Существующий тест `PreflightTracksSymlinkToTrustedFile`
(`tests/test_tty_elevate.c:527-551`) вызывает `tty_file_elev_preflight`
(проверка цели), а не `tty_elevate_preflight`; проверка доверия бинаря
должна остаться в верхнем слое (`tty_elevate.c`), иначе тест на
`/etc/hosts` начнёт зависеть от пути тестового бинаря. В
`real_preflight` (`tty_elevate.c:626-629`) результат `tty_file_self_exe`
сейчас не сохраняется, в `real_run` вызов отдельный (`:820-827`) —
нужно, чтобы оба пути использовали одну trusted-проверку до fork/sudo и
новый `TtyElevPre`-код с сообщением в `tty_elevate_pre_message`
(`:49-79`). Новый `tty_file_self_exe_trusted` (или изменённая семантика
`tty_file_self_exe`) должен быть добавлен в `tty_wrappers` и
`wrap_tty_file_self_exe...` в `check_fs_policy_tty.cmake:71-90,131-132`.
Новый `tests/check_tty_rpath.cmake` нужно зарегистрировать в `CMakeLists`
внутри `if (NOT WIN32)` с `$<TARGET_FILE:bred4_tty>` (цель называется
`bred4_tty`, OUTPUT_NAME `br4`, `:415-423`) и явно задать поиск
`readelf`/`otool`; иначе тест либо не попадёт в ctest, либо будет
искать не тот бинарь.

**P2-6. R5: строгий metadata-контракт не покрывает все вызовы и
требует нового файла в CMake.**
Снимок/сравнение метаданных затрагивает каждый вызов
`tty_file_write_atomic_ex`/`tty_file_write_atomic`: документы, печать
(`tty_print.c:421`), MRU/settings/paths/find (`tty_session.c:985,1022,
1123,1686,1719`). Нужно решить, что делать с отказом метаданных для
внутренних файлов состояния (сообщение `state: ...` уже есть, но
hardlink/special/xattr на конфиге теперь может навсегда сломать
сохранение настроек) и для print-to-file (отдельный текст причины).
Если вводится `tty_file_meta.{c,h}`, его нужно добавить в явный
`BRED4_TTY_SOURCES` (`CMakeLists.txt:359-381`), а его вызовы — в
fs-policy/тесты. В снимке явно зафиксировать: проверку имени
`security.capability/ima/evm` до чтения значения, порядок
owner/group/mode/ACL/xattr и повторный снимок именно разрешённой цели
симлинка (а не исходного `path`), а для Linux ACL — разбор
`system.posix_acl_access` без libacl и fail-closed при ошибке чтения;
macOS-ветку ACL отметить как непроверенную в отчёте/логе.

**P2-7. R6: cap/OOM и финализация paste требуют швов и явного списка
точек вызова.**
`TTY_PASTE_CAP` — локальный макрос `tty_keys.c:1149`; тесты
`PasteCapRollsBackWhole`/`PasteOomRollsBackWhole` не смогут проверить
256 MiB/OOM без debug-шва (уменьшаемый cap и/или инъекция отказа
malloc), а под ASan аллокация 256 MiB нежелательна. Нужно описать
`paste_dropped`: при превышении/OOM освободить буфер, продолжать
поглощать до `201~`/аборта, не вставлять ничего, сбросить
`paste_on/paste_len/paste_buf`, и отдельно обработать поздний маркер.
Финализацию перед `tty_recovery_flush` нужно привязать к конкретным
точкам (`tty_app.c:586,593,644`, `app_abort_flush`:566-573,
suspend через `tty_app_suspend`:367-377), но **не** к периодическому
flush в `tty_recovery_tick` (`tty_recovery.c:777`) — иначе частичная
вставка попадёт в recovery и затем вставится ещё раз при `201~`.
Также указать, что `tty_app_suspend` сейчас сам обнуляет paste-буфер,
поэтому финализация должна идти строго до него.

**P2-8. R7: публикация Cut/Copy должна вызываться вне `env_clip_set`, а
`cut_lost` — на всех путях выхода.**
Сейчас `clip_publish` вызывается внутри `env_clip_set` (`tty_app.c:82-
89`), то есть до возврата `brd_edit_cut` и удаления; при переносе в
отдельную стадию нужно указать точку вызова в `TTY_ACT_COPY`/
`TTY_ACT_CUT` (`tty_keys.c:389-402`). `brd_edit_cut` не возвращает
скопированные байты (`brd_edit_clip.c:81-104`) — публикация и статус
должны брать снимок из внутреннего store после успешного
`clip_set` (или из нового результата), а при пустом выделении
`brd_edit_cut` возвращает false без store — определить, показывать ли
статус/ставить ли флаг. Флаг `cut_lost` надо ставить при internal-only
Cut и сбрасывать в `tty_app_install` (`tty_app.c:188-246`), а
подтверждение выхода добавить во все интерактивные пути:
`TTY_ACT_QUIT` (`tty_keys.c:412-419`) и двойной Esc
(`tty_keys.c:1128-1134`); для EOF/сигналов подтверждения нет —
зафиксировать явно. Для tmux/helper-статусов нужен расширенный контракт
`tty_clip_exec.h` (сейчас только две bool-функции,
`tty_clip_exec.c:330-350`), которого нет в списке обновляемых
заголовков плана.

**P2-9. R7: существующие тесты, которые сломаются от новых правил, не
перечислены.**
`PasteFallsBackToExecOnSilence` (`tests/test_tty_app.c:2284-2288`)
сейчас ожидает, что поздний OSC 52 после fallback **пишется в store**;
`PastePendingDroppedAfterPromptCloses` (`:10097-10099`) — что ответ
после закрытия prompt пишется в store; новые правила D04 это
запрещают. `TtyClip.DecodeShapes` (`tests/test_tty_clip.c:88-90`)
ожидает `true` для `?`-ответа; `LargeCopySkipsOsc52`
(`tests/test_tty_app.c:10044-10076`) ожидает `"too large"` при
`osc52_max=4` и падении helper — по новой модели это
`HELPER_FAILED`, а не `TOO_LARGE` (payload 10 Б < 16 МиБ). Эти четыре
теста нужно явно внести в R7/R8 как обновляемые, иначе первый же
`ctest -L tty` упадёт.

**P2-10. R8: envp не пропускает tmux-переменные, а кандидаты mac не
покрывают Apple Silicon.**
Whitelist R8 (`HOME/DISPLAY/WAYLAND_DISPLAY/XAUTHORITY/XDG_RUNTIME_DIR/
TMPDIR/LANG/LC_*/CUPS_SERVER`) не содержит `TMUX`, `TMUX_TMPDIR` и
`TMUX_PANE`. `tmux load-buffer` без `TMUX` пойдёт на default-сокет и
при `tmux -L/-S`/нестандартном сервере либо откажет, либо попадёт не в
тот сервер; это ломает обязательный сценарий `$TMUX` из R7. Для macOS
список кандидатов не содержит `/opt/homebrew/bin/tmux` (Apple Silicon),
а `/bin` на merged-usr — симлинк: нужно явно задать, следуются ли
симлинки каталогов/файлов кандидатов и что происходит с `/bin/...`.
Для print-хелперов нужно так же проверить, что `lp`/`lpstat` ищутся в
тех же каталогах и что минимальный envp им достаточен.

**P2-11. R8: фиксированный PATH ломает существующие тестовые швы
helper'ов.**
`TtyClipProbe.ProbeHangingToolsIsBounded` (`tests/test_tty_clip.c:233-
259`) создаёт поддельные `pbpaste`/`xclip`/`xsel` в temp-каталоге и
подменяет `PATH`; после отказа от PATH-поиска тест перестанет
исполнять поддельные скрипты (станет вакуумным или упадёт при наличии
реального helper). `test_print_tty.c:671` и `tests/test_tty_app.c:7894`
проверяют `argv[0]` == `"lp"`/`"lpstat"`; если резолвер будет
подставлять абсолютный путь до `tty_print_exec_set_backend`, тесты
сломаются. Нужно определить, где именно резолвится путь (лучше внутри
production `spawn`/`run_fork`, после вызова fake-backend), добавить
шов подмены кандидатов/абсолютного пути для тестов и шов для
`ExecReadCapped` (сейчас `run_read_until` получает только argv и
форкает реальный helper; тест не может подать поток >16 МиБ, а
`check_test_hermetic` запрещает `execv`/`system` в тестах).

**P3-1. R1: длина сообщения и важность.**
`BrdTtyApp.msg` — 160 байт (`tty_app.h:235`); склейка
`NOT_DURABLE` + unrepr/escape/odd-tail легко обрежет предупреждение.
Нужно либо сокращать/приоритизировать текст в
`tty_session_save_warning_text`, либо увеличить буфер, либо показывать
часть предупреждения отдельным notice. План говорит
`tty_app_notice_err`, но политика статус-бейджа относит
предупреждения/лимиты к нейтральным (`memo/facts-common.md:354`);
выбрать важность и закрепить тестом. В `tty_session.h` для объявления
helper'а потребуется подключить `core/brd_save.h`; при неудаче
`brd_doc_serialize` stats должен быть инициализирован
(`unrepr_row0=-1`), даже если запись не состоялась.

**P3-2. R2/R5: недоговорённые ветки overwrite и симлинков.**
В `TTY_CONFIRM_OVERWRITE` ветка `NOT_DURABLE` не описана (сейчас
попадает в общий `else` и сбрасывает resume, `tty_keys.c:641-660`);
нужно явно сказать, что после NOT_DURABLE resume сбрасывается и
документ остаётся dirty. Esc/`n` в dirty-confirm контексте должны
очищать `save_resume_goal`; для обычного Ctrl+S `n=Reload` сохраняется.
При строгом metadata-снимке уточнить повторную проверку симлинк-цепи:
сравнивать identity разрешённой цели, а не `stat(path)`, иначе подмена
симлинка между проверками не ловится.

**P3-3. R7: побайтовые формулировки и `osc52_max`.**
В плане сказано «8-байтные `ESC]52;c;BEL` и `ESC]52;c;?BEL`»; второй
вариант — 9 байт (`?` + BEL). Правило «терминатор проверяется до
минимальной длины» верное, но тест должен фиксировать обе длины и оба
терминатора. Также развести `tty_clip_debug_set_osc52_max` (тестовый
порог OSC 52) и `TTY_CLIP_MAX_BYTES` (общий лимит 16 МиБ): иначе при
`osc52_max=4` и падении helper причина отказа будет `HELPER_FAILED`
(10 Б < 16 МиБ), а не `TOO_LARGE`; успешный Copy только через OSC 52
(unconfirmed) по решению «Copy молчит» считается успехом — это надо
закрепить тестом.

**P3-4. R9: reset в enter/leave и точные ожидания.**
Кроме `2J`, нужно обновить `BootstrapSequence`
(`tests/test_tty_app.c:364`: точная строка
`\x1b[?1049h\x1b[H\x1b[2J`) и решить, добавлять ли `\x1b[0m` перед
`?1049l` в `leave_screen` (план пишет «по проверке» — это не
contract). Все точные snapshot-строки `test_tty_paint.c` содержат
`\x1b[2J` в начале (`:55,297,354,401,442,484,524,561`); их тоже нужно
перечислить.

**P3-5. R10: вырожденные `rows=1/2` и `vp.rows==0`.**
`caret_screen` при `vp.rows==0` клампит `sr` в `-1`
(`tty_render.c:450-452`), `render_paint` затем пишет CUP по
отрицательной координате; `mouse_row_line`/`tty_mouse_hit`
(`tty_keys.c:799-861`) и `pane_at_row` рассчитаны на `rows>=1`.
`render_status` при `rows==1` не рисуется (`tty_render.c:960-965`), а
menubar занимает ту же строку — нужно явно задать приоритет/поведение
для `rows=1,2` и ширины `cols<gutter`, а также убрать/пересмотреть
`cols<4` clamp в `tty_app_on_resize` (`tty_app.c:313-318`), если тест
проверяет узкие ширины.

**P3-6. R6: подсказка stalled не должна жить в `a->msg`.**
`tty_keys_event` очищает `a->msg` на любом событии (`tty_keys.c:1198-
1199`), включая `EV_PASTE`; если хранить подсказку в `a->msg`, она
пропадёт от первого же байта вставки. Нужно завести отдельный флаг
состояния (например, `paste_stalled`) и рисовать подсказку в
`render_status`/`status_details` с явным приоритетом относительно
notice об откате cap/OOM и ошибок, плюс обрезка по `cols`.

**P3-7. R11/R13: точки объявления и документация.**
Для D17 объявить общий `tty_ev_text_cp/byte` в заголовке, доступном
`tty_settings.c`/`tty_prompt.c`/`tty_recovery.c`; для D18 тест с
`chdir` должен восстанавливать cwd (герметичность/параллельные кейсы);
для D19 включить в `live_sig` `find_range.active` и версию range, а не
только `find_range_ver`; для R12 обновить не только
`memo/facts-common.md:360`, но и `docs/keys.md` (статусы Cut/Copy,
paste-stalled/abort, `sudoedit`/root-owned install), при необходимости
`docs/REQUIREMENTS.md`, и зафиксировать непроверенную macOS ACL-ветку.
В `check_fs_policy_tty.cmake` помнить, что regex ловит `stat(`/`open(`/
`access (` даже в комментариях `.c` вне `tty_file_io.c` — новые
комментарии в `tty_elevate.c`/`tty_keys.c` могут неожиданно уронить
политику.

**P3-8. R4/R5: policy selftest и новые файлы.**
Если добавляются `tests/check_tty_rpath.cmake` и новые wrapper'ы
`tty_file_*`, стоит добавить соответствующие положительные/отрицательные
кейсы в `tests/check_policy_selftest.cmake` (там уже есть
`fs_tty_wrapper_*`, `:449-474`), иначе регресс политики не поймать.
Также проверить, что `tests/check_test_hermetic.cmake` не ловит
`execv` в строках новых тестов/заголовков (forbidden `execv` матчит и
`execve`, `:48-52`).

## Тесты

К перечисленным в плане добавить/уточнить:

- обновить существующие: `PasteFallsBackToExecOnSilence`,
  `PastePendingDroppedAfterPromptCloses`, `LargeCopySkipsOsc52`
  (`test_tty_app.c`), `TtyClip.DecodeShapes` (`test_tty_clip.c`),
  `BootstrapSequence` и все точные paint-снимки (`test_tty_paint.c`),
  `TtyClipProbe.ProbeHangingToolsIsBounded` (`test_tty_clip.c:233`),
  `test_print_tty.c:671`/`test_tty_app.c:7894` (`argv[0]` lp/lpstat);
- новые швы: уменьшаемый paste cap/OOM для R6b, подмена резолвера
  helper'ов/абсолютного пути и потока для `ExecReadCapped` в R8,
  инъекция метаданных для R4/R5, fake backend с tool_name/reason для
  R7 (расширить `tty_clip_exec.h` или ввести отдельный publisher-seam);
- R6: split-invariance с паузой 3 с на каждом байтовом смещении (как в
  внешнем ревью), partial closer/UTF-8/CRLF через 2 с stalled, Esc в
  одном чанке с другими байтами, `ESC]` в конце read, raw `0x9C`
  overflow, отсутствие emit payload при таймауте;
- R1: комбинации stats + NOT_DURABLE, UNVERIFIED/NO_STAT, пустые stats,
  переполнение буфера; R5: все новые причины, read-back mismatch,
  original changed before rename, symlink target, config/print callers.

## Риски

- **Стриктные метаданные (R5):** пустой ignore-list и сравнение всех
  xattr/ACL делают сохранение чувствительным к default-ACL каталогов,
  LSM/SELinux/`trusted.*` и файловым системам без xattr; это принятое
  решение, но нужны понятные причины отказа и проверка, что внутренние
  `settings.ini/mru.ini/...` не перестают обновляться на типовых
  системах.
- **R4:** root-owned цепочка бинаря откажет почти всем сборкам из
  `$HOME`/build-дерева; live WSL-проверка требует отдельной установки
  в root-owned путь, а `test_tty_elevate` должен оставаться на injected
  metadata/тестовом backend.
- **R6:** произвольное сохранение до 256 MiB в буфере paste и
  таймаутные сбросы требуют виртуальных часов и швов; без них тесты
  либо медленные/недетерминированные, либо не покрывают OOM/cap.
- **macOS:** ACL-ветка R5, `otool` RPATH-тест и отсутствие tmux
  `/opt/homebrew/bin` остаются непроверенными на Linux-машине; отметка
  в отчёте/логе обязательна.
