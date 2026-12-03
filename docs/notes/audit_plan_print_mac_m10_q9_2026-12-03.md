# Аудит плана M10 (Q9 lifecycle)

Дата: 2026-12-03. Объект: `plan_print_mac_m10_q9_2026-12-03.md`.
Проверено по `AppController`/`PrintController`, M0/M6-наблюдениям.

## Вердикт

**GO.** Кейсы безопасны: `abort()` только логирует, job/view не
освобождаются до didRun; painter читает клон, не `session.doc`.
Единственная неопределённость — реально ли sheet блокирует Quit/Close;
это и проверяем.

## Проверено

- `applicationShouldTerminate`: `printController.abort()` → quit reason →
  `confirmDestructiveAction` → terminate; при session-ending reason —
  flush recovery + `terminateNow` без диалога.
- `abort()` = `guard active != nil` + `MacLog.event("print: abort
  requested")`; `active` не чистится, `PrintJob.destroy` только в
  `printOperationDidRun`.
- `PrintJob` layouts — клоны с собственным пулом; `PrintView`/painter
  не читают `MacSession.doc`; `session.displayName` скопирован в
  `jobTitle`.
- File-пункты при открытой sheet в M6/M8 были disabled (Open/Reload/
  Close/Page Setup/Print); app-menu Quit в AX-дереве присутствует, его
  enabled не проверялся — кейс 1.
- Red close button в AX может не экспонироваться (в M6 был только
  zoom-button); если AX-кнопки нет — координатный клик по левому
  верхнему кружку (визуальный fallback), окно/позиция известны.
- `flo exit` логирует только пул сессии; job-пул при аварийном выходе
  может не освободиться — допустимо до exit; проверяем отсутствие
  крэша/UAF, не «0 live blocks» для job.
- Cancel панели уже проверен (M0/M6): app жив, повторный Print
  работает.

## Уточнения

1. Если Quit disabled — зафиксировать и не форсировать; Q9 закрыт как
   «sheet блокирует quit».
2. Если Quit завершает app — проверить unified log: `abort requested`,
   отсутствие crash report, процесс исчез; `flo exit` может быть 0
   (сессия) — job не считается.
3. Red button: сначала AX; если нет — координатный клик, затем
   наблюдение (app жив/окно закрыто). Не закрывать app насильно.
4. Reload/Open — только чтение enabled-состояния (клик не нужен).
