# Отчёт Probe B: WinRT print UI из unpackaged Win32

Дата: 2026-12-01. Стадии B0a/B1/B2/B3/B4, все GO; B0b (sparse package)
не потребовался. Проба — `E:\cpp\work\print_probe2` (вне git), один TU,
WRL без C++/WinRT; renderer-минимум скопирован из Probe A. Стенд тот же
(Win11 23H2 22631, VS 18, Microsoft Print to PDF). План:
`plan_print_probe_b_2026-12-01.md`; референс — SumatraPDF
`PrintWin11.cpp` (unpackaged, тот же контракт).

## Матрица проверок

| Проверка | Результат | Вывод |
|---|---|---|
| B0a: unpackaged `GetForWindow` + `ShowPrintUIForWindowAsync` | GO: flyout показывается, `shown=1`, job доходит до драйвера | identity/MSIX **не нужны**; B0b не выполнялся |
| B1: source/preview/PDF | GO (после фикса дедлока): `Paginate`→`MakePage`→`DrawPage`, превью `1 / N` с навигацией; Print → PDF 3 стр., текст векторный, два прогона байт-идентичны | контракт классический, жив на 23H2 |
| B1: отмена | GO: Cancel → `Canceled`, `MakeDocument` не вызывается, teardown чистый | отмена на стороне системы |
| B2: тумблеры | GO: `CreateToggleOption` + дефолт `TrySetValue`, `OptionChanged` с id (IStringable-fallback), live-обновление превью 7–13 мс | `BrdPrintStyle` ложится на B-UI без своего UI |
| B2: A4 до показа UI | GO: `put_MediaSize(IsoA4)` → `GetPageDescription` 793.7×1122.5 DIP → **PDF 595.3×841.9 pts (A4)** | открытый вопрос v3 №2 закрыт для B-пути |
| B2: цвет доходит до вывода | GO: печать с `mono=0` → в PDF цвет (1768 синих сэмплов стр.1, pdftoppm+PPM) | тумблер управляет финальным документом |
| B3: 100 страниц | GO: `AddPage` total 283.6 мс (p50 2.62 / p95 3.47 / max 12.28), **`Close` 9.77 с**; PDF 100 стр. A4, 331 705 байт | p95 ≪ 250 мс; `Close` блокирующий — вне UI-потока |
| B3: ленивое превью | GO: `MakePage` ×2 на 100 страниц (только видимые), 7.8–15 мс/стр | прокрутка не порождает 100 отрисовок |
| B3: репагинация | `Paginate` 0.4–1.4 мс на событие (смена принтера/опций/тумблеров; до 14 раз за сессию) | держать пагинацию лёгкой — реально |
| B4: импорт-аудит | `api-ms-win-core-winrt-*` (RoGetActivationFactory/строки), d2d1/dwrite/d3d11/ole32/USER32 + UCRT; documenttarget/printing DLL в импортах нет | Win8+ API через api-ms (combase); Win7-safe = `/DELAYLOAD` или GetProcAddress |

## Ключевая находка: самодедлок пробы (не контракт)

Первые прогоны дали «Loading preview» навсегда и `MakePage x0`. Причина —
**наша**: в хвостах `Paginate`/`MakePage` `logf()` вызывался под уже
взятым `lock_guard(g_logMutex)`; `std::mutex` не рекурсивен, recursive
acquire на MSVC/SRWLOCK зависает. `Paginate` не возвращался (лог: 0 строк
«Paginate done» при `push_back` ×14 — тайминг писался до зависания), и
система не доходила до запроса страниц. Вывод для production: в печатном
конвейере **никогда не логировать под собственным локом**; также
`InvalidatePreview` убран из `Paginate` (только в ответ на `OptionChanged`,
вызов вне renderer-мьютекса — защита от синхронного re-entry). После
фикса `MakePage` жив: контракт на 23H2 — классический Win8.

## Контракт (подтверждён прогонами)

- `IPrintManagerInterop` (`printmanagerinterop.h`) → `GetForWindow` →
  `add_PrintTaskRequested` → `CreatePrintTask(title, handler)` →
  `SetSource(IPrintDocumentSource)`; `IPrintTask2::put_IsPreviewEnabled(TRUE)`.
- `ShowPrintUIForWindowAsync` возвращает **`IAsyncOperation<bool>`** (docs
  врут про `IAsyncAction`; чужой IID → `E_NOINTERFACE`); завершается, когда
  flyout **показан** (`shown=1`).
- Source = `IPrintDocumentSource` (маркер) + `IPrintDocumentPageSource` +
  `IPrintPreviewPageCollection` (оба IUnknown-базные, `DocumentSource.h`);
  `GetRuntimeClassName` → `Windows.Graphics.Printing.IPrintDocumentSource`,
  `GetTrustLevel` → BaseTrust.
