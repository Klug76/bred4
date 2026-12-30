# План фиксов по раунду 2 слепой приёмки `tty-audit` — ред. 2 (2026-12-30)

Источник находок — `docs/notes/audit_tty_skill_acceptance_2026-12-29/round2/report.md`
(21 уникальный подтверждённый класс: 1 P1, 7 P2 + 1 E3-кандидат, 12 P3).
Внешнее ревью — `docs/notes/audit/audit30.12.26/br4-design-review.md`.
Ред. 2 учитывает внешнее ревью и грилинг 30.12: все открытые решения закрыты
(см. «Решения грилинга»); исходный план ред. 1 заменён. Код не менялся.

## Статус (30.12.26)

R1–R11 реализованы и закоммичены (R1 save stats/elevated warning; R2
dirty-confirm save conflict; R3 Replace recovery/sibling; R4 root-owned
self-exe chain + ACL + RPATH ctest; R5 strict metadata atomic save +
elevation routing; R6 paste-stalled/parser deadlines/escape gesture/cap;
R7 clipboard publication/tmux/OSC 52 statuses/quit warning/overwrite notice;
R8 absolute helper resolver/minimal envp/16 MiB cap/print NOT_DURABLE;
R9 SGR reset on full repaint/enter/leave; R10 tiny geometry/hit-testing;
R11 wheel/focus/modal inline text/completion/live-find). R12: Windows
`gate.bat` Debug 86/86 + perf 6/6, WSL Debug `ctest -LE perf` 70/70, WSL
ASan `ctest -L tty` 13/13, live WSL tmux smoke (Cut → tmux buffer, stalled
paste + isolated Esc abort + late marker, tiny heights 1..4), docs/memo
updated. R13 (skill `tty-audit` и слепая приёмка раунда 3) — отдельным
шагом после паузы/решения.

## Дефекты и идентификаторы

| ID | Приоритет | Класс | Ред. 1 | Срез |
|---|---|---|---|---|
| D01 | P1 | TTY-save выбрасывает `BrdSaveStats` (`?`-замена / UTF-16 odd-tail без предупреждения, clean + recovery drop, включая elevated) | A TTY-1 / B F01 | R1 |
| D02 | P2 | Cut удаляет выделение без проверенной внешней публикации | A TTY-2 / B F02 | R7 |
| D03 | P2 | Незакрытые OSC и DCS/APC/PM/SOS, overflow по raw `0x9C` глушат ввод | A TTY-3 / B F04 / C S-01 | R6 |
| D04 | P2 | Непрошеный/поздний OSC 52 ответ пишется в store и сбрасывает `paste_pending`/`osc52_blocked` | A TTY-4 / B F05 | R7 |
| D05 | P3 | Clipboard/print helper'ы ищутся через унаследованный `PATH` (`execvp`) | A TTY-5 / B F07 | R8 |
| D06 | P3 | Крошечная геометрия: `vp.cells` floor 4 / `rows=1` дают CUP за экраном; status перекрывает pane и кликается | A TTY-6 / B F09 / C F-09 | R10 |
| D07 | P3 | Atomic save: ошибки `fchown`/xattr игнорируются молча | A TTY-7 | R5 |
| D08 | P2 | 2-с paste-expiry разбирает хвост вставки как клавиши/команды | B F03 | R6 |
| D09 | P3 | `?`-отказ OSC 52 хранится как пустой clipboard и отключает exec-фолбэк | B F06 | R7 |
| D10 | P3 | Exec-путь clipboard без лимита payload и с неограниченным ростом read-буфера | B F08 / C S-02 | R7/R8 |
| D11 | P3 | Колесо над menubar/статусом/разделителем скроллит активную панель | B F10 | R11 |
| D12 | P2 | Elevated save запускает путь `/proc/self/exe` через sudo без проверки владельца цепочки | B F11 / C F-04 | R4 |
| D13 | P2 | Dirty-confirm save (`y`) обходит проверку конфликта с диском | C F-01 | R2 |
| D14 | P2 | Replace/Replace All обходит `env_on_doc_note`: `rec_dirty` и соседняя панель не обновляются | C F-02 | R3 |
| D15 | P2/E3 | Полный repaint шлёт `2J` под оставшимся SGR reverse без `0m` | C F-03 | R9 |
| D16 | P3 | Клавишный переключатель панели `pane ^= 1` обходит `tty_app_focus_pane` | C F-05 | R11 |
| D17 | P3 | Модальные оверлеи игнорируют CSI-u/modifyOtherKeys inline TEXT | C F-06 | R11 |
| D18 | P3 | Completion не листит текущий каталог для голого имени/`~` | C F-07 | R11 |
| D19 | P3 | Live-find cache не видит смену `find_range`; `live_clear` без repaint при ошибке unescape | C F-08 | R11 |
| D20 | P3 | Print-to-file на `NOT_DURABLE` рапортует «cannot write the file» | C F-10 | R8 |
| D21 | P3 | Пустой OSC 52 ответ с BEL (8 байт) отвергается `len < 9` | C F-11 | R7 |

## Решения грилинга 30.12.26 (все закрыты)

**Вставка.** Состояния `NORMAL`/`PASTE`/`PASTE_STALLED`: после 2 с тишины
`PASTE` → `PASTE_STALLED`; байты в обоих paste-состояниях — литеральный текст;
`ESC[201~` возвращает в `NORMAL` из любого; незавершённый closer, partial
UTF-8 и CRLF-состояние переживают паузу. Выход из `PASTE_STALLED` — только
одиночный Esc в отдельном read при ≥1 с тишины до него и 500 мс тишины после
него; Esc в чанке с другими байтами не считается. Аборт вставляет накопленный
буфер одной paste-транзакцией (одна undo-группа), возвращает обычный ввод;
запоздавший `201~` после аборта не вставляется, а даёт предупреждение.
Cap 256 MiB/OOM: ввод дочитывается/поглощается до маркера или аборта, буфер
откатывается целиком, ничего не вставляется, показывается notice; частичных
обрезанных вставок нет. В `PASTE_STALLED` статусная строка постоянно
показывает подсказку; в обычном `PASTE` — нет. При SIGHUP/SIGTERM/EOF/выходе
накопленный буфер финализируется в документ одной paste-операцией до
recovery-снимка (в PROMPT — в поле промпта; где paste запрещён — отбрасывается).

