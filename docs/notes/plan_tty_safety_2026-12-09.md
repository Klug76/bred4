# План: tty — защита данных и базовый UX (этап 1 аудита)

Дата: 2026-12-09. Источник: аудит проекта (HEAD `01eadd7`) и аудит
этого плана (`docs/notes/audit_plan_tty_safety_2026-12-09.md`).
Решения автора: перезапись — `y/n` через существующий
`TTY_MODE_CONFIRM`; snapshot v2 — этап 2; Win32 — отдельная фаза.

## 1. Цель и границы

Убрать необратимую потерю данных в tty и закрыть базовые UX-разрывы
относительно win/mac. Ядро и Win32/mac-слои не меняются; срез целиком
платформенный (`src/platform/tty`).

В срезе: подтверждение перезаписи в Save As и Print to PDF; Ctrl+S на
безымянном буфере; File→New с dirty-confirm; страницы PDF без
рисуемых глифов; чёрный футер; межпроцессная блокировка конфигов.

Не входит: таймаут `lp`/`lpstat`, PATH-поиск clipboard-инструментов,
формат PDF, recovery, новые диалоги.

## 2. Решения (после аудита плана)

1. **`confirm_goal` не подменяется.** Новый независимый флаг
   `a->confirm_target` + `confirm_path[4096]`, `confirm_path_is_pdf`,
   `confirm_target_resume`. Исходный `confirm_goal` (Quit/Open/
   OpenRecent/Reload) остаётся нетронутым, поэтому после `n` и
   повторного Enter с новым путём продолжение dirty-goal работает.
   - `confirm_answer` проверяет `confirm_target` **первым**;
   - `y` — выполнить отложенное действие через публичный
     `tty_minibuf_confirm_apply(a)`;
   - `n`/Esc — `confirm_target=false`, `mode=TTY_MODE_PROMPT`, поле
     `mb` не тронуто;
   - `confirm_goal` при этом не меняется и не сбрасывается.
2. **Resume — исчерпывающий switch.** `tty_keys_confirm_resume`:
   `OPEN` → промпт Open, `OPEN_RECENT` → открыть запись, `QUIT` →
   `quit=true`, остальные — no-op. Никакого `else quit`.
3. **Публичный шов выполнения.** `tty_minibuf_confirm_apply()` в
   `tty_prompt.{h,c}`: берёт `confirm_path`/флаги, добавляет raw-путь в
   path history только для Save As, выполняет `save_as_commit` или
   `print_pdf_commit`, очищает target-поля. Статические
   `mb_expand`/`print_options`/`job_title` остаются внутри prompt.c.
4. **Same path.** `sess.path` уже абсолютный и канонический
   (`session_abs_path` при open/save). Сначала лексическое сравнение —
   при совпадении никаких FS-вызовов. Иначе `stat` **только** явно
   введённой цели (пользователь нажал Enter) и `tty_file_canonical`
   тоже только цели; результат сравнивается с `sess.path`. MRU и
   path-history не резолвятся и не статятся — инвариант «не будить
   диск» не нарушается. Если это текущий файл — Save As ведёт себя как
   обычный Save: `tty_minibuf_close`, затем
   `tty_session_save_flow` (сохраняется disk-changed confirm). Pending
   resume переносится в новое поле `a->save_resume`, и
   `tty_session_save_flow`/`TTY_CONFIRM_OVERWRITE` вызывают
   `tty_keys_confirm_resume` после успешной записи.
5. **Каталог — не цель перезаписи.** `tty_file_is_dir` отсекает
   confirm; запись/рендер сами сообщат ошибку. `stat_ex == false`
   (существующий, но недоступный путь) не считается «отсутствующим
   файлом» для вопроса; запись сообщит причину.
6. **Ctrl+S на Untitled** → `tty_minibuf_begin(SAVE_AS, "")` без
   отдельного dirty-confirm.
7. **File→New** — уже существующий серый пункт: `en_always` +
   `TTY_ACT_NEW`. Грязный документ → `TTY_CONFIRM_NEW`; `y`/Enter —
   `tty_session_install_new`, `n`/Esc — отмена. Отдельная ветка в
   `confirm_answer` до generic-веток; текст вопроса в `tty_render.c`.
