# Аудит плана: tty — защита данных и базовый UX

Дата: 2026-12-09. Аудит плана
`docs/notes/plan_tty_safety_2026-12-09.md` против кода HEAD `01eadd7`
(до правок). Read-only; правки внесены в план, не в код.

## Вердикт

План пригоден после корректировок. Найдено пять блокеров, все учтены в
редакции 2 плана.

## Блокеры

1. **Подмена `confirm_goal` теряет dirty-goal.** `tty_keys_confirm_resume`
   (`tty_keys.c:526-540`) заканчивается `else a->quit = true`: новый
   `TTY_CONFIRM_OVERWRITE_TARGET` не смог бы вернуться к Quit/Open, а
   после `n` и нового пути старый goal привёл бы к ложному quit.
   Исправление: отдельный `confirm_target`, `confirm_goal` не трогать;
   resume — исчерпывающий switch, `quit` только для `QUIT`.
2. **File→New падал в generic confirm.** `handle_confirm`
   (`tty_keys.c:584-599`) превращает Enter в `y`; при `TTY_CONFIRM_NEW`
   это молча выбрасывало бы правки, а `n` уходило в quit-ветку. Нужна
   отдельная ветка для `y/n/Enter/Esc` и текст в `tty_render.c`
   (`status_details`, `:452-462`), иначе New показывал бы «Save
   changes?» с противоположным действием.
3. **Нет шва выполнения между prompt и keys.** `mb_execute`,
   `mb_expand`, `print_options`, `job_title` статические в
   `tty_prompt.c:682-782`; confirm-обработчик живёт в `tty_keys.c`.
   Добавлен публичный `tty_minibuf_confirm_apply()`, иначе пришлось бы
   дублировать bookkeeping Save As/PDF.
4. **Лок недоспецифицирован.** Commit-функции читают файл до
   `tty_file_make_dir` (`tty_session.c:443-452,525-543,744-751,822`),
   поэтому lock-open упадёт на первом запуске; нужны mkdir, mode,
   `O_CLOEXEC`, EINTR-retry для `open`/`flock`, release на всех выходах
   и идемпотентный fd. Вложенный acquire на втором fd — self-deadlock;
   лок нереентрантный, commit-функции не вложены. Код — только в
   `tty_file_io.c` (`check_fs_policy_tty.cmake:17-41`).
5. **Сравнение путей было неверным.** `mb_expand` раскрывает только
   `~` (`tty_prompt.c:682-686`), не делает путь абсолютным; relative
   spelling текущего файла дал бы ложный overwrite-вопрос. Нужно
   `tty_file_canonical`. `tty_file_stat_ex == false` для существующего
   недоступного пути (`tty_file_io.c:232-244`) нельзя трактовать как
   «файла нет»; запись сообщит причину. Same path должен идти через
   `tty_session_save_flow`, чтобы не потерять disk-changed confirm.

## Тестовые корректировки

- Blank/tab-страницы: `page_numbers=true` (default) уже открывает
  страницу глифом футера (`tty_print_pdf.c:320-327`), поэтому старый
  код проходит. Нужен `page_numbers=false` и контент на следующей
  странице; хвостовые пустые страницы тримятся
  (`brd_print.c:196-213`), значит страница должна быть внутренней.
- Footer color: нужен `syntax_colors=true` и lex-attached документ;
  проверять порядок — последний `rg` в PDF чёрный.
- Lock test 12 проходил бы на старом коде; нужен fork/`try_acquire`
  против `<XDG>/bred4/state.lock`.
- Включение New ломает ожидание DIM в `test_tty_app.c:883`; обновить.

## Неблокирующие замечания

- New уже существует пунктом меню (серый), а не добавляется.
- `page_end` уже безусловный; добавляется только `page_begin`.
- Deferred Save As обязан повторить bookkeeping `mb_execute`
  (`tty_prompt.c:727-741`): откат path/has_path при ошибке и
  `tty_session_apply_language` при успехе.
- `tty_minibuf_close` сбрасывает `confirm_save_as`
  (`tty_prompt.c:116-123`); resume сохраняется до close.
- `clear_mru` — blind overwrite (`tty_session.c:418-430`); лок не
  защищает от resurrection чужой записью.
- `confirm_return_prompt` из первой редакции избыточен.
- Полиш: reject directory до confirm (`tty_file_is_dir`), basename в
  статусной строке, актуализировать ссылку на §ARCHITECTURE (конфиги,
  не §13).

## Итог

`Plan is implementable as written: with corrections`. Редакция 2 плана
содержит все блокеры и тестовые корректировки; реализация — после
этого аудита.

## Уточнение 09.12: инвариант «не будить диск»

Сравнение путей не должно обращаться к не-текущим файлам. Принято:
`sess.path` уже канонический (open/save через `session_abs_path`),
поэтому сначала лексическое сравнение; `stat`/`realpath` — только для
явно введённой пользователем цели и только после Enter. MRU и
path-history не резолвятся и не статятся. При совпадении строк FS не
трогается вовсе.
