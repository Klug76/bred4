# Аудит плана S3 (WinRT hardening) — 2026-12-08

Объект: `plan_print_s3_winrt_hardening_2026-12-08.md`. Независимый
аудит по коду (субагент, read-only), база `dea897e`. Вердикт:
**в исходной редакции реализовывать нельзя** — два блокера в
F19/F24-дизайне, небезопасный F21 и неполный F22. Все находки учтены
в плане (редакция после аудита).

## Блокеры

**B1. Маршалинг сырых args = UAF при таймауте/отказе `PostMessage`.**
Очередь держала `IPrintTaskRequestedEventArgs*`/`IPrintTaskSourceRequestedArgs*`;
после возврата колбэка ОС может освободить args, а поздняя лямбда их
разыменует. **Решение:** args удерживаются `ComPtr` в замыкании;
`SourceRequested` вообще не маршалируется (ComPtr `source`
захватывается при подписке); у ожидающего вызова есть `canceled`,
и fn не стартует после возврата колбэка; таймаут 5 с.

**B2. F24 не покрывал делегаты и весь wndproc.** Исключения оставались
достижимы из `on_print_task_requested` (inline на UI), лямбд
Completed/OptionChanged/ShowUI, `WM_DESTROY`, дренажа teardown и
копирования `std::function`. **Решение:** envelope на каждой лямбде,
всём wndproc, дренаже; `std::move` вместо копии; `promise` всегда
получает HRESULT.

## HIGH

**H3. Контракт `run_on_ui` был неполон.** `std::function<HRESULT()>`
не получал ctx → сильный `shared_ptr` в замыкании давал цикл
ctx→queue→ctx; без catch ожидающий висел весь таймаут.
**Решение:** `fn(PrintJobContext&)`, в очередь только `weak_ptr`,
внутренний try/catch, budget 5 с, запрет вызова под
`work/layout/preview`-локами.

**H4. F21 (мьютекс вокруг preview-COM) дедлок-опасен.** Нерекурсивный
мьютекс + STA-реентерабельность (`InvalidatePreview` на UI может
диспетчеризовать `Paginate`, который снова берёт лок) и cross-thread
цикл (pool `DrawPage` → STA `Paginate`). **Решение: F21 отложен** до
фиксации модели потоков таргета; в коде — комментарий, в хендоффе —
открытый пункт, в приёмке — наблюдение за зависанием превью.

**H5. F6 даёт UI-задержку.** `build_and_publish` на UI под
`work_mutex` может ждать `MakePage`/блокирующий `Close` (~10 с).
Инверсии нет. **Решение:** принять как временный tradeoff до S6
(общий immutable-клон), комментарий + пункт приёмки.

**H6. F22 не защищал `MakeDocument` от повторного входа.** Два
`MakeDocument` на одной задаче могли оба дойти до `brd_print_job_begin`
и сбросить `m->ctl` посреди job. **Решение:** one-shot
`job_started.exchange(true)` перед begin; при отказе begin — сброс.

**H7. Утечка машины при OOM на `make_shared<PrintJobContext>`.**
**Решение:** `unique_ptr` с `brd_print_machine_destroy` до передачи
владения ctx; catch в `show` закрывает опубликованный `s_sess`.

## MEDIUM

**M8. Реентерабельный teardown во время `on_print_task_requested`.**
COM-вызовы качают сообщения; `WM_TIMER` мог вытереть `task/options`
под ногами. **Решение:** `ui_action`-guard: tick игнорирует тик при
активности; teardown при активности откладывается повторной
постановкой (кроме разрушения окна).

**M9. `DrawPage` после teardown.** При отложенном F21 — перепроверка
`closed` перед `DrawPage` (полное закрытие гонки — в задаче F21).

**M10. `Paginate` → `E_FAIL` при отказе dims.** Поведенческое
изменение; безопаснее A4 только при `print_task_options == NULL`,
иначе лог + `E_FAIL` (как MakeDocument). **Решение:** так.

**M11. `read_ranges` глотал явные COM-ошибки** (пустой вектор = «все
страницы»). **Решение:** отличать отсутствие range-опции (все
страницы) от отказа `get_CustomPageRanges`/`GetAt` (лог + `E_FAIL` в
MakeDocument); out-параметр `failed`.

**M12. Гейт-команда в плане была неверной:** `test.bat win32` не
запускает `print_gdi_policy` (метка `fast;policy`), фронтенд в тесты
не линкуется. **Решение:** цикл `build.bat Debug` + `test.bat fast`,
конец — `gate.bat`.

**M13. Release-only `/WX` не покрыт** (assert-код). **Решение:**
попросить `build.bat Release` (compile-only) в конце S3 по указанию
автора.

**M14. Пробелы приёмки:** смена бумаги/принтера при активном job,
тумблеры во время отрисовки, 100+ страниц, поведение ОС на E_ABORT
второй задачи, «повторная печать» = новый flyout. **Решение:**
добавлены в §7 плана.

**M15. Две no-op F25-правки** (`s_sess`-ранний-выход, inline teardown
на UI уже есть) — убраны; решение по HWND-reuse записано (benign,
очереди держат `weak`).

**M16. `Completed` с NULL sender** не совпадёт и не закроет сессию.
**Решение:** NULL = совпадение + лог.

**M17. Проверка `closed` в `GetPreviewPageCollection` была слишком
ранней** (до `GetPackageTarget`). **Решение:** перепроверка внутри
`layout_mutex` непосредственно перед присвоением `ctx->preview`.

## LOW/INFO

- `std::call_once` для гейта — ок; STA/interop привязаны к первому
  вызову (UI), неудача кэшируется как раньше — комментарий.
- `MakePage` texture/draw_preview остаются вне `work_mutex` (как есть);
  план это уточняет.
- Автопокрытия S3 нет (frontend не линкуется; `print_gdi_policy`
  сканирует GDI-TU) — компиляция + ручная приёмка.
- Порядок: F24 первым (envelope), F21 решён до F6, F25 последним.

## Подтверждено по коду

Все шесть находок на месте (номера строк сдвинуты на +1…+3):
`PrintTaskRequested` `win_print.cpp:1564-1574`, `SourceRequested`
`:1065-1076`, `OptionChanged` `:1182-1203`, `SetJobPageCount` `:860`,
`DrawPage` `:942`, `InvalidatePreview` `:973`, `CreatePrintTask`
`:1077`, `Completed` `:1085-1101`, сырой layout `:509`, A4-fallback
`:846-852`, preview-assign `:687-689` vs teardown `:1275-1276`,
`box`→`dispatch_queue` `:1354-1359` vs `delete box` `:1380`,
static gate `:1401-1403`. Уточнение: `PrintTask` создаётся при
открытии flyout (закрытие без печати даёт `Completed(Canceled)`),
guard `ctx->task` действует всю сессию.
