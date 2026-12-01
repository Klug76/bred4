## 2026-12-01 — Probe A3: импорт-аудит probe.exe, Probe A завершён

**A3 выполнена, GO** (`dumpbin /imports probe.exe`, проба в `E:\cpp\work\print_probe1` вне git): Win8+/Win10+-only статических импортов нет. Таблица: d2d1.dll ordinal 1 (= `D2D1CreateFactory`, подтверждён по `/exports`), DWrite `DWriteCreateFactory`, d3d11 `D3D11CreateDevice`, ole32 (COM+`CreateStreamOnHGlobal`), prntvpt ord 2/4/9 (= `PTOpenProvider`/`PTCloseProvider`/`PTConvertDevModeToPrintTicket` — Vista+ in-box), comdlg32 `PrintDlgExW` (2000+), user32/gdi32, UCRT/VC-redist. `documenttarget.dll`/`XpsDocumentTargetPrint.dll` в импортах **нет**: `CreateDocumentPackageTargetForPrintJob` — метод `IPrintDocumentPackageTargetFactory`, фабрика через `CoCreateInstance` по GUID-литералу; dxgi.dll тоже нет (`IDXGIDevice` — QI от d3d11-девайса). Ловушка командной строки: `dumpbin //imports` при `MSYS_NO_PATHCONV=1` уходит в dumpbin буквально (`LNK4044 unrecognized option`) — с env-переменной одинарный `/imports`.

**Win7-safe путь для bred4**: печатный TU — per-TU Win10-дефайны (`_WIN32_WINNT=0x0A00` + `NTDDI_VERSION=NTDDI_WIN10_RS2`) по образцу `win_d2d_wrap.cpp`; статические импорты — как у пробы (все Win7-safe, prntvpt линкуем статически, LoadLibrary не нужен); вся Win8+/Win10+-функциональность — QI (`ID2D1Factory1`/command list, Win7 SP1 требует Platform Update KB2670838) и `CoCreateInstance` (package target; на Win7 → `REGDB_E_CLASSNOTREG` → runtime-гейт печати, загрузка exe не страдает). На RTM Win7 без Platform Update печать D2D недоступна — аварийный fallback GDI/EMF или серый пункт меню (решение за планом v3 §8).

**Обновлены документы**: отчёт `docs/notes/print_probe_a_2026-12-01.md` финализирован (A0–A3 GO; секция «A3 — импорт-аудит» с таблицей, строка в матрице, bullet в выводах production, «Дальше» — frontend/Probe B/A5); handoff `handoff_print_a2_2026-12-01.md` синхронизирован (статус A3 GO, §6 п.1–2 помечены сделанными, индекс отчёта); `memo/facts-windows.md` — пункт (15) в блоке Print probe. Probe-код и артефакты не коммитятся; production-код и ARCHITECTURE/PLAN/REQUIREMENTS не тронуты. Предыдущий лог (с 23.11 по A2) — `archive/memo-log-windows-2026-12-01.md`.
## 2026-12-01 — план Probe B (WinRT print UI)

**Составлен исполняемый план** `docs/notes/plan_print_probe_b_2026-12-01.md`: стадии B0 (eligibility: B0a unpackaged `IPrintManagerInterop::GetForWindow` + `ShowPrintUIForWindowAsync` со stub-source; B0b sparse package — timebox 1 день), B1 (source/preview: `IPrintDocumentPageSource`/`IPrintPreviewPageCollection`, ожидание — `MakeDocument` QI на `IPrintDocumentPackageTarget` и путь A1 повторно; **шаг 0 — рекогносцировка ABI по SDK 10.0.26100**, имена в v3 §6 по памяти), B2 (A4 до UI, тумблеры `CreateToggleOption` B&W/page numbers, диапазон 1803+, `DisplayedOptions`), B3 (100 страниц, смена media, отмена из системного UI, таблица потоков, lifetime/UAF), B4 (импорт-аудит: ожидаем статический `RoGetActivationFactory` из combase.dll Win8+ → production Win7-safe = `/DELAYLOAD` или GetProcAddress; объём; headless-тестируемость). Go/no-go на каждой стадии; критерий выбора A/B — v3 §8, фейл B1 = блокер B.

**Ключевые проектные решения плана**: проба в `E:\cpp\work\print_probe2` вне git (конвенция probe1 победила над `temp/` v3); один TU + WRL без C++/WinRT projection; libs `runtimeobject` + набор A3; renderer-минимум A0 копируется; окно видимое (урок A2); async — только подпиской `Completed` (блокирующее ожидание на UI-потоке = дедлок); лог с thread id под mutex (колбэки с чужих потоков); CLI `--b0a|--b0b|--b1|--b2|--b3 [--pages N] [--no-toggles]`. Handoff-индекс дополнен планом B. Коммит — только план (проба позже, вне git).
## 2026-12-01 — Probe B: проба собрана (без запуска)

