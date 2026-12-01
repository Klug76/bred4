# План Probe A2: длинный job, отмена, копии/диапазон, XPS-стрим

Дата: 2026-12-01. Контекст: `plan_print_probes_2026-12-01.md` v3 §5,
`plan_print_probe_a_2026-12-01.md` §5, результаты A0/A1
(`memo/facts-windows.md`, `memo/log-windows.md`). Стенд и проба —
`E:\cpp\work\print_probe1` (вне git). A1 подтвердил базовую цепочку
`PrintDlgExW` → `DEVMODEW` → `PTConvertDevModeToPrintTicket(kPTJobScope)` →
`CreateDocumentPackageTargetForPrintJob` → `CreatePrintControl` →
`AddPage`/`Close` на Microsoft Print to PDF.

**Цель A2:** (1) измерить длинный job (p50/p95/max `AddPage`, `Close`);
(2) доказать отмену хотя бы одним путём и зафиксировать поведение второго;
(3) задокументировать фактическое поведение copies/page range у PDF-принтера;
(4) проверить XPS-вывод через `jobOutputStream`.

**Не-цели:** реальный принтер, WinRT UI (Probe B), production-интеграция
(A5), mac/tty, preview.

## 0. Общие изменения пробы

- **Родительское окно — видимое и пустое.** Вместо скрытого owner:
  top-level `WS_OVERLAPPEDWINDOW` 480×320, заголовок `bred4 print probe`,
  фон `COLOR_WINDOW`, `ShowWindow(SW_SHOW)` + `UpdateWindow` +
  `SetForegroundWindow` до `PrintDlgEx`, `DestroyWindow` в конце; лог
  `parent window shown`. Причина: со скрытым owner окно печати Win11
  (`ApplicationFrameWindow` в explorer.exe) не находится ни в Alt+Tab, ни
  на taskbar; пустое окно даёт приложению запись там и делает прогон
  наблюдаемым. Изменение уже внесено в `probe.cpp` и собирается; A1-регрессия
  обязательна (см. §6).
- **Рефакторинг:** `run_a1` → общий `run_print_job(const JobOptions&)`;
  A1 = `{pages=3, без модификаторов}`. `JobOptions`: `pages`, `copies`,
  `rangeFirst/rangeLast + hasRange`, `cancelAfterMs`, `cancelAfterPage`,
  `cancelDirect`, `xps`, `nullProps`.
- **CLI:** `--a2 [--pages N] [--copies N] [--range F-L]
  [--cancel-after-ms M] [--cancel-after-page N] [--cancel-direct] [--xps]
  [--nullprops]`. Дефолты: pages=100, copies=1, range нет, отмены нет.
  Валидация: 1 ≤ F ≤ L ≤ pages, cancelAfterPage ≤ pages, M ≥ 0.
- `docPages = N`: footer `pageNo / N` (абсолютный номер), `nMaxPage=N`,
  диапазон по умолчанию 1..N.
- **Тайминги:** QPC вокруг каждого `AddPage` → вектор; p50/p95/max; QPC
  `Close` и полного job; построчный лог `page k/N: record … AddPage … hr`.
- Имена артефактов PDF задаёт автор в Save As; в логе — подсказка:
  `out\a2_100.pdf`, `out\a2_cancel.pdf`, `out\a2_copies.pdf`,
  `out\a2_range.pdf`.

## 1. Длинный job (`--a2 --pages 100`)

Шаги: `PrintDlgEx` (`nMaxPage=100`, All pages) → 100 command list (footer
`k / 100`) → `AddPage` без пауз → `Close`.

Проверки: `pdfinfo` = 100 страниц; page size == DEVMODE ±0.5 мм;
выборочно `pdftotext`/`pdfimages` (текст векторный); p50/p95/max `AddPage`;
`Close(100)`. Пороги плана: p95 `AddPage` ≤ 250 мс, `Close(100)` ≤ 5 с;
превышение — не блокер, фиксируем влияние на UI-поток.

Ожидание по A1: первая `AddPage` ~88 мс (старт job), остальные ~2.6 мс → весь
job ~0.4 с, доминирует `Close` (653–655 мс на 3 страницах).

## 2. Отмена

Механизм: `std::thread`-сторож (`<thread>`, `<atomic>`) и главный поток.

- `--cancel-after-ms M` — сторож ждёт M мс и либо ставит atomic-флаг
  «cancel requested» (по умолчанию → отменяет главный поток между
  страницами), либо при `--cancel-direct` сам вызывает `target->Cancel()`.
- `--cancel-after-page N` — главный поток после `AddPage` №N вызывает
  `Cancel()` сам; N=0 — отмена до первой `AddPage`.
- Если заданы оба триггера — срабатывает первый; в лог: кто сработал и когда.

### 2a. Watchdog-поток (`--cancel-after-ms M --cancel-direct`) — разведка

- Сторож вызывает `IPrintDocumentPackageTarget::Cancel()` из не-STA потока:
  зафиксировать HRESULT (`S_OK`, `RPC_E_WRONG_THREAD`, `RPC_E_DISCONNECTED`),
  не блокируется ли вызов, что происходит с `AddPage`/`Close` (hr, время,
  блок).
- Проверить частичный PDF: существует/размер/`pdfinfo` (или job исчез).
- Время от возврата `Cancel()` до выхода цикла/`Close` — латентность.
- Второй вариант без `--cancel-direct`: сторож только ставит флаг; отмена
  идёт на главном потоке (путь b), M задаёт задержку.

