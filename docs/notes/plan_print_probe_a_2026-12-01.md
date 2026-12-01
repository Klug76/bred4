# План Probe A: D2D/XPS-печать на Microsoft Print to PDF

Дата: 2026-12-01. Контекст — `plan_print_probes_2026-12-01.md` v3 §5.
Цель: доказать базовый pipeline (D2D command list → print package target →
`ID2D1PrintControl` → PDF) и собрать числа для production-дизайна, не трогая
код bred4.

**Не-цели:** реальный принтер (нет на стенде; тестер позже), WinRT UI
(Probe B), интеграция реального row/glyph engine (срез A5, production), mac,
сетка глифов (probe рисует plain `DrawText` — сетка это тема A5).

## 1. Стенд

- Машина разработчика: Windows 11 23H2 (build 22631), VS 18 Community
  (`cl` через `vcvarsall x64`), Microsoft Print to PDF установлен.
- Каталог `temp/print_probe1/` (gitignored вместе с `temp/`), не входит в
  CMake и гейт; артефакты в `temp/print_probe1/out/`.
- Запуск из cmd; из Git Bash — с `MSYS_NO_PATHCONV=1` и удвоенными
  слэш-флагами (`dumpbin //imports`); каждая команда перед запуском
  эхается в чат (правила проекта).

## 2. Проект

- `probe.cpp` — один TU, C++, ~800–1200 строк; стадии выбираются argv:
  `--a0`, `--a1`, `--a2 [--pages N] [--cancel-after-ms M] [--xps]`,
  `--copies N --range first-last` (модификаторы A1/A2).
- `build_probe.bat` в каталоге пробы: `vcvarsall x64` →
  `cl /nologo /EHsc /MD /W4 /utf-8 -D_WIN32_WINNT=0x0A00 probe.cpp
  /Fe:probe.exe` + `d2d1.lib dwrite.lib d3d11.lib dxgi.lib
  windowscodecs.lib ole32.lib prntvpt.lib comdlg32.lib user32.lib gdi32.lib`.
  `/W4` без `/WX` (проба не в гейте), `_WIN32_WINNT=0x0A00` — пробе можно;
  production-обёртка будет компилироваться иначе (см. A3).
- Лог `out/probe.log`: каждый шаг с HRESULT, QPC-миллисекунды, flush после
  строки; PNG/PDF/XPS — в `out/`.

## 3. Стадия A0 — command list без диалогов и печати

Шаги:

1. `D3D11CreateDevice` (BGRA, hardware → WARP fallback) → `IDXGIDevice` →
   `D2D1CreateFactory(ID2D1Factory1)` → `CreateDevice` →
   `CreateDeviceContext`; `DWriteCreateFactory`; WIC factory.
2. Command list: `SetTarget(cl)` → `BeginDraw` → A4 794×1123 DIP
   (210×297 мм = 793.7×1122.5): белая заливка, рамка по page rect, вторая
   рамка по «imageable-эмуляции» (page − 96 DIP с каждой стороны — только
   визуальный ориентир), ~40 строк текста Consolas 10 pt через
   `DrawTextW`/`IDWriteTextLayout` (ASCII + кириллица + `你好` + табы),
   footer `1 / 1` по центру нижней полосы → `EndDraw` → `Close`.
3. Replay: `DrawImage(cl)` в WIC-bitmap 794×1123 @96 и второй раз @192
   (масштаб) → PNG `out/a0.png`, `out/a0_2x.png`.
4. Повторный replay того же command list → PNG побайтово сравнить с первым.

Меряем: QPC создания device, записи cl, replay, PNG; корректность рамок и
текста глазами.

**Go/no-go A0:** оба PNG записаны; рамки/текст/footer на месте; повторный
replay байт-в-байт; лог без ошибок. Фейл D3D11/WARP — блокер всего
pipeline, разбираем до A1.

## 4. Стадия A1 — PrintDlgEx → PrintTicket → package target → PDF

Шаги:

1. `CoInitializeEx(STA)`; окно-родитель (скрытое). `PrintDlgExW`:
   `PD_RETURNDC` (DC нужен только для метрик) `| PD_NOSELECTION |
   PD_USEDEVMODECOPIESANDCOLLATE`, `nMinPage=1`, `nMaxPage=3`. Пользователь
   выбирает Microsoft Print to PDF.
2. Из результата: `hDevNames` → имя принтера; `hDevMode` → `dmOrientation`,
   `dmPaperLength/dmPaperWidth` (0.1 мм), `dmCopies`; printer DC →
   `GetDeviceCaps(PHYSICALWIDTH/PHYSICALHEIGHT, HORZRES/VERTRES,
   PHYSICALOFFSETX/Y)` → лог imageable/origin этого принтера (для
   PDF-принтера ожидаем полный лист) → `DeleteDC`.
3. Page size в DIP: `dmPaperLength/254*96` и т.п. (образец Microsoft);
   ориентация из DEVMODE.
4. `PTOpenProvider(printer, 1)` → `PTConvertDevModeToPrintTicket(job
   scope)` → `PTCloseProvider`; `ticket->Seek(0)`.
5. `CoCreateInstance(CLSID_PrintDocumentPackageTargetFactory)` →
   `CreateDocumentPackageTargetForPrintJob(printer, L"bred4 print probe",
   NULL, ticket, &target)`.
6. `d2dDevice->CreatePrintControl(wic, target, &props{fontSubset=DEFAULT,
   rasterDpi=300, colorSpace=sRGB}, &pc)`; контрольный прогон с `nullptr`
   props — сравнить результат.