**Рекогносцировка ABI** (по плану B1 шаг 0, до кода): контракты выписаны из SDK 10.0.26100 — `PrintManagerInterop.h` (`GetForWindow`/`ShowPrintUIForWindowAsync`, IID `c5435a42-…`), `winrt/DocumentSource.h` (`IPrintDocumentPageSource`/`IPrintPreviewPageCollection` — **IUnknown-базные**, `MakePage(w,h)` без surface), `um/PrintPreview.h` (`IPrintPreviewDxgiPackageTarget`: `DrawPage(IDXGISurface, dpi)`/`SetJobPageCount`/`InvalidatePreview`, GUID = `__uuidof`), `windows.graphics.printing.h` + `optiondetails.h` (PrintTask/опции). Референс — SumatraPDF `PrintWin11.cpp`: B0a **работает из unpackaged exe** (требования: build ≥ 22000, процесс не elevated), `MakeDocument` → `CreatePrintControl` на системном `IPrintDocumentPackageTarget` (путь A1), тумблеры через `CreateToggleOption` + `DisplayedOptions`, preview-обновление — `InvalidatePreview`. D2D-сэмпл Microsoft (`D2DPrintingFromDesktopApps`) оказался про frontend A и для B бесполезен; сэмплов с реализацией source в public-репо нет — Sumatra единственный живой референс.

**Написана проба** `E:\cpp\work\print_probe2\probe.cpp` (~1200 строк, один TU, WRL без C++/WinRT): renderer из probe1 (D3D11+D2D1.1 device context, command list, Consolas 10pt, footer), класс `PrintDocumentSource` (RuntimeClass `WinRtClassicComMix`, override `GetRuntimeClassName` = `Windows.Graphics.Printing.IPrintDocumentSource` + `GetTrustLevel=BaseTrust` по образцу Sumatra), preview через D3D11-текстуру → `IDXGISurface` → `DrawPage`, печать через `ID2D1PrintControl`, B&W/номера — глобальные atomic (B&W off рисует синюю рамку/акцент — видимость тумблера), диапазоны из `CustomPageRanges`, тайминги Paginate/MakePage/AddPage/Close + summary, thread id в каждой строке лога. CLI: `--render` (A0-style smoke, PNG + пиксельная проверка, без WinRT), `--b0a|--b1` (полная сессия 3 стр.), `--b2` (+тумблеры, IsoA4, `DisplayedOptions`), `--b3` (100 стр.), `--pages N`, `--b0b` (manual/timebox). Видимое окно-owner (урок A2), async только через `Completed`, watchdog-таймер 250 мс + hard timeout 5 мин.

**Ловушки компиляции** (все — в facts-windows.md, блок «Print probe B»): MIDL runtime-классы forward-only → ключи специализаций `ITypedEventHandler` — runtime-классы (`PrintManager*`…), параметры колбэков — интерфейсы (`Invoke` получает `TSender_abi`); `WRL::Callback` — в `<wrl/event.h>` (не implements.h!); `Callback<I>(fn).Get()` в `ComPtr` (refcount стартует 1); `get_Options` → `IPrintTaskOptionsCore*`; `get_CustomPageRanges` → `IVector<PrintPageRange*>` + `IPrintPageRange::get_FirstPageNumber(INT32*)`; WinRT `Rect` = X/Y/Width/Height; `TrySetValue(value, boolean* succeeded)` — 2 параметра; `get_OptionId` возвращает IInspectable (бокс-строка, `IPropertyValue::GetString`); WIC `CreateBitmap` — 5 аргументов без данных; `GetVersion` deprecated → убран.

**Сборка**: `build_probe2.bat` (vcvars64 → `cl /W4 /utf-8 /D_WIN32_WINNT=0x0A00 /DUNICODE`, libs `runtimeobject d2d1 dwrite d3d11 dxgi windowscodecs ole32 uuid user32 gdi32` — prntvpt/comdlg32 не нужны) — **чисто, 0 warnings**; `probe2.exe` 168 КБ. Запуск не выполнялся (по указанию пользователя): первый прогон — `--render` (smoke), затем `--b0a` интерактивно. Production-доки и отчёт не тронуты; коммит — только факты и лог.
## 2026-12-01 — Probe B0a: первый прогон, GO