**Parser.** Незакрытые OSC/DCS/APC/PM/SOS и `osc_skip` после overflow
сбрасываются через 300 мс суммарно от входа в состояние (входящие байты таймер
не продлевают), payload не эмитится. `ESC ]` считается OSC только если
следующий байт — цифра или `?`, иначе это Alt+`]`; для DCS/APC/PM/SOS эвристики
нет, только таймаут. Raw `0x9C` в overflow-ветке корректно завершает skip.

**Clipboard/Cut.** Cut всегда успешен внутренне (internal store), публикация
наружу — отдельная best-effort стадия с честным статусом; helper не обязан
завершаться успешно для удаления. Внутри tmux (`$TMUX`): первый издатель —
`tmux load-buffer -w -` по доверенному абсолютному пути; exit 0 → статус
«Stored in tmux buffer», OSC 52/helper не дублируются; отказ/нет tmux →
fallback на OSC 52/helper; tmux < 3.2 — повтор `load-buffer -` с оговоркой,
что внешний clipboard не обновлён. Вне tmux отправляются оба пути (OSC 52 при
payload ≤ 256 КиБ и найденный helper); статус — по лучшему подтверждению:
helper exit 0 > OSC 52 written (unconfirmed) > internal only; у known failure
указывается причина. Cut показывает статус всегда; Copy — только при known
failure/слишком большом payload. Флаг последнего Cut: known failure → при
попытке выйти даже для чистого/сохранённого документа подтверждение
`Last cut was not published to the system clipboard; quit anyway?`; OSC 52
unconfirmed и успешные helper/tmux выход не задерживают; флаг заменяется
следующим Cut или заменой документа, Copy его не меняет. При перезаписи
internal clipboard поверх known-failure Cut новым Copy/Cut — неблокирующий
notice, что предыдущий cut остаётся только в undo. `TTY_CLIP_MAX_BYTES` =
16 МиБ для общего safety-лимита (OSC 52 порог остаётся 256 КиБ); при
превышении — отказ без частичной отправки/вставки.

**Метаданные atomic save.** Сравнение end-state temp с оригиналом: uid, gid,
mode, POSIX/macOS ACL, xattr (имена и значения); read-back с temp; повторная
проверка оригинала перед `rename`; fail closed при ошибке чтения; temp
удаляется, оригинал и буфер не тронуты. Ignore-list на старте пустой; любые
видимые расхождения/ошибки — отказ; `trusted.*` (невидимые unprivileged)
документируются как известный предел; исключения — только точечно с тестом.
Linux ACL — из `system.posix_acl_access` xattr без libacl; macOS ACL — через
нативную ACL-API (не xattr). Отказ без попытки записи для `st_nlink > 1`,
special bits `07000`, `security.capability`/`security.ima`/`security.evm` (не
копировать и не снимать привилегии). Owner/group/ACL/xattr mismatch на Linux
маршрутизируется в существующий elevated-save prompt (если preflight OK);
hardlink/special/security-атрибуты — сразу отказ с причиной без sudo; Save As
в новый путь доступен; на macOS показывается причина метаданных и совет Save
As, без «elevated not supported».

**Elevated save.** Self-hash/digest не используется; wire-протокол не меняется.
Только Linux; macOS остаётся заглушкой (`NOT_ELIGIBLE`/`ENOSYS`), без
`_NSGetExecutablePath` и `/proc/self/exe`; в документации — `sudoedit`.
Перед sudo: canonical `realpath` (не `(deleted)`), обычный исполняемый файл
uid 0 без group/other-write, каждый предок — настоящий каталог uid 0 без
group/other-write, отсутствие ACL-записи на запись любому не-root; fail closed
при нечитаемом ACL; симлинк допустим, если каноническая цепочка проходит;
при отказе sudo не запускается и показывается причина. Linux ACL проверяется
через `system.posix_acl_access` xattr без libacl. RPATH/RUNPATH закрывается
build/test-инвариантом (`SKIP_BUILD_RPATH`/`SKIP_INSTALL_RPATH` для `br4` +
ctest-проверка отсутствия RPATH/RUNPATH записей); runtime-парсер не добавляем.

**Печать.** Print-to-file при `NOT_DURABLE` (rename прошёл, fsync каталога
упал): печать успешна с предупреждением `Print: saved <path> (durability
unknown)`, CLI exit 0; ошибка — только если файл не записан.

**Порядок.** R1 (P1 save stats) → R2/R3 → R4 (elevated chain) → R5 (metadata) →
R6 (paste/parser) → R7/R8 (clipboard/tmux/helpers) → R9/R10/R11 (P3) → R12
(гейты/документы) → R13 (skill после фиксов, отдельным этапом).

## Принципы

- P1 — первым отдельным коммитом; P2 — следующими; P3 — тематическими
  срезами. Каждый срез заканчивается regression-тестом и прогоном tty-набора
  (WSL Debug), ASan — в конце блока P1/P2 и в конце прохода.
- `src/core/**` не меняется без необходимости; если срез трогает публичный
  core-заголовок — обязательны Windows `gate.bat` (Debug) и
  `test.bat full Asan`. План рассчитан на правки только `src/platform/tty/**`
  (и тестов/CMake-политик).
- `fs_policy_tty`: любые FS-вызовы (stat/access/open/readlink/xattr/ACL) —
  только в `tty_file_io.c`; новые обёртки и call sites добавляются в
  `tests/check_fs_policy_tty.cmake`. Тесты герметичны: без реального tty,
  фокуса, `Sleep`, реальных часов; новые швы — санкционированный способ.
- Контракты в заголовках обновляются честно (`tty_clip.h`, `tty_session.h`,
  `tty_file_io.h`, `tty_decode.h`, `tty_elevate.c`, `tty_app.h`). Комментарии в
  коде — только английский и только там, где код не говорит сам.
- Окружение: WSL Ubuntu 24.04 (gcc 13.3, cmake 3.28), сборка вне дерева;
  после правок на `/mnt/e` — `--clean-first`/пересборка затронутых таргетов.

## Карта находок → срезы

