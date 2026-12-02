# План шага 2: время жизни печатного сеанса (A3+A4+A5)

Дата: 2026-12-02. Основание: аудит
`docs/notes/audit_print_win32_2026-12-02.md`, находки **A3**, **A4**,
**A5**. Шаг 1 (приватный пул, A1+A7) закрыт. Цель шага — корректно
завершать сеанс по `Completed`, уничтожать message-окно и контекст, не
читать `src_doc` после замены документа.

## 1. Проблема

- **A3**: `print_session_teardown` (`win_print.cpp:984-1020`) снимает
  подписки и роняет `s_sess`, но не уничтожает `Bred4PrintCtl`; `box` в
  `GWLP_USERDATA` держит `shared_ptr<PrintJobContext>` до `WM_DESTROY`
  главного окна. Каждая печать оставляет machine (D3D11/D2D/WIC/DWrite)
  и до трёх клонов документа; исчерпание FloPool фатально.
- **A4**: дверь (a) `PrintTask.Completed` (`959-978`) не вызывает
  teardown: для `Submitted` она лишь взводит 10-секундный таймер, а при
  уже пришедшем completion'е `ShowPrintUI` таймер себя снимает — сеанс
  живёт до 5-минутного cap. Повторный Ctrl+P молча no-op, первая правка
  даёт ложный тост «Printing canceled» уже после `Submitted`.
- **A5**: `ctx->src_doc` — сырой указатель; 1 Гц таймер (`1028-1033`),
  `OptionChanged` (`941-943`) и `build_and_publish` (`387`) читают его
  после замены документа (`session_release`, `win_session.c:284-294`).
  В окне A4 это UAF, в т.ч. при auto-reload.

## 2. Решения

### 2.1 Teardown — настоящая дверь (a)

`Completed` на UI-потоке (probe B/design §5.1) вызывает
`print_session_teardown`:

- `completion == Submitted` → `ctx->submitted = true`, teardown **без**
  `cancel` и без `brd_print_job_cancel`: job уже сдан, а `MakeDocument`
  может ещё сидеть в `Close`; цикл страниц проверяет только `cancel`,
  поэтому спокойно доработает.
- `Canceled/Failed/Abandoned` → `cancel = true`, teardown с
  `brd_print_job_cancel` (неблокирующий контракт — шаг 4 A6).

`persist_style` вызывается в teardown (все двери, включая `Submitted`);
`kTimerShowCap`/`ui_done` удаляются: при teardown на `Completed` они не
нужны, а 5-минутный session-cap остаётся страховкой для открытого
flyout'а без задачи. Completion `ShowPrintUIForWindowAsync` остаётся
только для лога.

### 2.2 Уничтожение окна и сброс кэша (A3)

Teardown (UI-поток, контекст **по значению** — см. §2.5):

1. `if (s_sess == ctx) s_sess = NULL;` — до `DestroyWindow`, чтобы
   вложенный `WM_DESTROY` (сравнение `s_sess == *box`) не вошёл в
   teardown повторно;
2. `closed = true`; `cancel = true`, если не `submitted`;
3. `persist_style`; revoke подписок;
4. `KillTimer` сеанса; сохранить `HWND wnd = ctx->msg_wnd;
   ctx->msg_wnd = NULL;` и, если окно не саморазрушается, `DestroyWindow(wnd)`
   (его `WM_DESTROY` удалит `box`, то есть одну ссылку на контекст);
5. сбросить ComPtr'ы; `current = NULL` и **`cache.clear()`** под
   `layout_mutex` — клоны освобождаются сразу, а не на выходе.

Контекст умирает, когда вернётся последний пул-колбэк (shared_ptr), и
тогда уничтожает machine; приватные пулы шага 1 делают это безопасным с
любого потока. Вызов teardown из `WM_DESTROY` передаёт
`window_being_destroyed = true` и не вызывает `DestroyWindow` повторно.

### 2.3 Флаг `closed` и страховки колбэков

Добавляется `std::atomic<bool> closed` (сеанс окончен; в отличие от
`cancel` не рвёт уже сданный job). Проверяется на входе
`GetPreviewPageCollection`/`Paginate`/`MakePage`/`MakeDocument`, в
`ensure_layout`, в queued-лямбде `ensure_layout` и в
`on_source_requested`. `MakeDocument` в цикле страниц по-прежнему
смотрит только `cancel` (для `Submitted` он должен доработать).

### 2.4 `src_doc` и замена документа (A5)

Указатель остаётся (нужен для переснапшота при смене геометрии), но его
время жизни теперь обеспечивается явно:

- в `WinSession` добавляется шов
  `void (*replace_hook)(void *ud)` + `win_session_set_replace_hook`;
- `session_release` (`win_session.c:284`) вызывает хук **до** закрытия
  старого документа; это единственная точка замены (`install_new/file/
  recovery`, `session_destroy`), поэтому путь не пропустить;
- `win_main.c` регистрирует адаптер, зовущий `win_print_session_abort()`
  (новый C ABI в `win_print.h`): активный сеанс закрывается как
  «document replaced» (teardown с cancel);
- после teardown `s_sess` пуст, таймер убит, подписки сняты, поэтому
  `src_doc` больше не читается; `build_and_publish` защищён `closed`
  (переснапшот после замены невозможен).