**B0a — GO (два прогона, интерактивно)**: из unpackaged Win32-exe (`probe2.exe --b0a`) системный Win11 print flyout открылся, job дошёл до Microsoft Print to PDF (`PrintTask.Completed: Submitted`), PDF валиден и векторен (3 стр., footer `1/3..3/3` верный, `pdfimages` пуст; два прогона — байт-идентичные 167 362 байта, детерминизм). Цепочка: `RoGetActivationFactory(PrintManager)` → `GetForWindow` → `add_PrintTaskRequested` → `ShowPrintUIForWindowAsync` → task (1.8–14 мс handler) → `SetSource` → `GetPreviewPageCollection` + preview-target → `Paginate(APP_DEFINED)` 0.61 мс (Letter 816×1056 DIP, dpi 600, imageable полный лист) → `MakeDocument` → `CreatePrintControl` 95–160 мс → `AddPage` ×3 (p50 2.5–5.6 мс, первая до 79 мс) → `Close` 0.66–1.35 с → `Submitted`.

**Находки**:
- `ShowPrintUIForWindowAsync` возвращает **`IAsyncOperation<bool>`**, не `IAsyncAction` (docs stale; запрос IID_IAsyncAction → `E_NOINTERFACE`). Операция завершается, когда flyout **показан** (`shown=1`), а не при закрытии.
- **`MakePage` не вызван ни разу** (оба прогона, при `put_IsPreviewEnabled(TRUE)`): современный Win11-диалог не запрашивает preview-страницы через `IPrintPreviewPageCollection` — как рисуется его preview, открытый вопрос (визуальная приёмка за автором).
- **Потоки**: `PrintTaskRequested`/`SourceRequested`/`PrintTask.Completed` — UI/STA-поток; `GetPreviewPageCollection`/`Paginate`/`MakeDocument` — каждый на своём thread-pool-потоке. Marshal/read-only-snapshot контракт v3 §6 подтверждён практикой.
- Тайминги против порогов A2: p95 `AddPage` (наш код) 2.5–5.6 мс ≪ 250 мс; job целиком доли секунды, `Close` доминирует (как в A1).

**Баги пробы, найденные прогоном** (исправлены): потерянный при правке `showAction put_Completed` → `uiFinished` никогда не ставился → проба не выходила (процесс снят штатно `taskkill /PID`); summary вызывался после `g_source.Reset()` (перенесён в `run_session` до Reset); добавлен мягкий fallback-выход через 10 с после `taskFinished` с пометкой FINDING (не зависать, если операция не завершится). Мелочь: `MSYS_NO_PATHCONV=1` + `//PID` — снова двойной слэш не нужен.

Дальше: cancel-прогон `--b0a` (Cancel в диалоге), `--b2` (тумблеры/A4), `--b3` (100 стр.). Визуальные наблюдения диалога (preview-панель? бумага?) — за автором.
## 2026-12-01 — Probe B0a закрыт: GO по всем веткам, preview через proactive DrawPage

**Preview найден** (прогон 4): система на Win11 23H2 **не вызывает `MakePage`** («Loading preview» висит вечно — скриншот пользователя в прогоне 3). Гипотеза проверена экспериментом: `Paginate` теперь сам рисует все страницы (`InvalidatePreview` → `SetJobPageCount(FinalPageCount)` → D3D11-текстура → `IDXGISurface` → D2D → `previewTarget->DrawPage(page, surface, 96, 96)`) — диалог немедленно показал нашу страницу (рамка/текст/footer `1 / 3`) и счётчик `1 / 3` с навигацией. Контракт для production B: превью кормим сами из `Paginate`; `MakePage` реализуем, но мёртв на 23H2; при каждом repaginate (смена принтера/опций — в прогонах до 3 вызовов) перерисовка обязательна → стоимость на больших документах в B3.

**Cancel-ветка**: `PrintTask.Completed: Canceled (1)`, `MakeDocument` системой не начинался, teardown чистый, rc=0. Итого B0a: Print → Submitted + байт-идентичный векторный PDF (2 прогона), Cancel → Canceled, preview → работает через proactive DrawPage.

**Тайминги** (3 стр.): handler 1.8–14 мс; `Paginate`+proactive-отрисовка 0.6–34 мс (макс — первый вызов, шейдерный прогрев); `CreatePrintControl` 95–160 мс; `AddPage` p50 2.5–5.6 мс (первая до 79); `Close` 0.62–1.35 с. Потоки: task/source/completed — UI/STA; collection/Paginate/MakeDocument — разные thread-pool потоки.

