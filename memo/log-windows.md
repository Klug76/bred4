## 2026-12-23 — TTY elevated save: ручная приёмка T1–T5C и фикс протухшего notice

**Стенд.** WSL Ubuntu-24.04, `~/bred4-wsl-make` (Debug), `sudo 1.9.15p5` (`use_pty` on, пароль требуется), фикстура `/etc/bred4-elev-test/target0644.txt` (`root:root 0644`) и root-хелпер `/etc/bred4-elev-test/ext-change.sh` для внешнего изменения файла без пароля (`wsl.exe -u root -- /etc/bred4-elev-test/ext-change.sh`). Приёмка идёт заданиями в чате: T1 happy path, T2 отказ в TUI, T3 отказ в child, T4 сбои sudo, T5A/B/C конфликт с диском.

**T1–T4.** Happy path с реальным паролем: `Save with administrator rights? [y/N]` → sudo → child `Full path/Size/Action/Continue? [y/N]` → запись; файл 12 байт, `root:root 0644`, mtime новый, temp и каталог сокета убраны, `flo exit: 0`. Отмены TUI (`Enter`/`Esc`/`n`) и child (`Enter`/`n`/`Ctrl+C`) дают `Save cancelled`, `M` остаётся, sudo не пишет. Неверный пароль ×3, `Ctrl+C` на приглашении пароля и `Ctrl+Z` + `fg` — parent переживает, TUI восстанавливается, документ dirty, файл не тронут.

**T5A.** Внешнее изменение до `Ctrl+S` → `File changed on disk: y=Save Over, n=Reload, Esc=Cancel` → `y` → elevated-вопрос → `y` → child-промпт без `CHANGED` (baseline свежий после подтверждения), запись успешна, `M` снят; на диске `Palpha\nbeta\n`.

**T5B/C и дефект.** Изменение файла во время приглашения пароля sudo даёт `CHANGED` (child сравнивает baseline до промпта), файл на диске не тронут. При этом сообщение `The file changed on disk and was not saved. Press Ctrl+S again to resolve.` практически не видно: `session_message` считает `msg_hold_us` от `a->now_us`, который обновляется в начале `tty_app_iterate` и замирает на всё время sudo, поэтому на следующей итерации часы прыгают вперёд и notice гаснет в первом кадре. Фикс — обновление `now_us` в `tty_app_resume` после `enter_screen` (общая точка для elevated-флоу и job control); регрессионный тест `TtyApp.ElevateNoticeSurvivesLongSudo` двигает виртуальные часы на 60 с внутри fake-sudo — без фикса падает. WSL `ctest -LE perf` — 66/66; коммит `8948055b`.

**Win32 — аналога нет.** Тост-нотисы живут на интервальном `SetTimer` от момента показа (`win_toast.c`), при деактивации приложения (`WM_ACTIVATEAPP`) отсчёт останавливается и после возврата стартует заново, поэтому результат elevated-save получает полные 7 с активного времени; абсолютных дедлайнов у UI-сообщений в win32-слое нет (только таймауты внутренних блокирующих операций).

**Осталось.** Повтор T5C на новом бинарнике (5D), затем T6 (Save As `0600 root:root` → `Saved (elevated; verified by child)`), T7 (preflight-отказы), T8 (kill parent/child на commit), T9 (`use_pty` off), T10 (уборка/`$HOME`/терминал); после — обновить план/факты. Этот лог начат после переноса старого (>40 КБ) в `archive/memo-log-windows-2026-12-23.md`.
## 2026-12-23 — TTY elevated save: приёмка T5D–T10, `use_pty` off

**T5D.** Повтор `CHANGED` на бинарнике с фиксом часов: сообщение `The file changed on disk and was not saved. Press Ctrl+S again to resolve.` держится ~7 с (живая проверка `tty_app_resume`-фикса).

**T6.** Save As в существующий `0600 root:root` из нового документа: `Overwrite…` → окно опций (`Down`×3 на `[ Save ]`) → `Save with administrator rights? [y/N]` → child `Size: 6 bytes` → `Saved (elevated; verified by child)`; на диске `secret` (6 байт), `root:root 0600`, temp/сокета нет.

**T7A/B.** Preflight-отказы без вопроса и без sudo: `0444` → `file is read-only`; setuid → `special mode bits or security attributes`; hardlink → `multiple hard links`; immutable (`chattr +i`) → `file is immutable`; root-файл в `/tmp` → `untrusted directory`; фикстуры не тронуты. Symlink: при открытии `Requested path` не печатается — сессия канонизирует путь при загрузке (`session_abs_path`), поведение корректное; в Save As по симлинку child показал `Full path` (target) + `Requested path` (симлинк), после успеха путь сессии канонизирован.

