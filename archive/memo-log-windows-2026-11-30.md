## 2026-11-23 — Ctrl+/ (Split View) и флейк wrap-теста

**Контекст.** GUI-приёмка: Ctrl+/ не переключал split. Проба раскладки (PowerShell `MapVirtualKeyEx`/`VkKeyScanExW`): активная раскладка 0x0419 (RU), scancode 0x35 (клавиша "/?" в US) → VK 0xBF = `VK_OEM_2`; в RU эта клавиша печатает `.` (VK 0xBF), `,` (VK 0xBF+Shift), а `/` живёт на клавише `\|` (VK 0xDC+Shift). Вывод: физическая клавиша с «.?/,» — всегда `VK_OEM_2` (VK — это клавиша, а не символ); догадка «это Ctrl+.» верна по символу, но по VK это именно `VK_OEM_2`. В хоткей-таблице был только `VK_DIVIDE` (numpad `/`), поэтому Ctrl+/ не работал ни в одной раскладке.

**Правки** (коммит `5b26b45`). `k_hotkeys`: `{VK_OEM_2, HKMOD_CTRL, BRED4CMD_TOGGLE_SPLIT}` рядом с `VK_DIVIDE`; `hotkey_name` — `Slash`/`NumSlash` (лог больше не «Ctrl+BF»); matrix `HotkeyTable` — новая строка `ctrl-oem2` (эквивалентность hotkey/direct-команды). На US Ctrl+/ = OEM_2 (как обещает меню), на RU та же клавиша печатает `.` и тоже OEM_2 → Ctrl+. срабатывает; `VK_OEM_5` (RU `/`) намеренно не биндится — в US это Ctrl+\ и меню его не обещает.

**Флейк (найден этим же гейтом).** `gate.bat release` упал на `Edit.WrapWidePaneDisablesHScroll` (`test_edit_win32.c:5893`): фильтрованный Release-прогон — 8 падений из 30. Проба: `w` (`brd_wrap_width`) иногда 117, caret после `LINE_END` = 125 при одинаковой геометрии (`rc=1167`, `cw=8.667`) — тест снимал ширину раскладки до досезда метрик рендерера и сравнивал её с концом визуальной строки, посчитанным уже по новой ширине. К правке хоткея отношения не имеет (wrap-код не тронут); на W8-гейте проходил случайно. Фикс (коммит `00dc25a`): тест перечитывает ширину после `LINE_END` (`w_after`) и сравнивает с ней — 30/30 в Release.

**Проверка.** `gate.bat release`: Debug 53/53 + perf 3/3; Release 53/53 + perf 3/3 (повторный прогон без флейка).
## 2026-11-24 — Q1: поиск «в выделении» (D7) закрыт

**План и аудит.** `audit_backlog_2026-11-23.md` (полный инвентарь открытых пунктов после T5.2: win-хвосты, mac T5.3, tty T4/T6, core T5.4 и пост-v1 backlog), затем `plan_q1_search_selection_2026-11-23.md` + `audit_plan_q1_search_selection_2026-11-23.md` (коммиты `26d650d`/`0837cd4`). Аудит плана: P1 — tty создаёт `BrdFindQuery` по полям без обнуления (новое поле = мусор), `line_next` без верхней границы, wrap ретраит от края документа, live-якорь; win — без смены 48 сигнатур (поле панели + setter), виджет-ширина 580 DIP, сброс диапазона после замен.

**Правки** (коммит `6084c61`, 19 файлов, +582/−46). Core: `BrdFindRange` последним полем `BrdFindQuery`; `scan_doc` режет строки/границы, `line_next` получил `limit`, `brd_find_search` клампит старт, `es_find_run` замыкает wrap внутри диапазона, `brd_edit_find_live` якорится на его начале; `stats/collect` — по диапазону. Win: `EditState.find_range` + `win_edit_set/get_find_range`, `q.range` в find/live/count/replace_all, сброс в `set_doc`; виджет — тогл «In selection» (▭) со снимком STREAM-выделения, disabled без выделения и при BLOCK, сброс на смену панели/закрытие/изменение документа (`win_find_on_doc_changed` из win_main и тест-родителя; `F.replacing` защищает advance внутри replace), после замены; popup 610 DIP; debug-швы. Платформы: tty-запросы `= {0}`, mac Swift `range: BrdFindRange()`.

**Latent UAF (нашёл ASan).** `win_edit_set_doc` считал `win_edit_wrap_viewport` до swap'а: `view.doc` ещё указывал на уже закрытый сессией документ, и `gutter_w` (`win_edit_renderer_d2d.c:201`) читал `doc->line_count` из освобождённой памяти — реальный путь open/reload/new. Фикс: `view.doc = doc` до расчёта геометрии, затем прежний `brd_edit_swap_doc` (семантика drop-wrap при OOM сохранена). До фикса ASan валил три win32-набора.

