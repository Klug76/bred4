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