Дальше: `--b2` (тумблеры B&W/Page numbers через `CreateToggleOption` + `DisplayedOptions`, A4 через `put_MediaSize(IsoA4)`), затем `--b3 --pages 100` (стоимость proactive-отрисовки при repaginate — главный вопрос больших документов).
## 2026-12-01 — Probe B: найден и исправлен самодедлок, контракт preview восстановлен

**Находка автора (ключевая)**: «Loading preview» и «MakePage x0» в первых прогонах — **не свойство контракта, а наш самодедлок**. В хвостах `Paginate`/`MakePage` вызывался `logf()` под уже взятым `lock_guard(g_logMutex)` — std::mutex не рекурсивен, recursive acquire на MSVC/SRWLOCK зависает. Каждый `Paginate`: печатал вход, рисовал proactive-страницы в preview-таргет, делал `push_back` (поэтому SUMMARY насчитывал x14 при 0 строк «Paginate done» в логе) и **зависал в logf, не возвращаясь** — система ждала пагинацию и не доходила до `MakePage`. Диагноз автора подтверждён логом (0 вхождений «Paginate done» при растущем счётчике).

**Исправления** (все приняты): (1) лок `g_logMutex` — только вокруг `push_back`, `logf` снаружи (паттерн автора); (2) `InvalidatePreview` убран из `Paginate` (оставлен только в хуке `OptionChanged`, вызов вне `m_r.mutex` — защита от синхронного re-entry); (3) `invalidate_preview()` копирует ComPtr под локом и зовёт `InvalidatePreview` без него; (4) бонусом: `OptionId` в `OptionChanged` не читался как IPropertyValue-строка («?») — добавлен fallback `IStringable::ToString`.

**Контракт preview на 23H2 (исправленная версия, проверена прогонами 8–9)**: классический живой — `Paginate(APP_DEFINED)` возвращается (0.4–0.6 мс; `GetPageDescription` + `SetJobPageCount(Final,N)`, без InvalidatePreview) → система вызывает `MakePage(APP_DEFINED, w, h)` для текущей страницы (w/h — размер превью-области ≈ пол-Letter 415.7×538) → мы рисуем с `SetTransform(Scale(width/pageW))` → `DrawPage(jobPage, surface, 96,96)`. Превью показывает страницу с footer `1 / 3`, счётчик диалога «1 / 3», навигация стрелками (скриншот). `APP_DEFINED` обязан мапиться в страницу 1 (без этого — footer «4294967295 / 3» и пустой номер в счётчике). Proactive-отрисовка из Paginate убрана — не нужна.

**Ветки B0a на правильном контракте**: прогон 8 — Print → `Submitted` (AddPage ×3, Close 642 мс), прогон 9 — **Cancel → `Canceled`**. PDF: `b1.pdf`/`b1b.pdf` байт-идентичны; `b2.pdf` (B2-прогон) и `b1_1.pdf` (прогон с битым footer-номером) — артефакты промежуточных версий. B2-механика подтверждена логом: `put_MediaSize(IsoA4)` (после = 12), тумблеры созданы с дефолтом on, `DisplayedOptions Append` ок, `OptionChanged` приходит (14 repaginate за сессию).

Дальше: повтор `--b2` на исправленном коде (визуально тумблеры + A4 в More settings + живое обновление превью), затем `--b3 --pages 100`. Проба: `E:\cpp\work\print_probe2` (вне git); факты — обновлённый блок «Print probe B».
## 2026-12-01 — Probe B2: тумблеры/A4/цвет закрыты на исправленном коде

**B2 — весь чек-лист GO** (прогон 10, `--b2`, MS Print to PDF, Print в конце): (1) тумблеры `bred4Monochrome`/`bred4PageNumbers` видны в диалоге и щёлкаются — `OptionChanged` с правильными id (fallback `IStringable::ToString` для `OptionId` сработал; IPropertyValue-строкой id не читается); (2) **live-обновление превью**: каждое переключение → наш `InvalidatePreview` → система → `Paginate` 0.35–1.4 мс → `MakePage` 6.3–11.4 мс — свежий кадр за ~7–13 мс, итог `Paginate x7 / MakePage x7`; (3) **A4 end-to-end** (открытый вопрос №2 плана v3 закрыт для B-пути): `put_MediaSize(IsoA4)` до показа UI → `GetPageDescription` = 793.7×1122.5 DIP → **PDF 595.3×841.9 pts (A4)**; (4) тумблер доезжает до вывода: печать с `mono=0` → в PDF цвет (проверка: pdftoppm → PPM → 1768 синих сэмплов на стр.1), `nums` управляет footer; `MakeDocument` 3/3 стр., `Submitted`.