| Срез | ID | Итог |
|---|---|---|
| R1 | D01 | TTY-save показывает `BrdSaveStats` (обычный и elevated) |
| R2 | D13 | Save из dirty-confirm проходит disk-конфликт и возобновляет goal |
| R3 | D14 | Replace/Replace All уведомляет recovery и соседнюю панель |
| R4 | D12 | Elevated save: root-owned цепочка бинаря + RPATH build/test-инвариант |
| R5 | D07 | Atomic save: строгое end-state сравнение метаданных; отказ/elevation |
| R6 | D03, D08 | Parser resync и paste-stalled/аборт/cap/сигналы |
| R7 | D02, D04, D09, D21 | Честная публикация Cut/tmux и OSC 52-ответы |
| R8 | D05, D10, D20 | Helper'ы без PATH, лимиты, print NOT_DURABLE |
| R9 | D15 | Полный repaint сбрасывает SGR до `2J` (E3 live-проверка) |
| R10 | D06 | Крошечная геометрия: layout/CUP/status hit-testing |
| R11 | D11, D16, D17, D18, D19 | UI/локальные состояния |
| R12 | — | Итоговые гейты, live-проверки, документы, память |
| R13 | — | После фиксов: доработка skill и раунд 3 (отдельно) |

---

## R1 — TTY-save показывает `BrdSaveStats` (D01, P1)

1. `session_serialize_write` (`tty_session.c`) получает `BrdSaveStats *out_stats`;
   инициализирует `unrepr_row0 = -1`, передаёт в `brd_doc_serialize`, возвращает
   stats на успехе (обычный `tty_session_save` и elevated-путь
   `tty_session_elevate_answer`).
2. Чистый помощник `tty_session_save_warning_text(const BrdSaveStats *,
   BrdEncoding, char *out, size_t cap)` (объявление в `tty_session.h`): одно
   сообщение по смыслу Win/mac: `unrepr_count` → `N character(s) do not exist
   in <enc> and were saved as '?'.`; `escape_count` → `M undecodable byte(s)
   ... saved as '?'.`; `odd_tail_shifted` → `The saved file has an undecodable
   byte inside a UTF-16 unit; text after it will change when reopened.`; пустые
   stats → пустая строка; переполнение буфера обрезает безопасно.
3. `session_handle_write` получает stats; после успешной записи (OK/NOT_DURABLE)
   выставляет предупреждение через `tty_app_notice_err` (одно сообщение,
   комбинируя с NOT_DURABLE), не перетирая его успешным сообщением; при
   NOT_DURABLE существующий текст сохраняется. `session_saved_commit` по-прежнему
   clean + recovery drop (паритет Win/mac).
4. Elevated-путь: после `committed`/`session_saved_commit` показывать warning
   stats; при NOT_DURABLE комбинировать с его сообщением; при отказе/отмене —
   не показывать.
5. Тесты: `SaveWarnsOnUnrepresentableCharacters`, `SaveWarnsOnEscapeReplacement`,
   `SaveWarnsOnOddUtf16Tail`, `ElevateSaveWarnsOnStats` (fake backend),
   unit-тест `tty_session_save_warning_text` (комбинации/пусто/переполнение);
   обновить/добавить ожидания clean-состояния и recovery-drop.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`; в конце блока P1 Debug+ASan tty.

---

## R2 — Save из dirty-confirm проходит disk-конфликт (D13, P2)

1. В `BrdTtyApp` — явный goal возобновления (`TtyConfirmGoal save_resume_goal`
   + флаг) вместо голого `save_resume`; исходный goal сохраняется перед
   `TTY_CONFIRM_OVERWRITE`/`TTY_CONFIRM_ELEVATE` и восстанавливается перед
   `tty_keys_confirm_resume` после OK.
2. Dirty-confirm `y`: без пути → Save As с тем же goal; с путём и
   `tty_session_disk_changed(a)` → `TTY_CONFIRM_OVERWRITE` с сохранённым goal
   и resume; иначе обычный save.
3. `TTY_CONFIRM_OVERWRITE`: `y` → save; OK → restore goal + resume; NEED_ELEVATE
   → restore goal + `tty_session_elevate_enter(a, true, false)`; FAILED → сброс
   resume. `n`/Esc в контексте dirty-confirm — отмена без Reload и без выхода
   (документ остаётся dirty); для обычного Ctrl+S `n=Reload` сохраняется.
   Текст confirm-строки для dirty-confirm-контекста: `File changed on disk:
   y=Save Over, Esc=Cancel`.
4. Save As same path/target conflict + dirty-confirm использует тот же
   `save_resume_goal`; после OK возобновляется QUIT/OPEN/OPEN_RECENT/
   RECOVERY_OPEN с сохранённым pending путём.
5. Тесты: `DirtyConfirmQuitHonorsDiskConflict`,
   `DirtyConfirmOpenHonorsDiskConflict`, `DirtyConfirmConflictCancelKeepsDirty`,
   `CtrlSSaveConflictReloadStillWorks`, `DirtyConflictElevateResumesGoal`.
Гейт: WSL Debug `ctest -L tty`.

---

## R3 — Replace/Replace All уведомляет recovery и sibling (D14, P2)

1. `mb_replace_spans` (`tty_prompt.c`) после `brd_doc_replace_matches/_block`
   получает `BrdEditInfo ei`; вызывает новый helper
   `tty_app_note_replaced(a, pane_idx, &ei)` (`tty_app.c/.h`):
   - `tty_recovery_note_edit(a)` ставит `rec_dirty`/due;
   - `a->mark_latch = false`;
   - `BrdEditNote note = { &ei, &ei }`; соседняя панель получает
     `brd_edit_apply_foreign` с её `vp_reveal`;
   - активная панель получает согласованный wrap/anchor/скобки (тот же note
     до/вокруг remap каретки; selection clear и позиция каретки сохраняются);
     `needs_paint`, при `is_block` — relayout.
2. Тесты: `ReplaceAllMarksRecoveryDirty` (clean → Replace All → `rec_dirty`,
   следующий тик пишет восстановимый контейнер), `ReplaceAllUpdatesSiblingPane`
   (split, изменение длин/числа строк, carry/wrap/selection), регресс undo/redo.
Гейт: WSL Debug `ctest -L tty`.

---

## R4 — Elevated save: root-owned цепочка и RPATH-инвариант (D12, P2)

1. **Проверка пути бинаря** (`tty_file_io.c`, Linux):
   - `tty_file_self_exe` получает путь `readlink("/proc/self/exe")`, отвергает
     ошибки/`" (deleted)"`, резолвит `realpath` (fail closed);
   - новый `tty_file_self_exe_trusted(char *out, size_t cap, uint32_t *out_err)`
     (или проверка внутри `tty_file_self_exe`) валидирует **каноническую**
     цепочку: файл — обычный исполняемый (`S_ISREG`, есть `S_IXUSR`), uid 0,
     без group/other-write; каждый предок — настоящий каталог (`S_ISDIR`,
     без symlink-компонентов в канонической цепочке), uid 0, без
     group/other-write; для файла и каталогов нет ACL-записи, дающей запись
     любому не-root principal (Linux — разбор `system.posix_acl_access` xattr,
     ENODATA = нет ACL; ошибка чтения → fail closed). Симлинк исходного пути
     допустим, если каноническая цепочка проходит.
   - Чистая проверка вынесена в тестируемую функцию над инjected metadata
     (путь/uid/mode/ACL-признак), FS-сбор — через `tty_file_io`; новые
     FS-обёртки добавить в `tests/check_fs_policy_tty.cmake`.
2. `tty_elevate.c` preflight и `real_run` используют trusted-путь; при отказе —
   новый preflight-код/сообщение (`elevated save requires the br4 executable
   and all parent directories to be root-owned and not writable by others`),
   sudo не запускается. Wire-протокол не меняется (digest не добавляется).
3. **RPATH/RUNPATH**: CMake для `bred4_tty` — `SKIP_BUILD_RPATH TRUE`,
   `SKIP_INSTALL_RPATH TRUE`; новый policy-test `tests/check_tty_rpath.cmake`
   проверяет динамические RPATH/RUNPATH-записи собранного `br4`
   (`readelf -d` на Linux / `otool -l` на macOS; при отсутствии инструмента —
   ошибка, не тихий skip). Runtime-парсер не добавляем.
4. macOS: `tty_elevate.c` за non-`__linux__` остаётся заглушкой
   `NOT_ELIGIBLE`/`ENOSYS`; `_NSGetExecutablePath` не вводится; в документации
   (README/help/ARCHITECTURE) — `SUDO_EDITOR=br4 sudoedit <file>` как путь для
   root-owned файлов.
5. Тесты (`test_tty_elevate`/`test_tty_file_io`): trust-predicate на
   инjected metadata (user-owned exe, user-owned ancestor, group-writable
   ancestor, ACL write entry, deleted, stat fail, symlink-resolved pass);
   `preflight` отвергает untrusted путь без sudo; RPATH-тест.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`; live WSL: elevated save
