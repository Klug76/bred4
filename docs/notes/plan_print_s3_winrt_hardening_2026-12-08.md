# План S3: WinRT hardening — 2026-12-08

Стадия S3 общего плана `plan_print_fixes_2026-12-08.md`; вход — аудит
`audit_print_2026-12-08.md` §F19/F21/F22/F24/F6/F25,
`handoff_print_fixes_2026-12-08.md` §2.2 и план-аудит
`audit_plan_print_s3_winrt_hardening_2026-12-08.md` (находки учтены).
База: `dea897e` (S2 закрыта). Код в этом плане не меняется.
Фронтенд `win_print.cpp` не линкуется в тесты (политика «тесты не
показывают окон»), автоматического red-green нет: defensive-код +
компиляция + ручная приёмка.

## 0. Решения после аудита плана

1. **F21 отложен**, не делается в S3: нерекурсивный мьютекс вокруг
   `SetJobPageCount`/`DrawPage`/`InvalidatePreview` даёт self-deadlock
   при STA-реентерабельности и cross-thread цикл (pool `DrawPage` →
   STA `Paginate`). Целевая модель потоков preview-таргета не
   зафиксирована (design §1 не даёт гарантий). Решение: не добавлять
   лок; зафиксировать комментарий у `preview`; вернуться отдельной
   задачей с инструментальным подтверждением модели (overlap-лог) и,
   при необходимости, маршалингом preview-вызовов. В хендоффе — в
   открытые.
2. **F24 — первым** (envelope исключений), чтобы остальные пункты
   правились уже под защитой. Затем F19, F22, F6, F25.
3. Внешние границы (`show`/`direct`) ловят всё; `run_on_ui` даёт
   HRESULT и никогда не бросает.
4. Подтверждено аудитом: `PrintTask` существует с открытия flyout
   (закрытие без печати даёт `Completed(Canceled)`), поэтому guard
   `ctx->task` в `PrintTaskRequested` — на всю сессию flyout.

## 1. F24 — исключения не выходят за границы (первый коммит)

- `build_and_publish`: сырой `BrdPrintLayout*` — в
  `std::unique_ptr<BrdPrintLayout, void (*)(BrdPrintLayout*)>`
  (`brd_print_layout_destroy`); `entry->layout = layout.release()`
  после успешного `make_shared` (иначе пул клона освобождается).
- Границы: тела `MakeDocument`, `Paginate`, `MakePage`,
  `GetPreviewPageCollection` — `try { … } catch (std::bad_alloc &)
  { return E_OUTOFMEMORY; } catch (...) { return E_FAIL; }` (тело
  вынести в приватный `…_impl`, без гигантских отступов).
- Делегаты: каждая лямбда (`PrintTaskRequested`, `SourceRequested`,
  `Completed`, `OptionChanged`, `ShowUI`) — в `try/catch`, лог +
  безопасный HRESULT; `promise` всегда получает значение.
- `print_ctl_wndproc`: тело в `print_ctl_wndproc_impl`, обёртка
  `try/catch → 0` (весь wndproc, не только два case).
- `dispatch_queue`: `std::function f = std::move(q.front());` и каждый
  `f()` в `try/catch` (сбой одного не съедает очередь).
- `print_session_teardown`: дренаж pending — каждый `f()` в `try/catch`.
- `ensure_layout`/`teardown_async`: `queue.push_back` — в `try/catch`
  (лог; `ensure_layout` возвращает NULL, `teardown_async` — лог).
- `win_print_winrt_show`/`win_print_winrt_direct`: весь корпус в
  `try/catch`, `return false`; машина — `unique_ptr` с
  `brd_print_machine_destroy` до `ctx->machine = machine.release()`
  (OOM на `make_shared` не течёт). В `show` catch зовёт
  `win_print_winrt_session_abort()`, если `s_sess` уже опубликован.

## 2. F19 — control plane только на UI

