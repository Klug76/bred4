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