проходит с установленным root-owned бинарём и отказывает при user-owned
пути (без запуска sudo).

---

## R5 — Atomic save: строгие метаданные (D07, P3 → safety)

1. **Снимок метаданных** (POSIX-часть в `tty_file_io.c`, чистое сравнение в
   `tty_file_meta.{c,h}` или эквивалент): uid, gid, mode (07777), POSIX ACL
   (Linux: `system.posix_acl_access` xattr байтами; macOS: native `acl_get_file`
   → каноническое представление), список xattr `{name,value}`. Игнорируемый
   список на старте пуст; `trusted.*` невидимость unprivileged — предел,
   документировать.
2. **Проверки до записи**:
   - original regular (существующий symlink резолвится как сейчас),
   - отказ: `st_nlink > 1`, special bits (`mode & 07000`),
     `security.capability`/`security.ima`/`security.evm`, immutable/append-only
     flags (Linux ioctl/macOS `st_flags`);
   - если `st_uid != geteuid()` и euid != 0 — unprivileged replace невозможен
     (owner не сохранить) → отдельный refusal-код;
   - temp создаётся; применяются group, owner (`fchown`/`fchmod`, ошибки
     фатальны), mode, ACL, xattrs; **read-back** temp-снимка и сравнение с
     original; любое отличие/ошибка чтения → удалить temp, отказ;
   - перед `rename` повторно снимается original-снимок + identity
     (dev/ino/size/mtime/ctime); изменение → удалить temp, отказ `CHANGED`;
   - успех → `rename`, fsync каталога (NOT_DURABLE как сейчас),
     `session_saved_commit`.
3. **Результат/маршрутизация**: расширить результат `tty_file_write_atomic_ex`
   причиной отказа (`TtyFileRefuseReason`: `OWNER`, `ACL`, `XATTR`, `MODE`,
   `HARDLINK`, `SPECIAL`, `SECURITY_XATTR`, `UNREADABLE`, `CHANGED`, ...) или
   эквивалент; `session_handle_write` owner/ACL/xattr/mode mismatch (то, что
   root может воспроизвести) маршрутизирует в существующий elevated-save prompt
   при успешном preflight; hardlink/special/security/immutable — сразу отказ с
   явной причиной без sudo; на macOS (stub elevation) — причина метаданных +
   совет Save As; Save As в новый путь работает. Текст ошибки — конкретная
   причина (owner/ACL/xattr имя) без утечки управляющих символов.
