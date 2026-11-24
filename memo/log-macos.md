## 2026-11-23 — TTY-аудит: быстрый блок P1/P2 (A1–A4, A6–A8, A22)

**OSC 52 paste оживлён (A1/A22).** Флаг `osc52_available` заменён на `osc52_blocked` (memset → false): первая вставка всегда шлёт query и ждёт 300 мс, таймаут ставит `blocked` и уходит в exec, ответ снимает его. Обработчик ответа вставляет только при `paste_pending`: поздний ответ после exec-фолбэка кладётся в store, но не дублирует вставку. Тесты: fresh-session query без ручной установки флага, таймаут→exec, поздний ответ не вставляет.

**Декодер (A3/A4).** ESC ESC в одном feed — две клавиши: первый KEY_ESC отдаётся сразу, второй остаётся одиночным ESC (flush или продолжение CSI); `ESC ESC [A` даёт ESC+Up. Неполный UTF-8 на границе feed держится в `utf8_hold[4]` и склеивается со следующим feed; собранный скаляр отдаётся inline-формой события (`utf8_len`), чтобы не ссылаться на переиспользуемый hold-буфер. Тесты `EscEscInOneFeed`, `Utf8SplitByReadBoundary` (границы TEXT проверяются без нормализации).

**Layout/resize (A6/A7/A8).** Геометрия панелей вынесена в `app_layout`; `layout_gutter` + проверка в итерации пересчитывают `vp.cells`, когда число строк пересекает степень десяти (гуттер 3→4). Добавлен core-API `brd_edit_reveal_caret` (clamp+reveal без undo-seal и `on_caret`): resize вызывает его для активной панели по win-правилу `edit_resize` — при смене ширины только если каретка была в окне (`WRAP_SYNC_CARET_VISIBLE`), при чистой смене высоты всегда. Statusline больше не читает за `text[1024]`: цикл по `strlen` + пробельный паддинг. Тесты: рост 3→4, shrink 24→6, cols=1100 (ASan).

**Quit-confirm (A2).** `y` на безымянном dirty-документе открывает Save As (`confirm_save_as`), успешная запись возобновляет цель confirm через экспорт `tty_keys_confirm_resume`; Esc отменяет Save As вместе с выходом; ошибка save с существующим путём остаётся в CONFIRM и видна в строке подтверждения (`msg` + вопрос). Тесты: quit→y→Save As→Enter→quit+saved, Esc-отмена, confirm с несуществующим каталогом.

**Прогоны.** `build/test_tty_decode` 19/19, `build/test_tty_app` 89/89, `ctest -LE perf` 55/55; временная ASan-сборка clang в `/tmp/bred4-asan` (вне репозитория) — `test_tty_app` 89/89 без ошибок и утечек. Доки: `docs/keys.md` (Save As из quit), `memo/facts-common.md` (срез фиксов). Дальше по §6 аудита — гейты режимов/координат: A10–A12, A15, A18.
## 2026-11-23 — TTY-аудит: гейты режимов/координат (A10–A12, A15, A18)

**Paste по режимам (A10).** `paste_allowed` = NONE|PROMPT; гейт стоит в `start_paste` (в оверлеях не шлётся OSC 52 query), в `tty_keys_paste_via_exec`, в `paste_end` (bracketed paste в MENU/SETTINGS/CONFIRM отбрасывается) и в обработчике OSC52-ответа. Тест `PasteIgnoredInOverlays`: меню, Settings и confirm — документ не меняется, query в меню не уходит. Тест изолирует XDG: Esc из Settings коммитит settings.ini и иначе писал `gutter=off` в общий hermetic-каталог прогона, роняя следующие gutter-тесты.

**Координаты (A11/A12).** `mouse_point`/`mouse_row_line` отвергают строки вне текстовой области панели (статус, разделитель split); активация панели по клику — только внутри её текстовой области, разделитель и статус инертны. Menubar-клик обрабатывается только в NONE/MENU: в PROMPT/CONFIRM он больше не переключает режим (текст минибуфера не теряется), `tty_minibuf_begin` страхует от утечки `names`. Тесты: `StatusAndSeparatorClicksAreInert`, `MenubarClickKeepsModalMode`.

**Очередь событий (A15).** `BRD_TTY_DEC_EVENT_CAP` 32→512: 4-КиБ чтение плотных SGR-репортов (~372 события) больше не теряет хвост; при переполнении owned-событие (OSC52) освобождается, а не течёт. Тест `MouseBurstKeepsRelease`: 40 drag + RELEASE в одном feed, доходят все 41.

**Меню (A18).** `menu_toggle_key` в `tty_menu_key`: F9/F10/Alt+F закрывают открытое меню (toggle-ветка `tty_menu_toggle` теперь достижима). Тест `MenuToggleKeysClose` на все три клавиши.

**Латентный баг.** ASan-прогон вскрыл `env_on_caret`: `ud` — это `TtyPaneTag*`, а каст шёл к `BrdTtyApp*`; запись `needs_paint` попадала по смещению внутрь app-структуры и «работала» случайно. Исправлено на `TtyPaneTag`, анонимный дубль `pane_tag` заменён typedef'ом (пункт A29 о мёртвых дублях). Без фикса после сдвига полей TypingMovementUndo падал SIGSEGV под ASan.

**Прогоны.** `test_tty_decode` 20/20, `test_tty_app` 93/93, `ctest -LE perf` 55/55, ASan-сборка `/tmp/bred4-asan` — 93/93 без ошибок и утечек. Дальше — core-контракты (A5 goto, A13 stale/reload) и хранилище (A14/A27/A26).
## 2026-11-23 — TTY-аудит: core-операция goto (A5)

**A5.** В core добавлен `brd_edit_goto_line(st, line, now_us, vp)` — зеркало `win_edit_goto_line`: caret в начало строки (1-based, клампится), снимаются stream/BLOCK-выделение, оба anchor'а (`anchor_*`, `banchor_*`) и sticky goal (`set_caret(..., update_goal=true)`), затем `finish_caret` (clamp+reveal+seal). tty-обработчик Go to Line переведён на неё вместо `set_caret(false)` + `finish_caret`.

**Тест.** `GotoDropsSelectionAndGoal`: после Ctrl+A и колонки 2 goto на строку 2 даёт caret (1,0), `has_selection=false`, `sel_mode=NONE`, anchor=(1,0); следующий Down остаётся в колонке 0 (старый goal не тянет). `test_tty_app` 94/94. Остальные пункты T5.2a (A19 wrap-persist, A13 stale/reload) не входили.
## 2026-11-23 — TTY-аудит: хранилище и пейнтер (A9, A14, A26, A27)

**Atomic save (A14).** `tty_file_write_atomic` переписан: mode существующей цели читается `stat`'ом и ставится `fchmod` на tmp (маска 0777 — setuid/setgid на перезаписанные данные не возвращаются), симлинк остаётся симлинком (`realpath` → temp и rename в target), каталог после rename fsync'ается, новый файл получает `0666 & ~umask` вместо 0600. Ошибки не теряются: сигнатура `tty_file_write_atomic(..., uint32_t *out_errno)`.

**errno save (A27).** `tty_session_save` берёт errno из writer'а, а не глобальный после close/unlink: сообщение всегда про настоящую причину. Тесты `WriteAtomicKeepsMode` (0640), `WriteAtomicKeepsSymlink` (lstat — всё ещё link, target обновлён), `WriteAtomicFailureKeepsOriginal` (ENOENT в out_errno).

**settings-коммит (A26).** `buf_add` возвращает bool, сборка проверяется; `tty_session_commit_settings` при ошибке чтения кроме ENOENT файл не пишет (иначе стирал чужие секции) и показывает `settings: ...` в статусе. Тест `SettingsCommitKeepsUnreadableFile`: chmod 000 → Esc из Settings → msg, `[keep]` на месте.

**EL под REVERSE (A9).** В blank-to-EOL пути SGR сбрасывается и при `flags != 0`: EL красит эффективным фоном, а под SGR 7 это fg. Тест `EraseTailResetsReverse`.

**Прогоны.** `test_tty_file_io` 13/13, `test_tty_paint` 15/15, `test_tty_app` 95/95, `ctest -LE perf` 55/55; ASan-сборка (tty_app + file_io) без ошибок и утечек.
## 2026-11-23 — TTY: stale-guard и Reload (A13)

**Сохранение.** `tty_session_disk_changed` сравнивает baseline `TtySession.disk` (снимок open/save) с текущим stat по size/mtime; `tty_session_save_flow` — новый путь Ctrl+S/меню Save: при расхождении открывается CONFIRM с целью `TTY_CONFIRM_OVERWRITE` («File changed on disk: y=Save Over, n=Reload, Esc=Cancel»). `y` пишет редакторскую копию и обновляет baseline, `n` перечитывает файл с диска, Esc отменяет. Quit-confirm `y` по-прежнему пишет без вопроса — это явное «сохранить и выйти».

**Reload.** `tty_session_reload` запоминает `BrdViewPersist` и wrap обеих панелей, перечитывает путь через `tty_session_open_file` и восстанавливает вид (открытие само ставит MRU-вид активной панели, наш restore идёт после). Пункт File → «Reload As» (заглушка с `TTY_ACT_NONE`) заменён на «Reload»: включён при `has_path`, буква `r`; грязный документ спрашивает `TTY_CONFIRM_RELOAD` («Discard changes and reload?»), чистый перечитывается сразу. Строка confirm теперь выбирается по `confirm_goal`.

**Тесты.** `SaveConflictOverwrite` (y → файл перезаписан, baseline обновлён, следующий Ctrl+S молчит), `SaveConflictReload` (n → содержимое с диска, dirty снят, caret сохранён), `ReloadMenuAndDirtyConfirm` (n сохраняет правки, y отбрасывает, чистый reload без вопроса). `test_tty_app` 98/98, `ctest -LE perf` 55/55. Доки: `docs/keys.md` (File → Reload, stale-подсказка Ctrl+S). После среза P1/P2 аудита закрыты полностью, остались P3.
## 2026-11-23 — TTY-полировка P3: MRU, колесо, completion, тест-гигиена (A21, A25, A28, A30)