**Проверка.** Debug `gate.bat` 53/53 + perf 3/3; Release `gate.bat release` 53/53 + perf 3/3 (`/WX` чисто); **DebugAsan полного набора 53/53** без отчётов. Счётчики: `test_edit_win32` 338 (+2), `test_brd_search` 26 (+6), `test_edit_state` 160 (+1), `test_find_win32` 40 (+3); matrix 225, monkey/split/block зелёные.

**Доки.** D7 в ARCHITECTURE закрыт реализацией Q1; Т11 в REQUIREMENTS — статус; PLAN §M7 — «сделано Q1»; handoff — `handoff_q1_2026-11-24.md`.

**Остаток.** По `audit_backlog` §1: кеш total/rank `(pattern,version)` (S/M, прямое продолжение поиска), multi-line replace bulk swap (M/L), post-v1 IME/файловые ошибки/длинные пути/recovery/MRU/UAC, подсветка всех совпадений, M8/VM-стенд. Живая GUI-приёмка Q1 — по желанию автора.
## 2026-11-24 — Handoff для mac-машины (продолжение TTY)

**Документ.** `docs/notes/handoff_mac_tty_2026-11-24.md` — снапшот для mac-копии после win-линии (T5.2 + Q1): что забрать pull'ом и **сразу удалить stale `*.swift.o`** (изменился `brd_search.h` — Swift не трекает C-заголовки, иначе SIGTRAP layout-mismatch), что проверить (сборка Swift/tty, ctest `-LE perf`, `test_brd_search` 26, `test_edit_state` 160), продолжение TTY: T4 закрыт кроме T4.12 (Linux F-клавиши → T6/CI), опциональный Q1 в tty find-prompt (ядро готово), T5.4-остатки (copy-EOL setter не зовётся, mac delete-line, `blockPage`, column markers), затем mac GUI T5.3. Ловушки: `BrdFindRange` последним полем и нулевые query, STREAM-only/BLOCK запрещён, EOL-файлы (tty_prompt/FindController — LF), урок UAF (не читать закрытый doc через старый `view.doc`). Windows-линия на `97cd174`, тегов нет.
## 2026-11-24 — Win catch-up после мак/Linux-коммитов

**Что пришло.** Мак-линия запушила ~70 коммитов (tty T6/Linux CI, mc-интеграция, GCC-фиксы): core — `brd_doc_has_text`, `brd_mru_rekey`/`brd_mru_dedupe` (tty канонизирует MRU-пути), фикс `brd_snapshot` (size_t-wrap вместо `SIZE_MAX - 2`), casts в `brd_diag_css/csv`; тесты переведены на designated-init (GCC `-Wextra`); CMake — libm/install только под `NOT WIN32`, policy-pin в fs_policy-скриптах.

**Найдено/исправлено** (коммит `a40847b`; перед push — `pull --rebase`, мак успел добавить mc-revert скрипты). `brd_diag_json.c:978`: после перевода курсора на unsigned (`25ed157`) функция `uint16_t` возвращала `uint32_t` → MSVC C4244 под `/WX` (в css/csv cast уже был, json пропустили). Фикс — `(uint16_t)n` (n ≤ `BRD_DIAG_CKPT_BLOB_MAX` = 1024). Win-дубль `win_session_has_text` заменён на core `brd_doc_has_text` (единое правило).

**Проверка.** Debug `test.bat full` 53/53; `gate.bat release` — Debug 53/53 + perf 3/3, Release 53/53 + perf 3/3 (`/WX` чисто); **DebugAsan полного набора 53/53** — отчётов санитайзера нет.

**Урок (в фактах).** После pull'а мак/Linux-коммитов обязателен win-прогон: GCC-фиксы (`-Wextra`/narrowing) могут ломать MSVC `/WX`. Порядок: `git pull --rebase` → `build.bat Debug` → `gate.bat release`; core-правки — ещё `build.bat DebugAsan` + `test.bat full Asan`.
## 2026-11-24 — Handoff win-линии после catch-up

**Документ.** `docs/notes/handoff_win_after_catchup_2026-11-24.md` — текущий снапшот win-линии (заменяет `handoff_q1_2026-11-24.md`): T5.2 W0–W8 + GUI-приёмка + Release, Ctrl+/ (`VK_OEM_2`), дефлейк wrap-теста, Q1 «поиск в выделении» (ядро `BrdFindRange`, win-тогл, попутный UAF-фикс `win_edit_set_doc`) и catch-up с мак-ядром (`a40847b`: MSVC-каст в `brd_diag_json`, `win_session_has_text` → `brd_doc_has_text`). Зафиксировано, что пришло с мак-линии (новые `brd_doc_has_text`/`brd_mru_rekey`/`brd_mru_dedupe`, snapshot size_t-wrap, css/csv-касты, designated-init в тестах, CMake `NOT WIN32`, tty T6/Linux CI, T4 остаток — Linux F-клавиши), инварианты (обязательный win-прогон после pull мак-коммитов из-за GCC-фиксов vs `/WX`; `range` последним полем; STREAM-only/BLOCK запрещён; UAF-урок смены doc; MRU win пока на `meta.path`; EOL-правила; stale `*.swift.o`), состояние проверки (Debug/Release 53/53 + perf 3/3, DebugAsan 53/53, счётчики 338/26/160/40), дальнейшие кандидаты (кеш total/rank, multi-line replace, MRU-паритет, post-v1 список) и git-точки (`6b4e73b`). Код не менялся.
## 2026-11-24 — Аудит core MRU-API и план win-паритета

