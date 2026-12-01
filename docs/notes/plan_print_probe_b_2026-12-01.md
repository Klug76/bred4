# План Probe B: WinRT print UI из unpackaged Win32-exe

Дата: 2026-12-01. Контекст — `plan_print_probes_2026-12-01.md` v3 §6/§8,
отчёт Probe A `print_probe_a_2026-12-01.md` (A0–A3, GO). Цель: доказать
или опровергнуть жизнеспособность frontend B (системный WinRT print UI)
из обычного unpackaged exe и собрать числа/факты для решения A/B по
критериям v3 §8. Probe A остаётся запасным frontend — его база доказана.

**Не-цели:** реальный принтер (тестер позже), интеграция реального
renderer (A5), mac slice, автотесты (проба интерактивна), XPS-продукт.

## 0. Стенд и проект

- Тот же стенд (Win11 23H2, VS 18 Community, Microsoft Print to PDF;
  принтер по умолчанию — Adobe PDF: в системном UI выбираем MS Print to
  PDF, как в A1).
- Каталог `E:\cpp\work\print_probe2` (вне git, как probe1; в v3 был
  `temp/print_probe2` — фактическое место probe1 победило). Артефакты в
  `out/`.
- `probe.cpp` — один TU; `build_probe2.bat`: `vcvarsall x64` →
  `cl /nologo /EHsc /MD /W4 /utf-8 -D_WIN32_WINNT=0x0A00 probe.cpp
  /Fe:probe2.exe`, libs `runtimeobject.lib` (RoGetActivationFactory) +
  `ole32 d2d1 dwrite d3d11 windowscodecs user32 gdi32`. WinRT ABI без
  C++/WinRT projection — WRL (`wrl/client.h`, `Wrappers`, `Callback`),
  как в probe1.
- Renderer-минимум из A0 **копируется** (D3D11 device → `ID2D1Factory1` →
  device context, command list с текстом/рамкой/footer), не линкуется из
  probe1.
- Окно: видимое 480×320 (урок A2 — discoverability системного UI), STA
  (`RoInitialize(RO_INIT_SINGLETHREADED)`), обычный message loop.
  Async-завершения — только подпиской `Completed`: блокирующее ожидание
  на UI-потоке = дедлок (async завершается в том же потоке).
- Лог `out/probe.log`: шаг + HRESULT + QPC-мс + thread id, mutex на
  запись (колбэки могут приходить с чужих потоков), flush по строке.
- CLI: `--b0a | --b0b | --b1 | --b2 [--pages N] [--no-toggles] |
  --b3 [--pages N]`. Default pages: b1/b2 — 3, b3 — 100.

## 1. Стадия B0 — eligibility (главный риск)

### 1a. B0a — unpackaged `ShowPrintUIForWindowAsync`

1. `IPrintManagerInterop::GetForWindow(hwnd, IID_IPrintManager)`
   (`printmanagerinterop.h`; активация PrintManager по окну, не напрямую
   `RoGetActivationFactory`).
2. Подписка `PrintTaskRequested`: `Request.CreatePrintTask(L"bred4 print
   probe B", handler)`; в `SourceRequested` — `GetDeferral()` +
   `SetSource(stub)` + `Complete()`. Stub — минимальная реализация
   `IPrintDocumentSource`(+page source): 3 белые страницы A4; тело —
   задача B1, для B0a достаточно вернуть «что-то».
3. `ShowPrintUIForWindowAsync(hwnd)` → HRESULT; системный UI должен
   появиться поверх окна (`ApplicationFrameWindow`). Если активация
   требует DispatcherQueue — `CreateDispatcherQueueController`
   (combase, 1709+), зафиксировать требование.
4. Пользователь: Print (MS Print to PDF, Save As руками) и повторно
   Cancel. Лог: fired ли `PrintTaskRequested`, HRESULT каждой ступени,
   статус `PrintTask.Completion` (`Submitted/Canceled/Failed/Abandoned`),
   каких колбэков не хватило stub'у.

B0a отвечает: показывается ли системный UI из unpackaged exe; приходит
ли `PrintTaskRequested`; доходит ли job до драйвера; что значит каждый
финальный статус.

**Go/no-go B0a:** UI показан, task доходит до печати без identity → GO,
sparse package не нужен. Фейл активации/UI → B0b.

### 1b. B0b — sparse package (timebox 1 рабочий день)

1. Манифест sparse package (`uap10:AllowExternalContent`), регистрация
   `PackageManager.AddPackageByUriAsync` c `ExternalLocationUri`;
   unsigned может не пройти — self-signed cert + доверие на стенде.
2. Повторить B0a после регистрации.
3. Зафиксировать: полный список шагов/файлов/сертификата, время,
   остаётся ли exe обычным, поведение на чистой машине (вывод для
   поставки).