4. Тесты (`test_tty_file_io`/`test_tty_app`): pure compare (owner/group/mode/
   ACL/xattr difference, extra inherited ACL, empty ignore list, unreadable);
   `AtomicSaveRefusesHardlink/SpecialBits/SecurityXattr`;
   `AtomicSaveReadbackMismatchLeavesOriginal` (seam отказа/подмены);
   `AtomicSaveRefusesOriginalChangedBeforeRename`;
   `MetadataRefusalElevates` (fake elevate preflight OK → NEED_ELEVATE),
   `MetadataRefusalNoElevationMessage` (hardlink/special → no sudo),
   `SaveAsToNewPathStillWorks`; проверить `fchown`/`fsetxattr` failure seams.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`; пометить, что macOS ACL-
ветка не проверена на mac-машине (в отчёте/логе).

---

## R6 — Paste-stalled, аборт, cap и string-состояния (D03, D08, P2)

### R6a — Parser resync (D03)

1. В `BrdTtyDecode` — дедлайн string-состояний (total от входа, не
   продлевается байтами); `tty_decode_idle(dec, now_us)` вызывается из
   `tty_app_iterate`/тика: по истечении 300 мс `seq_osc`, `osc_skip`, `str_skip`
   сбрасываются в ground, буфер/payload отбрасывается, ничего не эмитится.
2. Overflow-ветка OSC: terminator BEL/raw `0x9C`/`ESC \` обрабатывается до
   выставления `osc_skip`; raw `0x9C`, вызвавший overflow, не оставляет
   `osc_skip` вооружённым.
3. `ESC ]` входит в OSC только если следующий байт — цифра или `?`; иначе
   Alt+`]` + нормальная обработка следующего байта. `ESC P/X/^/_` — как
   раньше `str_skip`, только таймаут.
4. Тесты `test_tty_decode`: `UnterminatedOscRecoversOnIdle(total)` с
   непрерывными байтами (таймер не сбрасывается), `UnterminatedDcsRecovers`,
   `AltBracketIsNotOsc`, `OversizedOscRawStTerminator`,
   `OverflowSkipRecoversOnIdle`; проверить split-invariance, кроме
   таймаутных позиций.

### R6b — Paste stalled/abort/cap/сигналы (D08)

1. Состояния `PASTE`/`PASTE_STALLED`: по 2 с тишины после последнего PASTE
   байта не эмитить `PASTE_END`, а пометить stalled; `paste_hold`, partial
   closer/UTF-8/CRLF-состояние сохраняются; `201~` из stalled завершает paste
   как обычно. В stalled статусная строка показывает постоянную подсказку
   (`Paste stalled: input is text; Esc alone ends`) до выхода; в обычном PASTE
   её нет.
2. Жест Esc: в stalled, только если read содержит одиночный Esc (`0x1b`),
   было ≥1 с тишины до него и затем 500 мс тишины; при приходе любого байта
   раньше 500 мс Esc становится данными paste, состояние остаётся stalled.
   После 500 мс — аборт: `tty_decode_paste_abort(d)` флашит `paste_hold` как
   PASTE, эмитит PASTE_END, сбрасывает paste-состояние; приложение вставляет
   накопленное одной paste-операцией (одна undo-группа), возвращается обычный
   ввод; `paste_aborted` флаг: запоздавший `201~` вне paste поглощается с
   notice (не вставляется).
3. Cap 256 MiB/OOM: при превышении не терять хвост молча — пометить
   `paste_dropped`, продолжать потреблять байты до маркера/аборта, в конце
   не вставлять ничего (откат всего paste) и показать notice; частичных
   вставок нет; `paste_len`/`paste_on` корректно сбрасываются.
4. Сигналы/выход: перед `tty_recovery_flush` на SIGHUP/SIGTERM/EOF/quit (и
   suspend) финализировать накопленный буфер в документ одной paste-операцией
   (в PROMPT — в поле промпта; где paste запрещён — отбросить; при
   `paste_dropped` — не вставлять), затем flush; тесты с virtual clock и
   фейковым recovery.
5. Тесты `test_tty_decode`/`test_tty_app`: `PasteStalledKeepsLiteralBytes`,
   `PasteStallEndMarkerAcrossPause`, `EscGestureRequiresIsolationAndSilence`,
   `EscGestureAbortsAndLateMarkerWarns`, `PasteCapRollsBackWhole`,
   `PasteOomRollsBackWhole`, `StalledPasteFinalizedOnSignal`,
   `StallStatusHintOnlyInStalled`; обновить
   `UnterminatedPasteFinalizesOnIdle`/`PasteChunkAfterCapIgnored` под новую
   семантику; использовать виртуальные часы fake ops без `Sleep`.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`; live WSL/tmux: незакрытая
paste + Esc-жест + хвост с ESC/C0 не исполняется как команды.

---

## R7 — Честная публикация clipboard, tmux, OSC 52 (D02, D04, D09, D21, P2/P3)

1. **Контракт публикации** (`tty_clip.h`/`tty_app.c`): enum/структура
   результата с полями `osc52_sent`, `exec_ok`, `tmux_ok`, `tmux_legacy`,
   `reason` (`HELPER_UNAVAILABLE`, `HELPER_FAILED`, `TOO_LARGE`), `tool_name`.
   `tty_clip_osc52_decode` возвращает статус `OK/EMPTY/REFUSED/INVALID`
   (терминатор BEL/ST проверяется до минимальной длины; 8-байтные
   `ESC]52;c;BEL` и `ESC]52;c;?BEL` валидны).
2. **Cut/Copy**: `tty_clip_set` хранит внутренний store; `env_clip_set`
   возвращает успех store (не внешней публикации), поэтому Cut удаляет при
   успехе store; publish — отдельная best-effort стадия. Внутри `$TMUX`:
   сначала `tmux load-buffer -w -` (доверенный абсолютный путь, фиксированный
   argv, stdin-pipe, timeout); exit 0 → `tmux_ok`, OSC/exec не вызываются;
   быстрый отказ (не timeout) → повтор `tmux load-buffer -` → `tmux_legacy`
   (буфер tmux, внешний clipboard не обновлён); отказ/нет tmux → обычный
   fallback. Вне tmux: OSC 52 при `len <= 256 КиБ` и `write_out` успехе, и
   helper write (если найден); статус — лучшее подтверждение
   (`tmux_ok` > `exec_ok` > `osc52_sent` > internal only).
3. **Лимит**: `TTY_CLIP_MAX_BYTES` = 16 МиБ; при `len > max` — ничего не
   отправлять (tmux/OSC/exec), known failure `TOO_LARGE`; `256 КиБ < len <=
   16 МиБ` — OSC 52 пропускается, helper допускается; exec write/read
   ограничиваются этим лимитом (R8).
4. **Статусы**: Cut показывает notice всегда: `Cut. Stored in tmux buffer.`,
   `Cut. Stored in tmux buffer (outer clipboard not updated).`,
   `Cut. Accepted by <tool>.`, `Cut. Sent to terminal (unconfirmed).`,
   `Cut. System clipboard failed; text is in br4 only (<reason>).` Copy
   показывает notice только при known failure/too large; успешный Copy молчит.
   Notice — `tty_app_notice` (7 с), без error-бейджа; текст без C0/C1.