- Хелпер `run_on_ui(ctx, fn, timeout_ms)`: `fn` —
  `std::function<HRESULT(PrintJobContext &)>` (заблокированный ctx
  приходит параметром; сильный `shared_ptr` в очередь НЕ кладётся —
  только `weak_ptr` + сама fn; иначе цикл ctx→queue→ctx).
  - на UI — выполнить сразу (внутренний try/catch);
  - иначе `closed/cancel` → `E_ABORT`; нет `msg_wnd` → `E_FAIL`;
  - состояние вызова (`promise`, mutex, `canceled`) — `shared_ptr`;
  - очередь; `PostMessage(kPrintDispatch)`; ожидание ≤ timeout
    (control plane 5 с, не 30 с как у relayout), проверяя
    `closed/cancel`; по таймауту — `canceled=true` (не запускать fn,
    если ещё не стартовала), короткая пауза на завершение, `E_FAIL`;
  - исключение внутри fn → `E_OUTOFMEMORY`/`E_FAIL` в promise.
- `post_ui(ctx, fn)`: без ожидания, только очередь + `PostMessage`;
  для OptionChanged (значения bool); при отказе — лог.
- `SourceRequested`: **без маршалинга** — `ComPtr<IPrintDocumentSource>`
  захватывается при подписке (UI, в `on_print_task_requested`), лямбда
  читает только свой ComPtr + `weak`/`closed`; `a->SetSource(...)` —
  синхронно в колбэке. Args не живут дольше вызова.
- `OptionChanged`: `ComPtr<IPrintOptionDetails>` для mono/nums
  захватываются при подписке; офф-UI лямбда считает `toggle_value` по
  своим ComPtr, затем `post_ui` с двумя bool (`publish_style` +
  `invalidate_preview`); `ctx->opt_mono/opt_nums` больше не читаются
  из колбэка.
- `PrintTaskRequested`: лямбда берёт `ComPtr<IPrintTaskRequestedEventArgs>`
  (AddRef) и `weak`; на UI — прямой вызов, иначе `run_on_ui` с этой
  fn. Args живы, пока колбэк ждёт (ComPtr) и на время очереди.
- `on_print_task_requested`: assert UI (`assert(IsUiThread(ctx))`);
  `ui_action`-guard (см. F22) на всё время COM-последовательности.
- `publish_style`/`invalidate_preview` принимают `PrintJobContext &`
  (не `shared_ptr`), чтобы не плодить сильные ссылки в очередях.
- `Completed`: без маршалинга; `sender` сравнивается с сохранённым
  `IPrintTask*` (F22); `nullptr` sender — считать совпадением (лог).

## 3. F22 — одна задача/один job на сессию

- `on_print_task_requested` (UI) в начале: `ctx->task` уже задан или
  `job_started` — `WIN_LOG_WARN`, `E_ABORT`, ничего не создавать.
- `MakeDocument`: one-shot перед `brd_print_job_begin` —
  `if (ctx->job_started.exchange(true)) return E_ABORT;` (второй
  параллельный `MakeDocument` отсекается до сброса `m->ctl`); при
  отказе `job_begin` — `job_started=false` (если не closed/cancel).
  Прежний `store(true)` после begin убрать.
- `Completed`-лямбда: `IPrintTask *task_ptr = ctx->task.Get()` при
  подписке; `sender != task_ptr` (и sender не NULL) — лог, `S_OK` без
  teardown.
- `brd_print_job_begin`/`_named`: перед Release непустого `m->ctl` —
  `win_log(WIN_LOG_WARN, "print: dropping an unclosed control")`
  (диагностика; second-task отсечён уровнем сессии).
- `ui_action` (int, UI-only) + RAII guard: `print_session_tick`
  игнорирует тик при `ui_action > 0`; `print_session_teardown` при
  `ui_action > 0` и не-`window_being_destroyed` откладывает себя
  повторной постановкой в очередь + `PostMessage` (RAII гарантирует
  decrement; без вечного цикла — окно/backstop).

## 4. F6 — `work_mutex` вокруг снапшота клона

`brd_print_layout_create` в `build_and_publish` — под
`std::lock_guard<std::mutex> g(ctx->work_mutex)`; публикация entry —
вне. Дедлока нет (воркеры, ждущие UI-задачу, `work_mutex` не держат;
`Paginate` зовёт `ensure_layout` до работы, `MakePage` — не зовёт).
Принятый tradeoff: при активном job (`MakePage`/блокирующий `Close`)
UI может ждать до ~10 с; снимается в S6 общим immutable-клоном.
Комментарий в коде + пункт ручной приёмки.