**Go/no-go B0b:** регистрация повторяема в timebox и не ломает поставку →
identity-критерий §8 не блокирует; иначе — фейл identity, аргумент за A
(окончательное решение — после B1–B3).

## 2. Стадия B1 — source/preview, реальные страницы

**Шаг 0 — рекогносцировка ABI.** Точные сигнатуры
`IPrintDocumentPageSource`/`IPrintPreviewPageCollection` выписать из
SDK 10.0.26100 (`windows.graphics.printing.h` + winmd), сверить с
документацией «Print from desktop app» и D2D print sample. Имена в v3 §6
(`Paginate`/`MakePage`/`MakeDocument`/`InvalidatePreview`/
`SetJobPageCount`) — по памяти, проверить по заголовкам; расхождения —
в комментарий пробы и отчёт. Без шага 0 код не писать.

Ожидаемая архитектура (проверяется шагом 0):

- Source реализует `IPrintDocumentSource` + `IPrintDocumentPageSource`;
  `GetPreviewPageCollection()` отдаёт нашу коллекцию.
- `Paginate`: page size из `PrintTaskOptions.GetPageDescription(jobPageId)`
  (`PrintPageDescription`; единицы PageSize сверить — ожидание DIP);
  rows_per_page/footer считаем по правилам v3 §2 (footer-полоса
  `line_h + 8 DIP`); итог — job page count (`SetJobPageCount`, если
  сигнатура это подтверждает).
- `MakePage(jobPage, previewPage, size, surface)`: surface →
  `IDirect3DDevice` (`IDirect3DDxgiInterfaceAccess` → DXGI) → D2D
  context на **общем** device задачи → replay command list страницы
  (код A0); DPI/масштаб сверить по фактическому размеру surface.
- `MakeDocument(target)`: ожидание — QI target на
  `IPrintDocumentPackageTarget` (тот же интерфейс, что A1) →
  `CreatePrintControl` → `AddPage` ×N → `Close`. Если QI падает —
  логировать все `IIDs` и попробовать контракт из документации; фейл —
  блокер B1, разбор до B2.

Прогон `--b1`: 3 страницы A4, текст (ASCII+кириллица+CJK, как A1),
footer `N / 3` (N абсолютный из jobPageId). Проверки: preview совпадает
с page-геометрией (рамки/footer); Print → PDF валиден (`pdfinfo` 3 стр.,
page size == preview ±0.5 мм, текст векторный).

**Go/no-go B1:** preview показывает наши страницы, PDF совпадает с
preview, лог чистый. Фейл MakeDocument/target-QI без альтернативы —
блокер B: фиксируем и выходим из пробы (frontend A остаётся).

## 3. Стадия B2 — A4, тумблеры, диапазон

1. **A4 до показа UI** (открытый вопрос v3 №2): что задаётся в
   `PrintTaskOptions` до `ShowPrintUIForWindowAsync` (ориентация,
   page size/список `PrintTaskOptionDetails`); видит ли UI A4 (Win11
   прячет paper size в «More settings» — сверить с A1); что приходит в
   `GetPageDescription`. Не задаётся — честно зафиксировать (вход для
   production-решения «сохранённый выбор > системный UI > A4»).
2. **Тумблеры** `PrintTaskOptionDetails.CreateToggleOption`:
   «Black and white» (default on), «Page numbers» (default on);
   `OptionChanged` → перерисовка страниц + `InvalidatePreview`. B&W:
   чёрный текст на белом без подсветки; номера on/off — footer
   исчезает, пагинация не меняется (v3 §2). Проверить, что системный
   preview обновляется на лету. `--no-toggles` — контрольный прогон.
3. **Диапазон** (Win10 1803+; точные имена ABI — по заголовкам,
   `PageRangeOptions`/`CustomPageRanges` из v3 §6): в системном UI
   выбрать Custom 2–3 → какие страницы система запрашивает у source
   (preview и `MakeDocument`), абсолютны ли jobPageId; footer при этом
   `2 / 3` (M — весь документ).
4. **`DisplayedOptions`**: сократить список системных опций (убрать
   Bordering и шум) — работает ли, осмысленно ли выглядит.

**Go/no-go B2:** оба тумблера видны и меняют preview; диапазон соблюдён
в PDF; A4 задан или отказ документирован. Тумблеры/опции не работают →
причина остаться на A (критерий §8).

## 4. Стадия B3 — большие файлы, потоки, отмена

1. `--b3 --pages 100`: тайминги `Paginate` (полная), `MakePage`
   p50/p95/max, `MakeDocument`+`AddPage`+`Close`; сверка с порогами A2
   (у нас p95 `AddPage` был 4 мс — теперь вопрос в накладных системы).
   Прокрутка preview в конец: нет `MakePage` для дальних страниц =
   ленивая отрисовка системы (не фейл, фиксируем).
2. Смена media/orientation в «More settings»: замерить повторную
   `Paginate`, что происходит с нарисованным (`InvalidatePreview` сам?
   повторные `MakePage`?).