7. Страницы (по выбранному диапазону, default 3): command list → рамка по
   imageable из DC-метрик, текст, footer `N / 3` → `Close` →
   `pc->AddPage(cl, pageSizeDIP, nullptr)`. QPC вокруг каждого `AddPage`.
8. `pc->Close()` с QPC; `DeleteDC`-контроль; лог полного пути PDF (Save As
   показывает драйвер — путь выбираем руками в диалоге).

Проверки PDF (после прогона): файл существует и > 0; число страниц ==
ожидаемому; размер страницы == DEVMODE ±0.5 мм; ориентация верна; текст
выделяется (открыть в Edge/reader руками — отметить в отчёте, не растр ли);
сравнить визуально с A0-геометрией.

**Go/no-go A1:** вся цепочка S_OK; PDF валиден; page size совпал; текст не
растр. Фейл шагов 4–5 на PDF-принтере — блокер базового пути: пересмотр
(GDI/EMF fallback или альтернативы) до любых фронтендов.

## 5. Стадия A2 — отмена, копии, диапазон, XPS-стрим

Шаги:

1. Длинный job `--pages 100`: p95/max `AddPage`, полное время, `Close`.
   Пороги плана: p95 `AddPage` ≤ 250 мс, `Close`(100) ≤ 5 с; превышение —
   не блокер, фиксируем в отчёте (влияние на UI-поток).
2. Отмена, два режима:
   - **(a) watchdog-поток** `target->Cancel()` после `--cancel-after-ms`
     (default 3000): зафиксировать HRESULT (риск `RPC_E_WRONG_THREAD` на
     STA), поведение `AddPage`/`Close` (ошибка? тихое завершение? блок?),
     появился ли частичный PDF.
   - **(b) отмена между страницами на UI-потоке**: после каждого `AddPage`
     проверяем флаг → `Cancel()`. Это гарантированный production-путь;
     измерить видимое время отмены (порог ≤ 2 с).
3. Копии/диапазон: `PrintDlgEx` с `nCopies=2`, диапазон 2–3 → PDF:
   сколько страниц реально, дублирует ли драйвер копии (у PDF-принтера
   поведение может отличаться) — залогировать фактическое.
4. `--xps`: `jobOutputStream = IStream` (HGLOBAL) вместо NULL →
   `out/job.xps`; проверить magic `PK`, размер; зафиксировать, что это XPS,
   не PDF (для тестов/эталонов, в v1 не продукт).

**Go/no-go A2:** отмена работает хотя бы путём (b); числа записаны;
поведение копий/диапазона документировано; XPS-стрим валиден или честно
зафиксирован как нерабочий.

## 6. Стадия A3 — совместимость загрузки

1. `dumpbin //imports probe.exe` → полный список; отметить Win8+-only:
   ожидаем `prntvpt.dll` (сам — XP+, безопасен) и отсутствие новых
   статических импортов от `documenttarget` — фабрика активируется через
   `CoCreateInstance` по GUID, DLL подключается динамически (проверить по
   импорту).
2. Вывод для production: bred4 должен загружаться на Win7 при выключенной
   печати — если какие-то Win8+-импорты всё же статические, описать
   runtime-проб (LoadLibrary/QI по образцу D3D-бэкенда M8).
3. Отметить: probe компилирован с `0x0A00`; production TU печатной обёртки
   будет компилироваться с Win10-дефайнами по образцу `win_d2d_wrap.cpp`,
   поведение — runtime-пробами.

**Go/no-go A3:** список Win8+-импортов probe исчерпан и объяснён; для
bred4 сформулирован Win7-safe путь (статических импортов, ломающих загрузку,
нет или они изолированы).

## 7. Артефакты и отчёт

- Артефакты: `out/probe.log`, `out/a0.png`, `out/a0_2x.png`, PDF,
  `out/job.xps`, текст `dumpbin /imports`.
- Отчёт `docs/notes/print_probe_a_2026-12-01.md`: матрица
  «проверка → результат → вывод», таблица таймингов (AddPage p95/max,
  Close, cancel), go/no-go по каждой стадии, список Win8+-импортов,
  выводы для production (runtime-проба, отмена, threading-намёки для B),
  явное разделение «локально подтверждено» vs «отложено до тестера с
  принтером» (hardware margins, origin, v3/v4-драйверы).
- Проба не коммитится; коммитится только отчёт.

## 8. Порядок работы

1. `build_probe.bat` + `probe.cpp` (только A0) → сборка → `--a0` → сверка
   PNG и лога.
2. Дописать A1 → `--a1` (открывается `PrintDlgEx` и Save As драйвера; путь
   PDF выбираем руками) → сверка PDF.
3. Дописать A2 → прогоны `--a2 --pages 100`, отмена (a)/(b), `--copies`,
   `--range`, `--xps`.
4. A3: `dumpbin //imports probe.exe`, разбор.
5. Отчёт; коммит отчёта.

## 9. Риски пробы

- `PD_RETURNDC` на PDF-принтере может не дать DC — тогда метрики берём
  только из DEVMODE, отмечаем в отчёте.
- `Cancel()` из watchdog-потока на STA-объекте — возможен
  `RPC_E_WRONG_THREAD`; путь (b) обязателен, (a) — разведка.
- Save As у PDF-драйвера выбирает пользователь — автопроверка ограничена;
  фиксируем путь в диалоге и логируем.
- `PTConvertDevModeToPrintTicket` может не найти принтер (сетевой/имя) —
  лог + повтор с локальным именем.
- Hardware D3D11 нестабилен для печати → WARP fallback заложен сразу.
- `CreatePrintControl` с `nullptr` props может дать другие дефолты — оба
  прогона обязательны, фиксируем разницу.