**Документ.** `docs/notes/plan_win_mru_canon_2026-11-24.md` — разбор нового core-API (`brd_mru_rekey`/`brd_mru_dedupe`, `7fbcc2f`) и план перехода win с ключа `meta.path` на канонический путь. Код не менялся.

**Аудит.** `path_eq` (`brd_mru.c:14-23`) сворачивает только A-Z: на POSIX это склеивает разные файлы (`README`/`readme` дают одну запись и в parse, и в touch) — дефект tty/мака; на win наоборот не склеивает кириллический регистр. `touch`/`update_view` не усыновляют новое написание (запись остаётся с легаси-ключом), `merge`/`dedupe` сравнивают написание, а не идентичность, `stamp` предполагает максимум в начале списка, `dedupe` скрывает пересортировку и нестабилен на равных `used_ft`. Формат в коде v2, `PLAN.md:219` всё ещё пишет v1.

**Решение и план.** Ключ MRU = итог `GetFinalPathNameByHandleW` (fallback — лексический абсолютный), как у маркера single-instance; формат не меняется. W1: ключевой хелпер с media-гейтом на лексическом и на каноническом виде (junction в сеть). W2: touch/capture ключуют канон, после успеха `rekey(m,0,key)` + `dedupe`. W3: load — только лексический проход (меню без FS). W4: save/forget — `merge` → `mru_canonicalize` → `dedupe` → запись, так схлопываются легаси-дубли 8.3/ссылок. W0 (опционально, общее с маком): усыновление написания в `touch`/`update_view` и max-`stamp`. W6: восемь новых win-кейсов (канонический ключ, кириллический регистр, легаси-дубли, 8.3, fallback, отказ сети при load).

**Остаток.** Реализация по W0–W7, затем `test.bat fast` → `gate.bat` (+ DebugAsan, если берём W0).
## 2026-11-25 — Win catch-up мак-линии: 37 языков, TTY Syntax, группы assets

**Что пришло.** Fast-forward `ea9244d..f442bc9` без конфликтов: восемь мак-коммитов — пять B-языков (nginx, Apache, Samba, systemd, SSH; только B-тир, CONF-сканер, `BRD_LEX_MODE_CONF`, `F_ANGLE`, INI-`$VAR`), `paths`-детект в реестре (в т.ч. `/etc/nginx/sites-available/default`), TTY View → Syntax с `brd_mru_set_lang` и per-file языком в `mru.ini`, реструктуризация `assets/` (`lex/<group>`, `render`, `perf`, `encodings`) с образцами на все 37 языков, перегенерация md-блоба, TTY-фикс control-байтов/бинарников, новые handoff-документы (`handoff_mac_tty_2026-11-24b`, `handoff_server_langs_2026-11-25`) и `tools/probe_keys.c`.

**Win32-проверка.** `build.bat Debug` под `/WX` чисто (новые `brd_lex_tables_{nginx,apache,samba,systemd,ssh}.c` уже в `CMakeLists`); `test.bat fast` 52/52; `gate.bat` 53/53 + perf 3/3; `test_brd_lex` 45/45, `test_brd_detect` 28/28; DebugAsan полный набор 53/53 без отчётов санитайзера. Меню View → Syntax строится динамически из `brd_lang_groups`, `_Static_assert` на 64 ID-слота проходит — пять языков попадают в Build & Ops без правок Win32. Детект Win получает полный путь (`win_session.c:279`), поэтому `paths`-подсказки работают и в GUI. Пути образцов в win-тестах идут через `test_asset_paths.h`/`BRED4_TEST_ASSETS_DIR`; прямых ссылок на старую плоскую раскладку не осталось, скипов в ctest нет.

**Генераторы на Windows.** `gen_lang_table.py --check`, `gen_lex_tables.py --check`, `gen_lex_vm.py --all --check` — всё «up to date», включая `md` (1658364 comp / 7430840 raw). Открытый вопрос mac-handoff о платформенной зависимости md-блоба закрыт: на Windows расхождения нет.

**Решение.** MRU-lang API (`brd_mru_set_lang`) на Win пока не подключаем — по указанию автора отложено; Win-MRU остаётся на `meta.path` без per-file языка.

**Факты.** В `facts-windows.md` обновлены счётчики ctest: 56 записей = 53 блокирующих (32 core + 18 win32 + 3 policy) + 3 perf, метка `fast` — 52, ~22 с в Debug.

