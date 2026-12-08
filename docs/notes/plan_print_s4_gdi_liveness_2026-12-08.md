# План S4: GDI liveness/гигиена + G1 — 2026-12-08

Стадия S4 общего плана `plan_print_fixes_2026-12-08.md`; вход — аудит
`audit_print_2026-12-08.md` §F9/F15/F17, `handoff_print_fixes_2026-12-08.md`
§2, G1 (задача автора) и план-аудит
`audit_plan_print_s4_gdi_liveness_2026-12-08.md` (находки учтены).
База: `45c1a86` (S1–S3 закрыты). Код в этом плане не меняется. Окно
печати не линкуется ни в один тест — автотестами покрыт только
job-loop (`test_print_gdi_win32`); F9/G1/liveness — defensive-код +
ручная приёмка.

## 0. Решения после аудита

1. **Cancel остаётся в `PrintSession`** (`volatile LONG cancel`), в
   job передаётся `&s->cancel`; `GdiJobArg` cancel не владеет. Сессия
   живёт до выхода воркера (bounded wait/handshake), поэтому запись
   UI безопасна. `g_job_cancel` (для `SetAbortProc`) выставляет
   `start_job` на `&s->cancel`, воркер снимает **CAS**-ом после
   `win_print_job_run`; сброс в `worker_finish`/handshake не нужен.
2. **IDOK не выключается на время job** (это кнопка Cancel задания).
   `update_ui` только **включает** его при `!busy` (и `!closing`),
   возвращая после ручного disable на «Cancelling...».
3. **G1 handles**: сессионные `HGLOBAL` не отдаются диалогу
   единственной копией — в `pd` кладутся **дубликаты**
   (`GlobalSize`+`GlobalAlloc`+`memcpy`); на `SUCCEEDED` возвращённые
   handles забираются в сессию для **всех** действий (PRINT/APPLY/
   CANCEL), старые освобождаются, NULL-возврат оставляет старое; на
   `FAILED` сессия не меняется, `pd`-handles не трогаем (bounded
   leak — диалог мог их заменить/освободить). Сессия умерла во время
   диалога — на `SUCCEEDED` освободить `pd`-handles/DC.
4. **G1 Apply**: setup меряется в **локальную** `WinGdiPageSetup`,
   сравнение/relayout по ней; `s->setup` присваивается только вместе с
   новым `s->layout` после успеха; любая ошибка (CreateDCW, setup,
   relayout, 0 страниц) оставляет старые layout+setup и показывает тост.
5. **F15 без reaper-потока**: bounded wait (2 с) + **last-holder
   handshake** на `volatile LONG orphaned` (0/1/2): teardown CAS(1,0)
   и воркер `InterlockedExchange(2)` — ровно одна сторона освобождает
   сессию; вечный воркер = утечка сессии до выхода процесса (не UI
   hang). Аварийного бесконечного join нет.
6. **Прогресс — window-local**: shared `WinPrintGdiPaint`/thunk не
   меняются; окно передаёт свой `paint_page`, который зовёт
   `win_print_gdi_paint_page` и постит прогресс не чаще, чем раз в 16
   страниц и на последней. DONE постится с проверкой/ретраем.

## 1. F9 — сессия жива после отмены

- `start_job`: `InterlockedExchange(&s->cancel, 0)` до старта воркера.
- `job_finished`: после успешного `worker_finish` и при `!closing` —
  `InterlockedExchange(&s->cancel, 0)`; `update_ui` при `!busy`
  включает IDOK (`EnableWindow(..., TRUE)`), текст «Print...».
- CANCELED оставляет окно и сессию переиспользуемой (IDOK снова
  «Print...»); `print_command` после сброса cancel не уничтожает окно.
- `volatile LONG` + `InterlockedExchange` сохраняются.

## 2. F17 — воркер без доступа к сессии, контракты

**`GdiJobArg`:** `PrintSession *s` (только `&s->cancel`, handshake,
DONE-HWND), `HWND dlg`, `HDC hdc`, `BrdPrintLayout *layout`
(не владеет; сессия живёт до выхода воркера), `WinGdiPageSetup setup`,
`BrdPrintStyle style` (копия), `BrdPrintColors colors` + приватная
палитра, `float font_px`, `WCHAR *job_name` (копия), `first/last`.
Никаких других чтений `PrintSession`.