**A21.** `session_abs_path` канонизирует `TtySession.path` через `realpath`: в `tty_session_open_file` — сразу после install (MRU-touch и поиск сохранённого вида идут по канону), в `tty_session_save` — после успешной записи (Save As из относительного имени тоже оседает абсолютным). На mac `/var/...` превращается в `/private/var/...`. Тест `OpenCanonicalizesThePath` открывает файл через симлинк и сверяет `sess.path`/MRU с каноном.

**A25.** Колесо скроллит панель под курсором (win parity) и не двигает фокус: `pane_at_row` вынесен из клик-активации и используется обоими путями. Тест `WheelScrollsThePaneUnderThePointer`: при фокусе на pane1 колесо над pane0 скроллит только pane0.

**A28.** Tab-completion добавляет `/` к каталогам: новый `tty_file_is_dir` в `tty_file_io.c` (FS-политика: `stat(` только в owner-файле), `mb_load_candidates` зондирует полный путь и растит кандидата на один байт. Тест `CompletionAppendsDirectorySlash` (единственный каталог `onlydir` → после Tab буфер кончается `/`).

**A30.** `AmbiwidthNarrowOverride` в конце возвращает `brd_width_set_ambiwidth(0)` — глобальный width-режим больше не течёт в следующие кейсы.

**Прогоны.** `test_tty_app` 101/101, `ctest -LE perf` 55/55, ASan-сборка `test_tty_app` чистая. Доки: `docs/keys.md` (колесо в split). Остались P3: A16 (h-скролл минибуфера), A17 (UTF-8 в статусе), A19 (wrap-persist — задокументирован), A20 (Save As без языка), A23 (OSC-overflow), A24 (idle-поллинг), A29 (мёртвый код).
## 2026-11-23 — TTY-полировка P3: Save As, статус, минибуфер, OSC, idle, чистка (A16, A17, A20, A23, A24, A29)

**A20.** `tty_session_apply_language` пересобирает head документа (первые строки) и зовёт `attach_language` + `tty_scan_prime`; вызывается после успешного Save As. Сам Save As больше не оставляет `sess.path` на неудавшейся записи: старый путь/`has_path` восстанавливаются, успешная запись канонизируется `realpath`. Тест `SaveAsReattachesLanguage` (fresh doc → out.json = `BRD_LANG_JSON`; провальный второй Save As сохраняет прежний путь).

**A17.** `render_status` сначала заполняет строку пробелами в REVERSE, затем рисует собранный текст через `tty_render_text_utf8`: кириллица в пути больше не превращается в `?`. Тест `StatusRendersUtf8Path` ищет U+0444 в строке статуса.

**A16.** Минибуфер получил горизонтальный сдвиг: `mb_field_shift` считает, сколько клеток поля надо отбросить, чтобы каретка осталась на правом краю; `tty_minibuf_caret_col` учитывает тот же сдвиг, рендер режет поле через `tty_render_utf8_suffix`, label не скроллится. Тест `MinibufferScrollsLongInput` (100 символов: caret=79, хвост виден).

**A23.** При переполнении OSC (>8 МиБ) декодер ставит `osc_skip` и глотает байты до BEL/ST (с учётом ST, разрезанного по feed); payload больше не репарсится как обычный ввод. Тест `OversizedOscSkipsToTerminator`: 8 МиБ + 64 base64-хвоста до BEL, затем `Y` — OSC52-события нет, доходит только `Y`.

**A24.** Idle-таймаут адаптивный: `app_idle_ms` даёт 16 мс только при held ESC, ожидании OSC52, открытой пасте, `find_hl_pending` или `tty_scan_pending`; иначе 120 мс (seal 1.5 с такую гранулярность терпит). Тест `IdleTimeoutAdapts` (fake ops пишет последний timeout).

**A29.** Удалены мёртвые `tty_app_close_request` (+декларация), `find_hl_version` (только записывался) и слоты темы `menu_fg`/`menu_sel_fg` (рендер меню сознательно на REVERSE+default); тесты используют литерал цвета. `tty_scan_pending` оставлен — это тест-шов.

**Прогоны.** `test_tty_app` 105/105, `test_tty_decode` 21/21, `ctest -LE perf` 55/55; ASan (app + decoder) чисто. Остался только A19 (wrap-persist скролла — задокументированный долг контракта, T5.2a).
## 2026-11-23 — Handoff c: аудит TTY закрыт

**Документ.** `docs/notes/handoff_t5_2026-11-23c.md` — снапшот после семи коммитов среза: все P1/P2/P3 аудита, кроме A19. Зафиксированы решения (OSC 52 `osc52_blocked` и поздний ответ, paste-гейты по режимам, stale-guard Save Over/Reload, File → Reload с сохранением вида, Save As язык/путь, canonical paths, колесо под курсором, adaptive idle, event cap 512, atomic save mode/симлинк/fsync, settings-коммит), инварианты и ловушки (UTF-8 inline-события, `osc_skip` до BEL/ST, layout/reveal, FS-политика `stat(` только в `tty_file_io.c`, XDG-гигиена тестов), оставшаяся работа (T5.2a и A19, win-сборка и T5.2 win, T5.3/T5.4, живая приёмка Terminal.app, pty-перепрогон) и риски (A19, 300-мс первая вставка, quit-confirm без stale-проверки, xattr/ACL, несобранный win).

**База.** ctest 55/55, `test_tty_app` 105/105, `test_tty_decode` 21/21, file_io 13/13, paint 15/15, прочие tty 2/6/4/3/3; ASan (clang, `/tmp/bred4-asan`) чисто. Facts: ссылка на handoff c; из старого T4.1-абзаца убраны удалённые слоты темы `menu_fg`/`menu_sel_fg`.

## 2026-11-23 — тильда на PC-клавиатуре: Karabiner keyboard type

- **Симптом и причина:** на PC-клавиатуре (USB «Keyboard», vendor 6700/product 11303) клавиша слева от «1» в английской раскладке давала ± вместо ~ (в русской Ё — как ожидалось). Причина: в `~/.config/karabiner/karabiner.json` виртуальная клавиатура была объявлена `"virtual_hid_keyboard": { "keyboard_type_v2": "iso" }` — все нажатия идут через неё, macOS считала клавиатуру ISO-европейской и брала ISO-вариант раскладки ABC, где эта клавиша даёт § (Shift+клавиша = ±). Кастомная RussianWin вариантов ANSI/ISO не имеет, поэтому русская раскладка не страдала. Физика при этом ANSI: `/Library/Preferences/com.apple.keyboardtype.plist`, `keyboardtype: "11303-6700-0" => 40` (40 = ANSI, 41 = ISO, 42 = JIS).
- **Фикс:** `keyboard_type_v2` → `ansi` одной правкой конфига; karabiner_grabber перечитал файл сам (core_service.log 17:03 — переподхват устройств, virtual_hid_keyboard_ready true). Проверка приёмки за человеком: в EN клавиша должна давать `/~. Если Karabiner не перечитал — перезапустить `org.pqrs.karabiner.karabiner_grabber` в launchctl. Диагноз ставился по слоям: `defaults read com.apple.HIToolbox AppleEnabledInputSources` (EN = ABC, RU = RussianWin), grep `karabiner.json` (правила не трогают grave-клавишу), plist типа клавиатуры, финально grep `keyboard_type` в karabiner.json.
## 2026-11-23 — T5.2a: core-API до миграций (S1–S4)

**S1 — scroll/view-entry (`92a7dfc`).** Публичные обёртки над статиками: `brd_edit_max_scroll_v/h`, `clamp_scroll`, `scroll_to_rows/cells`, `set_scroll`, `ensure_caret_visible`, `caret_in_viewport`; статики `wrap_on/edit_cell_of_col/wrap_caret_*/max_scroll_*` переведены на const (без кастов). View-entry: `restore_view(+at_cell)` (display живёт, selection сбрасывается), `copy_view_from` (split-copy: view+selection+anchor'ы, display приёмника, brk-кэш пересобирается), `swap_doc` (display и wrap-режим живут, caret/scroll/selection/anchor'ы сброшены, layout пересобран, при неудаче wrap off; doc==NULL гасит wrap_state, не флаг). Тесты: марджины прокрутки, клэмп обеих осей, caret-in-viewport (no-wrap/right-edge/wrap), restore/copy/swap.

**S2 — mouse/block/drag (`23ea721`).** `BrdEditHit{row,col,cell,affinity}` + `BrdEditClick` (plain/shift/alt/double/triple), `brd_edit_click/drag_to/drag_end`; блок-вход `begin_block/extend_block/drop_block/block_is_axis`, сырой `block_set_active` наружу не вынесен. Мёртвые `drag_row/drag_cell` заменены одним `drag_mode` (NONE/STREAM/BLOCK/WORD); block-drag под wrap падает в stream; degenerate Alt-клик держит drag через режим, а не через пустое выделение. Word-drag исправлен осознанно: win расширял anchor-слово и при движении вправо залипал; теперь расширяется слово под указателем (вперёд — конец, назад — начало). `click` зовёт `finish_caret`, `drag_to` — только selection+notify (автоскролл платформенный).

**S3 — env/entry (`9f4e77b`).** `clip_set` → bool: cut при сбое упаковки не удаляет и возвращает false; copy возвращает false только без `out_bytes` (tty получает байты и шлёт OSC 52), попутно закрыта утечка при `out_bytes == NULL`; `tty_clip_set` тоже bool (OOM). Сеттеры `clip_eol`, `vspace` (win-паритет: выключение сбрасывает виртуальную каретку, reveal только при фокусе), `highlight_brackets`; focus-гейт в состоянии (`focused`, дефолт true; tty не меняется), `bracket_refresh` и `wrap_sync` CARET_VISIBLE уважают фокус. Вход: `brd_edit_codepoint`, `brd_edit_enter`, `BRD_EDIT_CMD_INDENT`.

**S4 — find/reload/A19 (`ad6d770`).** Состояние попадания в core (hit/version/total/rank): `brd_edit_find` с win-правилом next/prev и restart, `find_live` с anchor (-1 = selection/каретка), `find_state`, `find_hit`, `select_match`, `reveal_match` (whole-span/peek, wrap-кросс). Reload-анкоры: `capture_reload` (sticky, пока doc/version/caret совпадают), `restore_reload` (source wins, затем виртуальная клетка; landed-точка становится sticky), `reload_anchor_clear`. A19 закрыт: `BrdViewPersist.v_scroll` — логические строки, capture под wrap конвертирует `visual_to_row` (fallback — строка каретки), restore под wrap по-прежнему пинит к каретке и значение игнорирует; контракт записан в `brd_view_persist.h`.

**Проверка и доки.** `test_edit_state` 152/152 (+23 кейса), `ctest -LE perf` 55/55; ASan-сборка `/tmp/bred4-asan` — `test_edit_state` 152/152, `test_tty_app` 105/105, `test_tty_decode` 21/21 чисто. Полный ASan-билд упирается в deprecated `sprintf` в `test_brd_doc_stress.c` (Werror, вне среза) — цели собирались поимённо. Документы: `plan_t5_2a_2026-11-23.md`, `handoff_t5_2026-11-23d.md`.

**Дальше.** T5.2 win (Windows-линия: замена машины на core, env-сейм, оракул `test_edit_matrix_win32`, prefill/replace на `find_state`/`find_hit`), затем T5.3 mac (umbrella+шим), T5.4 registry closure (copy-EOL/column-маркеры/delete-line/blockPage). Живая приёмка Terminal.app — за автором; win-линия после среза TTY всё ещё не собиралась — прогнать `gate.bat` на Windows.
## 2026-11-23 — Живая приёмка Terminal.app и фикс display-флагов при open/reload

**Приёмка.** Реальный `br4` в Terminal.app (125×31) прогнан по сценариям: старт с C-файлом (кириллица, японский, эмодзи, `© ⚠ ❤`, табы, EOL-метки), ввод и dirty-маркер, Ctrl+F live-find (подсветка всех совпадений, `Find: #printf`) + F3, Ctrl+O с длинным путём (h-скролл минибуфера: начало обрезано, хвост и каретка у правого края), F6-сплит и колесо над верхней (неактивной) панелью — скроллится только она, фокус остаётся в нижней; Ctrl+S при внешней правке — `File changed on disk: y=Save Over, n=Reload, Esc=Cancel`, `n` перечитывает; File → Reload по меню; Ctrl+V после `pbcopy` — OSC 52 query на Terminal.app не отвечает, срабатывает 300-мс таймаут → pbpaste, текст вставляется; Ctrl+Q и `flo exit: 0 live blocks, 0 bytes`. Палитра/ширины и глифы — в порядке (ambiguity narrow, широкие CJK/эмодзи, ZWJ-семья).

