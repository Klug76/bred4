# План: очистка `.old-*` после elevated-обновления в защищённом каталоге

Статус: ред. 2 — реализовано 2026-12-29 (после аудита
`docs/notes/audit_plan_old_exe_cleanup_fix_2026-12-29.md`,
approve-with-changes; unit-тесты, `gate.bat` Debug и VM live-прогон
пройдены).
Основание: `docs/notes/bug_old_exe_cleanup_after_elevated_update_2026-12-29.md`,
внешнее ревью `docs/notes/audit/audit29.12.26/bred4_in_place_updater_cleanup_review.md`,
грилинг 2026-12-29 (Q1–Q5).

## 1. Цель и границы

Закрыть баг: после elevated-обновления в `Program Files` остаётся
`bred4.exe.old-<suffix>`, потому что `DeleteFileW` при swap не может удалить
запущенный образ, а следующий обычный старт не имеет прав на удаление.

**Область действия контракта:** фикс действует для обновлений, которые
выполняет **сборка, уже содержащая фикс** (код elevated-ребёнка и установки
— это код старого/запущенного exe). Переход с уже выпущенного `v0.4.0` на
первый релиз с фиксом выполнит старый `v0.4.0`-код и оставит один
`.old-*` до следующего elevated-обновления/ручной очистки; это остаточное
ограничение фиксируется в T20/PLAN/bug-доке (отдельный VM-кейс — по
желанию, если появится промежуточный фикс-релиз).

Не входит:
- редизайн имён `old-<suffix>`/`new-<suffix>` и lock-файла, переход на
  `staged`/`previous`;
- ослабление ACL в `Program Files`, elevated-helper/демон, UAC-запрос на
  обычном старте;
- перенос старого exe в пользовательский каталог;
- версия/тег/релиз (`v0.4.0` уже выпущен; фикс идёт в `main` для
  следующего релиза).

## 2. Принятые решения грилинга

- **Q1:** для защищённых каталогов контракт — удаление при перезагрузке
  через `MoveFileExW(old_path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)` из
  elevated-установки + sweep `*.old-*` на следующем elevated-обновлении.
  В пользовательском каталоге остаётся sweep следующим стартом.
- **Q2:** текущие имена `.old-<suffix>`/`.new-<suffix>` и lock-файл
  сохраняются; редизайн `staged`/`previous` не делаем.
- **Q3:** планирование reboot-delete выполняется внутри
  `win_file_replace_exe` сразу после неудачного `DeleteFileW(old_path)`,
  best-effort, без изменения сигнатуры и call sites. `win_file_replace_exe`
  общий для обычного (`win_update.c:867`) и elevated-пути
  (`win_elevate.c:2041`), поэтому попытка планирования выполняется после
  любого неудачного `DeleteFileW`; успех ожидается только в elevated-
  контексте, в обычном пользовательском каталоге ошибка планирования —
  штатная (`WIN_LOG_DEBUG`), `.old-*` уберёт следующий старт.
- **Q4:** успешный swap = успешное обновление; `WIN_LOG_INFO` только при
  успешном планировании, `WIN_LOG_DEBUG` при ошибке планирования/удаления,
  без `WARN` для штатного живого образа; `sweep_kind` остаётся тихим.
- **Q5:** минимальные тестовые швы (failure старого delete и hook
  reboot-delete) + ctest-кейсы; реальный `PendingFileRenameOperations` и
  удаление после полной перезагрузки — live VM-прогон.

## 3. Изменения кода

### 3.1. `src/platform/win32/win_file_io.h`

- Обновить контракт `win_file_replace_exe`/`win_file_cleanup_update_files`:
  после swap старый файл удаляется best-effort; при неудаче планируется
  `MOVEFILE_DELAY_UNTIL_REBOOT`; для пользовательского каталога `.old-*`
  уберёт следующий старт, для защищённого — reboot или следующее
  elevated-обновление. Failures sweep в защищённом каталоге допустимы.
- Тестовые швы:
  - `void win_file_debug_set_old_delete_fail(DWORD err);` — при `err != 0`
    `DeleteFileW(old_path)` не вызывается и считается неудачным с `err`;
  - `typedef BOOL (*WinFileRebootDeleteHook)(const WCHAR *path, DWORD flags,
    DWORD *err);`
    `void win_file_debug_set_reboot_delete_hook(WinFileRebootDeleteHook hook);`.

### 3.2. `src/platform/win32/win_file_io.c`