3. **Отмена из системного UI** во время `MakeDocument` (Print на 100
   страницах → Cancel): доходит ли до source (HRESULT в `AddPage`/`Close`?),
   латентность, частичный PDF, что в `Completion`. Аналогично Cancel
   в preview-фазе.
4. **Таблица потоков**: thread id каждого колбэка (`PrintTaskRequested`,
   `SourceRequested`, `Paginate`, `MakePage`, `MakeDocument`,
   `OptionChanged`, `Completion`) — данные для threading-контракта v3 §6
   (marshal vs read-only snapshot, открытый вопрос №8).
5. Lifetime: teardown после `Submitted`/`Canceled`/`Failed`/`Abandoned`
   — когда система отпускает source (лог деструкторов), нет ли вызовов
   после release (риск UAF — главный для production-контракта
   «cleanup строго после completion»).

**Go/no-go B3:** числа собраны, threading-таблица полная, отмена
документирована (работает/не доезжает — контракт). Превышение порогов —
не блокер, фиксируем.

## 5. Стадия B4 — стоимость и совместимость

1. `dumpbin /imports probe2.exe` (методика A3): ожидаем статический
   `RoGetActivationFactory` (combase.dll — Win8+, на Win7 нет) + всё
   Win7-safe из A3. Вывод для production: Win7-safe загрузка = либо
   `/DELAYLOAD:combase.dll`, либо GetProcAddress-обёртка по образцу
   D3D-бэкенда M8; проверить, что delay-load не тянет combase на старте
   bred4.
2. Объём: строки source/collection/обвязки vs A-путь; число WinRT/COM
   слоёв; зависимость от сборки ОС (1803+, DispatcherQueue 1709+).
3. Headless-тестируемость: системный UI не автоматизируется в ctest;
   что остаётся — unit на source/коллекцию через прямые вызовы (вне UI).
   Сравнить с A: там job-конвейер — чистый C++ с фейковым target.

## 6. Порядок работ

1. Скелет probe2 (окно/STA/лог/CLI) + копия A0-renderer → сборка →
   холостой прогон (PNG без WinRT, как A0).
2. B0a → системный UI со stub-source → Print и Cancel → зафиксировать.
3. (если нужно) B0b — строго в timebox; таймбокс исчерпан — честный фейл.
4. B1 шаг 0 (рекогносцировка ABI) → source/коллекция/MakeDocument →
   preview + PDF.
5. B2: A4, тумблеры, диапазон, `DisplayedOptions`.
6. B3: 100 страниц, смена media, отмена, таблица потоков, lifetime.
7. B4: импорт-аудит, объём, тестируемость.
8. Отчёт `docs/notes/print_probe_b_2026-12-01.md`: матрица «проверка →
   результат → вывод», тайминги, таблица потоков, импорты, рекомендация
   A/B с явной привязкой к каждому критерию §8; факты/журнал; после
   отчёта — решение frontend и правки ARCHITECTURE/PLAN/REQUIREMENTS
   (v3 §9).

## 7. Артефакты

- `out/probe.log` — все прогоны (HRESULT/QPC/thread id).
- PDF: `b1.pdf`, `b2_toggles.pdf`, `b2_range.pdf`, `b3_100.pdf`,
  `b3_cancel.pdf` (имена — автор в Save As; в логе подсказки).
- Скриншоты системного UI (preview, тумблеры, диапазон) — автор руками
  в `out/`, пути в отчёте.
- Выхлоп `dumpbin /imports probe2.exe` — в отчёт.
- Проба не коммитится; план/отчёт — да.

## 8. Риски

- `ShowPrintUIForWindowAsync` может тихо фейлить у unpackaged — HRESULT и
  `Completed`-статус логировать всегда; возможное требование
  DispatcherQueue (1709+) — учесть в B0a.
- Блокирующее ожидание async на UI-потоке = дедлок — только `Completed` +
  message loop.
- `MakeDocument` target может не QI на `IPrintDocumentPackageTarget`
  (другой контракт/XPS OM writer) — шаг 0 B1 обязан сверить сигнатуры
  по заголовкам/сэмплу до реализации.
- Preview surface: DPI/формат/масштаб — если геометрия плывёт, логировать
  размер surface и сверить с A4 в DIP.
- Колбэки с чужих потоков и в неожиданном порядке — лог под mutex,
  порядок фиксируется таблицей потоков.
- Отмена может не доехать до source в явном виде — результат, не фейл.
- Win11 UI поверх `ApplicationFrameWindow`: владелец должен быть видим
  (урок A2), иначе UI теряется из Alt+Tab/taskbar.
- Интерактив (все клики в системном UI и Save As) — автор; числа — из
  лога, стеночное время не метрика.
- Опции 1803+/1709+ могут отличаться между сборками — фиксируем версию
  стенда; production-гейт решает по версии ОС.