**Найденный баг: open/reload сбрасывали display-флаги панели.** После Reload текст оставался, но invisibles (EOL `↓`, табы `→`, точки пробелов) и runtime-wrap пропадали: `tty_app_install` закрывал оба `BrdEditState` и инициализировал заново, а `tty_settings_apply` возвращал только явно заданные в `settings.ini` ключи (debug-дефолт invisibles из `tty_main` и ручной toggle терялись). **Фикс:** install больше не закрывает состояния — установленная панель переводится на `brd_edit_swap_doc` (S1) и сохраняет display-флаги/wrap-режим, init остаётся только для первого install; `tty_settings_apply` из install убран (настройки применяются при load_settings и живут в панели), ручной wrap-save/restore в `tty_session_reload` удалён как дубль.

**Focus-гейт в tty и restore.** Добавлен `tty_app_focus_pane` (install/split_toggle/клик-активация): core-флаги `focused` теперь совпадают с активной панелью, bracket-кэш неактивной панели гаснет (win-паритет). `es_restore_view` приведён к win-правилу: `ensure_caret_visible` только при `focused || wrap_on`. Итог: при Reload неактивная прокрученная колесом панель сохраняет свой скролл, а не откатывается к каретке. Тесты: `TtyApp.ReloadKeepsDisplayFlags` (invisibles+wrap переживают reload), `EditState.RestoreViewSkipsRevealWhenUnfocused` (focused → v_scroll 3, unfocused → 0).

**Прогоны.** `test_edit_state` 153/153, `test_tty_app` 106/106, `ctest -LE perf` 55/55; ASan (`/tmp/bred4-asan`) — edit_state 153/153 и tty_app 106/106 чисто. Доки: раздел 7 в `handoff_t5_2026-11-23d.md`. Замечание win-паритета: focused-панель при Reload по-прежнему вытягивает каретку в вьюпорт, поэтому её вид с кареткой за экраном не сохраняется — как в win; если нужно иначе, это отдельное решение.
## 2026-11-23 — T5.2 win32: план миграции и core-предусловия

**План/аудит.** `docs/notes/plan_t5_2_win32_2026-11-23.md` — построчный разбор win-линии (10.3 тыс. строк, `EditState` 318 строк, 0 ссылок на `BrdEditState`) и миграционная карта: какие поля `EditState` уходят в core (view/wrap/goal/anchor/block/drag/brk/find/reload/seal/focus), что остаётся платформе (рендер/геометрия/скроллбар/blink/таймеры/hit-test/автоскролл/clipboard-упаковка/find-виджет/prefill/replace/lex-diag-скан/preview/тест-швы), и посрезовый план W0–W8: оболочка → правка/undo → движение → view/scroll/wrap → block/clipboard → мышь → find/replace → persist/dirty/goto → уборка. Публичный `win_edit.h` (476 строк) не меняется; `test_edit_matrix_win32` (10 групп/225 кейсов) и `test_edit_win32` (330 тестов) — гейт каждого среза; `win_edit_edit_rows_range` сохраняется (его использует тест). Зафиксированы риски: смена dirty-правила (до первого save undo-до-исходного остаётся dirty), уже исправленный word-drag, синхронный DOC_CHANGED, seal через `brd_edit_tick`, владение wrap-layout, focus/preview, потеря внутри-core профайлинга, headless-часы, упаковка clipboard.

**P1 — запрос скана.** `brd_edit_wrap_scan_pending(st)` (`wrap_on && !wrap_scan_idle`) — платформенный таймер/марка прогресса больше не читают внутреннее поле.

**P2 — reload-анкор в split-copy.** `brd_edit_copy_view_from` теперь переносит `reload_valid/off/line_off/at_eol/affinity/doc_id/version/row/col`: win `win_edit_copy_view` копировал `reload_src`, core терял его при копировании панели.

**P3 — wrap-note для платформенных правок.** `brd_edit_wrap_note(st, ei)` — публичная обёртка `es_wrap_note_edit`: replace-one/all правят документ напрямую (мимо core-edit) и обязаны realign'ить wrap-layout; `brd_edit_apply_foreign` не подходит, он ещё и ремапит каретку, уже стоящую в новой точке.

**Тесты/прогоны.** Новые `EditState.WrapScanPendingQuery`, `EditState.CopyViewCarriesReloadAnchor`, `EditState.WrapNoteRealignsLayout`; `test_edit_state` 156/156, `ctest -LE perf` 55/55, ASan edit_state 156/156 чисто. Дальше — W0 на Windows: `BrdEditState core` в `EditState`, механический ренейм полей, env-сейм, `set_doc`→`swap_doc`, затем W1 (правка/undo) и W2 (движение).
## 2026-11-24 — mac после win-линии: сборка, designated-инициализаторы BrdFindQuery

