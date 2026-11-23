# Аудит docs/notes/plan_t5_2_win32_w6_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_edit.c`, `win_edit_view.c`, `win_find.c`,
`win_edit.h`, core `brd_edit_state.c`, `brd_search.c`,
`tests/test_edit_state.c`, `tests/test_edit_win32.c`,
`tests/test_find_win32.c`. Код не менялся.

**Вердикт.** W6 исполним одним коммитом: core-движок поиска полный и
покрыт тестами, win дублирует его `find_run`-ом и win-математикой
reveal. Пробелы: нет публичного сброса кэша попадания (нужен для ветки
replace-ошибки без правки), `log_find` придётся перевести на
`BrdEditFind`+`brd_edit_find_hit`, после удаления `find_run`
`ensure_match_visible`/`match_visible_cells` становятся мёртвыми, а
`match_cells` должен остаться ради `win_edit_match_rect`. Всё внесено в
план до реализации.

## Подтверждённые факты

1. **Core-движок полный.** `brd_edit_find` (`c:5638`), `_live`
   (`c:5668`), `_state` (`c:5695`), `_hit` (`c:5706`),
   `brd_edit_select_match` (`c:5575`), `brd_edit_reveal_match`
   (`c:5515`), `es_find_run` (`c:5606`) — построчный порт win
   `find_run`: wrap-retry от `backward ? line_count : 0`, те же поля
   кэша (`find_hit*`, `find_total/rank`), `restart`/start-point правила
   совпадают (`c:5650-5663` ≡ `edit.c:633-647`).
2. **`BrdEditFind` ≡ `BrdFindOutcome`.** Оба `{found, total, rank}`
   (`brd_edit_state.h:456`, `win_edit.h:408`) — маппинг 1:1.
3. **Статистика неудачи.** `brd_find_search` (`brd_search.c:362-397`)
   на неудаче отдаёт `total=ctx.index`, `rank=0`; core `es_find_run`
   кладёт их в `out` до `return false` — лог сохранит прежние числа
   (`edit.c:576-582`).
4. **Reveal — дубль.** `ensure_match_visible` (`view.c:391-455`) и
   `brd_edit_reveal_match` (`core:5515`) совпадают: те же
   `cells-2`/`peek`, wrap-переход `vS/vE`, горизонтальный follow-up;
   win-константы `MATCH_PEEK_CELLS=8` = `ES_MATCH_PEEK_CELLS`.
5. **`match_cells` нужен `win_edit_match_rect`.** Окклюзия виджета
   зовёт `win_edit_match_rect` (`win_find.c:707/792`), тот —
   `match_cells` (`view.c:461`); `caret_at_end` там не используется
   (`(void)caret_at_end`, `:462`).
6. **`find_hit_valid` пишет только платформа.** В core — `true` в
   `es_find_run` и очистка в `swap_doc` (`c:6110`); `replace_one`
   (`edit.c:835/853`) и `replace_all` (`:917`) сбрасывают флаг напрямую.
7. **Версия документа.** Любая правка идёт через
   `brd_doc_touch_content*` (`brd_doc.c:779/794`) → `content_version++`;
   `FindStateSurvivesToolbarButNotEdits` уже фиксирует staleness по
   версии. Значит, сброс флага после успешной замены избыточен.
8. **Оракул паритета.** Pane: `FindNextPrevCounterAndWrap` (`:7182`),
   `FindCaseAndWholeWord` (`:7241`), `FindStateSurvivesToolbarButNotEdits`
   (`:7270`), `ReplaceOneUndoAndAdvance` (`:7290`),
   `ReplaceAllSeriesAndSiblingSync` (`:7316`), `FindInWrapMode`
   (`:7344`), `FindReveals*` (`:7368-7482`), `FindDoesNotBlinkUnfocusedPane`
   (`:7547`), `ReplaceOneKeepsWrapBreaksExact` (`:4872`). Виджет:
   `test_find_win32` (26 кейсов: prefill, live/anchor, counter/loop,
   options, replace, occlusion, restart).