5. **OSC 52 event** (`tty_keys.c`): принимать только при `paste_pending &&
   tty_app_paste_target_alive(a)` и `sel == 'c'`; непрошеный/поздний/сменившаяся
   цель/другой sel — free и ничего не менять (store, `osc52_blocked`,
   `paste_pending`). `_OK/_EMPTY` — обновить store (empty: has=true,len=0),
   вставка при живой цели; `_REFUSED` — не писать store, `osc52_blocked=true`,
   `paste_pending=false`, при живой цели сразу exec-fallback; при отсутствии
   helper — notice. `tty_clip_debug_set_osc52_max` сохранить.
6. **Known-failure Cut**: при `TTY_ACT_CUT` с внутренним успехом и исходом
   `internal only` ставить `a->cut_lost=true`; успешный/`OSC52 unconfirmed`
   Cut сбрасывает флаг; Copy не меняет флаг; замена документа сбрасывает.
   При float-выходе (`TTY_ACT_QUIT`/закрытие) с `cut_lost` — отдельный
   confirm-goal `TTY_CONFIRM_CUT_UNPUBLISHED` даже для clean-документа:
   `Last cut was not published to the system clipboard; quit anyway? (y/N)`:
   `y` продолжает обычный quit-flow (dirty-confirm если нужно), `n`/Esc —
   отмена. При перезаписи internal store новым Copy/Cut при `cut_lost` —
   неблокирующий notice `Previous cut was not published; it stays only in
   undo.` (комбинировать с обычным статусом новой операции).