- Preview: `GetPreviewPageCollection(previewTarget, &collection)` →
  `GetPackageTarget(ID_PREVIEWPACKAGETARGET_DXGI)` → `Paginate(APP_DEFINED,
  options)`: `GetPageDescription(APP_DEFINED)` + `SetJobPageCount(Final, N)`
  (быстро, 0.4–1.4 мс) → система зовёт `MakePage(APP_DEFINED, w, h)` для
  видимых страниц (лениво; w/h — размер превью-области ≈ 0.5 от страницы);
  рисуем с масштабом `width/pageW` → `DrawPage(jobPage, surface, 96, 96)`.
  `APP_DEFINED` (`(UINT32)-1`) мапить в страницу 1 — иначе счётчик диалога
  пустой («/ 3») и footer печатает мусор.
- Печать: `MakeDocument(options, jobTarget)` → `CreatePrintControl` →
  `AddPage` ×N → `Close` — тот же путь, что в Probe A.
- Опции: `task->get_Options` → `IPrintTaskOptionsCore`; A4 —
  `IPrintTaskOptionsCoreProperties::put_MediaSize(IsoA4)`; диапазоны —
  `IPrintTaskOptions2::get_PageRangeOptions` (`Allow*`) +
  `get_CustomPageRanges` (`IPrintPageRange`, INT32); тумблеры —
  `PrintTaskOptionDetails` (RuntimeClass-активация) →
  `IPrintTaskOptionDetails2::CreateToggleOption`, дефолт через
  `TrySetValue(boxedBool, &ok)`; `OptionId` в `OptionChanged` — не
  IPropertyValue-строка, читается через `IStringable::ToString`;
  `DisplayedOptions` (`IPrintTaskOptionsCoreUIConfiguration`) — Append.

## Потоки (для threading-контракта v3 §6)

`PrintTaskRequested`/`SourceRequested`/`PrintTask.Completed` — UI/STA-поток.
`GetPreviewPageCollection`/`Paginate`/`MakePage`/`MakeDocument` — thread-pool
потоки (в разных прогонах и разные tid, и в части прогонов Paginate на
STA-потоке). Вывод: доступ к документу — marshal или read-only snapshot по
`(content_version, geom)` (открытый вопрос №8); lifetime source — до
`Completed/Abandoned`, cleanup после completion-события.

## Тайминги (MS Print to PDF)

| Сценарий | Значения | Probe A аналог |
|---|---|---|
| handler `PrintTaskRequested` | 1.8–14 мс | — (нет UI-хука) |
| `Paginate` (3–100 стр.) | 0.35–1.4 мс | — |
| `MakePage` (полстраницы @96) | 5.96–15 мс | replay @96 0.25–2.5 мс |
| `CreatePrintControl` | 95–160 мс | 48–156 мс |
| `AddPage` 3 стр. | p50 2.6–5.6, max 12.3 мс | p50 3.2–3.5, max 13.5 |
| `AddPage` 100 стр. | total 283.6 мс, p50 2.62, p95 3.47 | total 334.8 мс, p95 4.06 |
| `Close` 3 стр. | 623–1352 мс | 653–671 мс |
| `Close` 100 стр. | **9773 мс** | **12172 мс** |

Выводы те же, что в A: `Close` блокирующий — печать в рабочий поток;
`AddPage` быстрый. `Save As` PDF-драйвера — интерактив (пользователь).

## Совместимость загрузки (B4)

WinRT-вызовы импортируются через `api-ms-win-core-winrt-{l1-1-0,string-l1-1-0,
error-l1-1-0}` (на Win7 отсутствуют) — те же варианты, что в A3:
`/DELAYLOAD` (api-ms/combase) или GetProcAddress-обёртка по образцу
D3D-бэкенда M8. На Win7 печать B недоступна по определению (v3 §1) —
runtime-гейт по версии ОС, загрузка exe не страдает.

## Критерии frontend (v3 §8) — статус B

- B0 проходит: **unpackaged без sparse package**; поставка не меняется.
- B2: B&W/номера — да; диапазоны — `Allow*` включены, кастомный диапазон в
  UI не прогонялся (чек-лист ниже); A4 — да.
- B3: числа приемлемы (пагинация лёгкая, preview ленивый, `Close` вне UI).
- Identity не ломает поставку.
- Согласованность с mac (системный preview) — да, у B системный preview.

По критериям §8 B проходит; финальное решение — за автором (§9 шаг 4),
учитывая: preview-модель B = системный UI (без своего окна), стоимость
WinRT-слоя против `PrintDlgEx`+свой preview у A, и открытый №4
(`File → Print Preview` алиас при системном preview).

## Локально подтверждено / отложено до тестера

Подтверждено: unpackaged-запуск UI, классический preview-контракт,
тумблеры/A4/цвет end-to-end, отмена, 100-страничный job, импорты.
Отложено: кастомный диапазон страниц в системном UI (`CustomPageRanges`
читаются, UI-выбор не прогонялся), реальный принтер (hardware margins,
origin, v3/v4-драйверы), поведение на Win10 1803–22H2 (проверялось только
23H2), `PrintTaskOptions` тонкая настройка списка опций, валидация на
не-STA-комбинациях.

## Артефакты

`out/probe.log` (все прогоны, thread id + HRESULT + QPC), `b0.png`
(render-smoke), `b1.pdf`/`b1b.pdf` (байт-идентичные 167 362), `b1_1.pdf`,
`b2.pdf` (A4, цвет), `b3_100.pdf` (100 стр., 331 705 байт). Проба не
коммитится; коммитится отчёт и факты.