- **Синхронизация.** `git pull` до `01947f9` (win-линия T5.2 W0–W8 + Q1, handoff `docs/notes/handoff_mac_tty_2026-11-24.md`), дерево чистое. Удалены 201 устаревший `*.swift.o` перед сборкой (правило `Swift_COMPILER__*` не видит C-заголовки — `BrdFindQuery` вырос на поле `range`).
- **Разрыв сборки на clang.** Win-линия оставила позиционные инициализаторы `BrdFindQuery q = { flags, bytes, len }`: последнее поле `range` не инициализировано, MSVC молчит, а clang/gcc `-Wextra -Werror` даёт `-Wmissing-field-initializers`. Мест 20: `tty_prompt.c` 1 (live-highlight), `test_edit_state.c` 4, `bench_search.c` 2, `test_brd_search.c` 13. CI не поймал: push/PR-триггеры `macos-core` отключены с 19.11. Комментарий в `brd_search.h` («keep last: `{ flags, bytes, len }` inits») сам провоцировал шаблон — теперь предупреждает про `-Wextra`.
- **Фикс.** `tty_prompt.c` — `{ 0 }` + присваивания (стиль соседних `q`-инициализаций в том же файле), тесты и бенч — designated-инициализаторы `.flags/.bytes/.len` (так уже в `test_brd_lex_a_doc.c`; пропущенное поле zero-fill'ится без предупреждения). Swift-часть (`FindController` с `range: BrdFindRange()`) собралась без правок, stale-`*.swift.o` ловушка подтверждена.
- **Проверка.** Сборка всех целей (C + 8 Swift) без предупреждений, `ctest -LE perf` 55/55, `test_brd_search` 26/26, `test_edit_state` 160/160; `git diff --numstat` — без переворотов EOL.
- **Дальше.** По §3 handoff: T6 (Ubuntu-CI + доставка F-клавиш в Linux), затем Q1 в tty, T5.4 registry closure, T5.3 mac GUI. Локального Linux нет (docker/podman/lima отсутствуют), проверка T6 — через `gh workflow run` на GitHub-hosted Ubuntu.
## 2026-11-24 — T6: Linux CI, консольные F-клавиши и GCC-only диагностики

- **Workflow.** `.github/workflows/linux-core.yml` — Ubuntu, Debug/Ninja, `ctest -LE perf`, триггер только `workflow_dispatch` (push/PR-блок закомментирован, как у `macos-core`). Правок CMake для Linux не понадобилось: `NOT WIN32` уже выбирает `tests/posix_vmem.c` и tty-таргеты.
- **F-клавиши Linux-консоли (T4.12, headless-часть).** `TERM=linux` шлёт F1–F5 как `ESC[[A`…`ESC[[E`; второй `[` (0x5B) попадал в диапазон финальных байт CSI, `seq_complete` закрывала `ESC[[`, и F1 печатал «A» в документ. Теперь `ESC[[` не считается завершённой CSI (ждём четвёртый байт), `csi_dispatch` мапит `A..E` → F1..F5. Тест `TtyDecode.LinuxConsoleFunctionKeys`, `test_tty_decode` 22/22.
- **GCC-only диагностики (шесть прогонов, каждая — отдельный слой).** MSVC и clang их не выдают, поэтому win/mac-гейты молчали: `-Wtype-limits` (`brd_snapshot.c`: проверка `(uint64_t)body_len > SIZE_MAX - 2` всегда ложна на 64-бит → проверка переноса `raw_len = body_len + 2`); `-Wsign-compare` (`brd_diag_json.c`, `brd_diag_css.c`: `uint16_t n` против `1024u`; `tty_render.c`: `style - 2` против `15u` и тернарник `int32 sel_col1` / `uint32 brd_doc_line_len`); `-Wimplicit-fallthrough` (`brd_diag_csv.c`: `fall through: …` не матчится уровнем 3 — двоеточие запрещено → `fall through - …`); `-Wformat-truncation` (`render_status`: путь резался по 768 байтам даже при свободном месте и посреди UTF-8, `text[1024]` не вмещал `pbuf` + `"  "` + `det` → `text[1152]`, `room` клампится, вставки через `%.*s`); линковка — `ubench.h` вызывает `sqrt`, на Linux нужен `-lm` (`if (UNIX AND NOT APPLE)` для `bred4_bench`/`bench_search`).
- **Состояние.** mac: сборка без предупреждений, `ctest -LE perf` 55/55. Linux: прогоны остановились на линковке бенчей — зелёного прогона ещё нет, тестовая стадия не запускалась. Workflow **выключен по просьбе автора** (`disabled_manually`: письма о failed-прогонах); возобновление — `gh workflow enable linux-core.yml`, затем `gh workflow run linux-core.yml --ref main`. План и чек-лист — `docs/notes/plan_t6_linux_ci_2026-11-24.md`; живая проверка F-клавиш в Linux-терминале (WSL/реальный Linux) — за автором.
## 2026-11-24 — T6 закрыт: зелёный Linux-прогон

- **Результат.** `Linux core` (`.github/workflows/linux-core.yml`) на Ubuntu: **46/46 passed**, Debug/Ninja, весь шаг 57 с (`test_brd_doc_stress` 17.7 с). mac-линия после всех правок — 55/55. CI-часть T6 (последний открытый пункт T4) закрыта.
- **Чем окупилась линия.** Шесть упавших прогонов вскрыли то, что MSVC и clang не видят: `-Wtype-limits` (snapshot-overflow), `-Wsign-compare` (diag-слой и `tty_render`), `-Wimplicit-fallthrough` (csv), `-Wformat-truncation` (статус-строка tty — две настоящие обрезки: путь по 768 байтам мимо свободного места и посреди UTF-8, `text[1024]` под `pbuf + "  " + det`), `-lm` для `ubench.h`. Плюс headless-фикс консольных F1–F5 (`ESC[[A`…`E`).
- **Режим.** Триггер остался только `workflow_dispatch` — автозапуск по push не включался (письма о падениях и минуты — решение автора; push/PR-блок с path-фильтрами лежит закомментированным). Живая приёмка F-клавиш в Linux-терминале (WSL/реальный Linux) — за автором; T5.5-хвосты (мышь/Alt+Enter/F9/F10/F6) — там же.
## 2026-11-24 — Linux-бинарник br4 для живой проверки

- **Выгрузка.** В `linux-core.yml` добавлен шаг `actions/upload-artifact` (`br4-linux-x64`, путь `build/br4`, после Build — бинарник есть даже при падении тестов). Прогон `45264274797` — зелёный (46/46), артефакт скачан через `gh run download`.
- **Доставка.** `br4` — ELF 64-bit x86-64 PIE, Debug, не stripped (6.2 МБ), `GLIBC_2.34` максимум символов → нужен Ubuntu 22.04+/Debian 12. Скопирован в `/Volumes/netdir/bred4/br4-linux-x64`, sha256 `b31dd706…4f1eb10e2`, бит исполнения сохранён.
- **Дальше.** Живая приёмка на Linux: F-клавиши (в т.ч. `TERM=linux` F1–F5), хвосты T5.5 (мышь, Alt+Enter, F6/F9/F10), палитра в xterm/VTE. Обратная связь — по чек-листу `handoff_tty_t4_2026-11-21.md` §6.
## 2026-11-24 — исходники для живой проверки на CentOS 7

- **Контекст.** Машина живой приёмки — CentOS 7.9.2009 (glibc 2.17): артефакт из CI (Ubuntu 24.04, максимум символов `GLIBC_2.34`) там не запускается.
- **Доставка.** Снимок `main` `12af18e` упакован в `bred4-src-2026-11-24.tar.gz` (12 МБ, 1238 файлов; исключены `.git`, `build`, `archive`, `.serena`), sha256 сверен с локальным; архив и `BUILD_CENTOS7.md` лежат в `/Volumes/netdir/bred4/`. Распаковка дерева прямо на SMB-шару оказалась нежизнеспособной (macOS AppleDouble, ~2 с на файл) — частичное дерево удалено, возим только архивом, распаковка на целевой машине.
- **Совместимость кода.** glibc 2.17 достаточно: нет `memmem`/`reallocarray`/`asprintf` (двухбайтный поиск свой), `clock_gettime` в libc с 2.17, `st_mtim` и `O_CLOEXEC` есть. Узкое место — тулчейн: проект требует CMake ≥ 3.28 и C17 (gcc ≥ 8), в базе CentOS 7 gcc 4.8.5 и cmake 2.8.12. Инструкция: vault-репозитории (CentOS 7 EOL), `centos-release-scl` + devtoolset-11, CMake pip-колесом `cmake>=3.28` (Python 3.6 из base), сборка Unix Makefiles (Ninja не обязателен, Swift/mac-цели на Linux не собираются), тесты `ctest -LE perf` — 46 кейсов.
- **Дальше.** Автор собирает на CentOS, прогоняет тесты и живую приёмку (F-клавиши, мышь, Alt+Enter, F6/F9/F10); при сбоях — `gcc --version`, `cmake --version`, хвост сборки. Запасной путь, если devtoolset недоступен: собрать в CI в контейнере `manylinux2014` (CentOS 7 base, glibc 2.17) и отдать готовый бинарник.
## 2026-11-24 — install-правило и чистый архив для CentOS

- **Install.** В `CMakeLists.txt` добавлено `install(TARGETS bred4_tty RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})` под `if (NOT WIN32)`. Первая версия правила упала на конфигурации (`install TARGETS given target "br4" which does not exist`): цель называется `bred4_tty`, `br4` — только `OUTPUT_NAME`. Проверено локально: `cmake --install build --prefix /tmp/bred4-inst` → `bin/br4`; mac-набор 55/55. GUI-цели в установку не входят — у них свои платформенные пути (`bred4.exe`, `.app`).
- **Архив.** Снимок `8e5ecc4` пересобран как `bred4-src-2026-11-24c.tar.gz` с фильтрами macOS-мусора (`._*`, `.DS_Store`, `__MACOSX`, `.AppleDouble`, `.Spotlight-V100`, `.Trashes`, `.fseventsd`, `*.dSYM`). В дереве и прежних архивах мусора не было (он появлялся при распаковке на SMB), но фильтры закреплены в команде. На шаре оставлен один архив, старые удалены, sha256 сверен.
- **Документация.** `BUILD_CENTOS7.md` — раздел 7 про установку (`cmake --install build [--prefix ...]`), путь `settings.ini`, состав установки; ссылка на c-архив.
## 2026-11-24 — `._*` после распаковки: это SMB-шара, не архив

- **Симптом.** Автор после распаковки на CentOS увидел `._*` рядом с каждым файлом. Проверка архива: 1238 файлов, ни одной записи `._`/`.DS_Store`/`__MACOSX` (фильтры в команде сборки, повторная проверка `tar -tzf | grep`). На самой шаре в `/Volumes/netdir/bred4/` нашлись `._BUILD_CENTOS7.md`, `._br4-linux-x64`, `._bred4-src-2026-11-24c.tar.gz` — 4 КБ каждый, созданы сервером шары.
- **Причина.** SMB-сервер хранит метаданные macOS как AppleDouble: `._<имя>` появляется для любого файла, записанного на шару — и с mac, и когда Linux-клиент распаковывает туда tar. В архиве их нет by construction.
- **Решение.** Распаковывать на локальный диск CentOS (`~/bred4-src`), не на шару; уже распакованное чистить `find <dir> -name '._*' -delete`. Три sidecar-файла на шаре удалены, `BUILD_CENTOS7.md` дополнен предупреждением и командой очистки.
## 2026-11-24 — GCC 11 на CentOS: `%*d` в гуттере

- **Симптом.** Сборка у автора (devtoolset-11, gcc 11.2) упала на `tty_render.c:577`: `snprintf(num, sizeof num, "%*d ", (int)w - 1, line + 1)`. `-Wformat-truncation` оценил ширину как `[1, INT_MAX]`, потому что граница выводится в `tty_render_gutter_width()` (static, в Debug без инлайна) и GCC 11 через вызов её не видит; GCC 13/14 в CI выводят, поэтому Linux-прогон был зелёным.
- **Фикс.** `char num[32]` поднят из цикла, `w` клампится в `[1, sizeof num - 2]` до циклов — семантика не меняется (реальная ширина ≤ 11: число цифр `line_count` + 1). Это единственное `%*`-место в дереве (grep). mac: сборка чистая, tty 9/9.
- **Доставка.** Архив пересобран: `bred4-src-2026-11-24d.tar.gz` (снимок `98391e0`, sha256 `3a3cea05…418fb2db9`), в шаре заменён c-архив. `BUILD_CENTOS7.md` обновлён: ссылка на d, в §8 — сборка с `-k` для сбора всех ошибок за один проход.
- **Урок.** GCC 11 строже в range-анализе через вызовы; CI на GCC 14 такие места не ловит — при падениях на машине автора чинить локально, проверку не отключать.
## 2026-11-24 — канал обновлений на CentOS: патчи вместо bundle

- **Уточнение.** На машине автора **gcc 8** (devtoolset-8), не 11 — на диагноз это не влияет: слабый range-анализ `-Wformat-truncation` у обоих, фикс гуттера (кламп ширины) остаётся верным.
- **Bundle отпал.** `git bundle create --version=1` на git 2.47 отвечает `fatal: unsupported bundle version 1`, а v2/v3 git 1.8.3.1 (машина автора) не читает. Значит, git-канал — патчи.
- **Сделано.** `git format-patch -1 98391e0` → `/Volumes/netdir/bred4/patches/0001-gutter-format-fix.patch` (1.2 КБ); `BUILD_CENTOS7.md` §9: clone по HTTPS с PAT при наличии сети, иначе `git am`/`patch -p1` из `patches/`, обратный канал — `git format-patch` с их стороны. Факты поправлены (devtoolset-8, канал обмена).
## 2026-11-24 — путь шары на CentOS: /netdir/files/bred4

- Автор сообщил точку монтирования на CentOS: `/netdir/files/bred4` (с mac — `/Volumes/netdir/bred4`). В `BUILD_CENTOS7.md` подставлены конкретные пути (распаковка архива, `patches/`), добавлена строка про соответствие точек монтирования; формулировка про GCC поправлена на «старые GCC (devtoolset-8)». Факты обновлены.
## 2026-11-24 — fs_policy на CMake 3.28: IN_LIST без версии политик

- **Симптом.** Сборка автора (CMake 3.28, gcc 8) прошла полностью, `ctest` — 45/46: `fs_policy` упал на `if(NOT name IN_LIST fs_owner_files)` — сначала warning CMP0057, затем `Unknown arguments specified`. В script-режиме (`cmake -P`) у процесса нет версии политик, `IN_LIST` — оператор только при CMP0057 NEW, а OLD-поведение доступно до CMake 3.31. CI (`ubuntu-latest`, CMake 3.31) и mac (CMake 4.5, где OLD уже удалён) этого не видят — дыра в покрытии.
- **Фикс.** `cmake_minimum_required(VERSION 3.28)` в `tests/check_fs_policy.cmake` и `tests/check_fs_policy_mac.cmake` (с комментарием о причине). mac: policy 5/5, полный набор 55/55; Linux CI после правки — зелёный.
- **Доставка.** `git format-patch -1 --start-number 2` → `/Volumes/netdir/bred4/patches/0002-Pin-a-policy-version-in-the-FS-policy-scripts.patch`; на машине автора — `git am` поверх 0001.
- **Урок.** Policy-скрипты (и вообще CMake-код) проверять на минимально заявленной версии 3.28, а не только на версиях CI/мака.
## 2026-11-24 — CentOS 7: первая успешная сборка и запуск br4

- **Сборка.** У автора (CentOS 7.9, gcc 8/devtoolset-8, CMake 3.28, glibc 2.17) после патчей 0001 (ширина `%*d` в гуттере) и 0002 (`cmake_minimum_required` в policy-скриптах) — 46/46, `br4` запускается и работает. T6 закрыт по обеим половинам: CI зелёный, локальная сборка на минимальном заявленном тулчейне проходит.
- **Приёмка.** Автор отметил «много недоделок», разбор отложен, списка пока нет. Чек-лист: `handoff_tty_t4_2026-11-21.md` §6 — F-клавиши (в т.ч. консольные F1–F5), мышь, Alt+Enter, F6-сплит, F9/F10-меню, палитра в xterm/VTE; хвосты T5.5.
- **Доставка.** Канал — архив + `patches/` на шаре (`/netdir/files/bred4` на CentOS); дерево автора под git, обновление `git am`.
## 2026-11-24 — MRU: дубликат одного файла в Open Recent

- **Баг.** Открытие файла из `Open Recent` добавило вторую запись того же файла (на скриншоте — `./Documents/.../foo3.txt` и `Documents/.../foo3.txt`). Причина: ядро ключует записи MRU по строке пути, а tty сохранял разные написания одного файла (`x`, `./x`, абсолютный): `path_eq`/`normalize` их не схлопывают, и каждый вариант живёт отдельной записью.
- **Фикс ядра.** `brd_mru_rekey(m, idx, path)` — платформенная канонизация ключа (освобождает старую строку) и `brd_mru_dedupe(m)` — публичный `normalize` (порядок по `used_ft` + схлопывание равных путей).
- **Фикс tty.** `mru_canon` (realpath; ключ — абсолютный путь, fallback — исходная строка) и `mru_touch_path` в `tty_session_open_file`/`tty_session_save`; `tty_session_load_mru` канонизирует загруженные записи и вызывает `brd_mru_dedupe` — легаси-дубликаты чистятся при старте, включая уже записанный `./`-вариант.
- **Тесты.** `Mru.RekeyAndDedupeCollapseSpellings`, `TtyApp.RelativeSpellingsShareOneMruEntry`, `TtyApp.MruLoadCanonicalizesLegacyPaths` (последние два — с chdir в temp-каталог, XDG_CONFIG_HOME локальный). `test_brd_mru` 12/12, `test_tty_app` 108/108, полный набор 55/55.
- **Доставка.** Коммит `7fbcc2f`; патч `0003-Key-the-MRU-by-canonical-absolute-paths.patch` собран в `/tmp/p3/`, но шара в этот момент не смонтирована (`/Volumes/netdir` отсутствует) — положить в `patches/` сразу не удалось.
## 2026-11-24 — ошибка открытия удалённого файла не видна

- **Баг.** Открытие удалённого файла из Open Recent «ничего не делает»; тост если и появляется, то на долю секунды.
- **Причина.** (1) `tty_session_open_file` на ошибках писал `a->msg` без `needs_paint` — кадр с сообщением не запрашивался, его показывал только случайный следующий repaint. (2) `tty_keys_event` сбрасывал `msg` в начале любого события, а клик по меню — это press+release: release стирал сообщение сразу после показа.
- **Фикс.** Поле `msg_hold_us` + `TTY_MSG_HOLD_US` (7 с, паритет win `BRED4_TOAST_MS`): ошибки сессии идут через `session_error` (сообщение + hold + `needs_paint`); `tty_keys_event` не снимает сообщение с неистёкшим hold; `tty_app_iterate` снимает по дедлайну и перерисовывает; `app_idle_ms` просыпается к дедлайну. Обычные сообщения (find, «reloaded») по-прежнему снимаются следующим вводом.
- **Тесты.** `TtyApp.FailedOpenShowsHeldMessage` — ошибка видна сразу, переживает mouse-release, снимается по виртуальным часам. `test_tty_app` 109/109, полный набор 55/55.
- **Доставка.** Коммит `1b66490`; патч `0004-Hold-failure-messages-on-screen-and-repaint-them.patch` собран в `/tmp/p4/`, шара `/Volumes/netdir` в этот момент всё ещё не смонтирована.
## 2026-11-24 — тост на всю строку, с именем файла и закрытием кликом

- **Запрос.** Тост рисовался после `[No Name]` (путь/имя текущего документа), без имени файла, вызвавшего ошибку; нужно на всю нижнюю строку.
- **Фикс рендера.** `render_status`: сообщение занимает всю строку, блок «путь + детали» не рисуется; `TTY_MODE_CONFIRM` отдаёт строку вопросу (`q`, затем msg — вопрос не должен обрезаться длинной ошибкой). Тексты ошибок сессии — `Cannot open file`/`Cannot save file` + `<path> (<strerror>, <errno>)`, паритет win (`win_toast_show_path`).
- **Клик.** `mouse_press`: нажатие на нижнюю строку при активном сообщении снимает его (`msg_hold_us = 0`, repaint) и не уходит в выделение текста. Без клика сообщение снимается по 7-секундному дедлайну.
- **Тесты.** Обновлены ожидания (`Cannot save file`), `FailedOpenShowsHeldMessage` проверяет имя файла на нижней строке, новый `TtyApp.StatusClickDismissesMessage` — клик по строке. `test_tty_app` 110/110, полный набор 55/55.
- **Доставка.** Коммит `ebb93f5`; патч `0005-Show-status-messages-on-the-full-row-and-name-the-fa.patch` в `/tmp/p5/` — шара `/Volumes/netdir` всё ещё не смонтирована.
## 2026-11-24 — длинный тост и Clear List в Open Recent

- **Нехватка ширины.** `tty_render_text_utf8` обрывает текст на границе экрана (без переноса и без эллипсиса), `a->msg` ограничен 160 байтами — длинный путь съедал причину ошибки. Теперь `session_set_error` считает ширину (`a->cur.cols`, не больше буфера) и при нехватке режет **путь слева** с `…`, сохраняя имя файла и `(<strerror>, <errno>)`: `Cannot open file: …/long-missing.txt (No such file or directory, 2)`.
- **Clear List.** В подменю File → Open Recent добавлен последний пункт `Clear List` (паритет win `IDM_FILE_MRU_CLEAR`, при пустом списке disabled). Действие `TTY_ACT_MRU_CLEAR` → `tty_session_clear_mru`: `brd_mru_clear` + **перезапись** mru.ini пустым списком (именно перезапись, не `commit_mru`: тот мержит с диском и вернул бы старые записи), сообщение `recent list cleared`. `TTY_MENU_DYN_MAX` поднят до `BRD_MRU_CAP + 1`.
- **Тесты.** `LongErrorPathKeepsReason` — причина и basename на месте, длина ≤ ширины, имя видно на нижней строке; `ClearListDropsMruAndFile` — навигация по меню до пункта, очистка, пустой mru.ini переживает перезапуск. `test_tty_app` 112/112, полный набор 55/55.
- **Доставка.** Коммит `8ad63bb`; патч `0006-Add-Clear-List-to-Open-Recent-and-fit-long-error-pat.patch` в `/tmp/p6/` (шара не смонтирована).
## 2026-11-24 — минибуфер: Shift+Tab, стрелки по подсказкам, двухступенчатый Esc, притушенный меню-бар

- **Согласовано с автором** (три решения): стрелки листают панель только когда она показана; меню-бар при модальном диалоге притушить и игнорировать клики; Esc двухступенчатый.
- **Клавиши.** `mb_completion(a, back)` — цикл с заворотом вперёд/назад; Shift+Tab приходит как `TAB|SHIFT` (CSI Z); Up/Down при `mb.names` двигают выделение и подставляют кандидата, без панели — прежняя история find/replace (в Open её нет, значит no-op, как и было). Esc: при показанной панели снимает только её (`mb_clear_candidates`), второй Esc закрывает диалог.
- **Меню-бар.** `render_bar`: в режимах PROMPT/CONFIRM/SETTINGS заливка и буквы рисуются `theme.dim` (без bold); клики уже отсекаются роутером (`TTY_MODE_PROMPT` → обработчик минибуфера, `CONFIRM` → return). Модальность не размывается.
- **Тесты.** `TtyApp.OpenCompletionShiftTabAndArrows`: LCP, Shift+Tab назад с заворотом, Up/Down по панели, `fg == theme.dim` у меню-бара, Esc×2. `test_tty_app` 113/113, полный набор 55/55.
- **Доки.** `docs/keys.md` §TTY-линия — новое поведение Tab/Shift+Tab/Up/Down/Esc и притушенный бар.
## 2026-11-24 — Help → About: модальный оверлей вместо статус-строки

- **Баг.** About писал `"bred4 terminal line"` в `a->msg`, то есть в статус-строку, которая снимается следующим вводом — выглядело как «ничего не происходит».
- **Фикс.** Новый `TTY_MODE_ABOUT` и оверлей в стиле Settings (`tty_settings.c`, общий `box_at`): рамка 44×5, заголовок `About`, строка `br4 <version> - bred4 terminal line`, подсказка `Esc / Enter / click closes`. Версия приходит из `BRED4_APP_VERSION` (CMake-cache, добавлен compile-definition для `bred4_tty_app_objs`/`bred4_tty_app_test_objs`; fallback `"dev"`). Закрытие: Esc/Enter или любой клик; меню-бар в этом режиме притушен (модальный).
- **Тесты.** `TtyApp.AboutOverlayShowsVersionAndCloses` — заголовок/строка продукта, dim-бар, клик и Esc закрывают. `test_tty_app` 114/114, полный набор 55/55.
- **Доки.** `docs/keys.md` (Прочее) — About и способ закрытия.
- **Открытый вопрос.** Закрытие Settings мышью: сейчас работает только клик вне панели (это описано в keys.md, но неочевидно); варианты вынесены автору на выбор.
## 2026-11-24 — Settings: строка [ Close ]

- **Решение автора** (из трёх вариантов): кнопка-строка `[ Close ]` внизу панели, кликабельная и выбираемая с клавиатуры; клик вне панели оставлен вторым способом.
- **Реализация.** `SETTINGS_SEL_COUNT = SETTINGS_ITEMS + 1`; `settings_sel` ходит по пунктам и Close; Enter/Space/←/→ на Close (или клик по строке) → `settings_close` (commit + mode NONE); Esc и клик вне панели идут через тот же `settings_close`. Панель выросла на строку (`h = items + 3`: заголовок, 5 пунктов, Close, подсказка про ambiwidth), кнопка рисуется справа (`x + w - 11`) и выделяется bold+underline при выборе.
- **Тесты.** `TtyApp.SettingsCloseRowAndOutside` — отрисовка `[ Close ]`, ↑ с первого пункта заворачивает на Close, Enter закрывает; клик по строке (SGR, y=9) закрывает. `test_tty_app` 115/115, полный набор 55/55.
- **Доки.** `docs/keys.md` — Settings: ↑/↓ включают Close, клик по строке/Esc/клик вне панели закрывают.
## 2026-11-24 — find гейтится пустым документом (win parity)

- **Баг.** В tty Find/Replace были `en_always` и открывались на пустом документе; в win `search_menu_update_state` гасит Find/Replace/Find Next/Prev/Go to Line по `win_session_has_text`.
- **Фикс.** В ядро добавлен `brd_doc_has_text(doc)` (line_count > 1 || line_len(0) > 0); tty `en_nonempty` теперь через него, Find/Replace переведены на `en_nonempty`, Find Next/Prev — на `brd_doc_has_text && find_has`. В `tty_keys_exec_action` общий guard для GOTO/FIND/FIND_NEXT/FIND_PREV/REPLACE: на пустом документе — сообщение `document is empty` и выход (клавиши Ctrl+F/F3/Ctrl+R/Ctrl+G тоже).
- **Тесты.** `DocFixture.HasTextPredicate` (пусто/один символ/разрыв строки) и `TtyApp.SearchCommandsNeedText` (action, Ctrl+F, F3 на пустом; после ввода текст — промпт открывается). Четыре старых теста, полагавшихся на find на пустом документе, дополнены вводом текста (префилл пуст при каретке в EOL). `test_tty_app` 116/116, полный набор 55/55.
- **Доки.** `docs/keys.md` — строка про недоступность поиска на пустом документе.
## 2026-11-24 — алиасы для F3/F6 на mac-терминале

- **Контекст.** На mac-клавиатурах F3/F6 не доставляются приложению (системное поведение клавиш), а у next/prev и фокуса панелей не было альтернатив.
- **Решение автора.** Ctrl+N / Ctrl+P — Find Next / Find Previous; Ctrl+W — Focus Other Pane (без split включает его, как F6); плюс пункт меню View → Focus Other Pane.
- **Реализация.** `k_binds`: `Ctrl+N/Ctrl+P → TTY_ACT_FIND_NEXT/PREV`, `Ctrl+W → TTY_ACT_FOCUS` (F3/Shift+F3 и F6 остались алиасами, если профиль терминала их всё же отдаст). `k_view`: новый пункт `Focus Other Pane`; `TTY_ACT_FOCUS` уже имеет нужную семантику (split_toggle при отсутствии split, иначе смена панели). Внутри find-промпта Enter/Shift+Enter уже дают next/prev — Ctrl+буквы там не дублировались.
- **Тесты.** `TtyApp.CtrlAliasesForF3AndF6`: поиск «abc» (2 совпадения), Ctrl+N → match 2 of 2, Ctrl+P → match 1 of 2, Ctrl+W дважды — split, затем смена панели. `test_tty_app` 117/117, полный набор 55/55.
- **Доки.** `docs/keys.md` §Поиск и §Вид — алиасы и пункт меню.
## 2026-11-24 — курсор под wrap «залипал» в колонке 0; меню перехода к краям файла

- **Баг 1 (найден headless-тестом).** После большого wrap-документа открытие файла с короткими строками оставляло *нарисованный* курсор в колонке 0, хотя каретка внутри двигалась. Причина: `caret_screen` в `tty_render.c` звал `brd_wrap_byte_cell` и игнорировал `false`; эта функция возвращает `false` для строк, которые не переносятся (нет breaks, одна визуальная строка) — `cell` оставался 0. При длинных строках (многострочная укладка) баг не виден, поэтому и всплыл на переходе «мега-JSON → XML».
- **Фикс.** Тот же fallback, что в core/win/mac: при `false` — `brd_grid_cell_of_col`. Проверено: старый tty-рендер без fallback был единственным таким местом (win `view_cell_of_col`, mac `cellOf` — оба с fallback).
- **Тесты.** `TtyApp.WrapCaretSurvivesMegaLineSwitch` (1 МБ одна строка + wrap → XML, курсор следует за кареткой), `TtyApp.WrapCaretFollowsOnShortLines` (короткие строки под wrap, screen col == caret col). В `MenuUndecodableNavWorks` учтены два новых пункта меню.
- **Баг 2 (Ctrl+Home/End).** Headless-тест с `CSI 1;5H/F` подтверждает, что приложение обрабатывает модифицированные Home/End корректно (в т.ч. под wrap) — значит, Terminal.app не доставляет комбинацию (на mac-клавиатурах Home/End = Fn+←/→). Добавлены гарантированные пункты меню Search → `Go to Start of File` / `Go to End of File` (`TTY_ACT_MOVE`, `en_nonempty`). Точную привязку под конкретный терминал решим по выводу `cat -v` от автора.
- **Прогоны.** `test_tty_app` 120/120, полный набор 55/55.
## 2026-11-24 — края документа: решение «только меню»

- **Проверка автора:** `cat -v` на Ctrl+Home, Ctrl+End и Ctrl+← не дал **ничего** — Terminal.app эти комбинации не отправляет (macOS забирает Ctrl+стрелки на Spaces/Mission Control). Option-комбинации автору недоступны («на PC-клавиатуре нет Option»). Остаются Ctrl+буквы (C0-байты), обычные клавиши и меню.
- **Решение автора:** новых клавиш не вводить, оставить только меню Search → `Go to Start of File` / `Go to End of File` (добавлены ранее в `b4220c2`; `TTY_ACT_MOVE` + `en_nonempty`).
- **Следствие, записанное в доки:** Ctrl+Home/End в tty работают лишь при доставке терминалом; шаг по словам Ctrl+←/→ на macOS-терминале в этой связке тоже не доставляется (удаление слов Ctrl+Backspace/Delete работает — идёт C0-байтами). В `docs/keys.md` §Поиск добавлен пункт про меню-путь к краям файла и причину.
## 2026-11-24 — Alt не работал: в Terminal.app выключен Option-as-Meta

- **Диагноз.** Автор: «Alt+Z вводит некий символ» — на US-раскладке Option+Z даёт `Ω`. Значит, профиль Terminal.app не в режиме Meta: Option+буква посылает UTF-8-символ, а не `ESC + буква`, поэтому в tty мертвы **все** Alt-биндинги: wrap (Alt+Z), невидимые (Alt+8), Settings (Alt+Enter), меню (Alt+F), прокрутка (Alt+стрелки/PgUp/PgDn), BLOCK-выделение (Alt+Shift+стрелки), флаги find-промпта (Alt+C/W/O/A), undo по Alt+Backspace.
- **Решение автора:** включить «Use Option as Meta key» в Terminal → Settings → Profiles → Keyboard; код не меняем — биндинги поддержаны, тесты декодера на `ESC`-последовательности зелёные. Проверка: `cat -v` + Option+Z → `^[z`; в br4 Alt+Z включает wrap, Alt+Enter — Settings, Alt+C в поиске — Aa.
- **Оговорки.** Ctrl+8 терминал шлёт как Backspace (не альтернатива Alt+8); Ctrl+Home/End и Ctrl+стрелки Terminal не отправляет (см. запись про края документа); Meta отключает печать Option-символов/dead keys — для терминального редактора приемлемо.
## 2026-11-24 — русская раскладка: ответы н/т и Alt-шорткаты по физической клавише

- **Проблема.** Приложение видит символ, а не физическую клавишу: в ЙЦУКЕН `y`→`н`, `n`→`т`, поэтому подтверждения не принимали ответ; Alt+Z/Alt+F/Alt+C/W/O/A присылали `ESC я/а/с/…` и не совпадали с биндингами.
- **Декодер.** ESC + UTF-8 (Alt+нелатинская буква) раньше разрезался на `ESC`+байт. Добавлен `seq_utf8`: после ESC собирается полная UTF-8-последовательность (в т.ч. разбитая по чтениям) и отдаётся одним TEXT-событием с ALT. Тест `TtyDecode.AltCyrillicLetter` (целиком и по байту).
- **Клавиши.** Экспортированы `tty_ev_first_cp` (первый codepoint TEXT-события) и `tty_key_qwerty_letter` (ЙЦУКЕН→QWERTY по физической клавише, 33 буквы + ё). `event_text` нормализует cp для ALT перед `bind_match` (включая shift-blind проход), `tty_minibuf_key` — для флагов поиска, `handle_confirm` принимает `y/Y/н/Н` и `n/N/т/Т`.
- **Тесты.** `TtyApp.AltShortcutsFollowRussianLayout` (Alt+Я включает wrap; Alt+С в промпте переключает Aa), `TtyApp.ConfirmAnswersInRussian` (т = нет → quit; н = да → Save As). `test_tty_decode` 23/23, `test_tty_app` 122/122, полный набор 55/55.
- **Доки.** `docs/keys.md` §Прочее — ответы н/т в подтверждениях.
## 2026-11-24 — копирование в системный буфер и Ctrl+V в промпте

- **Диагноз.** Ctrl+C клал текст во внутренний буфер сессии и слал OSC 52; Terminal.app OSC 52 не поддерживает, а exec-фолбэка для **записи** не было (`tty_clip_exec_write` существовал, но не вызывался) — наружу ничего не попадало. В промпте поиска Ctrl+V глотался обработчиком минибуфера (Cmd+V терминала работал через bracketed paste).
- **Копирование.** Публикация перенесена в `env_clip_set` (`tty_app.c`): сохранение в store → OSC 52 set + `tty_clip_exec_write` (pbcopy/xclip). Так покрыты и copy, и cut (у cut раньше OSC 52 вообще не отправлялся); обработчик `TTY_ACT_COPY` больше не дублирует store/OSC, только освобождает байты.
- **Промпт.** Новый `tty_keys_paste_flow` (экспорт в tty_keys.h): в `TTY_MODE_PROMPT` при непустом store — `tty_minibuf_paste` напрямую; иначе обычный флоу (OSC 52 → таймаут → pbpaste), ответ маршрутизируется в минибуфер через `paste_chunk`. `TTY_ACT_PASTE(_PLAIN)` и Ctrl+V в промпте идут через него.
- **Тесты.** `exec_stub_install` в `main` (тесты не трогают реальный буфер), счётчик exec-записей, `PromptPastesInternalClipboard`, `PromptPastesViaExecFallback`; в copy-тесте проверяется вызов exec-тула. `test_tty_app` 124/124, полный набор 55/55.
- **Доки.** `docs/keys.md` §TTY-линия — пункт «Буфер».
## 2026-11-24 — sh-скрипты, выгрузка на шару, mc вместо mcedit

- **Скрипты.** Добавлены `build.sh` (unix-аналог `build.bat`: Debug → `build/`, Release → `build/Release/`, Ninja при наличии, в конце `test_core`), `clean.sh` (сносит `build/`), `install.sh` (приоритет Release-дереву, default prefix `~/.local`; `cmake --install`). Все исполняемые, коммит `c93a61b`. Проверено: `./build.sh Debug` собрал и прогнал smoke; `./clean.sh` снёс дерево; `install.sh /tmp/...` поставил `bin/br4`; Debug-дерево пересобрано, полный набор 55/55.
- **Шара.** После возврата `/Volumes/netdir/bred4` выгружены: новый архив `bred4-src-2026-11-24e.tar.gz` (HEAD `c93a61b`, 13 МБ, sha256 `ac227222…edcc7d8`) и серия `patches/0001…0033` от d-снимка (`98391e0`) до HEAD (старые 0001/0002 удалены). `BUILD_CENTOS7.md` обновлён: e-архив, серия патчей (с оговоркой про `git am --skip` при уже применённых), devtoolset-8 вместо 11, разделы сборки/установки через скрипты.
- **mc.** Ответ автору: редактор не привязан к mcedit — `[Misc] use_internal_edit=0` в `~/.config/mc/ini` + `EDITOR=br4` (mc вызывает внешний редактор), либо per-type `Edit=br4 %f` в `mc.ext`; пути конфигов показывает `mc -F`. F3-просмотр остаётся внутренним.
## 2026-11-24 — скрипт интеграции br4 в mc

- **`tools/mc_br4_setup.sh`** (коммит `7983a8d`): идемпотентно ставит `[Misc] use_internal_edit=0` в ini Midnight Commander (путь из `mc -F`, fallback `~/.config/mc`, затем `~/.mc`), добавляет `export EDITOR=br4` в `~/.bashrc`, предупреждает если `br4` не в PATH. При правке ini — бэкап `<ini>.bak`. Правка через `sed` в temp-файл (не `sed -i`): скрипт должен работать и на GNU, и на BSD/macOS.
- **Проверка** на временных HOME: замена существующего ключа, вставка после `[Misc]`, добавление секции с нуля; повторный запуск не плодит дубли (`grep -c` = 1). На mac mc не установлен — fallback-путь тоже проверен.
- **Шара.** Скрипт положен в корень `/Volumes/netdir/bred4/` и входит в серию `patches/0001…0036` (серия пересобрана от `98391e0`); `BUILD_CENTOS7.md` получил §10 с командой и ручным эквивалентом. Архив `e` не пересобирался (в нём скрипта нет) — при желании скрипт берётся с корня шары или из патчей.
## 2026-11-24 — двойной Esc на выход (mcedit parity), скрипт mc в корне

- **Esc.** Одиночный Esc в NONE-режиме больше не выходит: он по-прежнему снимает выделение, но выход теперь по паре — первый Esc показывает `press Esc again to quit` (сообщение с hold = окно), второй в течение `TTY_ESC_QUIT_US` (1.5 с) уходит в выход/dirty-подтверждение. Любое другое событие сбрасывает пару (`esc_us`/`esc_wait` в `BrdTtyApp`; время 0 — валидная метка, поэтому для «пары нет» отдельный bool, иначе тесты с виртуальными часами от 0 ломались).
- **Тесты.** `TtyApp.EscTwiceQuitsCleanDocument` (подсказка, истёкшее окно = новая пара, второй Esc выходит); в трёх тестах, ожидавших выход/confirm с одного Esc, добавлен первый Esc (цепочка выделение → Esc-пара); gutter-тесты получили явный `a.gutter = true` — каскад падений шёл от раннего `return` в упавшем тесте, который не восстанавливал XDG_CONFIG_HOME (временный cfg с `gutter=off` утекал в следующие тесты).
- **Скрипт mc.** `mc_br4_setup.sh` перенесён из `tools/` в корень проекта (`git mv`), как остальные пользовательские скрипты; `BUILD_CENTOS7.md` §10 обновлён.
- **Прогоны.** `test_tty_app` 125/125, полный набор 55/55.
## 2026-11-24 — mc на mac: правка секции и шелла; шара приведена к архиву + распаковщику

- **Почему mc не подхватил br4 (mac):** (1) скрипт писал `export EDITOR=br4` в `~/.bashrc`, а шелл — **zsh** (`.zshrc`); (2) при повторном запуске mc перезаписывает `~/.config/mc/ini` из памяти, поэтому правка, сделанная при запущенном mc, откатывается; (3) ключ живёт в секции **`[Midnight-Commander]`**, `[Misc]` в этом файле — про кодепейджи (вставка туда бесполезна). Значение mc пишет как `false` (и `0` читает), скрипт переведён на `false`.
- **Скрипт `mc_br4_setup.sh`:** путь ini — `mc -F` → `[User data]` → `Config directory`; правка существующего ключа, иначе вставка в `[Midnight-Commander]` (или создание секции); rc выбирается по `$SHELL` (zsh/bash/profile); в сообщении — «закройте mc перед запуском». Проверено на временных HOME (4 ветки + идемпотентность) и применено на mac: ini `false`, `.zshrc` с export; mc сохраняет `false`.
- **Шара:** по просьбе автора — только `bred4-src.tar.gz` (снимок `main`, стабильное имя, 13 МБ, sha256 `98304d71…fcece4a4`) и `unpack_bred4.sh` (распаковка в `~/bred4-src`, удаляет `._*`, печатает следующие шаги). Удалены: `BUILD_CENTOS7.md`, старые архивы, `patches/`, `mc_br4_setup.sh` из корня; файлы автора (`bred4.exe`, `bred4_OLD.exe`) не тронуты.
- **Гид переехал в дерево:** `docs/BUILD_LINUX.md` (обновлён: архив+распаковщик, devtoolset-8, build/clean/install, mc-скрипт, без патчей); он же внутри архива.
- **Проверки:** распаковка на mac во временный каталог — 1243 файла, биты исполнения у скриптов сохранены; sha256 архива совпадает на шаре и локально.
## 2026-11-24 — Linux: после поиска пропадал остаток строки (ESC[K посреди строки)

- **Симптом.** На реальном Linux после поиска `const` в `assets/brackets_js.js` у строк с совпадениями пропадал весь текст правее; в mac-tty не проявлялось (там поиск по этому файлу не гоняли).
- **Причина.** `paint_run` (tty_paint.c) для клетки с `seq_len` сканировал вправо «пробельный хвост» и слал `ESC[K` (erase-to-EOL) с позиции сразу за клеткой. В **полном** кадре это безвредно (хвост строки тут же перерисовывался), в **инкрементальном** — кадр поиска красит только совпадения, всё правее EL не перерисовывается → строка визуально обрезается. Срабатывало на любой клетке перед пробелом: ASCII-клетки тоже несут `seq_len` (сырые байты кластера).
- **Фикс.** `ESC[K` остаётся только когда пробельный хвост доходит до конца строки (`t == cur->cols`) — там стирать нечего; серединный хвост перерисовывается по клеткам пробелами (bounded, не задевает текст вне run). Условие по `seq_len` сохранено — `TtyPaint.WideGlyphPairStaysTogether`/`SeqStrayTailErased`/`WideAdvanceReanchored` остались зелёными.
- **Регресс-тест.** `TtyApp.FindKeepsTheRestOfTheLine`: файл с `const`-строками, Ctrl+F, набор `const` — проверяет, что в кадре нет `ESC[K` и что полный текст остаётся в буфере.
- **Прогоны.** `test_tty_paint` 15/15, `test_tty_app` 126/126, полный набор 55/55.
## 2026-11-24 — патч на дерево, apply_fix.sh, нормализация EOL

- **Долг по EOL.** Serena пишет файлы в CRLF (project.yml `line_ending: crlf`), и мои правки через неё перевернули 16 tty/tests-файлов из LF в CRLF — попало в коммиты. Сверка с `b72ccac` (начало сессии) показала список; все нормализованы обратно в LF коммитом `629f5f7` (16 файлов, чистый EOL-дифф). Проверка после — `test_tty_app`/`test_tty_paint`, полный набор 55/55. Урок: перед коммитом сверять `git ls-files --eol` / `git diff --numstat` для правок Serena.
- **Патч для Linux-дерева.** `fix-2026-11-24-find-erase.patch` — только `src/platform/tty/tty_paint.c`, LF-контекст (в дереве из архива файл LF, проверено), 48 строк.
- **`apply_fix.sh`** (шара): применяет `*.patch` из своего каталога к дереву (по умолчанию `~/bred4-src`), `git apply` при наличии git (работает и вне репозитория), иначе `patch -p1 -N -s`; идемпотентен — повтор даёт `skipped (already applied?)`, печатает `rebuild: ./build.sh Release`.
- **Проверки.** Патч применён к распаковке архива: git-путь и patch-путь; повторный прогон обоих — skip; файл содержит новый код. Гид `docs/BUILD_LINUX.md` §9 обновлён: патч-путь + архив.
## 2026-11-24 — Linux: F4 в mc открывает vi; проверочный скрипт

- **Симптом.** На mac-tty `mc_br4_setup.sh` сработал, на реальном Linux F4 стал открывать **vi**: `use_internal_edit=false` применился (mcedit ушёл), но `EDITOR` не виден mc. Причина класса — login-shell bash на CentOS читает `~/.bash_profile`/`~/.profile`, а установщик писал только в `~/.bashrc` (и старый вариант вообще писал в `.bashrc` при любом шелле). Второй вариант — `br4` нет в PATH у mc, третий — mc запущен до правки (держит старое окружение).
- **`mc_br4_setup.sh` обновлён:** для bash пишет `export EDITOR=br4` в `.bashrc` **и** в `.bash_profile` (или `.profile`, если `.bash_profile` нет; создаёт `.bash_profile`, только если нет ни одного — чтобы не затенять `.profile`); при отсутствии br4 в PATH и наличии `~/.local/bin/br4` добавляет `export PATH="$HOME/.local/bin:$PATH"`. Для zsh — `.zshrc`. Идемпотентно (проверено на трёх вариантах HOME + повторный запуск).
- **Новый `check_mc_setup.sh`** (read-only диагностика): `SHELL`/`EDITOR`/PATH и `command -v br4`; версия mc, путь конфига через `mc -F`, `use_internal_edit` с секцией; наличие `EDITOR=br4` в `.bashrc`/`.bash_profile`/`.profile`/`.zshrc`; что увидят свежие `bash -lc`/`bash -ic`; предупреждение о запущенном mc; подсказки по вердикту.
- **Шара.** На `/netdir/files/bred4` добавлены `check_mc_setup.sh` и обновлённый `mc_br4_setup.sh`; архив `bred4-src.tar.gz` пересобран (sha256 `5824eb90…513b050c7d`); `docs/BUILD_LINUX.md` §10 дополнен пунктом «F4 открывает vi → check_mc_setup.sh».
## 2026-11-24 — mc/vi: причина найдена по check.log — старая сессия

- **По логам.** `check.log`: конфиг верный (`br4` в PATH, `use_internal_edit=false`, export в `.bashrc` и `.bash_profile`, свежие `bash -lc`/`bash -ic` видят `EDITOR=br4`). `check2.log`: в секции «this shell» — `EDITOR = <unset>`, mc не запущен, mc 4.8.7 переписал значение в `use_internal_edit=0` (его форма булева, не ошибка).
- **Вывод.** Текущая интерактивная сессия (или tmux/screen) стартовала до правки rc, поэтому mc из неё наследует пустой `EDITOR` → vi. Свежие subshell'ы rc перечитывают, поэтому там br4.
- **Лечение.** В текущей сессии — `export EDITOR=br4` перед запуском mc или `exec bash -l`; долгоживущий tmux — перезапуск сервера/сессии. Установщик не перезапускать не нужно — всё уже настроено.
- **Чекер обновлён:** сравнивает `EDITOR` текущего шелла со свежими login/interactive и печатает вердикт «сессия старше rc-правки; mc отсюда получит vi; fix now/permanent»; дампит env запущенного mc через `/proc/<pid>/environ` (на mac gracefully «no /proc»). Скрипт на шаре; `docs/BUILD_LINUX.md` §10 дополнен tmux/старой сессией.
## 2026-11-24 — mc_br4_setup.sh в sourced-режиме чинит текущий шелл

- **Вопрос автора:** почему лечение «экспортировать EDITOR в текущую сессию» нельзя занести в скрипт. Ответ: обычный `sh script` — дочерний процесс, его `export` не влияет на родительский шелл (и на уже запущенные процессы: окружение фиксируется при exec). Но если запустить **sourced** (`. script`), он исполняется в текущем шелле, и `export` остаётся.
- **Реализация.** Детект sourced-режима по `BASH_SOURCE[0] != $0` (bash; zsh тоже работает при явном `.`); при sourced — не включаем `set -e` (чтобы не уронить вызывающий шелл), в конце `export EDITOR=br4` и, при необходимости, `~/.local/bin` в PATH. При обычном запуске печатает «current shell unchanged: a script cannot export into its parent» + две команды (fix now / `. script`). Проверено: `bash -c '. script'` → `EDITOR=br4` в том же шелле; `sh script` → предупреждение и rc-правки.
- **Шара.** `mc_br4_setup.sh` обновлён; архив пересобран (sha256 `b5dc3a86…be83e8c0`); `docs/BUILD_LINUX.md` §10 дополнен sourced-вариантом.
## 2026-11-24 — mc: обратный скрипт (возврат mcedit)

- **Подтверждение.** `check4.log` (CentOS): в текущей сессии `EDITOR=br4`, у запущенного mc `EDITOR=br4` в `/proc/<pid>/environ`, PATH содержит `~/.local/bin` — F4 открывает br4.
- **`mc_mcedit_setup.sh`** (корень дерева и шара): идемпотентно возвращает встроенный редактор — `use_internal_edit=true` в `[Midnight-Commander]` (замена существующего ключа, вставка после секции или создание секции; бэкап `ini.bak`). rc-файлы по умолчанию не трогает (`EDITOR=br4` полезен для git и пр.); флаг `--clean-rc` убирает добавленные строки `export EDITOR=br4` (с бэкапом `<rc>.bak`). Если уже `true` — печатает «already internal».
- **Проверки.** mac: копия реального ini с `false` → стало `true`, повтор — «already internal»; вставка после секции и создание секции; `--clean-rc` удаляет строку и делает бэкап.
- **Шара.** `mc_mcedit_setup.sh` добавлен; архив пересобран (sha256 `182ca9f8…89be22c`); `docs/BUILD_LINUX.md` §10 дополнен командой возврата.