**Не сделано.** Визуальная приёмка GUI (37 языков в меню, подсветка пяти новых образцов) — за автором, `bred4.exe` не запускался.
## 2026-11-25 — Резюме аудита MRU-API и разбора ФС

**Документ.** `docs/notes/audit_mru_api_summary_2026-11-25.md` — выжимка аудита (`plan_win_mru_canon_2026-11-24.md` §2) и обсуждения обращения к ФС: классы вызовов (`GetFullPathNameW` — без ФС, `GetDriveTypeW` — mount manager, `CreateFileW`+`GetFinalPathNameByHandleW` — реальное открытие), что план добавляет (W1 — один открытый «горячий» файл на touch/capture, W3 — ноль вызовов на load, W4 — ≤16 на save/forget под мьютексом), остаточные риски (junction в сеть — второй гейт, отсутствующий/занятый файл — быстрый fallback, провайдер без final name, 250-мс таймаут лока) и отвергнутые альтернативы (канонизация на load, фон-поток, v3 с file id, передача `meta.canon`). Код не менялся.
## 2026-11-25 — MRU M1: win на контракт fold_case

**Что пришло с мака.** Девять коммитов (`08b799a`…`9e7fa37`) по `audit_mru_keys_2026-11-25.md` (ревизия 2): ключ MRU — абсолютный путь в написании вызывающего на момент open/save; канонизация отменена (решение автора: фризы недопустимы, дубли сим-/хардлинков приемлемы), регистр решает ядро — `BrdMru.fold_case` + простая Unicode-свёртка вместо A-Z, совпадение усыновляет написание, `stamp` по максимуму. tty больше не зовёт `realpath` на load (`tty_file_canonical` в FS-owner, относительные записи отбрасываются компакцией), mac `MruStore` включает fold и ищет вид `.caseInsensitive`. Наши `plan_win_mru_canon_2026-11-24.md` и резюме получили шапки «заменено»; `PLAN.md` M5.5 и `ARCHITECTURE.md` D5 обновлены. Handoff — `handoff_win_mru_2026-11-25.md`.

**Правка win.** `win_mru_init` = `brd_mru_init` + `brd_mru_set_fold_case(true)` в трёх точках: `win_mru_load`, локальные `BrdMru disk` в `save_internal` и `win_mru_forget` (флаг обязан стоять до `parse`/`merge`). Ключ остался лексическим (`win_path_lexical`), media-гейт и сигнатуры не менялись, канонизации и новых обращений к путям списка нет. `win_mru.c` +11/−3.

**Тесты** (`test_mru_win32`, +5 → 17/17). `LoadCollapsesLegacyCase` (v2 с `C:\FOO.TXT`/`C:\foo.txt` → одна запись, выживает новое написание), `TouchCollapsesCyrillicCase` (`Привет.txt`/`привет.txt` → одна, подпись — написание вызывающего), `LoadKeepsRemoteEntriesQuickly` (UNC+missing, load <100 мс), `TouchWorksAfterTheFileIsGone` (touch после `DeleteFileW` — файл не открывается), `SaveDoesNotProbeListedPaths` (UNC в списке, save <100 мс).

**Проверка.** `gate.bat`: Debug 53/53 + perf 3/3; `test.bat full Asan` 53/53, отчётов нет; `/WX` чисто. Release не гонялся.

**Факты.** В `facts-windows.md` добавлен абзац «MRU (25.11)»: ключ, флаг, запрет ФС по путям списка, отношение к ссылкам/8.3 и `meta.canon`.
## 2026-11-25 — Release-гейт после MRU M1

**Прогон.** `gate.bat release`: Debug 53/53 + perf 3/3; Release 53/53 + perf 3/3. `/WX` чисто, единственные предупреждения — известный vendored C4028 в `tests/ubench.h`; `_DEBUG`-кейсы в Release не регистрируются. Живая приёмка MRU отложена автором (меню при вынутом USB, кириллический регистр, схлопывание легаси-записи, обновление подписи).
## 2026-11-25 — Markdown-классы: pull с мака и win-прогон

**Что пришло.** Шесть коммитов (`688d676`…`a008d99`): md-скоупы разведены по классам — `markup.heading`/`meta.heading` → keyword (3), `markup.inline.raw` → string (2), `string.other.link`/`markup.underline.link`/`constant.other.reference.link` → variable (8), остальной markup — 14; блобы md/php/cpp и `markdown.gold` перегенерированы, в win-теме светлой палитры `markup` 0.30 → 0.42 (единственная win-правка, уже в коммите мака); mac-рендер индексирует палитру как win, иконка mac без красного бейджа. Handoff — `handoff_win_md_kinds_2026-11-25.md`.