- Поток — `_beginthreadex`/`_endthreadex` (`<process.h>`), без
  `CREATE_SUSPENDED`/`ResumeThread` (DONE диспатчится только после
  возврата `start_job`; handle уже сохранён — подтверждено аудитом).
  Отказ создания — `job_arg_free` + false (вызывающий удаляет DC).
- `job_abort_proc`: читает `g_job_cancel` (CAS-load); нет флага →
  TRUE (не абортить); `SP_OUTOFDISK` → FALSE; `g_sess` не читается.
- `g_job_cancel` выставляет `start_job` до `_beginthreadex`; воркер
  после `win_print_job_run` снимает **CAS**-ом (не затирает флаг
  следующего job'а).
- Прогресс: окно передаёт `job_paint` (window-local): зовёт
  `win_print_gdi_paint_page`, затем `PostMessage
  WM_APP_PRINT_PROGRESS(page,total)` при `page==last` или
  `(page-first)%16==0`. Общий thunk/`WinPrintGdiPaint` не меняются.
- DONE: `PostMessageW` с 3 попытками (10 мс), при отказе — warn;
  окно уничтожено — пост просто не нужен.
- `win_print_job_run`: отказ `start_doc` → `CANCELED`, если cancel
  взведён (иначе FAILED), `abort_doc` не зовётся (doc не открыт);
  отказ `end_doc` при cancel → CANCELED, abort остаётся ровно один.
- Шапка/комментарии владения: DC/layout — сессия, освобождаются
  после выхода воркера; воркер владеет arg-копиями.

## 3. F15 — teardown без UI-join

- `worker_finish(s, ms)`: `WaitForSingleObject`; `WAIT_OBJECT_0` →
  `CloseHandle`, `job_active=0`, `DeleteDC(job_hdc)` (и если
  `job_thread==NULL`, DC всё равно удалить defensively), true;
  `WAIT_TIMEOUT`/`WAIT_FAILED` → false (лог для FAILED).
- `WM_APP_PRINT_DONE`: `worker_finish(2000)`; успех — обычный путь;
  таймаут — `closing=true` + `DestroyWindow` (teardown доведёт).
- `session_teardown`: `closing=true`, `InterlockedExchange(cancel,1)`,
  `g_sess=NULL` (если совпадает); `worker_finish(2000)`:
  - успех — `session_free`;
  - иначе — handshake: `prev = InterlockedCompareExchange(&orphaned,
    1, 0)`; `prev==2` (воркер уже закончил) → `session_free`; иначе
    teardown уходит, воркер в конце (после DONE-поста, снятия
    `g_job_cancel`, всех чтений сессии) делает
    `if (InterlockedExchange(&orphaned, 2) == 1) session_free(s);`.
  - вечный воркер — сессия утекает до выхода процесса (лог); UI не
    висит; F23/S6 не расширяем.
- `session_free`: layout, painter, палитра, job_name, `dev_mode/
  dev_names`, CoUninitialize (если взят), free; `g_sess` уже снят.
- UI после detach к сессии не обращается (`g_sess=NULL`, окно
  разрушено); воркер касается только `cancel`, `orphaned`, `dlg`.

## 4. G1 — Apply обновляет превью, выбор запоминается

**`PrintSession`:** `HGLOBAL dev_mode, dev_names` — последний выбор;
освобождаются в `session_free`. `measure_default(owner, ...)` получает
owner для `PRINTDLGEXW` (сейчас NULL, доки требуют валидный HWND;
`PD_RETURNDEFAULT` — оба handles NULL, как и раньше).

**`print_command`:**
- `PRINTDLGEXW` — **heap** (calloc/free; доки требуют динамическую
  структуру).
- `pd.hDevMode/Names` = дубликаты сессионных (`dup_hglobal`); сессия
  не трогается до результата.
- После `PrintDlgExW` и liveness:
  - `g_sess != s`: на `SUCCEEDED` освободить `pd`-handles/DC, вернуть.
  - `FAILED`: лог; `pd`-handles не трогать (undefined), сессия цела;
    `dwResultAction` на ошибке не логировать.
  - `SUCCEEDED`: забрать `pd.hDevMode/Names` в сессию (для всех
    действий; NULL — оставить старое, старое освободить), `pd.*=NULL`.
- `PD_RESULT_PRINT` — текущий путь (job получает `pd.hDC`).
- `PD_RESULT_APPLY` — adopt без job:
  - DC: `pd.hDC`, иначе `CreateDCW` по `hDevNames`+`hDevMode`
    (lock/unlock, fallback); `setup_from` в **локальную** `measured`;
  - `win_gdi_page_setup_changed(&measured, &s->setup)` → relayout из
    `brd_print_layout_doc(s->layout)`; успех → `s->layout=new`,
    `s->setup=measured`, `page=1`, `update_ui` + invalidate; ошибка →
    тост, старые layout+setup;
  - DC удалить, если создан/больше не нужен.
- `PD_RESULT_CANCEL` — ничего; `hDC` удалить, если вернулся.
- Повторный Print... в этом окне сеет диалог сохранёнными handles.
  Новое окно после успешной печати начинает с default-принтера
  (session-scoped — как в handoff; персист за пределами сессии вне
  объёма).

## 5. Тесты и приёмка

- `test_print_gdi_win32`: новые job-loop кейсы —
  `start_doc`-отказ с cancel → CANCELED и `abort_doc==0`;
  `start_doc`-отказ без cancel → FAILED, `abort_doc==0`;
  `end_doc`-отказ при cancel, выставленном на последней странице →
  CANCELED, ровно один abort (использовать `JobCounters.cancel_at`).
- Окно/диалог в тестах не линкуются — F9/G1/handshake без
  автотестов (в плане зафиксировано честно).
- Ручная приёмка (нужен `bred4.exe`): Print... → landscape → Apply →
  превью альбомное; повторный Print... помнит выбор; Print после
  Apply печатает альбом; **Cancel** диалога не меняет превью и выбор
  помнится; **IDOK-Cancel** задания → кнопка снова «Print...», печать
  работает; закрытие окна во время `PrintDlgExW` (F14) не падает;
  закрытие редактора во время печати на offline-принтере — UI не
  висит, процесс выходит; не-default принтер Apply; прогресс
  «Page X / Y» виден и не клипается.

## 6. Гейты

- `build.bat Debug`; `test.bat fast` (65/65, включая
  `test_print_gdi_win32` и `print_gdi_policy`); конец стадии —
  `gate.bat` (Debug 67/67 + perf 4/4).
- Asan: окно не покрыто; `build.bat DebugAsan` — компиляция.
- Release — только по указанию автора (попросить compile-only).

## 7. Порядок коммитов

1. F9 + job-loop cancel-маппинг + тесты.
2. F17/F15: arg-копии, session-cancel + CAS `g_job_cancel`,
   `_beginthreadex`, bounded wait + handshake, window-local прогресс,
   DONE-ретрай, комментарии.
3. G1: dup/take handles, APPLY с локальным setup, heap PRINTDLGEXW,
   owner в `measure_default`, CoUninitialize.

## 8. Риски

- **G1 handle ownership**: MSDN описывает input как «must allocate»,
  возвращённые — «free»; модель dup/take не отдаёт единственную
  копию. На `FAILED` дубликаты могут утечь (bounded, лог) — принято.
- **F15 handshake**: вечный воркер = утечка сессии (не hang); выход
  процесса убивает потоки — F23/S6 не расширяем.
- **g_job_cancel**: один job на процесс/сессию; CAS-снятие защищает
  от затирания следующего; orphan-overlap безопасен (abort читает
  живой флаг сессии).
- **F9**: IDOK остаётся кнопкой Cancel во время job — намеренно.
- **G1 Apply**: любая ошибка оставляет согласованную пару
  layout+setup (локальный `measured`).

## 9. Вне объёма

F23/F4/F2 (S6), импорт-гейт/контракт (S7), mac, персист выбора
принтера между окнами/сессиями, headless-шов для окна.