8. **PDF.** В цикле страниц добавить только `tty_print_pdf_page_begin`
   (page_end уже безусловный); футер — `tty_print_pdf_set_color(0,0,0)`
   перед `paint_footer`.
9. **Лок конфигов.** Шов в `tty_file_io`: `TtyFileLock` (fd),
   `tty_file_lock_acquire` (mkdir каталога, `open(O_RDWR|O_CREAT|
   O_CLOEXEC,0600)` с EINTR-retry, `flock(LOCK_EX)` с EINTR-retry),
   `tty_file_lock_try_acquire` (LOCK_NB, для теста конкуренции),
   `tty_file_lock_release` (LOCK_UN + close, идемпотентно). Лок
   нереентрантный; вложенных commit нет. Все read-merge-write
   (`mru`, `paths`, `find`, `settings`, `clear_mru`) берут лок и
   отпускают его на каждом выходе. Только `tty_file_io.c` открывает
   файлы (fs_policy_tty сохраняется).

## 3. Файлы

| Файл | Изменение |
|---|---|
| `tty_prompt.h` | `TTY_CONFIRM_NEW`, `tty_minibuf_confirm_apply` |
| `tty_app.h` | `confirm_target`, `confirm_path`, `confirm_path_is_pdf`, `confirm_target_resume`, `save_resume` |
| `tty_prompt.c` | target-check, canonical-same-path, deferred apply, `save_as_commit`/`print_pdf_commit`, history на `y` |
| `tty_keys.c` | Ctrl+S flow, `TTY_ACT_NEW`, target/NEW confirm, исчерпывающий resume |
| `tty_keys.h` | `TTY_ACT_NEW` |
| `tty_menu.c` | New: `en_always`/`TTY_ACT_NEW` |
| `tty_render.c` | тексты target-confirm и New |
| `tty_print.c` | page_begin, цвет футера |
| `tty_file_io.h/.c` | `TtyFileLock` + acquire/try/release |
| `tty_session.c` | лок в commit-функциях; resume в save_flow/overwrite |
| `tests/test_tty_app.c` | overwrite/Ctrl+S/New/PDF/quit-resume |
| `tests/test_print_tty.c` | пустые/таб-страницы, футер |
| `tests/test_tty_file_io.c` | lock lifecycle + конкуренция |
| `docs/keys.md`, `docs/ARCHITECTURE.md`, `memo/facts-common.md` | поведение, lock-файл |

## 4. Потоки

### 4.1 Save As / Print to PDF: существующая цель

```
mb_execute(SAVE_AS):
  path = expand(mb.buf)
  if is_dir(path): обычная запись (ошибка от save)
  if same_canonical(path, sess.path):
      resume = confirm_save_as; mb_close; save_resume = resume
      tty_session_save_flow(); return
  if stat_ex(path).exists:
      confirm_target = true; confirm_path = path
      confirm_path_is_pdf = false
      confirm_target_resume = confirm_save_as
      mode = CONFIRM; return          // mb не трогаем, history не пишем
  обычный save_as_commit(path, confirm_save_as)

mb_execute(PRINT_FILE):
  path = expand(mb.buf)
  if !is_dir(path) && stat_ex(path).exists:
      confirm_target = true; confirm_path = path
      confirm_path_is_pdf = true; mode = CONFIRM; return
  print_pdf_commit(path)
```

Target confirm:
- `y`/Enter → `mode=NONE`; `tty_minibuf_confirm_apply()`.
- `n`/Esc → `confirm_target=false`; `mode=PROMPT`; target-поля
  очищены; `mb` и `confirm_goal` не тронуты.

`tty_minibuf_confirm_apply`:
- Save As: `tty_path_hist_add(mb.buf)` (raw), затем
  `save_as_commit(confirm_path, confirm_target_resume)`;
- PDF: `print_pdf_commit(confirm_path)`;
- очистить target-поля.

`save_as_commit(path, resume)` — общий с прежним кодом: подменить
`sess.path/has_path`, закрыть промпт, `tty_session_save`; при успехе
`tty_session_apply_language`, при `resume` — `tty_keys_confirm_resume`;
при ошибке вернуть старые path/has_path.

### 4.2 Ctrl+S

```
save_flow:
  if !has_path: mb_begin(SAVE_AS, ""); return
  if disk_changed: confirm_goal=OVERWRITE; mode=CONFIRM; return
  if save() && save_resume: save_resume=false; confirm_resume()
```