- Статические `s_old_delete_fail`, `s_reboot_delete_hook` + сеттеры.
- `schedule_reboot_delete(path, &err)` (bool):
  - `err = 0` на входе;
  - если hook задан: вызвать `hook(path, MOVEFILE_DELAY_UNTIL_REBOOT, &err)`;
    `TRUE` → успех (err игнорируется/0), `FALSE` → ошибка, при `err==0`
    нормализовать в `ERROR_GEN_FAILURE`;
  - иначе `SetLastError(0); MoveFileExW(path, NULL,
    MOVEFILE_DELAY_UNTIL_REBOOT)` и при неудаче `GetLastError()` (0 →
    `ERROR_GEN_FAILURE`);
  - `*out_err = ok ? 0 : err`; вернуть `ok`.
- В `win_file_replace_exe` после swap (`new_written = false`):
  - `DWORD derr = 0; BOOL del_ok;`
  - если `s_old_delete_fail != 0` → `del_ok = FALSE; derr = s_old_delete_fail;`
  - иначе `del_ok = DeleteFileW(old_path); if (!del_ok) derr = GetLastError();`
  - если `!del_ok`:
    - `DWORD serr = 0;`
    - `if (schedule_reboot_delete(old_path, &serr)) win_log(WIN_LOG_INFO, "update: scheduled reboot delete: %ls", old_path);`
    - `else win_log(WIN_LOG_DEBUG, "update: reboot delete schedule failed (%lu): %ls", (unsigned long)serr, old_path);`
    - `(void)derr;`
  - `*out_err`/возврат функции не меняются из-за неудачи очистки/планирования.
- `sweep_kind` и `update_sweep_unlocked` не меняются: они уже подметают
  `.old-*` на следующем elevated-обновлении. Следует помнить о
  machine-wide `PendingFileRenameOperations`: sweep до ребута может удалить
  файл, оставив устаревшую запись; повторные обновления до ребута
  добавляют записи (ограниченно, по одной на обновление), smss не даёт
  обратной связи при сбое удаления. Это документируется, кода не требует.

### 3.3. Документация

- `docs/REQUIREMENTS.md` T20: заменить «очистка `.old` следующим стартом»
  на: пользовательский каталог — следующим стартом; защищённый —
  `MoveFileExW(..., MOVEFILE_DELAY_UNTIL_REBOOT)` из elevated-установки
  (перезагрузка/холодный старт) + sweep следующим elevated-обновлением;
  оговорить Fast Startup и остаточный хвост для сборок без фикса (в т.ч.
  переход `v0.4.0 → первый фикс`).
- `docs/PLAN.md` (M10/T20, строка 1081): та же формулировка + датированная
  запись о фиксе/приёмке.
- `docs/notes/app_update/bred4-update-plan.md` (§9.10/§17) и
  `docs/notes/app_update/plan_remaining_2026-12-25.md`: обновить/пометить
  новым контрактом (superseded note), чтобы не осталось «только следующим
  elevated-обновлением».
- `docs/notes/bug_old_exe_cleanup_after_elevated_update_2026-12-29.md`:
  статус «исправлено» + механизм/ограничение `v0.4.0 → первый фикс` +
  VM-результат; секцию fix options пометить закрытой.
- Историческую `docs/notes/acceptance_update_stand_2026-12-25.md` не
  переписывать (архивный результат прогона).

## 4. Тесты

`tests/test_file_io_win32.c`:
- В `IoFixture` `UTEST_F_SETUP` и `UTEST_F_TEARDOWN` явно сбрасывать
  `win_file_debug_set_old_delete_fail(0)` и
  `win_file_debug_set_reboot_delete_hook(NULL)` (рядом с существующими
  сбросами version/move/write_fail).
- `ReplaceExeSchedulesRebootDeleteWhenOldLocked`: `old_delete_fail =
  ERROR_ACCESS_DENIED`, reboot-hook пишет `path`/`flags`/count и `TRUE`;
  replace → `true`, `*out_err == 0`, цель содержит `new`, hook ровно 1 раз
  с `MOVEFILE_DELAY_UNTIL_REBOOT`, путь внутри fixture-dir и содержит
  `app.exe.old-`, файл по записанному пути существует (delete был
  симулирован).
- `ReplaceExeIgnoresRebootDeleteScheduleFailure`: тот же fail, hook `FALSE`
  с `ERROR_ACCESS_DENIED`; replace → `true`, `*out_err == 0`, старый файл
  остаётся, hook 1 раз (ошибка hook не всплывает в результат обновления).
