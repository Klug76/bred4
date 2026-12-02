# Аудит плана шага 2 (время жизни печатного сеанса) — 2026-12-02

Проверка `plan_print_fix_lifetime_2026-12-02.md` против кода до
реализации. Ссылки — `файл:строка`.

## 1. Подтверждено

- **`Completed` приходит на UI/STA**, `Completed(Canceled)` возможен при
  живом `MakeDocument` (дизайн §5.1, probe B: «Completed/Abandoned — UI,
  lifetime до completion»). `remove_Completed` из собственного
  обработчика безопасен: источник события держит ссылку на делегат на
  время dispatch, наш `ComPtr` можно сбросить.
- **`MakeDocument` в цикле проверяет только `cancel`**
  (`win_print.cpp:563-568`), а `closed` не смотрит — значит после
  teardown на `Submitted` (cancel=false) задание корректно доработает
  `Close` (`604`). Проверка `closed` на входе (`538`) не мешает: вход уже
  пройден.
- **`session_release` — единственная точка закрытия старого документа**
  (`win_session.c:284-294`); вызывается из `install_new/file/recovery`
  (`win_session.c:341,363,386`) и `win_session_destroy` (`:335`).
  Хук перед `brd_doc_close` покрывает все замены и выход.
- **Все install-вызовы идут с UI-потока**: `doc_load_enc_err`
  (`win_main.c:616`, open/reload/auto-reload), `doc_new`
  (`win_main_save.c:58`), startup empty (`win_main.c:1836`), recovery
  (`win_main_recovery.c:114`); CLI — main-поток, `s_sess` пуст.
- **`win_session_init` обнуляет WinSession `memset`-ом**
  (`win_session.c:323-330`), новые поля хука инициализируются нулём;
  `win_session_destroy` после `session_release` тоже `memset` (`:335-337`).
- **`src_doc` читают только UI-потоковые места**: таймер (`1028-1033`),
  `OptionChanged` (`941-943`), `build_and_publish` (`387`, всегда UI:
  inline по tid или queued-задача). После teardown таймер убит, подписки
  сняты, `Paginate`/лямбда проверяют `closed` — чтения после освобождения
  документа нет.
- **`print_ctl_wndproc` WM_TIMER** передаёт `*box`; teardown уничтожит
  окно и `box`, поэтому нужна локальная копия shared_ptr до вызова
  (правка §2.1 аудита).
- **`WM_DESTROY` уже удаляет box** (`1071-1078`); при teardown из него
  нельзя звать `DestroyWindow` повторно — флаг
  `window_being_destroyed` + `msg_wnd = NULL`.
- **`persist_style` идемпотентен** (`persisted`, `802-811`) и может
  вызываться из teardown на любой двери; `style_changed` пишет prefs на
  UI-потоке.
- **`kTimerShowCap`/`ui_done`** используются только в show-обработчике,
  таймере и teardown — удаление полное.
- **Удаление `ui_done` не ломает completion `ShowPrintUI`**: обработчик
  остаётся для лога и не зависит от контекста; после teardown его вызов
  безопасен.
- **Приватные пулы шага 1** делают `brd_print_layout_destroy`/machine
  release безопасными на потоке пула; `cache.clear()` в teardown не
  конфликтует с пул-колбэками (shared_ptr держит layout).

## 2. Правки плана (внесены до реализации)

1. **`msg_wnd` — `std::atomic<HWND>`**: `ensure_layout` читает его с пула
   (`445`), teardown пишет NULL с UI; обычный HWND даёт data race.
   `win_print_show` делает `store`, `ensure_layout` — `load`, teardown —
   `exchange(nullptr)`.
2. **`preview.Reset()` перенести под `layout_mutex`** (заодно закрывает
   A13): сейчас teardown (`1014`) сбрасывает ComPtr без лока, а
   `Paginate`/`MakePage` копируют его под локом (`640-644`, `659-663`).
3. **`MakeDocument` не проверяет `closed` в цикле страниц** — только на
   входе; для `Submitted` цикл должен доработать. В плане это сказано,
   но фиксирую как обязательный инвариант.
4. **WM_TIMER: копия `sess = *box` до `print_session_tick`**, после
   teardown `box` не читать (окно/box могут быть уничтожены).
5. **Teardown строго по значению** (`std::shared_ptr<PrintJobContext>`):
   иначе `DestroyWindow` → `WM_DESTROY` → `delete box` оставляет
   висячую ссылку у вызывающего.
6. **`s_sess = NULL` до `DestroyWindow`**, чтобы вложенный `WM_DESTROY`
   не вошёл в teardown повторно (сравнение `s_sess == *box`).
7. **`win_print_session_abort` — UI-only**, документировать; в CLI
   headless `s_sess` пуст, хук — no-op.
8. **`win_session.h` не тянет `win_print.h`**: шов — generic
   `WinSessionReplaceHook`; адаптер регистрируется в `win_main.c` сразу
   после `win_session_init`, до любого install.
9. **Регистрация хука в `wWinMain` до CLI-ветки**: CLI-загрузка тоже
   проходит через `session_release`, вызов no-op.
10. **Тесты не меняются**: хук не установлен в тестовых сессиях (NULL),
    поведение прежнее. Автотест frontend-сеанса — шаг 7 (A15);
    приёмка шага — ручная (GUI).
11. **Обработчики привязываются к своему контексту, а не к `s_sess`**:
    `PrintTaskRequested`/`SourceRequested`/`OptionChanged`/`Completed`
    получают `weak_ptr<PrintJobContext>` и на входе делают `lock()`.
    Иначе поздний колбэк старого сеанса после старта нового читал
    `s_sess` = новый контекст и мог снять/отменить чужой сеанс
    (`Completed`), опубликовать чужой стиль (`OptionChanged`) или
    подставить чужой source. Захват weak — в момент создания колбэка;
    после teardown `lock()` пуст.

## 3. Остаточные риски, принятые в шаге

- `brd_print_job_cancel` для не-submitted по-прежнему под machine-lock
  (A6, шаг 4): teardown при правке/замене может ждать `Close`.
- Два сеанса (старый `Close` + новый print) делят глифовый движок
  (A2, шаг 3).
- 5-минутный cap может оборвать открытый flyout (A19).
- `submitted` выставляется только по `Completed(Submitted)`; если
  пользователь заменит документ между Submit и Completed, abort
  отменит job (контракт «правка/замена → cancel»), хотя задание уже
  могло уйти в спулер. Принято: замена документа — явная отмена.

## 4. Вердикт

План согласован с кодом; правки §2 внесены. Реализация: teardown на
`Completed`, уничтожение ctl-окна и `cache.clear()`, `closed`-флаги,
атомарный `msg_wnd`, хук замены `WinSession` + `win_print_session_abort`,
удаление `ui_done`/show-cap. Проверки: Debug + fast; GUI-приёмка по
§5 плана.

## 5. Реализовано (02.12)

Все правки §2 внесены, включая привязку обработчиков к своему контексту
через `weak_ptr` (п. 11); `test.bat fast` 58/58, включая новый
`test_session_win32/ReplaceHookRunsBeforeClose` (хук вызывается до
`brd_doc_close`, документ в этот момент ещё установлен). Остаточные
риски §3 остаются на шаги 3 (A2), 4 (A6) и 7 (A19/A15).