### 2b. Главный поток (`--cancel-after-page N`) — гарантированный путь

- После `AddPage` №N: `Cancel()` + QPC; цикл останавливается; далее
  пробуем `Close()` и фиксируем hr/время; смотрим частичный PDF.
- Порог: видимая отмена ≤ 2 с (от `Cancel()` до остановки job).
- N=0: `Cancel()` до первой `AddPage`, затем одна `AddPage` — ожидаем
  ошибку/тихий отказ; покрывает «отмена до старта».
- Это production-путь; 2a — только разведка поведения STA.

## 3. Копии и диапазон (`--copies N --range F-L`)

В `PrintDlgEx` на вход: `nCopies=N`, `Flags |= PD_PAGENUMS`, `nPageRanges=1`,
`lpPageRanges={F,L}`, `nMinPage=1`, `nMaxPage=pages`,
`PD_USEDEVMODECOPIESANDCOLLATE`. Логировать возвращённые `pd.nCopies`,
`pd.nPageRanges`, `pd.lpPageRanges`, `DEVMODE.dmCopies`, `DM_COLLATE`,
`PD_PAGENUMS` — Win11-диалог может перезаписать входные значения.

Прогоны:
1. `--pages 3 --range 2-3` → ожидаем 2 страницы в PDF (footer `2 / 3`,
   `3 / 3`).
2. `--pages 3 --range 2-3 --copies 2` → сколько страниц реально (2? 4?);
   дублирует ли драйвер копии.
3. `--pages 3 --copies 2` → поведение копий без диапазона.

Результат — «фактическое поведение задокументировано», не pass/fail:
у PDF-принтера свои правила, реальный принтер — чек-лист тестера.
Проверки: `pdfinfo` pages, порядок/номера страниц, визуально первая/последняя.

## 4. XPS-стрим (`--xps`)

- В `CreateDocumentPackageTargetForPrintJob` вместо NULL передать `IStream`
  (`CreateStreamOnHGlobal(nullptr, TRUE)`); принтер остаётся источником
  тикета, Save As не появляется.
- После `Close`: `Seek(0)`, сохранить `out/job.xps`; проверить magic
  `PK\x03\x04` (OPC/ZIP), размер > 0; отметить, что это XPS, не PDF
  (для тестов/эталонов, в v1 не продукт).
- Дополнительно `--xps --cancel-after-page N`: есть ли частичный пакет,
  валиден ли ZIP.
- Go/no-go: XPS валиден или честно зафиксирован как нерабочий.

## 5. Артефакты и отчёт

- `out/probe.log` (все прогоны); PDF: `a2_100.pdf`, `a2_cancel*.pdf`,
  `a2_copies.pdf`, `a2_range.pdf`; `out/job.xps`; `a1_ticket.xml`
  (соответствует последнему job).
- В отчёт `docs/notes/print_probe_a_2026-12-01.md` — матрица
  «прогон → ожидание → факт → вывод», таблица таймингов (p50/p95/max
  `AddPage`, `Close`, латентность отмены), поведение copies/range, XPS.
- Проба не коммитится; план/отчёт — да.

## 6. Порядок работ

1. Видимое родительское окно + рефакторинг `run_print_job` + парсер A2 —
   сборка; **регрессия A1** (3 страницы, PDF как раньше): цепочка не
   изменилась.
2. `--a2 --pages 100` → PDF, числа p50/p95/max/Close.
3. `--a2 --pages 100 --cancel-after-page 10` (путь b) → hr/латентность/
   частичный PDF; затем `--cancel-after-ms 100 --cancel-direct` (путь a) →
   hr/поведение; pages/M при необходимости подобрать по фактической скорости.
4. `--a2 --pages 3 --range 2-3`, варианты с `--copies 2` → страницы/логи.
5. `--a2 --xps`; `--a2 --xps --cancel-after-page 1`.
6. Отчёт, факты/журнал.

## 7. Go/no-go A2

Отмена работает хотя бы путём (b) (латентность ≤ 2 с, HRESULT зафиксирован);
числа длинного job записаны; поведение копий/диапазона документировано; XPS
валиден или отказ зафиксирован. Пороги p95 `AddPage`/`Close` — ориентиры:
превышение фиксируется, не блокирует.

## 8. Риски

- `Cancel()` из чужого потока на STA-объекте — `RPC_E_WRONG_THREAD`,
  зависание или тихий отказ; путь (b) обязателен, 2a — разведка.
- `Close()` блокирует и не качает очередь сообщений — видимое окно может
  «не отвечать» это время (для пробы допустимо; в лог — время `Close`).
- 100 страниц при ~2.6 мс/страницу дают job ~0.4 с: отмена по времени M
  должна попадать внутрь job, иначе сработает после `Close`; поэтому
  детерминированный `--cancel-after-page` — основной, M — вспомогательный.
- Win11 modern dialog может игнорировать входные `nCopies`/`nPageRanges` —
  фиксируем фактические значения; диапазон может выбирать автор в UI.
- Порт `FILE:`/`PORTPROMPT:` и галка «Print to file» влияют на Save As;
  XPS-путь идёт без диалога.
- Частичный PDF при отмене может отсутствовать или быть невалидным — это
  результат, не фейл.
- Видимое окно-owner может перехватить фокус: показываем до `PrintDlgEx`,
  в лог — HRESULT `SetForegroundWindow`/кто foreground при необходимости.