**Нюанс от автора**: синяя акцент-линия «B&W off» поверх первой строки текста выглядела как зачёркивание («по плану или глюк?») — по плану (маркер цвета), но перенесена в верхнее поле над imageable-областью, текст не пересекает; пересобрано.

**Наблюдение для threading-таблицы**: `Paginate`/`MakePage` в фиксированных прогонах приходили и на STA-потоке сессии (12436/1316), и на пуле — не стабильный пул, как в ранних (зависших) прогонах; финальную таблицу собрать в B3.

Дальше: `--b3 --pages 100` — тайминги больших документов; затем отчёт Probe B и решение frontend (A/B) по критериям v3 §8.
## 2026-12-01 — Probe B3/B4: 100 страниц и импорт-аудит; отчёт Probe B

**B3 — GO** (`--b3 --pages 100`): `MakeDocument` 100/100, `AddPage` total 283.64 мс (p50 2.62 / p95 3.47 / max 12.28 — лучше порога A2), **`Close` 9.77 с** (Probe A: 12.2 с) — блокирующий, вне UI-потока; PDF 100 стр. A4 (331 705 байт), `Submitted`. **Превью ленивое**: `MakePage` ×2 на 100 страниц (только видимые, 7.8–15 мс) — прокрутка к концу не порождает 100 отрисовок. Репагинация дешёвая (0.4–1.4 мс, до 14 раз за сессию в B2).

**B4 — импорт-аудит `probe2.exe`**: WinRT через `api-ms-win-core-winrt-{l1-1-0,string-l1-1-0,error-l1-1-0}` (combase, Win8+; на Win7 отсутствуют), d2d1/DWrite/d3d11/ole32/USER32 + UCRT — набор как в A3; documenttarget/printing DLL в импортах нет. Win7-safe = `/DELAYLOAD` api-ms или GetProcAddress-обёртка (M8-образец); на Win7 печать B гейтится по версии ОС, загрузка не страдает.

**Отчёт Probe B** — `docs/notes/print_probe_b_2026-12-01.md`: матрица B0a/B1/B2/B3/B4 (все GO, B0b не потребовался), контракт (IAsyncOperation<bool>, классический preview, IStringable для OptionId, INT32 в PrintPageRange), дедлок-находка и правило «не логировать под своим локом», threading-наблюдения, тайминги vs Probe A, статус критериев §8 (**B проходит: unpackaged без sparse, тумблеры/A4/цвет end-to-end, числа приемлемы, identity поставку не ломает**) — финальное решение frontend за автором (§9 шаг 4). Отложено на тестера: кастомный диапазон в UI, реальный принтер, Win10 1803–22H2, не-STA комбинации.

Дальше по плану v3 §9: решение frontend (A/B) → правки ARCHITECTURE §13 / PLAN M8.5 / REQUIREMENTS / keys.md → production (core `brd_print`, срез A5, mac slice).
## 2026-12-01 — Решение frontend: B; Print Preview удаляется; threading = snapshot+marshal

**Решения автора**: (1) **frontend B** (WinRT print UI) — по критериям v3 §8, отчёт Probe B все стадии GO; (2) **`File → Print Preview` удаляется из плана** (не алиас системного UI — preview живёт внутри print flyout); (3) threading-контракт (№8) — **snapshot как основа + marshal точечно**.

**Threading-контракт (для production, записан в плане v3 §12)**: до показа UI на UI-потоке — `brd_print_layout_create` (иммутабельный снапшот, ключ `(content_version, geom)`) + отдельный `ID2D1Device` печатной задачи; pool-колбэки (`Paginate`/`MakePage`/`MakeDocument` — наблюдались на thread-pool, `MakeDocument` до ~10 с) читают только снапшот + print-renderer + иммутабельный `BrdPrintStyle`, `BrdDoc`/lex не трогают; control-plane на UI-потоке — `PrintTaskRequested`/`OptionChanged` (флаги стиля + `InvalidatePreview`)/правка → `content_version` mismatch → `Cancel()` + тост/`Completed` → teardown. Пересоздание снапшота при смене media/orientation — marshal пул→UI с ожиданием + inline-фолбэк (Paginate может прийти и на STA), кэш по `(content_version, geom)`. D2D — сериализация внутри задачи (print-мьютекс как в пробе или MULTITHREADED), экранный device не шарится. Lifetime: revoke/release строго после `Completed/Abandoned`; отмена — флаг между `AddPage` (гарантированный путь A2).