`TTY_CONFIRM_OVERWRITE` y: save(); при `save_resume` — resume.
n: reload; `save_resume=false`.

### 4.3 File→New

```
act NEW:
  if dirty: confirm_goal=NEW; mode=CONFIRM
  else install_new()
confirm NEW:
  y/Enter -> mode=NONE; install_new()
  n/Esc   -> mode=NONE
```

### 4.4 PDF

- `page_begin` до рядов; `page_end` уже безусловный;
- `set_color(0,0,0)` до футера.

## 5. Тесты

`test_tty_app`:

1. Save As в существующий файл: confirm; `n` — файл цел, промпт с тем
   же текстом; `y` — перезаписан.
2. Save As по текущему пути (в т.ч. relative/`~`) — без confirm.
3. Save As в новый путь — без confirm.
4. Ctrl+S на Untitled → Save As → файл создан, dirty снят.
5. File→New чистый/грязный: `n` сохраняет документ, `y` создаёт
   пустой, undo пуст.
6. Dirty Quit → y → существующий путь → target confirm → n → новый
   путь → Enter: quit выполняется, файл сохранён (регресс на
   `confirm_goal`).
7. Print to PDF в существующий путь: confirm; `n` — файл цел; `y` —
   перезаписан.
8. Меню: New больше не DIM (`test_tty_app.c:883` обновить).

`test_print_tty`:

9. Blank/tab-only первая страница при `page_numbers=false` и контенте
   на второй: `/Count 2`; trailing-пустые страницы по-прежнему
   тримятся (внутренняя страница, не хвостовая).
10. Футер: `syntax_colors=true`, lex-attached C-документ, последний
    `rg` в PDF — `0 0 0` (старый код оставит цвет комментария).

`test_tty_file_io`:

11. Lock lifecycle: acquire создаёт `<XDG>/bred4/state.lock`, release
    идемпотентен, повторный acquire проходит.
12. Конкуренция: fork-ребёнок держит lock, `try_acquire` родителя
    возвращает false; после release родитель acquires.

## 6. Гейты

- Debug + `ctest -LE perf`; DebugAsan, UBSan, TSan — те же наборы;
- `fs_policy_tty`, `test_hermetic`;
- живая приёмка pty/Terminal: Save As/PDF `y/n`, Ctrl+S Untitled,
  File→New dirty, quit→save-existing; `flo exit: 0`.

## 7. Риски

| Риск | Мера |
|---|---|
| confirm_target перетирает dirty-goal | отдельный флаг, `confirm_goal` не трогаем; регресс-тест 6 |
| `confirm_save_as` сбрасывается close | resume копируется в `confirm_target_resume`/`save_resume` до close |
| NEW Enter молча теряет правки | отдельная ветка до generic; `y` только по явному вопросу |
| `n`/Esc теряют введённый путь | `mb` не закрывается; возврат в PROMPT |
| relative/`~` путь к себе даёт ложный confirm | lexical-first, canonical только цели и только после Enter |
| Сравнение путей будит не-текущий диск | MRU/path-history не статятся/не резолвятся; FS-вызов только для явно запрошенной цели |
| Лок: нет каталога/частичный выход | mkdir в acquire; release на всех return; try для теста |
| Пустая страница тест проходит на старом коде | `page_numbers=false` + контент на следующей странице |
| `clear_mru` не merge-семантика | лок берём, но acceptance не обещает resurrection-защиту |
| Старые тесты меню ждут DIM New | обновить одно ожидание |

## 8. Приёмка

- [ ] Save As/Print to PDF не перезаписывают файл без `y`; `n`/Esc
      возвращают в промпт.
- [ ] Save As по текущему пути не спрашивает.
- [ ] Ctrl+S на Untitled открывает Save As.
- [ ] File→New работает на чистом/грязном, правки не теряются без `y`.
- [ ] Dirty Quit + существующий путь + отказ + новый путь завершает
      quit.
- [ ] PDF содержит страницы из пустых строк/табов; футер чёрный.
- [ ] Lock-файл создаётся, конкуренция видна тесту.
- [ ] Debug/Asan/UBSan/TSan зелёные; `flo exit: 0`.
