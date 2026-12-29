# Баг: `.old-*` не удаляется после elevated-обновления в защищённом каталоге

Дата: 2026-12-29.
Статус: исправлено 2026-12-29 (unit-тесты, `gate.bat` Debug, VM live-прогон
реального `MoveFileExW` + перезагрузка; см. «Исправление и проверка»).
Область: Windows-апдейтер (`win_update.c`, `win_file_io.c`, `win_elevate.c`),
требование T20 (`docs/REQUIREMENTS.md`).

## Симптом

После ручного обновления искусственной сборки `0.3.2` → `0.4.0` в
`C:\Program Files\Bred4ManualTest\` с подтверждением UAC в каталоге остаётся
старый бинарник:

```text
C:\Program Files\Bred4ManualTest\bred4.exe                     6 834 176 Б  0.4.0
C:\Program Files\Bred4ManualTest\bred4.exe.old-010a94524cac    6 774 272 Б  0.3.2
```

Сам апдейт при этом успешен: exe заменён, `VersionInfo` = `0.4.0`,
`Check for Updates… (restart required)` отработал, после перезапуска
приложение работает уже как 0.4.0. Не удаляется только временный `.old-*`.

## Условия воспроизведения

1. Целевой каталог exe недоступен обычному пользователю на запись/удаление
   (`C:\Program Files\Bred4ManualTest\`, ACL: `Users` только
   `ReadAndExecute`).
2. Запущена версия с апдейтером (`Release`/`ReleaseStatic`), установленная
   в этот каталог (например, искусственная `0.3.2` из текущего кода).
3. `Help → Check for Updates…` → найден подписанный `v0.4.0` → Update →
   UAC принят → установка прошла как `elevated`.
4. Закрыть приложение и запустить обновлённый `bred4.exe` ещё раз.

В каталоге, доступном пользователю на запись (например, temp-прогон
`C:\Users\admin\AppData\Local\Temp\bred4-update-test\`), `.old-*` штатно
удаляется следующим стартом. Проблема проявляется только в защищённом
каталоге.

## Подтверждение из лога

`C:\Users\admin\AppData\Local\Bred4\bred4_dbg.log` (запуск с
`BRED4_LOG=info`), успешная UAC-ветка:

```text
18:08:42.338 INF update: on disk 0.3.2
18:08:53.782 INF update: check started
18:08:55.956 INF update: manifest v0.4.0 verified
18:08:56.009 INF update: v0.4.0 available
18:09:01.687 INF elevate: wait shown ...
18:09:09.955 INF elevate: wait done ...
18:09:09.956 INF update: installed v0.4.0 (elevated)
18:09:09.956 INF update: installed 0.4.0, restart required
18:09:15.547 INF close: exiting
18:09:22.366 INF update: on disk 0.4.0
```

После перезапуска `bred4.exe.old-010a94524cac` остался на диске.

## Причина

- `win_file_replace_exe` (`src/platform/win32/win_file_io.c`) под
  `<path>.update.lock` переименовывает текущий exe в
  `<path>.old-<suffix>` (`:252`), ставит новый (`:257`) и делает
  `DeleteFileW(old_path)` (`:276`) как best effort. В момент установки
  старый процесс ещё жив, поэтому Windows не даёт удалить запущенный образ.
- На следующем старте `win_update_startup` (`win_update.c:1062`) вызывает
  `win_file_cleanup_update_files(self)`. Тот создаёт
  `<path>.update.lock`, делает `update_sweep_unlocked` →
  `sweep_kind(path, L"old", false)` (`win_file_io.c:137`) и пытается удалить
  `bred4.exe.old-*`.
- Следующий старт — уже обычный незапущенный от администратора процесс.
  В `Program Files` ACL не даёт ему `DELETE` на файл/каталог, поэтому
  `DeleteFileW` в `sweep_kind` не срабатывает; ошибка нигде не логируется и
  не повторяется.
- Следующее успешное **elevated**-обновление (или ручной запуск с правами)
  снова проходит `update_sweep_unlocked` под админскими правами и может
  удалить старый файл, но до этого `.old-*` остаётся в каталоге
  неограниченно долго.

## Ожидаемое поведение

Для пользовательского каталога `.old-*` убирается следующим стартом
(`win_file_cleanup_update_files`). Для защищённого каталога (`Program Files`
и т.п.) — elevated-установка планирует удаление при перезагрузке
(`MoveFileExW(old_path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)`) после неудачного
`DeleteFileW`, а sweep `*.old-*` на следующем elevated-обновлении остаётся
страховкой; Fast Startup («Завершение работы» с гибридной загрузкой) может
отложить удаление до полной перезагрузки/холодного старта. Контракт T20
обновлён.

Ограничение: фикс исполняется в старом/запущенном exe (именно он делает
swap/elevated-ребёнка). Переход с уже выпущенного `v0.4.0` на первый релиз с
фиксом выполнит старый код и оставит один `.old-*` до следующего
elevated-обновления; для сборок с фиксом (искусственная 0.3.2 → 0.4.0 в VM)
механизм подтверждён.

## Влияние

- В защищённом каталоге остаётся лишний исполняемый файл предыдущей версии
  (≈6.7 МБ) с устаревшим кодом; он не запускается, но занимает место и
  может смутить при разборе каталога установки.
- Лог не сообщает о неудачной очистке — проблема недиагностируема без
  ручной проверки каталога.
- На сам факт обновления, подпись и работу новой версии не влияет.

## Исправление и проверка

**Код.** `win_file_replace_exe` после swap при неудачном `DeleteFileW(old_path)`
best-effort вызывает `MoveFileExW(old_path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)`
через `schedule_reboot_delete`; успех — `WIN_LOG_INFO`, ошибка — `WIN_LOG_DEBUG`;
`*out_err`/результат обновления не меняются. Имена `.old-<suffix>`/`.new-<suffix>`,
lock-файл и sweep не менялись; тестовые швы —
`win_file_debug_set_old_delete_fail`/`win_file_debug_set_reboot_delete_hook`.

**Тесты.** `test_file_io_win32`: `ReplaceExeSchedulesRebootDeleteWhenOldLocked`,
`ReplaceExeIgnoresRebootDeleteScheduleFailure`,
`ReplaceExeDeletesOldWithoutScheduling`,
`ReplaceExeFailedSwapDoesNotScheduleRebootDelete`,
`CleanupUpdateFilesDoesNotCallRebootDelete`; `test.bat win32` — 31/31,
`gate.bat` Debug — 85/85 + perf 6/6.

**VM live-прогон 29.12** (Hyper-V клон `updfix-20261229-200028-01`, локальный
HTTPS-стенд с подписанным v0.4.0; искусственная 0.3.2 с фиксом в
`C:\Program Files\Bred4`, UAC одобрен через `Msvm_Keyboard`):
`update: manifest v0.4.0 verified` → `installed v0.4.0 (elevated)` →
`restart required`; до перезагрузки в `PendingFileRenameOperations`:
`*1\??\C:\Program Files\Bred4\bred4.exe.old-000bbbb910d4`; после штатного
полного `shutdown /r`: `.old-*` отсутствует, `PendingFileRenameOperations`
для Bred4 нет, `bred4.exe` 0.4.0, повторный запуск — `update: on disk 0.4.0`.
INFO-строка elevated-ребёнка в общий `bred4_dbg.log` не попала (лог
elevated-процесса в этот файл не пишется), но запись в реестре подтверждает
планирование. Клон после прогона удалён.

Направления фикса закрыты выбранным вариантом (`MOVEFILE_DELAY_UNTIL_REBOOT`);
ACL/перенос в user-каталог и rewrite `staged`/`previous` отклонены в грилинге.
