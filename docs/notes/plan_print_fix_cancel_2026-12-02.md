# План шага 4: неблокирующий Cancel (A6)

Дата: 2026-12-02. Основание: аудит
`audit_print_win32_2026-12-02.md`, находка **A6**. Шаги 1–3 закрыты.
Цель — `brd_print_job_cancel` не должен ждать machine-lock, который
`brd_print_job_close` держит вокруг блокирующего `Close` (~10 с на
100 страниц).

## 1. Проблема

`brd_print_job_close` (`win_d2d_print.cpp:699-715`) берёт `m->lock` и
держит его на всё время `ctl->Close()`. `brd_print_job_cancel`
(`717-726`) берёт тот же `m->lock`. Teardown на UI (правка, замена
документа, закрытие окна — `win_print.cpp:1024-1025`) вызывает cancel и
зависает до конца `Close`. Design §5.4/§6.3 требует неблокирующий Cancel;
probe A2 подтвердил, что `IPrintDocumentPackageTarget::Cancel()` с
другого потока во время `Close` возвращает S_OK (~0.5 мс) и валит
AddPage/Close.

## 2. Решение

Отдельный мьютекс **только для указателя на package target** и флага
открытого job; `m->lock` (страницы/Close) cancel не берёт вообще.

Поля `BrdPrintMachine`:

```c
std::mutex cancel_mutex;               /* pkg + job_open only            */
IPrintDocumentPackageTarget *pkg;      /* guarded by cancel_mutex      */
bool job_open = false;                 /* guarded by cancel_mutex      */
```

Порядок блокировок: `m->lock` → `cancel_mutex` (begin/close берут
cancel_mutex под m->lock); cancel берёт **только** cancel_mutex →
инверсии нет.

- `brd_print_job_cancel`: под `cancel_mutex`, если `job_open && pkg` →
  `pkg->Cancel()`; m->lock не трогает, поэтому UI не ждёт `Close`.
  `Cancel()` — быстрый неблокирующий вызов (probe A2); держим мьютекс на
  время вызова, чтобы не звать Cancel после закрытия и не гонять два
  Cancel одновременно.
- `brd_print_job_close`: как и раньше, `m->lock` на `Close`; после
  возврата `Close` (ctl release) — под `cancel_mutex`:
  `job_open = false; pkg->Release(); pkg = NULL;`. Освобождение pkg
  происходит только после Close, поэтому cancel, пришедший во время
  Close, видит `job_open = true` и валит job.
- `brd_print_job_begin`/`_named`: старый pkg освобождается под
  `cancel_mutex` (`job_open = false`); после успешного
  `job_begin_pkg` новый pkg публикуется под `cancel_mutex` с
  `job_open = true`.
- `brd_print_machine_destroy`: pkg освобождается под `cancel_mutex`
  (защита от гипотетического позднего cancel; lifetime машины и так
  гарантирован контекстом).

Окно между `job_begin_pkg` и публикацией pkg: cancel в этот момент —
no-op, но `MakeDocument` проверяет `ctx->cancel` перед каждой страницей и
позовёт cancel снова; UI-teardown уже выставил флаг.

## 3. Правки

1. `src/platform/win32/d2d_com/win_d2d_print.cpp` — поля, begin/begin_named,
   close, cancel, destroy; комментарии контракта.
2. `src/platform/win32/d2d_com/win_d2d_print.h` — уточнить
   `brd_print_job_cancel`: «не берёт page/job lock, безопасен рядом с
   блокирующим Close».
3. Тесты: существующий `test_print_win32/job_cancel_and_reuse` (cancel →
   Close fail → reuse) остаётся; отдельный тест «cancel не ждёт Close»
   требует блокирующегося фейка Close (production seam ради теста не
   добавляем). Проверка — ручная: правка во время 100-страничной задачи,
   UI не замирает; выход во время Close не висит.

## 4. Проверки

`build.bat Debug`, `test_print_win32`, `test.bat fast` (58/58).
Release/Asan/gate — в конце серии.

## 5. Не входит в шаг

A8 (NULL ticket), A9/A10, P2/P3, A20. GUI-приёмка с физическим принтером
— за автором.

## 6. Риски

- **`Cancel()` под cancel_mutex**: если драйвер/таргет задержит Cancel,
  UI задержится на это время (probe: ~0.5 мс, контракт target —
  неблокирующий). Альтернатива (AddRef + Cancel без лока) допускает
  Cancel после закрытия job и параллельные Cancel — хуже по
  предсказуемости.
- **Close → cancel_mutex**: close после `Close` берёт cancel_mutex;
  cancel в этот момент уже завершается (быстро), взаимной блокировки
  нет (cancel не берёт m->lock).
- **Begin → cancel_mutex** под m->lock: короткая секция освобождения
  старого pkg; cancel может подождать её, но не `Close`.

## 7. Статус — СДЕЛАНО 2026-12-02

Реализовано: `cancel_mutex` + `job_open` в `BrdPrintMachine`, cancel без
page-lock, публикация/освобождение pkg в begin/begin_named/close/destroy;
комментарий контракта в `win_d2d_print.h`. `test_print_win32` 16/16
(job-кейсы), `test.bat fast` 58/58. Полная Debug-сборка exe временно
блокирована запущенным `bred4.exe` (LNK1168); компиляция и тестовые цели
зелёные. Ручная проверка «правка во время 100 стр.» — за автором.
