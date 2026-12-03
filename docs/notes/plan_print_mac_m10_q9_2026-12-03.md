# План M10: Q9 — lifecycle при открытой панели печати — СДЕЛАНО 03.12

Результат: sheet блокирует Quit/Close; File-пункты замены сессии
заблокированы guard'ом в `validateMenuItem`; Cancel/повторный Print
штатные; `flo exit: 0`. Отчёт — `q9_mac_2026-12-03.md`.

Дата: 2026-12-03. База: `plan_print_mac_2026-12-03.md` Q9/§3.6,
`print_probe_mac_2026-12-03.md` (⌘Q/⌘W пробой не доставились), M3
`PrintController` (`abort()` — лог, teardown в didRun).

## 1. Цель

Проверить на живом app, что при открытой print sheet:
- File → Open/Reload/Close недоступны (sheet window-modal);
- app-menu Quit либо disabled, либо штатно завершает без UAF/крэша;
- закрытие окна (red button) блокируется sheet;
- Cancel панели возвращает редактор, повторный Print работает.

## 2. Ожидаемое поведение

- `PrintController.abort()` вызывается из `applicationShouldTerminate`,
  `install`, `closeSession`; освобождает только didRun.
- Layout-клон независим от `MacSession.doc`; painter читает только
  layout, `displayName` захвачен строкой — UAF при quit нет.
- Если Quit с активной sheet проходит, `applicationWillTerminate` →
  `closeSession` закрывает doc/pool, а job остаётся до процесса; утечка
  до exit допустима (M3), но `flo exit: 0` должен подтвердить, что
  пулы освобождены (job.destroy в didRun или процесс).
- Close окна sheet блокирует (M0), red button может быть недоступен.

## 3. Кейсы (GUI)

1. Открыть Print → проверить enabled File-пунктов (Open/Reload/Close/
   Page Setup/Print) и app-menu Quit.
2. Нажать Quit: ожидание — либо disabled, либо app завершается; лог
   `print: abort requested`, `print: done success=false` (или отсутствие
   done), `flo exit: N`; крэша/UAF нет.
3. Перезапуск: открыть Print → red close button; ожидание — sheet
   блокирует/кнопка disabled; app жив.
4. Cancel панели → повторный Print; редактор без изменений.
5. Reload/Open при открытой панели — disabled (AX).

## 4. Реализация/гейт

Только GUI-проба (нужно разрешение на запуск app); кодовых изменений
нет, если не найден дефект. При дефекте — отдельный фикс с Debug/Asan
гейтом. Отчёт — `q9_mac_2026-12-03.md`, обновление §3.6/§9.
