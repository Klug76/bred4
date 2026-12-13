# План: P3-гигиена, пакет H4 — ошибка vs «молча ничего» (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (раздел P3, «Ошибка vs „молча ничего“»),
рабочие заметки аудита `%TEMP%\bred4_audit\notes.md` (A2-3, A3-5, E8-5, E9-10,
E16-5, E23-5), план этапа в шапке `plan_p3_h1_docs_dead_2026-12-13.md`, handoff
`handoff-2026-12-13-163043.md`. Независимый аудит плана —
`audit_plan_p3_h4_errors_2026-12-13.md` (approve-with-changes: soak нельзя
ужесточать целиком — есть легитимные отказы; `brd_alloc_fail_at` не достаёт до
search (plain malloc) — нужен core-шов; restart-инвариант max_cells; skip
checkpoint'а должен инвалидировать старый слот; в скоуп добавлены win-аналоги
E16-5 и collect-failure). Ритм: план → аудит → реализация.

## Принципы

- Отказ/неполнота видны вызывающему или пользователю: код возврата либо явное
  «неизвестно» («—») в UI. Молчаливое «всё хорошо» запрещено.
- Отказные ветки не меняют успешные пути; ресурсные предохранители (arena OOM)
  остаются защёлками, «непредставимое состояние» — нет.
- Тест обязан падать на старом коде; инъекция отказа — только существующим или
  новым явным швом, не «подкруткой» размера.