7. Тесты: `Osc52DecodeEmptyBelAndSt`, `Osc52DecodeRefused`,
   `UnsolicitedOsc52Ignored`, `LateOsc52AfterTimeoutIgnored`,
   `Osc52WrongSelectorIgnored`, `Osc52RefusalFallsBackToExec`,
   `CutAlwaysRemovesWithInternalStore`, `CutReportsInternalOnlyWhenHelperFails`,
   `CutReportsOsc52Unconfirmed`, `CutReportsHelperAccepted`,
   `CopySilentOnSuccessReportsFailure`, `TmuxLoadBufferPreferred`,
   `TmuxLegacyFallbackReportsOuterUnknown`, `CutQuitWarningForKnownFailure`
   (clean и dirty), `CutOverwriteWarning`. Mock publisher/exec backend,
   fake ops, virtual clock.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`; live WSL/tmux: tmux
`load-buffer -w -`, Cut без helper (notice/quit warning), OSC 52 отказ/
непрошеный ответ.

---

## R8 — Helper'ы, лимиты и print NOT_DURABLE (D05, D10, D20, P3)

1. **D05 PATH**: в `tty_file_io.c` — `tty_file_find_helper(const char *const
   *candidates, char *out, size_t cap, uint32_t *err)` (абсолютные пути,
   `stat`/`access`, регулярный исполняемый файл, не group/other-writable;
   fail closed). Кандидаты фиксированные: mac `/usr/bin/pbpaste`,
   `/usr/bin/pbcopy`, `/usr/bin/xclip`, `/usr/bin/xsel` (и `/usr/local/bin/...`
   по списку); Linux `/usr/bin`, `/bin`, `/usr/local/bin` для `xclip`, `xsel`,
   `tmux`; print `lp`/`lpstat` те же каталоги. `execvp` заменить на `execve`
   с абсолютным путём и минимальным envp (фиксированный `PATH`, только
   необходимые `HOME`/`DISPLAY`/`WAYLAND_DISPLAY`/`XAUTHORITY`/
   `XDG_RUNTIME_DIR`/`TMPDIR`/`LANG`/`LC_*`/`CUPS_SERVER`). Новые обёртки — в
   `tests/check_fs_policy_tty.cmake`.
2. **D10 cap**: `run_read_until` останавливает чтение и убивает helper при
   превышении `TTY_CLIP_MAX_BYTES` (16 МиБ), возвращает false; `run_write`
   отказывает/не пишет при `len > max` (частичная отправка запрещена).
3. **D20 print NOT_DURABLE**: `tty_print_to_file` использует
   `tty_file_write_atomic_ex`; при `TTY_FILE_WRITE_NOT_DURABLE` — успех с
   сообщением `Print: saved <path> (durability unknown)`; CLI exit 0, меню
   показывает warning; при `FAILED` — прежняя ошибка/exit 1.
4. Тесты: resolver (temp executable regular vs dir/symlink/non-exec/writable),
   envp whitelist, `ExecReadCapped` (fake helper поток > max),
   `ClipMaxRejectsOversize`, `PrintNotDurableIsSuccessWithWarning` (seam
   `tty_file_debug_set_dir_sync_fail`), обновить `LargeCopySkipsOsc52` под
   новые статусы.
Гейт: WSL Debug `ctest -L tty`, `fs_policy_tty`.

---

## R9 — Полный repaint сбрасывает SGR (D15, P2/E3)

1. `tty_paint_diff` (full-ветка) перед `\x1b[2J` выводит `\x1b[0m`, обнуляет
   `st->fg/bg/flags/have_attr`; `tty_app_enter_screen` включает reset до `2J`
   (и при leave_screen — по проверке).
2. Обновить ожидания `tests/test_tty_paint.c`/`test_tty_app.c` (полный кадр
   теперь `\x1b[0m\x1b[2J...`); `FullRepaintResetsSgrAfterReverse` — после
   reverse-статуса и `prev=NULL`/resize кадр начинается с reset, paint-состояние
   сброшено.
3. Live E3: реальный терминал/WT — resize, смена color mode, suspend/resume,
   фон не остаётся reverse-цветом.
Гейт: WSL Debug `ctest -L tty`; live.

---

## R10 — Крошечная геометрия и hit-testing (D06, P3)

1. `app_layout`: `text_rows = max(0, rows - (TTY_MENU_BAR_ROWS + 1))`; split
   `body = max(0, text_rows - 1)`, панели могут иметь 0 строк;
   `vp.cells = max(1, cols - gutter)` без floor 4; `vp_reveal` согласован.
2. `tty_render_paint`/`caret_screen`: не рисовать выходящие за `cur.rows`
   строки; CUP всегда в `[0, rows-1] × [0, cols-1]`; при 0 строках текста
   каретка не выводит CUP за экран; `fill_row`/`render_gutter` уважают
   `vp.rows==0`/узкий `cols`.
3. `tty_mouse_hit`/`pane_at_row`: status-row, menubar, separator никогда не
   дают hit; split с 0 строк не арифметизирует отрицательные.
4. Тесты: `TinyGeometryClampsCupAndLayout` (rows 1/2/3/4, cols 4..10,
   split/non-split, разбор output buffer), `StatusRowClickIsInertTiny`;
   адаптировать `NarrowTerminalWithGutterSkipsTextMap`.
Гейт: WSL Debug `ctest -L tty`.

---

## R11 — UI/локальные состояния (D11, D16, D17, D18, D19, P3)

Отдельными коммитами/тестами:
1. **D11 wheel**: `tty_keys.c` wheel при `pane_at_row < 0` игнорировать (не
   скроллить активную панель); тест колесо над menubar/status/separator.
2. **D16 focus**: `TTY_ACT_FOCUS` в split — `tty_app_focus_pane(a, a->pane ^ 1)`;
   тест `find_range` сброшен/`brd_edit_set_focus` обоих панелей обновлён.
3. **D17 modal inline text**: helper `tty_ev_text_cp/byte` (учитывает
   `utf8_len ? utf8 : bytes`, mods) для Settings/Save options/Recovery
   prompt/list; тесты с CSI-u `CSI 32u`, `CSI 100u`, `CSI 27;1;32~`.
4. **D18 completion cwd**: пустой `dir` при `seg_start==0` → `"."` для
   `tty_file_list_dir`, `~` без `/` раскрывать; тест временный cwd + `fo`+Tab,
   `~`+Tab.
5. **D19 live-find**: включить `find_range`/`find_range_ver` в `live_sig` (или
   явно сбрасывать pending на Alt+S); при `!qbytes` после `live_clear`
   выставлять `needs_paint`; тесты range toggle и invalid escape.
Гейт: WSL Debug `ctest -L tty` после каждого коммита/в конце.

---

## R12 — Итоговые гейты, live-проверки, документация

1. WSL Debug `ctest -L tty`, `fs_policy_tty`, `test_hermetic` (и полный
   `ctest -LE perf`, если время); ASan `-DBRED4_ASAN=ON` — `ctest -L tty` в
   конце P1/P2-блоков и в конце. Если затронут core/публичные заголовки —
   Windows `gate.bat` + `test.bat full Asan`.
2. Live (WSL PTY/tmux, реальный терминал):
   - lossy Save As/elevated save → warning; dirty-confirm conflict → Save
     Over/Cancel/Reload; Replace recovery/sibling регресс;
   - paste: stalled + Esc-жест + late marker; cap rollback; signal recovery;
   - незакрытые OSC/DCS/Alt+`]`/raw `0x9C`; 300 мс total timeout;
   - Cut/Copy статусы: tmux buffer (`-w`), helper exit 0, OSC52-only, no helper,
     too large; quit warning за known failure; overwrite notice;
   - metadata refusal: non-owned/group-writable файл → elevated prompt;
     hardlink/special → отказ без sudo; Save As; print NOT_DURABLE;
   - elevated save с root-owned установленным бинарём; user-owned путь —
     preflight-отказ без sudo; RPATH ctest;
   - SGR resize/resume/color-mode; tiny geometry/status click.
3. Документы/память: `memo/log-windows.md` (запись на фиксы и live),
   `memo/facts-common.md` (обновить открытые дефекты → статус/факты),
   `docs/notes/plan_tty_round2_fixes_2026-12-29.md` (статус), контракты
   `tty_clip.h`/`tty_file_io.h`/`tty_session.h`/`tty_decode.h`/`tty_app.h`,
   `docs/ARCHITECTURE.md` при изменении поведения, README/help — `sudoedit`
   на macOS и требования root-owned install для Linux elevation.

---

## R13 — После фиксов: skill `tty-audit` (отдельно)

После R12 и отдельного go: внести в `.agents/skills/tty-audit/SKILL.md`
пробелы, найденные раундом 2 (вторые пути save/Replace, публикация clipboard/
Cut/tmux, OSC 52 ответы/отказ/пустой BEL, PATH/лимиты helper'ов, SGR-reset,
root-owned цепочка elevated, tiny geometry/status hit-test, paste-stalled/
сигналы, string-state timeout/эвристика), и повторить слепую приёмку
(раунд 3) с явным token/time-бюджетом; цель — precision 100%, P1 100%,
P2 ≥75% repeatability.

## Поправки аудита плана (ред. 3, 30.12.26)

Аудит — `docs/notes/audit_plan_tty_round2_fixes_2026-12-30.md`
(approve-with-changes: 1 P1, 11 P2, 8 P3). Поправки приняты и входят в срезы:

- **R6 (P1-1, P2-7, P3-6):** `tty_decode_feed` получает `now_us`
  (`tty_decode_feed_at`/поле в декодере), дедлайны `seq_osc`/`osc_skip`/
  `str_skip`/`ESC]`-ожидания выставляются при входе и проверяются внутри
  feed/drain (не только в iterate); `PASTE_STALLED` — флаг приложения,
  декодер владеет `in_paste`/`paste_hold`; Esc-жест обрабатывается отдельным
  полем/ожиданием и при аборте **отбрасывается**, а не флашится как PASTE;
  partial closer/UTF-8/CRLF переживают паузу; состояние `esc_osc_pending`
  после `ESC ]` имеет собственный таймаут/flush; подсказка stalled —
  отдельный флаг рендера, не `a->msg`; cap/OOM — debug-швы (уменьшаемый cap,
  инъекция OOM), буфер освобождается, хвост поглощается до маркера/аборта;
  финализация paste привязана к `app_abort_flush`/signal/EOF/quit/suspend
  точкам до `tty_recovery_flush` и **не** к периодическому `tty_recovery_tick`;
  `tty_app_suspend` обнуляет paste-буфер — финализация строго до него.
- **R1 (P2-1, P3-1):** warning stats склеивается со всеми committed-исходами
  elevated (`OK` — обычный notice, `UNVERIFIED`/`UNVERIFIED_NO_STAT`/
  `NOT_DURABLE` — объединить тексты в один notice) в порядке до
  `tty_keys_confirm_resume`; `msg` 160 байт — короткий формат/увеличение
  буфера; `tty_session.h` подключает `core/brd_save.h`; stats инициализируются
  и при неудаче serialize.
- **R2 (P2-2, P3-2):** единый инвариант `has_save_resume_goal` +
  `save_resume_goal` проходит через Save As options/target confirm/
  `pending_open_path`; при `OVERWRITE -> NEED_ELEVATE` исходный goal
  восстанавливается **до** `tty_session_elevate_enter`; полный список сбросов:
  Esc/отмена Save As, FAILED/NOT_DURABLE, `tty_minibuf_close`,
  `tty_app_install`; NOT_DURABLE после overwrite сбрасывает resume и оставляет
  документ dirty.
- **R3 (P2-4):** один путь remap: активная панель получает
  `brd_edit_apply_foreign` с `BrdEditNote {&ei,&ei}` до/вместо ручного remap
  (после selection clear), при `is_block` — relayout; `ei` используется
  синхронно; sibling получает тот же note.
- **R4 (P2-5, P3-8):** trust-проверка self-exe — в верхнем слое
  `tty_elevate.c` (не в `tty_file_elev_preflight`, чтобы
  `PreflightTracksSymlinkToTrustedFile` не зависел от пути тестового бинаря);
  новый preflight-код + `tty_elevate_pre_message`; `real_preflight` и
  `real_run` используют одну проверку до fork/sudo; новые обёртки — в
  `tty_wrappers`/`wrap_*`; `check_tty_rpath.cmake` регистрируется в
  `if (NOT WIN32)` с `$<TARGET_FILE:bred4_tty>` и явным `readelf`/`otool`
  (ошибка при отсутствии); policy-selftest пополнить кейсами.
- **R5 (P2-3, P2-6, P3-2):** `TtyFileRefuseReason` +
  `tty_file_write_atomic_ex` возвращает причину; `session_handle_write`
  обрабатывает **все** не-OK/NOT_DURABLE исходы до `session_saved_commit`:
  `OWNER/GROUP/ACL/XATTR/MODE` → elevated при preflight OK (mac stub — причина
  + совет Save As), `HARDLINK/SPECIAL/SECURITY/UNREADABLE` → отказ без sudo,
  `CHANGED` → сообщение/повтор; bool-обёртку проверить на print и state-
  файлах (`tty_session.c:985,1022,1123,1686,1719`, `tty_print.c:421`) —
  внутренние файлы состояния не ломать строгим metadata-контрактом (для них
  отдельная политика/сообщение, зафиксировать); `tty_file_meta.{c,h}` —
  в `BRED4_TTY_SOURCES`; snapshot проверяет `security.capability/ima/evm` до
  чтения значения, порядок owner/group/mode/ACL/xattr, повторный снимок
  разрешённой цели симлинка; macOS ACL — отметить непроверенным.
- **R7 (P2-8, P2-9, P3-3):** публикация переносится из `env_clip_set` в
  точки `TTY_ACT_COPY`/`TTY_ACT_CUT` (`tty_keys.c:389-402`); источник —
  снимок внутреннего store после успешного `clip_set` (или новый результат);
  пустое выделение (`brd_edit_cut == false` без store) — без статуса/флага;
  `cut_lost` ставится/сбрасывается по исходам Cut, сбрасывается в
  `tty_app_install`; проверка quit в `TTY_ACT_QUIT` и двойном Esc, для
  EOF/сигналов подтверждения нет; расширить `tty_clip_exec.h` (результат с
  `tool_name/reason/legacy`) и добавить publisher-seam; обновить
  `PasteFallsBackToExecOnSilence`, `PastePendingDroppedAfterPromptCloses`,
  `TtyClip.DecodeShapes`, `LargeCopySkipsOsc52`; длины `?`-ответа/BEL: 8 байт для
  empty, 9 байт для `?`; `osc52_max` (тестовый порог OSC) отличается от
  `TTY_CLIP_MAX_BYTES` (16 МиБ); Copy с OSC52-only (unconfirmed) молчит и
  считается внутренне успешным.
- **R8 (P2-10, P2-11):** envp whitelist добавляет `TMUX`, `TMUX_TMPDIR`,
  `TMUX_PANE`; mac candidates — `/opt/homebrew/bin/tmux` (и принятое правило
  симлинков `/bin`/merged-usr); резолв пути — внутри production
  `spawn`/`run_fork` после fake-backend seam; тестовые швы подмены кандидатов
  и `ExecReadCapped`; обновить `ProbeHangingToolsIsBounded` и ожидания
  `argv[0]=="lp"/"lpstat"`; проверить `lp`/`lpstat` каталоги и envp.
- **R9 (P3-4):** обновить `BootstrapSequence` и все точные paint-снимки;
  `\x1b[0m` в enter; в `leave_screen` reset перед `?1049l` (зафиксировать
  контрактом и тестом).
- **R10 (P3-5):** при `vp.rows==0` `caret_screen` не даёт `-1`/отрицательный
  CUP; явно задать приоритет строк для `rows=1/2` и `cols<gutter`,
  `tty_mouse_hit`/`pane_at_row` безопасны при 0 строках; `cols<4` clamp
  пересмотреть под тест узких ширин.
- **R11/R12 (P3-7):** `tty_ev_text_cp/byte` — в общем заголовке; D18-тест
  восстанавливает cwd; `live_sig` включает `find_range.active` + версию;
  обновить `docs/keys.md` (статусы Cut/Copy, paste-stalled/abort, `sudoedit`/
  root-owned install), при необходимости `REQUIREMENTS.md`; macOS ACL-ветка
  помечена непроверенной; новые комментарии вне `tty_file_io.c` не должны
  содержать `stat(`/`open(`/`access (` (policy regex ловит и комментарии).

## Критерии готовности

- Ни один подтверждённый класс D01–D21 не воспроизводится по коду; на каждый
  есть regression-тест или явно указанный live-пункт.
- WSL Debug `ctest -L tty` + `fs_policy_tty` + `test_hermetic` зелёные после
  каждого среза; ASan tty зелёный в конце P1/P2 и всего прохода.
- `src/core/**` не изменён (или при изменении — Windows `gate.bat` зелёный).
- Новые FS-вызовы только в `tty_file_io.c`, policy-списки обновлены;
  тесты без реального tty/фокуса/`Sleep`.
- Документы и memo обновлены; macOS-непроверенные части явно отмечены.