## 5. F25 — мелочи

- `dims_from_options`: лог HRESULT причины (QI/GetPageDescription).
  `Paginate`: `print_task_options == NULL` → `dims_a4()` как раньше;
  non-NULL, но dims не получены → лог + `E_FAIL` (не молчаливый A4).
- `GetPreviewPageCollection`: `closed` перепроверить **после**
  `GetPackageTarget`, внутри `layout_mutex`, непосредственно перед
  `ctx->preview = preview`; при closed — `E_FAIL`.
- `read_ranges`: отличать «range-опция не поддерживается» (QI/нет
  vector → пусто = все страницы) от явных ошибок
  `get_CustomPageRanges`/`GetAt` — лог HRESULT и `E_FAIL` в
  `MakeDocument` (новый out-параметр `failed`).
- `print_ctl_wndproc` `kPrintDispatch`: локальная копия
  `shared_ptr` из `box` перед `dispatch_queue` (вложенный teardown
  может удалить box).
- `win_print_winrt_available`: `std::call_once` (кэш как сейчас;
  первый вызов — UI; комментарий про STA-привязку).
- F21: комментарий у `preview`: конкурентные вызовы полагаются на
  COM/apartment-сериализацию; мьютекс здесь — дедлок (см. §0).
- `teardown_async`/`s_sess`-ранний-выход — без изменений (ветки
  недостижимы; не плодим мёртвый код). HWND-reuse — benign: все
  очереди держат `weak`, stale-сообщение лишь будит чужую очередь.

## 6. Порядок коммитов и гейты

1. F24 (envelope) → F19 (marshal) → F22 (one job) → F6 (work_mutex) →
   F25 (мелочи); F21 — отложен, только комментарий/документация.
2. Между пунктами: `build.bat Debug` (TU с `/W4 /WX`) + `test.bat
   fast` (включает `print_gdi_policy`; `test.bat win32` политику НЕ
   запускает — исправлено после аудита).
3. Конец стадии: `gate.bat` (Debug 67/67 + perf 4/4). Release — только
   по указанию автора; попросить `build.bat Release` (compile-only)
   в конце S3, т.к. Debug не ловит Release-only `/WX` в assert-коде.
4. Asan фронтенд не покрывает; прогон не даёт сигнала по S3.

## 7. Ручная приёмка (с разрешения на `bred4.exe`)

- Ctrl+P → flyout: превью, смена бумаги/ориентации; закрытие flyout
  без печати; повторный Ctrl+P после отмены/закрытия (новый flyout).
- Тумблеры mono/page-numbers **во время отрисовки превью** (F19).
- Смена бумаги/принтера **при активном job** (F6: возможна задержка
  UI, документировать; job не портится).
- 100+ страниц; второй Print во время активного job (должен быть
  отклонён, первый job не страдает; поведение ОС на E_ABORT
  проверить).
- Закрытие owner/flyout во время job; CLI direct `--out` (0/1,
  непустой PDF); печать после серии смен бумаги (LRU).
- F21: следить за зависанием превью при быстрых тумблерах/смене
  бумаги; при регрессе — инструментальный overlap-лог и отдельная
  задача.

## 8. Риски

- **F19 маршалинг**: блокирующее ожидание UI из системного колбэка;
  args удерживаются ComPtr, `canceled` не даёт выполнить fn после
  возврата колбэка; таймаут 5 с. UI не ждёт PrintManager-событий.
- **F22**: отказ второго Print виден как неудача — намеренно.
- **F6**: UI-задержка при активном job — принятый tradeoff до S6.
- **F24**: catch-обёртки скрывают дефекты в Release; логируем
  каждый HRESULT.
- Откат — по коммитам; пункты независимы (F24 первый).

## 9. Вне объёма

F21 (отложен, нужен design-вход), F23/F4/F2 (S6), F10 и импорт-гейт
(S7), mac/GDI.
