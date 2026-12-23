# Приёмка: Windows autosave/recovery (S10, Hyper-V)

Дата: 2026-12-23. Сборка: `DebugStatic` (static CRT, чистая VM).
Стенд: `tools/accept_vm`, golden `win11-24h2`, клон
`bred4win32-20261219-153927-01` (reuse). Команда:

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools/accept_vm/run-acceptance.ps1 -Mode smoke -Scenarios S10 -Config DebugStatic
```

Артефакты: `C:\HyperV\WinRT\projects\bred4win32\results\bred4win32-20261219-153927-01\20261223-200428\`
(`result.json`, `bred4_dbg.log`, `screens/`). Прогон на финальном бинаре —
**PASS, 24/24 шагов**; предварительный прогон до последней правки
(`20261223-200255`) — тоже PASS 24/24.

## Что проверено

| Шаг | Результат |
|---|---|
| s10a-start/pane/dirty | приложение открыло `s10.txt`, набор дал `*` в заголовке |
| s10a-container | через ~3 с появился `rec-*.brd` (periodic snapshot) |
| s10a-restored | после `Stop-Process -Force` и перезапуска — `*C:\testshare\apps\s10.txt (recovered) - Bred4 0.3.2`, тост `Restored unsaved changes from 8:03 AM: …` |
| s10a-log-restored | `recovery: restored … (2 lines, claim …)` |
| s10a-saved | Save убрал и `*`, и `(recovered)` |
| s10a-text | на диске `xbase line` — введённый символ сохранён |
| s10a-close | exit=0 |
| s10b-clean/dropped | Ctrl+Z до clean → тик удалил контейнер (`recovery: dropped`) |
| s10b-no-restore | kill → перезапуск без маркера `(recovered)` |
| s10c-discarded/no-container/no-restore | набор → сразу Close → Don't Save (дебаунс не истёк) → контейнера нет, после kill восстановления нет (фикс «forget при пустом имени») |
| s10d-container | A (dirty) держит живой контейнер |
| s10d-b-start | B без аргументов стартует с `NoName - Bred4 0.3.2`, без `(recovered)` |
| s10d-log-skip | `recovery: skipped live container` (named mutex виден второму процессу) |
| s10d-a-writes | mtime контейнера A растёт, пока A печатает (16:05:10 → 16:05:16) |

Скриншоты: `s10a-container.png`, `s10a-restored.png`,
`s10d-two-instances.png` (в артефактах). На `s10a-restored` видны
`*… (recovered)` в заголовке, тост со временем и восстановленный текст.

## Лог

```
recovery: wrote ...\rec-9124-...-0.brd (58 bytes)
recovery: claimed ...\rec-9124-...-0.brd.1048.claim
recovery: restored C:\testshare\apps\s10.txt (2 lines, claim ...)
recovery: dropped ...\rec-9124-...-0.brd
flo exit: 0 live blocks, 0 bytes
recovery: skipped live container: ...\rec-8296-...-0.brd
recovery: wrote ...\rec-8296-...-0.brd (59 bytes)
flo exit: 0 (5 раз за прогон)
```

`LEAK` в логе — 0 вхождений. Приложение закрывалось штатно (exit=0) во всех
кейсах, кроме намеренных `Stop-Process -Force`.

## Замечания

- Время в тосте — локальное время гостя (08:03), совпадает с логом;
  таскбар на скриншоте показывает другое время из-за TZ/часов VM — к коду
  отношения не имеет.
- `skipped live container` логируется дважды на старт B: restore-loop и
  последующий fan-out сканируют каталог независимо; поведение корректное,
  лог можно считать шумным (INFO, только при живом контейнере).