**T8.** kill parent (`kill -9`) на child-промпте: child отменил запись по `POLLHUP` и убрал сокет-каталог, файл не тронут, процессов не осталось; шелл получил недописанную строку и нарисовал prompt у правого края — артефакт SIGKILL, лечится `reset`, данных не касается. kill child: child под root, нужен `wsl -u root -- kill -9 <pid>`; parent показал `Cannot save file: elevated save result unknown; file may have changed on disk`, dirty, записи нет.

**T9/T10.** `Defaults !use_pty` через drop-in (валидирован `visudo -c`, после прогона удалён): happy path без изменений, `Tsym` (4 байта). sudo-rs в WSL отсутствует (пункт отдельной машины). Итоговые проверки: файлов root в `/home/admin` нет, temp/сокет-каталогов нет, терминал после штатных выходов чистый; фикстуры и `/etc/bred4-elev-test` после приёмки удалены.

**Итог.** План `docs/notes/plan_tty_elevate_2026-12-22.md` (раздел 13) обновлён результатами приёмки; `memo/facts-common.md` — уточнениями про `Requested path`, `now_us` и SIGKILL. Backlog: красный текст/фон для error-сообщений статус-строки (запрос 23.12).
## 2026-12-23 — TTY статус-строка: error-бейдж и единый API сообщений

**Грилинг и ревью.** Q1–Q7: форма (бейдж, не полная красная строка и не красный текст), `bool msg_error`, ` ERROR ` 7 клеток с деградацией `! ` / без бейджа, единый API, сохранение hold-семантики, без бейджа в confirm, юнит + WSL + ручной смоук. Внешнее ревью `docs/notes/audit/audit23.12.26/br4-status-error-coloring-review.md` (чёрный на `#F44747` 6.3:1, bool сейчас, badge вместо полной строки, без `Error: `-префикса); паритет Win32 проверен — тосты текстовые, enum не требуется. План ред. 2 и аудит `docs/notes/audit_plan_tty_status_badge_2026-12-23.md` (P1: bg post-pass и 5 точек сброса; P2: cap под бейдж, пропущенный `reloaded`, узкие тесты до init; P3: SGR-значения, guard/paint, init-сообщения).

**Реализация.** В `tty_app` — `msg_error` + `tty_app_msg`/`_err`/`_hold`/`notice`/`notice_err`/`notice_v`/`msg_clear`, общая точка `msg_commit`; все 30 прямых `snprintf(a->msg…)` переведены (prompt 15, keys 11, app 3, session 1); `session_message`/`session_set_error` остаются static, добавлен `session_message_err`, error-классификация по таблице плана (CHANGED/UNKNOWN/CONFLICT/sudo/preflight/serialize/decode — error; OOM/лимиты/find/print/selection/persist — нейтральные); `render_status` рисует ` ERROR `/`! ` и ставит bg post-pass; `tty_app_badge_cells` и уменьшение cap в `session_set_error` под бейдж; confirm-ветка не тронута.

**Тесты/проверка.** `test_tty_app`: `StatusErrorBadgePaintsCells`, `StatusErrorFromOpenFailure` (реальный open-failure → бейдж), `StatusErrorBadgeNarrowsWithWidth` (20 и 7 колонок), `StatusErrorBadgeHiddenInConfirm`; `test_tty_paint`: `ErrorBadgeSgr` (truecolor `0;38;2;0;0;0;48;2;244;71;71`, 256 `0;38;5;16;48;5;203`). WSL `ctest -LE perf` — **66/66**. Ручной смоук остаётся за автором: `br4 /etc` (бейдж), Ctrl+F с отсутствующим словом (нейтральное без бейджа), сужение до <24 колонок (`! `).

**Доки.** `docs/ARCHITECTURE.md` — раздел статус-строки (API, бейдж, классификация); план — ред. 3 (отклонение: `tty_app_msg_hold` для Esc-подсказки и `msg_commit`); `memo/facts-common.md` — факт про API и бейдж.

## 2026-12-23 — Синхронизация: mac-фикс «accepted limitation» (f814af0c)

**Что пришло.** Один коммит `f814af0c` — только документация: вертикальный клип scaled-юнита (`U+1F747`, срез 0.21 px) на mac зафиксирован как **accepted limitation** (замер `inkY [-8.39, 5.80] * 0.859` против полосы `[-7, 25]`), правки в `docs/PLAN.md`, `docs/notes/plan_glyph_unit_fit_mac_2026-12-23.md`, `memo/facts-macos.md`, `memo/log-macos.md`.

**Действий на Windows не нужно.** Кода в диффе нет; монохромный Win-путь (`win_edit_renderer_d2d.c` — сегментация по font-слотам, без per-cluster ink-fit) по решению автора не трогали. Порт ink-fit на D2D — отдельная задача, не сейчас.