**Проверка.** `python -I tools/gen_lex_vm.py --all --check` на Windows чист (все блобы up to date — платформенной зависимости нет); `build.bat Debug` под `/WX` чист; `test.bat fast` 52/52; `gate.bat` Debug 53/53 + perf 3/3 (`test_brd_lex_a`/`test_brd_lex_a_doc` на новом golden зелёные). Release не гонялся. Живая приёмка md отложена: заголовок синий, inline-код красный, ссылки синие, Off/Auto.
## 2026-11-25 — Замечание: per-directory case sensitivity

**Проверка SDK.** `FileCaseSensitiveInfo` есть в Windows SDK 10.0.26100: `FILE_CASE_SENSITIVE_INFO { ULONG Flags; }` (`WinBase.h:9099`), флаг `FILE_CS_FLAG_CASE_SENSITIVE_DIR 0x1` (`winnt.h:15557`), info-класс гейтится `NTDDI_VERSION >= NTDDI_WIN10_19H1` (`minwinbase.h:207`).

**Запись.** Замечание добавлено в `audit_mru_keys_2026-11-25.md` §7 и в handoff §3: флаг можно спрашивать у каталога документа в момент open/save (файл всё равно открыт, policy разрешает), но не у путей MRU-списка; на Win7/сетевых ФС/не-NTFS — мягкий откат к платформенному правилу. `BrdMru.fold_case` — флаг списка, а не записи, поэтому точная схема «по каталогу» — отдельная правка ядра (per-entry правило или отдельный список). Код не менялся, реализация отложена.
## 2026-11-25 — Handoff для mac: core-хвосты поиска и замены

**Документ.** `docs/notes/handoff_mac_core_search_replace_2026-11-25.md` — два пункта win-backlog переданы мак-линии, т.к. оба core: (A) total/rank на каждый вызов `brd_find_search` (полный проход; live/F3/count/replace-all; старые замеры 92 мс на 10 МБ в Debug) и (B) multi-line replace (серия построчная, `BRD_OP_REPLACE_SERIES` не меняет число строк). Внутри: инвентарь со ссылками, обязательный Release-профиль на 2.3/10/20 МБ с порогом 16–30 мс, порядок «reuse collect → early-exit без total → кеш `(pattern,flags,range,version)` только по результатам», B0 guard от `\n` в rep (контракт `brd_doc.h:415` не проверяется), B1 `BRD_OP_REPLACE_BLOCK` на piece-формате `DELETE_RANGE`/`INSERT_RANGE` одним swap, B2 многострочный паттерн отдельно. Решения автора — §6; win-обвязка — §7 (reuse collect в Replace All — win-only, можно сделать сразу). Код не менялся.
## 2026-11-26 — Win catch-up 54 коммитов мака и план W9

**Синхронизация.** Fast-forward `5d12e23..1aad0f1` (54 коммита): mac закрыл T5.3 M1–M7, ядро получило спан `BrdFindMatch`, `brd_find_next`/`brd_find_count`, `brd_doc_replace_block`/`BRD_OP_REPLACE_BLOCK`, block-page, `brd_edit_block_insert`, `brd_edit_sel_snap/restore`; tty-минибуфер вычищает LF/CR. Win уже частично адаптирован маком (`win_edit_replace_one` отвергает multi-row, `edit_step_rows` знает `is_block`).

**Проверка.** `build.bat Debug` под `/WX` чисто (только vendored C4028 в `ubench.h`), `test.bat fast` 52/52, `gate.bat` 53/53 + perf 3/3, `build.bat DebugAsan` + `test.bat full Asan` 53/53 без отчётов.

**Регресс.** `Edit.SplitSiblingPartialUndoRedoDelta` упал: mac-правка `es_wrap_rows_ei` кладёт в wrap-запись консервативный span (`delta_rows = span`), а точный Δ строк едет цепочкой `note->steps`. Win-тест B3 читал `note->wrap`; адаптирован — Δ суммируется по steps, sibling caret по-прежнему проверяется через `BRED4WM_DOC_APPLY` (коммит `f40cc05`).

**План W9.** Решения автора: multi-line поиск/замена — полный паритет с mac; F3 — на `brd_find_next` с отложенным `brd_find_count`; `Alt+Shift+PgUp/PgDn` добавляем. План — `docs/notes/plan_win_search_parity_2026-11-26.md`. Аудит нашёл латентный баг: win не зовёт `brd_edit_find_clear` при смене query/flags/range, поэтому старт и ранг могут считаться от чужого хита; закрывается в W9.2. Ctrl+Enter занят replace-one, отдельный аккорд для `\n` не вводим — декодер `\n`/`\\` в поле.

**Дальше.** W9.1 (один collect в Replace All) → W9.2/W9.3 (escape, multi-line, fast path) → W9.4 (block-page) → Release/ASan/приёмка.
## 2026-11-27 — W9: win-паритет поиска и замены

**A1.** `do_replace_all` собирает матчи один раз (`win_edit_find_collect`) и применяет тот же массив через `win_edit_replace_matches`; диалог и правка больше не делают два прохода. `win_edit_replace_all`/`win_edit_find_count` остались тонкими обёртками для тестов.

