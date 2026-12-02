# Аудит плана шага 4 (неблокирующий Cancel) — 2026-12-02

Проверка `plan_print_fix_cancel_2026-12-02.md` против кода до реализации.

## 1. Подтверждено

- **Close держит `m->lock` на весь вызов** (`win_d2d_print.cpp:699-715`);
  Cancel берёт тот же лок (`717-726`). Teardown на UI зовёт cancel
  (`win_print.cpp:1024-1025` для non-submitted).
- **Probe A2**: `Cancel()` с другого потока во время job вернул S_OK за
  0.5 мс, `AddPage` — `0x8007003F`, `Close` — `0x8899002B`; латентность
  9.3 мс. Контракт неблокирующего Cancel подтверждён.
- **`m->pkg` используется только job-функциями** (`begin`, `begin_named`,
  `close`, `cancel`, `destroy`); других читателей нет — отдельный
  cancel_mutex покрывает весь указатель.
- **begin/begin_named уже держат `m->lock`** и освобождают старый
  ctl/pkg в начале (`520-528`, `559-567`); добавление cancel_mutex не
  меняет порядок «m->lock → cancel_mutex».
- **`job_begin_pkg` вызывается под `m->lock`** (`520`,`559`) и пишет
  `m->ctl`; публикация `pkg` после успеха — единственное место, где
  `job_open` становится true.
- **`brd_print_machine_destroy`** освобождает ctl/pkg без лока
  (`135-147`); lifetime машины гарантирован контекстом (последний
  shared_ptr), но мьютекс на pkg делает гипотетический поздний cancel
  безопасным по указателю.
- **Существующий тест** `test_print_win32/job_cancel_and_reuse` проверяет
  cancel → `Close` fail → повторный job; семантика сохраняется:
  `Cancel()` под cancel_mutex, `Close` после возврата ставит
  `job_open = false` и отпускает pkg.
- **Mem target Cancel** (`MemPrintTarget::Cancel`, `1145-1149`) —
  `cancelled_ = true`, быстрый; тест не требует блокирующего Close.

## 2. Правки плана (внесены до реализации)

1. **`job_open` выставляется в том же критическом сечении, что и
   `m->pkg`** — cancel, пришедший между `job_begin_pkg` и публикацией,
   делает no-op; `MakeDocument` проверит `cancel` перед первой страницей
   и позовёт cancel снова.
2. **В begin/begin_named старый pkg отпускается под cancel_mutex с
   `job_open = false`** (до создания нового); это же снимает «cancel
   после закрытия».
3. **Close отпускает pkg только после возврата `Close`** и под
   cancel_mutex — cancel во время Close видит `job_open = true` и валит
   job (probe A2), а после закрытия уже не зовётся.
4. **Cancel держит cancel_mutex на время `pkg->Cancel()`** — исключает
   два параллельных Cancel и Cancel-after-close; вызов короткий
   (probe ~0.5 мс), UI ждёт максимум его, но не `Close`.
5. **destroy** берёт cancel_mutex вокруг pkg (порядок с m->lock не
   возникает: destroy локов не держит).
6. **Отдельного автотеста «cancel не ждёт Close» нет**: нужен
   блокирующийся fake Close (production seam ради теста не добавляем);
   проверка ручная — правка/выход во время 100-страничной задачи.

## 3. Вердикт

План согласован с кодом; правки §2 внесены. Реализация: `cancel_mutex` +
`job_open`, cancel без `m->lock`, публикация/освобождение pkg в
begin/close/destroy. Проверки: Debug, `test_print_win32` (job-кейсы),
fast; ручной сценарий «правка во время 100 стр.».

## 4. Реализовано (02.12)

Правки §2 внесены; `test_print_win32` 16/16, `test.bat fast` 58/58.
Полный линк exe не выполнялся: на машине запущен `bred4.exe`
(не наш процесс), LNK1168; компиляция объектов и тестовые цели зелёные.
Ручной сценарий отмены — в приёмку.
