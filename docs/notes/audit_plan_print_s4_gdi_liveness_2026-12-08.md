# Аудит плана S4 (GDI liveness + G1) — 2026-12-08

Объект: `plan_print_s4_gdi_liveness_2026-12-08.md`. Независимый аудит
по коду (субагент, read-only), база `45c1a86`. Вердикт: **в исходной
редакции реализовывать нельзя** — четыре блокера в модели владения
(cancel, IDOK, G1-handles, G1-Apply). Все находки учтены в плане
(редакция после аудита).

## Блокеры

**B1. Cancel-владение противоречиво (UAF или мёртвая отмена).**
План держал cancel внутри `GdiJobArg` и одновременно писал его из UI
через `s->job_cancel`: воркер освобождает arg сразу после
`PostMessage(DONE)`, а UI (close/IDOK/teardown) может писать в него
раньше, чем DONE-обработчик снимет `job_active` → UAF; либо UI писал
`s->cancel`, а воркер читал `a->cancel` → отмена не наблюдалась.
**Решение:** cancel остаётся в `PrintSession`, job получает
`&s->cancel`; `g_job_cancel` выставляет `start_job` (до потока),
воркер снимает CAS-ом после `win_print_job_run`; сессия живёт до
выхода воркера (bounded wait/handshake).

**B2. `EnableWindow(IDOK, !busy)` выключал кнопку Cancel задания.**
IDOK — единственная кнопка отмены job (IDCANCEL — Close, закрывает
окно после DONE). **Решение:** IDOK не выключать на время job;
`update_ui` только включает его при `!busy && !closing` (после
ручного disable на «Cancelling...»).

**B3. G1 transfer-in/return-out терял handles на FAILED и CANCEL.**
Сессионные handles обнулялись до вызова; на ошибке — утечка и потеря
принтера, на Cancel — забытый выбор. MSDN: input-handle «you must
allocate», возвращённые — «be sure to free». **Решение:** в `pd` —
дубликаты (`GlobalSize/GlobalAlloc/memcpy`), сессия не трогается до
результата; на `SUCCEEDED` возвращённые handles забираются в сессию
для всех действий (NULL — оставить старое, старое free); на FAILED
сессия цела, `pd`-handles не трогаем (bounded leak); сессия умерла —
free `pd` на успехе.

**B4. G1 Apply сравнивал setup с уже перезаписанным `s->setup`.**
`setup_from` писал прямо в сессию, `win_gdi_page_setup_changed`
сравнивал новое с новым → relayout никогда не запускался, а
`setup`/`layout` рассинхронизировались (paint отвергает чужую cell).
**Решение:** мерить в локальную `WinGdiPageSetup measured`, сравнивать
с `s->setup`; присваивать `setup`+`layout` только после успешного
relayout; любая ошибка — старые значения + тост.

## HIGH

**H1. Fallback reaper'а на бесконечный join возвращал F15.**
**Решение:** reaper-поток убран; bounded wait + last-holder handshake
(`orphaned` 0/1/2): teardown CAS(1,0), воркер `InterlockedExchange(2)`
— ровно одна сторона освобождает; вечный воркер = утечка сессии до
выхода процесса (лог), UI не висит.

**H2. Выход процесса с живым воркером не покрыт F23/S6 (они WinRT).**
**Решение:** handshake не освобождает сессию из UI при живом воркере;
на выходе процесса потоки убиваются ОС, наша память не освобождается
(утечка намеренная). F23/S6 не расширяем.

**H3. DONE-post не проверялся; прогресс мог забить очередь.**
**Решение:** DONE — 3 попытки по 10 мс + warn; прогресс — window-local
wrapper, не чаще 1/16 страниц и на последней; shared
`WinPrintGdiPaint`/thunk не меняются (layering).

**H4. Глобальный `g_job_cancel` мог затереться/прочитаться чужим
job'ом.** **Решение:** снятие CAS-ом (только свой `&s->cancel`), один
job на сессию, orphan-overlap безопасен (abort читает живой флаг
сессии).

**H5. G1 Apply failure paths не описаны.** **Решение:** CreateDCW/
setup/relayout/0 страниц — старые layout+setup + тост; `measured`
локальный.

## MEDIUM

**M1. Запоминание выбора session-scoped:** после успешной печати окно
закрывается, новое окно стартует с default-принтера. **Решение:**
зафиксировано как объём (handoff: round-trip в `PrintSession`);
персист между окнами — вне S4.

**M2. Прогресс в shared-структуре — layering regression.** **Решение:**
window-local paint wrapper, общий API не меняется.

**M3. Механика reaper'а:** заменена handshake; `WAIT_FAILED` —
не освобождать (лог); `g_job_cancel` снимать CAS-ом; `g_sess` — только
если совпадает; teardown идемпотентен.

**M4. Тесты:** добавлены job-loop кейсы start_doc/end_doc-отказ под
cancel; ручная приёмка — IDOK-Cancel (не Close), Cancel→Print помнит
принтер, F14 закрытие во время `PrintDlgExW`, не-default принтер.

**M5. «Окно нельзя тестировать» неточно:** hermetic запрещает
фокус/клавиатуру, а не скрытые окна; реальный блокер — TU окна не
линкуется в тесты. **Решение:** в плане — честно «нулевое
автопокрытие», headless-шов вне объёма.

**M6. `PRINTDLGEXW` на стеке, хотя доки требуют динамическую
структуру; `measure_default` с `hwndOwner=NULL`.** **Решение:** heap в
обоих call-site, owner в `measure_default`.

**M7. CANCEL и NULL-возвраты handles.** **Решение:** забирать
возвращённые на всех `SUCCEEDED`; NULL — оставить старое.

## LOW/INFO

- `CoInitializeEx` без `CoUninitialize` — добавить баланс в
  `session_free`/ранние выходы.
- `worker_finish` при `job_thread==NULL` всё равно удаляет `job_hdc`.
- `job_arg_free` для частичных отказов arg.
- `job_abort_proc` без флага → TRUE.
- Не логировать `dwResultAction` на FAILED.
- Прогресс-лейбл короче («Page X / Y») — влезает в 40 DLU.
- DONE-before-`start_job`-return безопасен: UI не качает сообщения
  внутри `start_job`, DONE диспатчится после возврата; `CREATE_SUSPENDED`
  можно убрать (подтверждено).
- Сессионная lifetime-модель (layout/DC до выхода воркера) корректна;
  остальные чтения сессии — `g_sess` в abort proc (убирается),
  cancel (решение B1), HWND поста (безопасно после destroy).

## Подтверждено по коду

Симптомы F9/F15/F17 реальны (актуальные якоря: cancel
`:435,454,504,743`; `join_worker` INFINITE `:250`; `CreateThread`
`:297`; `ResumeThread` `:305`; worker session reads `:225-234`;
abort proc `g_sess` `:191-192`; IDOK disable `:455,:505`; мёртвый
`WM_APP_PRINT_PROGRESS` `:19,:519-525`; cancel-маппинг
`win_print_gdi_job.c:15-16,32-33`). `test_print_gdi_win32` — 44 кейса
(39 UTEST + 5 UTEST_F); добавление кейсов не меняет счёт ctest.
Гейты корректны: `build.bat Debug`, `test.bat fast` (включает
`print_gdi_policy` и `test_print_gdi_win32`), `gate.bat`; Asan —
compile-only; Release — по указанию.