9. **`restart` не покрыт pane-тестом.** Все вызовы `win_edit_find` в
   `test_edit_win32` идут с `restart=false`; путь `restart=true`
   используется только из `replace_one` (fresh). Отдельный кейс нужен.
10. **Сигнатуры `win_edit.h` не меняются** — виджет и тесты не трогаются.

## Находки

### P1 (внесено в план)

1. **Нет публичного сброса кэша.** Ветка `replace_one`, где delete не
   удался (правки не было, версия та же), обязана забыть hit; прямой
   `st->core.find_hit_valid = false` — второй источник истины. Добавить
   `brd_edit_find_clear` (+ ожидание в core-тесте).
2. **`log_find` после перехода.** Хит берётся только при found через
   `brd_edit_find_hit` (core оставляет прежний кэш на неудаче),
   total/rank — из `BrdEditFind`. Иначе лог соврёт о hit.
3. **`find_pattern` остаётся платформенным.** `brd_edit_find` ждёт
   санитизированные внутренние байты (комментарий в `h:469`); пустой
   паттерн → `false` без лога, как сейчас.
4. **vp/now.** `brd_edit_find`/`_live` требуют `BrdEditViewport`
   (reveal-vp, floor+1 — `win_edit_viewport`) и `now_us`
   (`win_edit_now_us`); без них reveal/finish посчитаются неверно.
5. **`ensure_match_visible` становится мёртвым** после удаления
   `find_run`; его win-математика (`match_visible_cells`,
   `MATCH_PEEK_CELLS`) уходит, `match_cells` остаётся для
   `win_edit_match_rect` и теряет неиспользуемый `out_caret_at_end`.
6. **`replace_one` успех.** Кэш stale через `content_version`; снятие
   `find_hit_valid=false` не меняет поведение advance-поиска (fresh=false
   в обоих случаях, старт — каретка после `after_edit`). В ветке ошибки
   без правки — `brd_edit_find_clear` (P1.1). `replace_all` — то же,
   версия меняется в `brd_doc_replace_matches`.

### P2 (учтено)

7. **`banchor_cell` под wrap.** Core считает wrap-aware
   (`edit_cell_of_col`), win — `brd_grid_cell_of_col`; расхождение
   только в кэше banchor, BLOCK-команды его перезаписывают. Принято.
8. **Порядок finish/reveal** — core `select_match`: finish, затем
   reveal; win: `finish_caret`, затем `ensure_match_visible`. Паритет,
   тесты `FindReveals*` это держат.
9. **Лог** — формат и поля прежние; источник hit/total/rank меняется.
10. **Виджет** (`show`/counter/occlusion/prefill) — не трогается;
    `win_edit_find_count`/`win_edit_find_prefill`/`win_edit_match_rect`
    остаются платформенными.
11. **`win_edit_find_state`** без doc: core `find_fresh` вернёт false и
    нули; guard `st` остаётся.
12. **Замена остаётся платформенной** (`sel_snap_of`, doc-group,
    `range_ei*`, `notify_doc_changed`, `after_edit`, wrap-note) —
    мастер-план; W6 трогает только источник hit/свежести.

### P3 (учтено)

13. **Счётчики.** `test_edit_win32` 335 → 336 (`FindRestartReevaluatesSameMatch`);
    core-тест дополняется, `test_edit_state` остаётся 159.
14. **grep-гейт.** В `src/platform/win32` не должно остаться
    `find_run`, `ensure_match_visible`, `match_visible_cells`,
    `MATCH_PEEK_CELLS`, `find_hit_valid`; `win_edit_match_rect`/
    `match_cells`/prefill/count — на месте.
15. **`win_edit_edit.c`** сокращается на ~60 строк (`find_run`),
    `win_edit_view.c` — на ~65 (`match_visible_cells`+`ensure_match_visible`).
16. **Perf.** Find не входит в `Edit.Mega*`, но прогон strict обязателен
    (общий гейт среза).
17. **ARCHITECTURE.** Фраза о владении: поиск/применение/reveal — core,
    платформа — санитизация паттерна, лог, виджет, prefill, replace.
