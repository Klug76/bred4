# Аудит плана P3-H5 (tty/POSIX): POSIX/tty и mac-специфика (2026-12-13)

**Вход:** `docs/notes/plan_p3_h5_tty_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены декодер,
меню, сессия/lock, spawn печати, init/close и тестовые швы. Рабочие файлы не
менялись.
**Вердикт: approve-with-changes** — скоуп верный (шесть tty-пунктов 1:1 с
H5-строкой этапа, mac-половина отложена явно), но #2 удалил бы F3 на
xterm-классе, тест #5 повис бы на blocking flock, а #7 не ловил достижимый
отказ init.

## Blocker

1. **#2: SS3 идёт через тот же switch.** `seq_dispatch` вызывает
   `csi_dispatch(d, NULL, 0, d->seq[2])` (`tty_decode.c:363-370`), поэтому
   `case 'R'` (`:233`) — единственный обработчик и для `CSI …R`, и для
   `ESC O R` (F3 xterm по умолчанию). Удаление case ломает Find Next на
   обычном терминале. **Правка:** флаг `ss3` в `csi_dispatch` (вызовы CSI=false,
   SS3=true); `case 'R': if (ss3) ev_key(F3); return;`. CPR (CSI) режется
   `default`-веткой целиком и как текст не пере-парсится; `ESC[6n` в `src/`
   нет. **Правка:** различать origin, не удалять case.

## Major

2. **#5-тест — deadlock, не тест.** `tty_file_lock_acquire` — blocking
   `LOCK_EX` (`tty_file_io.c:448-451`); два `open` одного файла в процессе —
   независимые flock-описания, commit будет ждать вечно (ctest-timeout 120 с).
   **Правка:** тест через `state.lock`-каталог (`open(O_RDWR|O_CREAT)` →
   `EISDIR`, root-safe, settings.ini при этом читается); либо try-acquire, но
   он требует правки fs-policy owner-списка.

3. **#5-обоснование неверно.** Blocking flock при конкуренции ждёт, а не
   отказывает — «два инстанса теряют записи» неверно. Реальный дефект: при
   невозможности взять lock (`EACCES`/`EISDIR`/`EMFILE`/`ENOLCK`/`ENOTSUP`)
   запись молча идёт без лока. Переписать «Факт».

4. **#5 «сообщение + return» может ухудшить поведение.** `commit_mru/paths/
   prefs` — выходные (`tty_main.c:60-63`), сообщения не видны; отказ писать
   теряет сессию, а `clear_mru` после скипа воскресит очищенные записи при
   выходном merge. **Правка:** на отказе — сообщение и **запись без лока**
   (atomic rename консистентен; блокирующий acquire сохраняет сериализацию при
   живой конкуренции); release только при успехе. Заодно пробросить `werr`
   `tty_file_write_atomic` в сообщение у mru/paths/prefs.

5. **#7: достижимый отказ init не пробрасывается.** `tty_app_init` возвращает
   false только на отказе пула (`tty_app.c:136-137`), при этом `msg` пуст;
   отказ `tty_session_install_new` (`tty_session.c:180-186`) только сообщает —
   `failed` остаётся false, init true, `sess.doc == NULL`, alt-screen, и
   `tty_render_paint`/`fill_row` разыменовывает `doc`. **Правка:**
   `install_new` на отказе ставит `a->failed = true`; отказ пула пишет
   `a->msg`; `tty_main` зовёт `tty_app_close` перед `return 1`. `tty_app_close`
   zero-safe на всех частичных состояниях (проверено).

## Minor

6. **#1: экспорт `json_mode_for_path` — слабый шов.** Лучше чёрный ящик:
   `test_tty_scan` уже линкует app-объекты, включает `brd_diag.h` и считает
   `brd_diag_count` (`:198-236`). Загрузить `tsconfig.json` с `//` → 0
   диагностик; тот же текст как `bad.json` → >0. Экспорт не нужен.
7. **#1-факты:** `jsonc_basename` `:42-51`, `utf8_basename` `:53-59`,
   `json_mode_for_path` `:61-73`. «Никогда не срабатывает» — перебор: голое
   относительное имя без сепаратора работает; ломается всё с `/` (в т.ч.
   после `session_abs_path`). На POSIX `\` — легальный байт имени: разделять
   оба — паритет с win, но это edge, отметить.
8. **#3-факты:** `ev_text_cp` делят только synthetic-codepoint источники (kitty
   `:245`, modifyOtherKeys `:288`, Alt-ASCII `:567`, C0 `:658`); обычный UTF-8
   и paste — мимо. modifyOtherKeys уже режет `cp > 0x10FFFF` (`:282`), но не
   суррогаты; cp==0 downstream уже режется (`brd_edit_core.c:1959`,
   `tty_prompt.c:221-225`). Добавить modifyOtherKeys-суррогат в тесты; влияние
   на prompt реально для суррогатов/внедиапазона (`tty_prompt.c:797-822`).
   `brd_sesc_sanitize_external` NUL считает валидным — новая политика локальна.
9. **#4-источник:** Alt+не-ASCII приходит как TEXT+ALT с заимствованным
   `ev->bytes` и `utf8_len == 0` (`tty_decode.c:540-554,593-605`), не
   `ev->utf8`. Использовать `tty_ev_first_cp` (`tty_keys.h:66`,
   `tty_prompt.c:1130-1132` — тот же паттерн) + `tty_key_qwerty_letter`.
   `AltShortcutsFollowRussianLayout` (`:5440`) меню не покрывает; дополнить
   `MenuToggleKeysClose` (`:2262`).
10. **#6-обоснование:** child делает `setpgid(0,0)` (`:27`), поэтому чтение с
    tty дало бы `SIGTTIN` (стоп до таймаута), а не кражу ввода; перенаправлённый
    stdin мог бы вычитаться. Фикс (`close(STDIN_FILENO)`) верен и
    policy-чист (`open("/dev/null")` — прямой fs-вызов вне владельца).
11. **#11 скоуп:** E21-7 (CSI-хвост >64, `:609-616`) — без владельца;
    E21-9 (мёртвая tail-hold ветка `:468-481`) не упомянут. E21-9 удалить в #8,
    E21-7 явно отложить в H8.
12. **#12 команда:** `ctest -R 'test_tty_(decode|app|prompt)'` не покрывает
    `test_tty_scan` (дом JSONC-теста) и `test_tty_file_io` — использовать
    `ctest -L tty`.
13. **Nit: ссылки.** Acquire-сайты `448,462,546,773,873`; `lock_dir`
    `421-446`; modifyOtherKeys `279-291`; #14: префикс сообщения per-site
    («settings»/«state»), не общий «save».
14. **Nit: имя и риск #2.** Тесты названы в плане; риск переформулирован:
    F3 приходит из SS3/`CSI 13~`/`ESC[[C`, терминалов с F3=`CSI R` нет.

## Без находок

- #1-баг реален; extension-пути `.jsonc/.jsonl/.code-workspace` работают
  (`strrchr`), теряется только basename-детект; `win_session.c:40-54` уже
  делит оба сепаратора.
- #2: F3-источники подтверждены (`CSI 13~` `:301`, Linux console `:184`), тестов
  на `CSI R`→F3 нет — только добавления.
- #3: граф вызовов и отсутствие поломок легитимных путей подтверждены;
  `KittyCSIu`/`ModifyOtherKeys` используют валидные значения.
- #4: нормализация раскладки живёт в `event_text`/prompt, не в меню;
  `tty_key_qwerty_letter(0x0430) == 'f'`; Alt+не-ASCII = TEXT+ALT.
- #5: пять acquire-сайтов подтверждены, `lock_dir` создаёт каталог, release
  после отказа — no-op, конфиги в тестах XDG-изолированы.
- #6: child без stdin-редиректа; clip-прецедент `tty_clip_exec.c:70`.
- #7: close zero-safe на всех частичных состояниях; success-path не тронут;
  main уже закрывает на отказах load/enter_screen.
- Скоуп/mac-отложение записаны легитимно; E19-4 уже назначен H6; tty-тесты
  `fast;core;tty` (`CMakeLists.txt:854-894`), tty-таргеты только `NOT WIN32`;
  план не вносит запрещённых токенов в hermetic-скан.

## Внесено в план

Блокеры 1–5, minor 6–14 внесены в `plan_p3_h5_tty_2026-12-13.md` (пункты
#1–#8, тесты, риски, H5M). План после правок реализуем как есть.