**Обоснование против marshal-модели** (M): re-entry дедлок (Paginate может прийти на STA при блокирующем ожидании UI-потока) и вынос `MakeDocument`+`Close` (~10 с) на UI-поток — прямое нарушение §5/§7. Snapshot ложится на уже спроектированный контракт `brd_print` (v3 §2: layout «owns a temp BrdWrap»).

План v3 дополнен §12 «Решение по итогам проб» + статусы открытых вопросов (№2 закрыт для B, №4 решён — удалить пункт, №5 закрыт — sparse не нужен, №8 решён). Следующий шаг — production-документы: ARCHITECTURE §13, PLAN M8.5, REQUIREMENTS, keys.md.
## 2026-12-01 — threading-контракт: уточнения автора, design-документ v2

**Уточнения автора приняты в `docs/notes/design_print_threading_2026-12-01.md`** (v2): (1) **PrintJobContext на shared_ptr** — pool-колбэк берёт локальную копию на входе; `Completed` может прийти, пока `MakeDocument` сидит в `Close`: UI при teardown только ставит cancel + revoke + роняет свои ссылки, контекст умирает с последним колбэком, UI не делает join/wait; (2) **стиль иммутабелен, атомарная замена shared_ptr** — атомики из пробы дали бы разностильный документ (стр.1 ч/б, стр.50 цвет) посреди 10-секундного MakeDocument; (3) **колбэки могут идти параллельно** — снапшот всегда локальной копией указателя на входе, расхождение размеров MakePage/снапшот — правилом масштабирования по долям; (4) **единый атомарный флаг отмены** (системный Cancel + content_version mismatch + teardown), проверка между AddPage и в начале MakePage. Решения по подпунктам: порог «большого» — **по времени** (прогресс после ~300 мс раскладки); D2D — SINGLE_THREADED + print-мьютекс **на страницу, не на задачу** (в пробе мьютекс держался с Close ~10 с, стояли Paginate/MakePage); Cancel() неблокирующий, проверить порядок `Completed(Canceled)` vs возврат `Close` (метки времени в лог); marshal — общая очередь UI-задач (один WM_APP, для тостов тоже), таймаут в блокирующем ожидании + inline-фолбэк по `GetCurrentThreadId()`, при занятом UI — ошибка из Paginate вместо вечного ожидания; кэш снапшотов — квантование геометрии (~0.01 DIP, float-ключ промахивается на хвосте), LRU 2–3. **Новый риск зафиксирован (§7)**: `Completed` для unpackaged может не прийти вовсе (наблюдали в Probe B) — teardown по трём дверям: Completed / закрытие окна / таймаут, иначе контекст и снапшоты застревают в памяти.
## 2026-12-01 — Production-документы: печать (frontend B) в ARCHITECTURE/PLAN/REQUIREMENTS

**ARCHITECTURE.md §13 «Печать (frontend B; план M8.5)»** (перед «Открытыми вопросами дизайна»): слои core/painter/frontend; core `brd_print` (C17, снапшот `(content_version, geom)`, footer-полоса всегда, пустой документ); Win32-frontend — печатный TU с per-TU Win10-дефайнами, WinRT через `api-ms-win-core-winrt-*`, рантайм-гейт Win7; цепочка interop→ShowPrintUI→source→preview(Dxgi target, лениво)→`ID2D1PrintControl`; опции до UI (MediaSize A4, тумблеры, PageRangeOptions); threading-контракт — указатель на design-документ; UI-пункты: `File → Print`, `Print Preview` отсутствует; персистентность: `BrdPrintStyle` в ini, job settings не персистятся; non-goals v1 (GDI/EMF только fallback, Win7-печать, tty, свой PDF-writer); mac slice — отдельный этап.

**PLAN.md M8.5 «Печать (frontend B)»** (после M8, перед Backlog): три среза — (1) core `brd_print` + тесты ядра, (2) painter A5 (command-list + print mode на реальном engine, PNG-сверка), (3) WinRT-frontend (interop/source/preview/печать, тумблеры, A4, диапазоны, threading-контракт, рабочий поток для Close); приёмка: PDF 3+100 стр. векторно, отмена, live-тумблеры, A4 доезжает, правка → Cancel+тост, Win7 серые, импорт-аудит, полный гейт + Asan; физический принтер — чек-лист тестера; mac slice — после win32.

**REQUIREMENTS.md Т16** (после Т15): полный набор требований печати со статусом «принято 01.12; реализация — M8.5». Инцидент попутно: вставка Т16 через inline `python -c` с бэктиками — bash-подстановка испортила текст (нарушение собственного правила «без inline-скриптов»); откат через `git checkout --` и повтор через Edit-инструмент; файл цел.