- `ReplaceExeDeletesOldWithoutScheduling`: обычный случай (файл не запущен
  — тест синтетический), reboot-hook считает вызовы; replace → `true`,
  `.old-*` отсутствует, hook не вызван, `*out_err == 0`.
- `ReplaceExeFailedSwapDoesNotScheduleRebootDelete`: move-hook валит второй
  rename (rollback проходит); reboot-hook не вызывается.
- `CleanupUpdateFilesDoesNotCallRebootDelete`: `win_file_cleanup_update_files`
  не вызывает reboot-hook (hook не установлен/счётчик 0).
- Существующие `ReplaceExe*`/`CleanupUpdateFiles*` сохраняют поведение.

Проверки:
- `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`;
- `MSYS_NO_PATHCONV=1 cmd /c test.bat win32` (и `test.bat fast` при желании);
- `MSYS_NO_PATHCONV=1 cmd /c gate.bat` (Debug-гейт конца этапа по
  `AGENTS.md`). `ReleaseStatic`-сборка/тесты — только по явному указанию
  пользователя (в этот проход не включаются).

## 5. VM live-приёмка (после unit-тестов и gate.bat)

Цель — проверить настоящий `MoveFileExW(..., MOVEFILE_DELAY_UNTIL_REBOOT)`
и удаление при полной перезагрузке, не юнит-тестом.

1. **Сборка искусственной 0.3.2 с фиксом:** temp-копия рабочего дерева
   (после коммита — `git archive HEAD` или копия), заменить только
   `project(bred4 VERSION 0.4.0 ...)` на `0.3.2` (не коммитить), собрать
   `ReleaseStatic` в temp, вернуть исходное дерево. Проверить
   `VersionInfo` = 0.3.2.
2. **VM:** чистый Hyper-V клон (по `vm-ui-test`/`tools/accept_vm`); положить
   exe в `C:\Program Files\Bred4` (или `Bred4ManualTest`) с правами
   администратора, чтобы обычный пользователь не мог удалять файлы.
3. **Апдейт:** предпочтительно реальный GitHub `v0.4.0` (подписанный
   манифест уже опубликован; в госте проверить доступ к `api.github.com`);
   если сети/прокси нет — использовать локальный HTTPS-стенд
   `tools/accept_vm/update_stand` с временной сборкой клиента под
   stand-ключ/URL (как `acceptance_update_stand_2026-12-25.md`). Запустить
   с `BRED4_LOG=info`, нажать `Help → Check for Updates…` → Update,
   одобрить UAC (в VM — `Alt+Y` через `Msvm_Keyboard`/`stand_matrix`).
4. **До перезагрузки:** проверить в госте (elevated)
   `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\PendingFileRenameOperations`
   (`REG_MULTI_SZ`): есть `\??\C:\Program Files\...\bred4.exe.old-*`;
   в логе `update: installed v0.4.0 (elevated)` и
   `update: scheduled reboot delete: ...`.
5. **Перезагрузка:** штатный полный `shutdown /r /t 0` внутри гостя (не
   Fast Startup/выключение и не принудительный reset); после загрузки
   проверить: `.old-*` отсутствует, `bred4.exe` 0.4.0, запись
   `PendingFileRenameOperations` для этого пути исчезла; запустить exe с
   `BRED4_LOG=info` и увидеть `update: on disk 0.4.0`.
6. **Остаточный кейс `v0.4.0 → первый фикс`:** зафиксировать в bug-доке
   как ограничение (старый v0.4.0 не планирует удаление); отдельный
   VM-прогон — только если понадобится промежуточный фикс-релиз.
7. Если VM-клон/сеть недоступны в текущем окружении — явно указать это в
   memo и оставить пункт открытым (не подменять юнит-тестом).

## 6. Порядок работ

1. Код + шавы + тесты (`win_file_io.{c,h}`, `tests/test_file_io_win32.c`).
2. `build.bat Debug`, `test.bat win32`.
3. `gate.bat` (Debug).
4. VM live-прогон (§5), фиксация результата/лога в memo/bug-доке.
5. Документация T20/PLAN/update-plan/plan_remaining/bug-док.
6. Финальная проверка diff/ограничений, запись в `memo/log-windows.md`,
   коммит (английское сообщение) и push; без нового тега.