## H4A. `max_cells`: stale-high после сжатия строки за фронтиром

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/core/brd_doc.c:801-844` (`brd_doc_max_cells_scan_begin/step`), `BrdDoc` (`brd_doc.h:214`) | проход идёт по `max_scan_row`; сжатие строки-аргмакса **за фронтиром** зовёт `begin` из `cells_bump` (`:384-397`) / `brd_cells_publish` (`:580-594`), но `begin` при `max_scan_active` молча выходит — запрос теряется. В конце грязного прохода при `max_scan_max >= max_cells` публикуется устаревший высокий максимум и проход разоружается | завышенный `max_cells` живёт до следующего триггера; правка «вниз» молча не доезжает | `bool max_scan_restart` в `BrdDoc`; `begin` при активном проходе ставит флаг; общий `restart_pass(doc)`: `max_scan_row=0`, `max=0`, `arg=-1`, `max_scan_version=content_version`, `max_scan_restart=false`, `active` остаётся true, `done` остаётся false. `step` применяет `restart_pass` в начале (если флаг) и в конце, если версия грязная и `max_scan_max < max_cells` (вместо разоружения). Флаг гасится в `begin` при старте с нуля, при публикации/разоружении и в `brd_cells_recompute_max` |
| 2 | `tests/test_brd_doc.c` (рядом с `MaxCells*`, `:1510-1620`) | покрыты сжатие до прохода и рост во время прохода; сжатие **за фронтиром** — нет | без проверки баг неотличим: публикуется то же число, что уже стоит | кейс `MaxCellsShrinkBehindPassFrontierReachesExact`: doc `"abcdef"` + Enter + `"gh"` + Enter (max=6, row 0); `brd_cells_recompute_max`; `brd_doc_max_cells_scan_begin`; `step(1)`; `brd_doc_delete_fwd(doc, 0, 0, 6, ...)`; **bounded** цикл `for k<200 && active: step(100)`; `ASSERT_FALSE(active)`, `ASSERT_EQ(2u, max_cells)`, `ASSERT_EQ(1, max_cells_row)`. Старый код: 6/0 |
| 3 | `tests/test_brd_doc.c` | end-ветка restart'а не покрыта | без сброса `max_scan_version` грязный проход перезапускается вечно (livelock win/mac таймеров) | кейс `MaxCellsPassRestartTerminates`: doc 5 строк (`"abcdef"`, `"gh"`, `"ij"`, `"kl"`, `"mn"`); recompute; begin; `step(1)` (row 0 позади); удалить row 0 (begin→restart); `step(1)` (restart, row 0 пуст); `step(2)` (прошли row 1); дописать в row 1 до 8 клеток (рост не-аргмакса: `max_cells` растёт синхронно, `begin` не зовётся); bounded цикл до `!active`; `ASSERT_EQ(8u, max_cells)`, `ASSERT_EQ(1, max_cells_row)`, `ASSERT_FALSE(active)` |

## H4B. `ckpt_full`: непредставимое состояние не отключает checkpoint'ы навсегда

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 4 | `src/core/diag/brd_diag.c:24-66` (`ckpt_store`), `:105-153` (`intra_store`) | `len == 0` (JSON при глубине > 110 не влезает в 1024 Б: `brd_diag_json.c:945-957`, `JSON_CKPT_HDR=34`, `OPEN_MAX=110`; markup: `brd_diag_markup.c:579-610`) или `len > BRD_DIAG_CKPT_BLOB_MAX` → `ckpt_full = true` навсегда (до re-attach) | один глубокий участок отключает checkpoint'ы до конца прохода: последующие мелкие состояния не сохраняются, resume откатывается к блоку 0 — тихий perf-cliff | `ckpt_store`: на `!len`/oversize — `return` без защёлки **и инвалидировать слот** (`if (bi < ckpt_cap) ckpts[bi].valid = 0;`), иначе после правки восстановится старый blob от другого префикса. То же для `intra_store` (`intra[idx].valid = 0`). Инвалидация также на раннем `state_clean`-выходе. Защёлки — только OOM (`ckpt_ensure`/`intra_ensure`/arena) |
| 5 | `tests/test_brd_diag.c` | `ckpt_full`-путь не тестируется | нужен документ, где состояние на checkpoint'е непредставимо, а позже снова представимо, и старая валидная запись уже лежит | кейс `DiagFixture.json_deep_state_does_not_latch_checkpoints`: 200 строк, **пустые** строки-филлеры, строка 63 — 200 `'['`, строка 64 — `"1"`, строка 65 — 200 `']'` (строгий JSON: пустые строки = whitespace); `open_text_lang(..., BRD_DIAG_JSON, 0)`, `scan_all`; `ASSERT_FALSE(ckpt_full)`; `ASSERT_FALSE(ckpts[1].valid)` (row 64, состояние после row 63 — глубина 200); `ASSERT_TRUE(ckpts[2].valid)` (row 128, чистое состояние 34 Б). Старый код: `ckpt_full == true` |
| 6 | `tests/test_brd_diag.c` | инвалидация старого слота не проверяется | skip без инвалидации оставляет валидный blob от прошлого прохода | продолжение кейса #5: сначала просканировать документ без глубокой строки (ckpts[1].valid true), затем `brd_doc_insert_bytes(doc, 63, 0, 200 '[')` и `scan_all`; `ASSERT_FALSE(ckpts[1].valid)` (skip инвалидировал слот), `ASSERT_FALSE(ckpt_full)` |

## H4C. soak: отказ правки/сбора не считается успехом (без ложных падений)

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 7 | `tests/test_brd_soak.c` helpers (`:206-341`) | вставка/удаление/enter/automaton возвращают `ok ? doc_valid : true` — отказ правки проходит как успех; `soak_replace_all` (`:246-263`) возвращает `true` при отказе `brd_find_collect` | soak не ловит регрессии, где правка перестала применяться. Но blanket-ужесточение ломает легитимные отказы: undo без истории (`soak_undo_redo:218-223`, seed 1 начинает с op 6), outdent без ведущих пробелов (`brd_doc.c:2654-2658`), backspace в (0,0) (`brd_doc.c:1742-1743`) | `soak_insert/delete/enter/indent-с-prefix/replace_all`: `return ok && doc_valid(doc)`; `soak_replace_all`: `if (!brd_find_collect(...)) { free(matches); return false; }`. Легитимные no-op — явные пре-гейты: undo при `doc->hist.pos == 0` → true; outdent при отсутствии снимаемого префикса в диапазоне → true (или считать `total==0` no-op); backspace при row==0 && col==0 → true. Ветка `count > 10000` остаётся true (осознанный cap) |
| 8 | `tests/test_brd_soak.c:404-408`, `:157-167` (`soak_roundtrip`) | пул уничтожается без проверки живых блоков; `soak_roundtrip` тоже | утечка в правках/undo/roundtrip не видна | после `brd_doc_close`/`brd_file_close`: `flo_live_state`, `ASSERT_EQ(0u, live/bytes)`, затем `flo_pool_destroy`; то же в `soak_roundtrip` перед destroy |

## H4D. mac `FindController`: OOM сбора не выглядит как «No results»

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 9 | `src/platform/mac/edit/FindController.swift:61-65` (`status`), `:194-220` (`collect`), `:88-98` (`find`), `:155-160` (`replaceAll`) | `collect()` при `state.findCollect == nil` ставит `matches = []`, `total = 0`, `collectFresh = false`; `status` для `total == 0` отдаёт «No results»/«N of ?». `find()`: `findTotal ?? 0` → 0. `replaceAll`: отказ собственного `find_collect` возвращает 0 с `replaceFailure == .none`, UI (`AppController.swift:1300-1312`) ничего не показывает | OOM сбора молча показывается как «совпадений нет» / «Replace All сделал 0» | `private var collectFailed = false`: `true` при nil из `findCollect` и nil из `findTotal`, `false` при успешном/пустом сборе; `status` первым отдаёт `"\u{2014}"` при `collectFailed` (конвенция win). `replaceAll`: `guard ok` отдельно; при `!ok` — `replaceFailure = .editFailed`, `return -3` (обновить док-комментарий: -3 = сбой сбора), вызывающий уже трактует `< 0` через `reportReplaceFailure` |
| 10 | `tests/test_find_mac.swift` | OOM-путь не тестируется; `brd_alloc_fail_at` **не достаёт** до search: `brd_search.c` использует plain malloc/realloc (`:475,493,741-750,858`), seam в `brd_alloc.c` хукает только `brd_*` | нужен явный шов | core: `void brd_search_debug_fail_collect_once(void)` в `brd_search.c`, одноразовый флаг в начале `collect_impl` (общий для `brd_find_collect` и `brd_find_collect_capped`), объявление в `brd_search.h`. Шов обязан жить в search, а не в `brd_edit_find_collect`: win-путь `win_edit_find_collect` (`win_edit_edit.c:789`) зовёт `brd_find_collect` напрямую; проверено при реализации. Тест: успешный сбор «foo»; `brd_search_debug_fail_collect_once()`; `find.invalidate()`; `ASSERT(status == "\u{2014}")`; `find.invalidate()`; снова числовой статус. Плюс `replaceAll` с тем же швом → `-3`/`.editFailed` |

**Mac-оговорка:** #9/#10 — Swift; на Windows не компилируются и не гоняются.
Windows-гейт их не проверяет; закрытие H4 требует прогона `test_find_mac`
(+ mac-гейт) на mac-машине после pull. План фиксирует это явно.

## H4E. win32: те же «молчаливые» пути (E16-5 и collect-failure)

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 11 | `src/platform/win32/win_find.c:524-532` (`do_search`) | пустой паттерн по IDOK/F3 → «No results»; live-путь и `counter_from_pane` (`:227-236`) для пустого/неудачного запроса показывают «—» | E16-5: пустой ввод выглядит как «совпадений нет» | пустой паттерн → `set_counter_text(L"\u2014")` без тоста |
| 12 | `src/platform/win32/win_find.c:618-628` (`count_now`) | `!win_edit_find_collect(...) || count == 0` вместе → «No results» + тост | отказ сбора неотличим от нуля совпадений | разделить: `if (!ok) { free; set_counter_text(L"\u2014"); return; }`; `count == 0` — прежние «No results» + тост |
| 13 | `tests/test_find_win32.c` | оба пути не покрыты | шов #10 доступен и win-тесту (core-библиотека) | кейсы: (а) пустой find-текст + `win_find_debug_exec(WIN_FIND_CMD_NEXT)` → counter «—»; (б) текст `"alpha"`, `brd_search_debug_fail_collect_once()`, `win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL)` (collect идёт в `do_replace_all`) → counter «—», документ не изменён; затем тот же exec без шва → нормальная замена |

`FindController.replaceAll` (Swift) входит в #9. Фраза аудита «max_cells/disabled-
меню» отдельного raw-пункта не имеет — в H4 не входит.

## Тесты и гейты

- Windows: `build.bat Debug`, `test.bat fast` (#2/#3 — `test_brd_doc`, #5/#6 —
  `test_brd_diag`, #11–#13 — `test_find_win32`), `gate.bat` (74/74 + skip-check +
  perf 4/4).
- `test_brd_soak` — метка `slow;core` (`CMakeLists.txt:971-976`): гонять
  `test.bat slow` (или бинарник напрямую), не `fast`.
- mac: `test_find_mac` + обычный гейт — на mac-машине после pull; до этого H4
  не закрыт (явная строка в memo/handoff).
- Asan/Release не нужны; Release — по указанию автора.

## Риски

- #1/#3: restart сбрасывает и версию — иначе грязный проход перезапускается
  вечно (livelock таймеров). Все циклы в тестах bounded; публикация «вверх»
  по-прежнему синхронна, занижение в грязном проходе не публикуется.
- #4/#6: инвалидация слота обязательна и для `state_clean`-выхода: blob'ы не
  версионируются, старый валидный слот от другого префикса иначе
  восстановится. OOM-защёлки не трогаются.
- #7: ужесточение только для путей, где `false` — настоящий отказ; легитимные
  no-op получают пре-гейты (undo без истории, outdent без префикса,
  backspace в начале документа). Существующий корпус (seed 1) обязан пройти.
- #9–#10: mac-код не компилируется на Windows — обязательный mac-прогон;
  core-шов `brd_search_debug_fail_collect_once` process-global одноразовый,
  тест его снимает успешным вызовом.
- #11–#12: «—» — уже принятая конвенция win-виджета для «неизвестно»; тост
  «No matches found.» остаётся только для честного нуля.