keys.md не менялся — хоткеи печати в решениях нет (пункт меню без акселератора; добавить — решение автора при реализации). Следующий шаг: срез 1 — core `brd_print` + тесты ядра (PLAN M8.5).
## 2026-12-01 — раскладка печатных исходников (вопрос автора про win_d2d_wrap.cpp)

**Решение: не расширять `win_d2d_wrap.cpp` — два новых SDK-острова по M8-паттерну.** Причины: (1) lifecycle — экранная цель живёт с окном (swapchain/resize/present/device-loss/PNG), печать — с задачей (свой `ID2D1Device` на job, command lists, `ID2D1PrintControl`); (2) контракт `win_d2d_wrap.h` («pure-C bridge to Direct2D + DirectWrite, C consumers see no SDK types») не покрывает интерфейсы печати — другой остров SDK; (3) `bred4_render_objs` линкуется в render-тесты, прогоняемые на Win7-VM — `api-ms-win-core-winrt-*` в рендер-целях недопустимы (загрузка упадёт); (4) изоляция Win10-дефайнов — печать законный второй TU по M8-паттерну.

**Разрез**: core `src/core/brd_print.{h,c}` (срез 1, C); `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` — срез 2/A5, стиль `win_d2d_wrap`: print device на задачу, command list painter (склейка с `render/win_edit_glyphs` — C→C), `CreatePrintControl`/`AddPage`/`Close`, PNG-smoke, **без WinRT** (painter тестируем до frontend, как проба A0); `src/platform/win32/win_print.{h,cpp}` — срез 3, стиль `win_dlg_system.cpp`: WinRT frontend (interop/source/collection/PrintTask/PrintJobContext + threading), использует C-ABI `win_d2d_print.h`. CMake: `bred4_print_objs` + `bred4_print_fe_objs` отдельно; в exe обе + render; render-тесты без печати; painter-smoke — print_objs + render_objs. Разрез по шву «команда системы → наш вывод»: срезы идут A5 → frontend, painter обязан жить без WinRT, import-аудит каждого TU чище. Зафиксировано в ARCHITECTURE.md §13 («Файловая раскладка»).
## 2026-12-01 — M8.5 срез 1: core brd_print СДЕЛАНО (план → аудит → реализация)

**Цикл «план → аудит → реализация»** (`docs/notes/plan_m8_5_print_core_2026-12-01.md` + `audit_plan_m8_5_print_core_2026-12-01.md`): план составлен после чтения core-контрактов (`brd_wrap.h` — самостоятельный объект, измеряется против doc; `brd_doc.h` — открытая структура, `content_version` поле; `brd_doc_snapshot`/`from_snapshot` — готовый lossless-клон через malloc/BrdFile-путь; `bred4_add_test` шаблон). Аудит — 15 предположений против кода; находки: **(крит.) `brd_doc_close` НЕ освобождает `doc->file`** (владелец платформа; контрольный порядок — `test_brd_snapshot.c`), `text_bytes` включает EOL (пустота — только Σ `line_len`), `visual_to_row` клампит (нужна строгая граница до вызова), `BRED4_CORE_SOURCES` — один список, клоны не хранят `tab_size` (Geom авторитетен), `scan_step` caps 0 = без лимита кластеров.

**Реализация**: `src/core/brd_print.{h,c}` — `BrdPrintGeom/Style/PageRange` + `BrdPrintLayout`: create = snapshot-клон + wrap (`reset → set_width → set_tab`) + полный честный замер через `scan_step` (256 строк / 65 536 кластеров на шаг, хуки `progress`/`cancelled` с `ud` между шагами); `rows/page_count/row_at` со строгими границами; cleanup одним хелпером (`create_cleanup`) — **файл клона читается до `doc_close`** (use-after-free на Debug-CRT ловили живьём: заливка 0xDDDD, `file_close(мусор)` → AV; в destroy — через поле layout, там безопасно). Тесты `test_brd_print.c`: 11 кейсов (empty/EOL-only/через пустые ряды/page math/row_at vs ref-wrap oracle/shift таба через oracle/изоляция от правок (два layout — memcmp рядов; после правки — новый layout видит новый текст)/content_version/hooks progress+immediate-cancel/invalid args (doc жив)/moderate 2000 строк).

**Ловушки на цикле**: utest прерывает тест на первом провале → «утечки» в teardown были не-уничтоженными layout'ами, не багами ядра; `start_byte` в `BrdWrapRow` — смещение ВНУТРИ строки (не по документу); строки_per_page=2 → page/index проекция, а не page/index одной страницы; inline `python -c` с бэктиками — второй раз напоминание себе: только Edit-инструмент/скрипты в %TEMP%; core — без stdio (debug-маркеры в ядре сломали /WX-сборку, exe был stale при отладке — сверять mtime!). Фильтры utest (`"*Name*"`) игнорируются при UTEST_MAIN-in-file — точечно тесты гонять полным прогоном exe.