`src_doc` документируется как UI-only, валидный до teardown'а по хуку.
Таймер остаётся для правок (тот же документ): `content_version`
сравнивается как раньше.

### 2.5 Передача контекста по значению (иначе UAF shared_ptr)

Teardown может уничтожить окно, а вместе с ним `box` — единственный
`shared_ptr` в `GWLP_USERDATA`. Если teardown принимает
`const shared_ptr&` от `*box`, после `DestroyWindow` ссылка станет
висячей. Поэтому:

- `print_session_teardown(std::shared_ptr<PrintJobContext> ctx, const
  char *why, bool window_being_destroyed)` — по значению;
- `print_ctl_wndproc` WM_TIMER сначала копирует
  `std::shared_ptr<PrintJobContext> sess = *box;` и работает с копией,
  а `box` после teardown не трогает;
- `Completed`-обработчик держит `auto sess = s_sess` (копия).

## 3. API

`win_print.h`:

```c
/* Close the active print session (UI thread) before the document it
 * snapshotted is replaced; no-op when idle. Wired to the session
 * replace hook. */
void win_print_session_abort(void);
```

`win_session.h`:

```c
typedef void (*WinSessionReplaceHook)(void *ud);
void win_session_set_replace_hook(WinSession *s, WinSessionReplaceHook fn,
                                  void *ud);
```

Хук вызывается на потоке, который ставит/уничтожает сессию (UI), до
закрытия исходящего `BrdDoc`. `WinSession` получает два поля; `init`
обнуляет их через `memset`.

## 4. Правки по файлам

1. `win_print.cpp` — teardown по значению, `submitted`/`closed`,
   уничтожение окна, `cache.clear()`, проверки `closed`, teardown на
   `Completed`, удаление `ui_done`/`kTimerShowCap`, show-обработчик
   только логирует, `win_print_session_abort`.
2. `win_print.h` — `win_print_session_abort`, обновлённый комментарий о
   дверях teardown и о вызове abort перед заменой документа.
3. `win_session.{h,c}` — `WinSessionReplaceHook`, поле, сеттер, вызов в
   `session_release` до `brd_doc_close`.
4. `win_main.c` — регистрация адаптера
   `static void print_on_doc_replace(void *ud) { win_print_session_abort(); }`
   сразу после `win_session_init(&g_session)` (до любого install; CLI
   получает no-op).
5. Документация: ARCHITECTURE §13 (threading/UI), PLAN M8.5 (шаг 2),
   статусы A3/A4/A5 в аудите, memo.

## 5. Приёмка (ручная, GUI)

- После `Submitted`: Ctrl+P сразу — второй сеанс стартует; правка
  документа в первые секунды не даёт ложного «Printing canceled».
- Печать 100+ стр. → File → Open/New/Reload во время `Close`: сеанс
  тихо отменяется, крэша нет; после выхода — `flo exit: 0` без LEAK.
- Закрытие окна во время задачи: teardown, окно не зависает дольше
  `Close` (A6 — отдельный шаг).
- Отмена в flyout: тост/лог, повторная печать работает.
- 5 минут с открытым flyout без задачи: сеанс закрывается по cap.

## 6. Проверки

`build.bat Debug`, `test.bat fast` (58/58; frontend автотестами не
покрыт, см. A15). Release/Asan/gate — в конце серии.

## 7. Не входит в шаг

A2 (статики глифового движка), A6 (блокирующий Cancel — teardown всё ещё
зовёт `brd_print_job_cancel` для не-submitted), A8-A19. Автотест
frontend-сеанса — шаг 7 (A15).

## 8. Риски

- **`Completed` и `Close`**: teardown на `Submitted` не выставляет
  cancel и не зовёт `job_cancel`; `MakeDocument` дорабатывает на пуле.
  Контекст/machine живут до возврата колбэка и освобождаются на его
  потоке (D2D/D3D release — без других пользователей; COM-апартамент
  не трогаем).
- **Два сеанса одновременно (старый `Close` + новый print)**: машины и
  пулы независимы; общий глифовый движок всё ещё гоняется (A2, шаг 3).
- **Хук замены** вызывается и из `win_session_destroy` на выходе:
  `s_sess` к этому моменту обычно NULL (окно-ребёнок разрушено), вызов
  no-op; если нет — teardown без окна корректен.
- **5-минутный cap** по-прежнему может оборвать долго открытый flyout
  (A19, отдельный пункт).

## 9. Статус — СДЕЛАНО 2026-12-02

Реализовано с правками аудита: teardown по значению, `closed`/`submitted`,
уничтожение окна, `cache.clear()`, atomic `msg_wnd`, teardown на
`Completed`, удалены `ui_done`/`kTimerShowCap`; хук
`win_session_set_replace_hook` в `session_release` + адаптер в
`win_main.c` + `win_print_session_abort`; обработчики
`PrintTaskRequested`/`SourceRequested`/`OptionChanged`/`Completed`
привязаны к своему контексту через `weak_ptr` (поздний колбэк старого
сеанса не трогает новый). Новый тест
`test_session_win32/ReplaceHookRunsBeforeClose` (хук до закрытия
документа). `test.bat fast` 58/58. GUI-приёмка по §5 — за автором;
Release/Asan/gate — в конце серии.