**Core.** `brd_edit_find_next` — навигация с ранним выходом, total не считается (`BRD_FIND_TOTAL_UNKNOWN`); `brd_edit_find_total` досчитывает без массива и кэширует при свежем хите; `brd_edit_find_total_clear` гасит только total (смена флагов, хит остаётся для restart); total валиден по версии документа. `brd_sesc_unescape_ui` — общая escape-конвенция `\n`/`\\`, CR отвергается. Новый тест `EditState.FindNextKeepsTotalPerDocumentVersion` + кейс декодера.

**Win.** `read_text_utf8` декодирует escape-конвенцию для обоих полей. `EditState.find_query_hash` (FNV-1a по санитизированному паттерну) чистит core-кэш при смене паттерна — закрыт латентный баг «старт/ранг от чужого хита» (win не звал `find_clear`); смена флагов сбрасывает только total, поэтому toggle с restart переоценивает тот же матч. F3/Enter идут `win_edit_find_next`, live — полный поиск; счётчик показывает «N of ?» до отложенного `win_edit_find_total` (200 мс; в headless считается сразу), мисс без wrap делает один полный проход, чтобы отличить «No matches» от «No more matches». `win_edit_match_rect` расширен на multi-row спан.

**Multi-line.** `win_edit_replace_matches` при LF в замене идёт через `brd_doc_replace_block` (run'ы, одна undo-запись); Replace All и Replace One поддерживают многострочную замену, многострочный шаблон по-прежнему только поиск — Replace/Replace All дают тост «Multi-line: search only» без правки документа. Тесты: рост строк, undo/redo, Replace One, отказ.

**Block-page.** `Alt+Shift+PgUp/PgDn` → `BRED4CMD_BLOCK_PAGE_UP/DOWN` → core `BRD_EDIT_MOVE_BLOCK_PAGE_*`; кламп по документу и сохранение X-клетки, строка в hotkey-матрице, monkey-наборах и `docs/keys.md`.

**Проверка.** `gate.bat release`: Debug 53/53 + perf 3/3, Release 53/53 + perf 3/3 (`/WX` чисто, только vendored C4028). `build.bat DebugAsan` + `test.bat full Asan` — 53/53 без отчётов. Счётчики: `test_edit_win32` 339 (+1 block-page), `test_find_win32` 45 (+5: query change, multi-line span/replace/reject), `test_edit_state` 165 (+1), `test_brd_sesc` +1.

**Числа (Release/win).** `Search.FindNextFast10MB` 26.5 мс, `FindPrevFast10MB` 25.3, `FindNextFastLog20MB` 35.0, sparse 57.1. Replace: `All1k` 2.3 мс, `All100k` 212 мс, `All455k` 1.01 с, `AllMultiline100k` 248 мс (M2 140 мс — железо медленнее, алгоритм тот же). Скан/count/collect в пределах прежних чисел.

**Дальше.** Живая GUI-приёмка (multi-line Find/Replace, счётчик `N of ?` → точный, Q1-тогл, block-page) — только с разрешения автора. Кандидаты после W9: причина файловой ошибки в тостах (S), IME-позиционирование (S, post-v1), подсветка всех совпадений (M), `brd_edit_block_insert` на win (post-v1). Handoff для mac/tty: `brd_sesc_unescape_ui` и контракт `find_next`/total — в `memo/facts-common.md`.
## 2026-11-27 — W10: причина файловой ошибки в тостах

**Общий слой.** Добавлен `BrdFileErrorKind` — `src/core/brd_file_error.h`, только enum (not found/path/access/cannot_create/in_use/disk_full/read_only/too_large/bad_name/name_too_long/read_failed/write_failed/device_not_ready/network/out_of_memory/exists/is_directory/other), без OS-типов и текстов. Win-маппер `win_file_error_kind(DWORD)`, теги и английские тексты — `win_file_io`; TTY/mac позже дадут `errno`/`NSError` мапперы в тот же enum. Решение уровня 1: общий классификатор, платформенные текст и показ.

**Win IO.** `win_file_write_atomic`, `win_file_write_bytes_direct`, `win_file_write_parts_direct` получили `DWORD *out_err`: на успехе 0, на отказе — финальная ошибка операции; `write_parts_handle` сохраняет первый код записи/flush. Atomic fallback: temp `ERROR_ACCESS_DENIED` → direct, ошибка direct возвращается, успешный direct оставляет 0. Read-пути уже отдавали `out_err`; короткий read даёт `ERROR_READ_FAULT`. Логи open/save/temp/replace/move/recovery/state теперь с кодом и тегом (`err 32/in_use`).

**Тосты.** `win_file_error_text` — фиксированная английская таблица без `FormatMessageW`, неизвестный код → `system error N`; `win_file_error_tag` — ASCII-тег для логов (NULL = other). `win_file_error_message` собирает `lead (reason): brief-path`: причина стоит до пути, путь сокращается `win_path_brief`, а не правым обрезом. `WIN_TOAST_TEXT_MAX` вынесен в `win_toast.h`. Load: `Cannot open file (...)`, decode — `Cannot decode file (unknown or unsupported encoding)`, line-index OOM — свой текст. Save: `Cannot save file (...)`, serialize OOM — `not enough memory`.

**Тесты.** `test_file_io_win32` 17 (+8): маппинг/тексты/теги, unknown `system error 12345`, сообщение с причиной до пути, длинный путь с сохранением листа, missing file → `ERROR_FILE_NOT_FOUND`, locked read/direct write → `ERROR_SHARING_VIOLATION`, read-only direct write → `ERROR_ACCESS_DENIED`, успех обнуляет `out_err`. `AtomicSaveFailureKeepsOriginal` проверяет код sharing violation.

**Проверка.** `test.bat fast` 52/52; `gate.bat release` — Debug 53/53 + perf 3/3, Release 53/53 + perf 3/3 (`/WX` чисто, только vendored C4028); `build.bat DebugAsan` + `test.bat full Asan` — 53/53 без отчётов. `core_pure` и `fs_policy` зелёные.

**Приёмка.** Визуально на `C:\Users\admin\AppData\Roaming\UnityHub\logs\cli-log.json` (файл держит UnityHub): ожидается `Cannot open file (the file is in use by another program): <path>` и `err 32/in_use` в логе. Это до отдельного среза share mode; после смягчения `FILE_SHARE_*` файл начнёт открываться, и sharing-ошибку можно будет воспроизвести только holder'ом с `share=0`.
## 2026-11-27 — Share mode чтения: живой файл открывается, Save падает

**Приёмка W10.** Автор визуально подтвердил на `cli-log.json`: тост показывает причину, всё корректно. Код ошибки — `32/in_use`.

**Share mode.** `win_file_read_bytes` переведён на `GENERIC_READ` + `FILE_SHARE_READ|WRITE|DELETE` — как preview, `win_state_file` и recovery. Файл, который UnityHub держит на запись, теперь открывается снимком. Запись не смягчалась: direct write остаётся `GENERIC_WRITE` + `FILE_SHARE_READ`, atomic save — temp+ReplaceFileW/MoveFileExW. Save на живой файл падает с причиной, оригинал не трогается, temp удаляется.

**Тесты.** `test_file_io_win32` 19 (+2): `ReadWriterHeldFileReturnsSnapshot` (writer с share `READ|WRITE`, чтение `payload` succeed), `AtomicSaveFailsWhileWriterHoldsSharedWrite` (тот же writer, save false, ошибка sharing/access, оригинал `old`, `*.tmp` нет). Reader с `share=0` по-прежнему не открывается — это не лечится share mode. Семантика чтения: размер-снимок; append не мешает; truncate во время чтения даёт short read → `ERROR_READ_FAULT`, частичный документ не открывается.

**Другие таргеты (без правок).** TTY: `open(O_RDONLY)` не имеет `FILE_SHARE_*`; POSIX-шаринг мандаторно не проверяется, файл, который пишут, открывается; read-loop принимает короткий снимок (`len = got`), `session_set_error` показывает `strerror(errno)+код`. mac GUI: `Data(contentsOf:)` — тоже POSIX open без share flags; при ошибке `NSError` теряется (`try?`/`catch { return nil }`), поэтому там остаётся общий alert; проброс `NSError` и общий `BrdFileErrorKind` — отдельный срез mac-линии. TTY/mac save (temp+rename) на POSIX может пройти, пока другой процесс держит старый inode — это другая семантика, не Windows-баг.

**Проверка.** `gate.bat release`: Debug 53/53 + perf 3/3, Release 53/53 + perf 3/3. `build.bat DebugAsan` + `test.bat full Asan`: 53/53 без отчётов. `core_pure`/`fs_policy` зелёные.

**Дальше.** Визуально: open `cli-log.json` должен пройти, правка+Save — упасть с `Cannot save file (the file is in use by another program): <path>`. Отдельные кандидаты: mac `NSError`→kind, TTY единый kind, Save As-подсказка при sharing violation.
## 2026-11-27 — Save прошёл на cli-log.json: разбор и handoff в mac

**Наблюдение.** Автор сообщил, что Save на `cli-log.json` прошёл, хотя ожидали sharing violation. Проба сразу после: файл существует, 504547 байт (было 503295), новый lastWrite 01:55, и все пробы share — включая `share=None` — OK, то есть **holder в этот момент не держал файл**. UnityHub открывает/закрывает cli-лог на операцию, поэтому между open и save он успел отпустить файл (или holder шарит delete). Гарантия «Save падает» остаётся верной только для writer'а без `FILE_SHARE_DELETE` — именно этот случай покрыт `AtomicSaveFailsWhileWriterHoldsSharedWrite`.

**Доки.** `plan_win_share_mode_2026-11-27.md` дополнен наблюдением; `facts-windows.md` — нюанс про Save. Код не менялся.

**Handoff.** Подготовлен `docs/notes/handoff_mac_file_errors_2026-11-27.md`: mac подключает `core/brd_file_error.h` в bridging, маппит `NSError`→kind (NSCocoaErrorDomain/NSPOSIXErrorDomain), `DocLoader.load`/`MacSession.save` перестают терять ошибку, `AppController` показывает причину по win-формулировкам; POSIX «file in use» не воспроизводится — mac share mode не трогает. TTY остаётся вне среза: `strerror+errno` уже даёт причину, переход на kind — опциональный мини-срез.
## 2026-11-30 — Поиск сценарного теста: на Windows не найден, handoff на mac

**Запрос.** Автор вспомнил «сценарный тест»: в отличие от monkey команды не случайны, а по сценарию — из файла первой ревизии получают несколько последующих ревизий, файлы для теста берутся из git-истории проекта; предположил, что тест мог остаться на mac-машине, и спросил, верно ли, что взято три файла.

**Поиск на Windows (main `f314119`, дерево чистое).** Ничего не найдено: mac-тесты и C-тесты используют синтетические фикстуры (`test_edit_matrix_win32.c` — сценарная клавиатурная матрица, но документы — литералы в коде); tools-генераторы (`gen_perf_assets.py`, `gen_acceptance_assets.py`) git не зовут; грепы scenario/replay/ревизи/git-show по `tests/`, `tools/`, `docs/`, `memo/` (с `archive/`) мимо; ветка одна, stash нет. Кандидаты «тройки» из памяти автора: три цепочки `test_monkey_mac` (base/BLOCK/split), три `sample_*` в корне `assets/` (perf/bench-синтетика), три win32 monkey-файла.

**Handoff.** Подготовлен `docs/notes/handoff_scenario_test_search_2026-11-30.md`: чек-лист проверки mac-копии (untracked, ветки/стэши, грепы, `~/.zcode`, другие клоны), вопрос автора о трёх файлах, план создания теста при отсутствии (генератор фикстур из git-истории → `tests/assets/scenario/` + manifest, сценарий из диффов соседних ревизий, драйверы core-C + mac-Swift через `debugKey`, оракулы «текст == ревизия N» и undo-to-rev1), карта покрытия команд (что сценарий закроет, что остаётся существующим тестам; справка по покрытию `testKeyRouting` — не покрыты F8, word-deletes, ⇧Tab, ⌘-стрелки, блок-клавиши, клип-клавиши). Код не менялся.
## 2026-11-30 — Replay-тест найден на origin, C4125 в данных починен, win-гейт закрыт

**Разрешение утреннего поиска.** Push хэндоффа отвергся — origin ушёл вперёд: mac-машина уже сделала сценарный replay-тест (`1fc64c2` план, `54e39b4` реализация, 28.11). Ребейз локального коммита на `origin/main`, hendoфф переписан под свершившийся факт. Ответы автору: файлов **четыре** (tty_session.c 5 шагов, win_file_io.c 6 CRLF, brd_search.c 5, ARCHITECTURE.md 6 кириллица — 22 шага), не три; словарь ops шире фактического корпуса (INSERT/CUT/SELECT_BLOCK/явные UNDO/REDO не задействованы).

**C4125 под /WX.** Debug-сборка MSVC падала на `tests/test_edit_replay_data.c`: трёхзначный октал (`\247`) буквально перед цифрой (`§3` → `\2473`) — C4125 «decimal digit terminates octal escape sequence», под `/W4 /WX` — ошибка; clang/gcc молчат, mac-гейт не ловил. Фикс — в генераторе (`c_string`): после октал-эскейпа литерал рвётся перед цифрой (соседние литералы конкатенируют значения, байты не меняются). Корпус перегенерирован.

**Воспроизведение корпуса.** Аргументы исходной генерации восстановлены подбором до байт-в-байт совпадения с закоммиченным файлом: `--revs 6`, анкоры `tty_session←629f5f7`, `win_file_io←c1a39eb`, brd_search и ARCHITECTURE от старейших коммитов; окна от tip не зависят, корпус стабилен. Команда записана в `facts-common.md`. Грабли сравнения: два самописных python-парсера «находили» потерю контента — оба артефактные (кавычки-разделители и экранированные кавычки); оракулом стал сам тест.

**Гейт.** `build.bat Debug` чисто, `test.bat fast` **53/53**, `test_edit_replay` 0.27 с (22 шага байт-точны с undo/redo-раундтрипами). Win-гейт из плана replay-теста (§1.6) закрыт. bred4.exe не запускался. Handoff — `docs/notes/handoff_scenario_test_search_2026-11-30.md` (mac: pull, пересборка, при наличии локальных правок replay-теста — доехать).