**Гейт**: сборка Debug зелёная под /W4 /WX; `test.bat fast` **56/56** (новый `test_brd_print` в fast/core). Release/Asan гейты — при готовности среза 2. Следующий шаг — срез 2 (A5): painter command list на реальном engine + accessor байтов клона (`brd_print_layout_line_bytes`).
## 2026-12-01 — handoff печати: решения + M8.5 срез 1

**Handoff** `docs/notes/handoff_print_m8_5_s1_2026-12-01.md` (заменяет `handoff_print_a2_2026-12-01.md` — в старый добавлен указатель): доказанное пробами (коротко), решения автора (frontend B, Print Preview удалён, threading-контракт по design-документу v2), production-документы, срез 1 СДЕЛАНО с находками (use-after-free file в cleanup — критическая аудита; ловушки utest/core-stdio/бэктиков), следующие шаги (срез 2 A5 painter c accessor'ом байтов клона → срез 3 WinRT → гейты/приёмка → mac slice), индекс коммитов/документов/проб.
## 2026-12-01/02 — M8.5 срез 2: painter A5 (D2D print-машина без WinRT)

**Срез сделан** (коммит `37aefa3`, push): план
`docs/notes/plan_m8_5_print_painter_2026-12-01.md` + аудит
`audit_plan_m8_5_print_painter_2026-12-01.md` (14 пунктов против кода;
правки: mono=NULL-syntax, порядок EndDraw→Close, COM-контракт, поля
кластера, max_w). Реализация: `win_d2d_print.{h,cpp}` (машина: D3D11
HW→WARP, SINGLE_THREADED factory1 + device, cmdlist-страницы через общие
`win_edit_glyphs_build` + `brd_dw_draw_grid_text`, footer `N / M`,
mono/color, спаны как фронтенд-контракт), bridge `brd_d2d_cmdlist_target_*`
(kind `CmdList` в `win_d2d_wrap.cpp`, SetTarget+GRAYSCALE), core accessors
`brd_print_layout_geom/line_bytes` (+`geom` в layout),
`BrdDisplayCluster.first_cell/cells`, общий `win_edit_fonts.h` (k_base_fonts
вынесен из рендера), CMake `bred4_print_objs` + exe + `test_print_win32`.

**Печать против фейка через реальный print pipeline**: `CreatePrintControl`
ожидает `IXpsDocumentPackageTarget` (riid `3b0b6d38…`, GUID MSXPS; трейс в
`GetPackageTarget`), а не IStream — первая версия фейка дала
`0x80004002`; фейк собран на XPS-OM (`CLSID_XpsOMObjectFactory` →
`CreatePackageWriterOnStream` в HGlobal-стрим) — `Close` даёт честный OPC
(`PK`, 44 928 байт / 3 стр., add+close ~10–14 мс). GUID-константы
`DocumentTarget.h` не в uuid.lib — включены через `initguid.h`. Cancel —
через package target (его Cancel ломает job; у print control Cancel нет):
`CancelStream` делает `E_ABORT` на Write после отмены → Close фейлится,
машина переиспользуемая.

**Ловушки цикла** (все закрыты): ClearType по умолчанию на D3D-контекстах —
фринжи забивались в recorded runs и replay (mono-тест 169 «синих» пикселей)
— GRAYSCALE на запись И replay (рейстеризация текста — в replay);
дробные page dims → AA-кайма fill-края листа (302 «вне imageable» px) —
целые листовые размеры в тестах; trailing-пустая строка документа даёт +1
ряд — тесты сведены без хвостового `\n`; helper-функция не может звать
ASSERT utest (`utest_result` — локальная) — teardown-проверки только
макросами; `MSYS_NO_PATHCONV=1 cmd /c` не совмещать с `//c` (баннер и
молчание); dumpbin — MSVC `14.51.36231` (8.3-имя `1451~1.362` → полная
версия длиннее).

**Статусы**: тесты печата 12/12, fast 57/57, gate (Debug) 58/58 + perf
3/3; импорт-аудит: winrt/documenttarget/xpsservices/dxgi-статиков нет
(WIC/XPS-OM через CoCreate); Release/Asan — по указанию автора в конце
крупного этапа. Дальше — срез 3 (WinRT frontend `win_print.{h,cpp}`),
Release/Asan гейты и GUI-приёмка после срезов 2–3.
