# Аудит плана P3-H2: утечки и жизненный цикл (2026-12-13)

**Вход:** `docs/notes/plan_p3_h2_lifecycle_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом; каждая строка плана
сверена с деревом, история меню — `git log/show`, семантика `utest.h` и
ctest-фильтров разобрана по коду. Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — направление и большинство ссылок верны,
но два пункта в исходном виде нереализуемы (тест не компилируется; перенос
destroy не достигает заявленной цели на единственном пути с пользовательским
вводом), ещё три содержат фактические/design-ошибки.

## Blocker

1. **#2/#3: `FC_WORD` из теста не называется.** Enum контролов приватен
   (`win_find.c:78-93`), `win_find.h` отдаёт только `WIN_FIND_CMD_*`/
   `WIN_FIND_BTN_*`; `test_find_win32.c` не соберётся. **Правка:** либо no-arg
   шов `win_find_debug_fail_init_once(void)` (отказ следующего `make_control`),
   либо публичный enum `WIN_FIND_CTL_*` в секции швов. Принят no-arg вариант.

2. **#7: посылка о порядке неверна для обычного закрытия.** Нормальное
   закрытие идёт через `WM_CLOSE` → `DestroyWindow(wnd)` (`win_main.c:1325`);
   find-popup — owned-окно `g_main` и умирает там; `WM_DESTROY` обнуляет
   `g_main` (`:1517`) до выхода из цикла. Предложенный вызов в начале
   `app_shutdown` (`:1601`) на нормальном пути всё равно идёт после смерти
   popup'а и помогает только ранним выходам, где popup и так забирает
   `DestroyWindow(g_main)`, а реально живёт лишь HFONT. Главный
   пользовательский баг не закрывается: при открытом live-виджете
   `win_find_destroy` на `:1928` читает мёртвый `F.combo_find`, и последний
   набранный запрос теряется из истории. **Правка:** `win_find_destroy()` в
   `WM_CLOSE` перед `DestroyWindow(wnd)`, сохранить вызов в начале
   `app_shutdown` для ранних выходов, `:1928` убрать. Опционально — сброс
   handle'ов в `WM_NCDESTROY` `find_proc` (в план не внесён: все пути теперь
   убивают виджет раньше owner'а).

## Major

3. **#6: прецедент про `RPC_E_CHANGED_MODE` ложен.** `win_print_gdi_window.c:947-953`
   (`PrintDlgExW`) и `win_print.cpp:1900-1905` (`RoInitialize`) считают его
   жёстким отказом именно из-за STA; толерантны только `ensure_wic`
   (`win_d2d_wrap.cpp:1624-1627`) и direct-print (`win_print.cpp:2192-2198`).
   `IFileDialog` — STA, как `PrintDlgExW`, так что «считать успехом» — осознанное
   расхождение, а кэшировать его как успех неверно: `ensure_ole` не владеет
   init-ref, владелец может позже вызвать `CoUninitialize`. **Правка:** кэшировать
   только `S_OK`/`S_FALSE`; на `RPC_E_CHANGED_MODE` возвращать `false` **без
   защёлкивания** и повторять на следующем вызове — залипание чинится без
   изменения исхода. Формулировку «as now» убрать: сейчас `CoCreateInstance`
   при отказе `ensure_ole` не достигается.

4. **#9: место restore в teardown не задано и легко ошибиться.**
   `UTEST_F_TEARDOWN(LexFixture)` (`test_brd_lex.c:31-42`) содержит
   `ASSERT_EQ` о live-блоках (`:38-39`); при утечке (вероятный сценарий отказа)
   assert вернётся раньше, чем выполнятся restore-вызовы. **Правка:** сброс
   тогглов — в самое начало teardown, до первого assert, под
   `#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0`.

5. **#11: фикстура запоминает уровень до инициализации лога.** В
   `test_render_win32.c` `main` не зовёт `win_log_init`; это делает
   `ensure_renderer` (`:71`). Под `--filter=render.sample_minified*` первый
   выбранный кейс — `sample_minified_h_scroll_frames`: setup запомнит
   `WIN_LOG_OFF` (`win_log.c:16`), тело инициализирует лог (Debug → DEBUG) и
   ставит свой уровень, teardown вернёт OFF — следующие perf-кейсы пойдут с OFF
   вместо сегодняшнего утёкшего DEBUG, изменив проверки и тайминги. **Правка:**
   `win_log_init()` в `main` до `utest_main` (как в `test_find_win32.c:1383`).

6. **#11: список кейсов атрибутирован неверно.** `:1544` — второй
   `win_log_set_level(WIN_LOG_TRACE)` внутри `lang_jp_line_click_mapping`
   (начат 1504); `h_scroll_cjk_click_mapping` (1570) уровень не трогает.
   Вызовов 9, различных кейсов 8. **Правка:** 8 кейсов; `h_scroll...` фикстура
   не нужна.

7. **#8: предложенный helper не может восстановить нужное.** В
   `static void relative_spellings_case(int *utest_result)` нет доступа к
   сохранённым `cwd`/`XDG_CONFIG_HOME`, а assert до `chdir` пропустит restore.
   **Правка:** capture `cwd`/`have_cwd` и старого env — в внешнем `UTEST` до
   первого assert, helper получает только `utest_result`, restore env/cwd —
   безусловно после вызова, `rc` проверяется после restore. Отметить, что
   `tty_app_close` при assert в теле по-прежнему пропускается (класс H8).

8. **Полнота H2.** Кластер аудита «Ресурсы/жизненный цикл» включает
   `brd_alloc_fail_at` sticky (`brd_alloc.c:35-39`, `test_brd_doc.c:3561-3563`),
   а также `brd_wrap_debug_fail_edit` (`brd_wrap.c:880-881`,
   `test_brd_wrap.c:820`), blob provider (`test_brd_lex_a_tables.c:489-519`),
   `brd_deriv_debug_set_watermark` (`test_brd_doc_stress.c:347/375`),
   `brd_render_set_backend` (`test_render_win32.c:3596/3607/3626`) — план их не
   покрывал и не откладывал. **Правка:** покрыть дешёвые фикстурами/helper'ом
   или явно перечислить как H8-отложенные. Принят второй вариант: H2 остаётся
   в границах, названных планом этапа; список — раздел H2F.

## Minor

9. **#5: голый `else` ловит и `edit == NULL`** — задублирует уже
   залогированный `"menu: edit popup failed"` (`win_main_menu.c:118-120`)
   ложным `"menu: edit append failed"`. **Правка:** лог только во внутреннем
   `else` при непустом `edit`.

10. **#7: таблица противоречит сама себе.** «popup и HFONT остаются процессу»
    против «popup — owned-окно»: на ранних выходах остаётся только HFONT;
    потеря `F.typed`/истории там невозможна (`prefs_loaded`/`typed` — false).
    `remember_find` (`win_find.c:346-350`) читает только combo, панели не
    трогает. **Правка:** исправить обоснование; реальная польза — кейс
    `WM_CLOSE` из находки 2 плюс освобождение HFONT до смерти `g_main`.

11. **#3: тест слабоват.** `win_find_debug_widget_alive()` по одному `F.self`
    пропустит «починку» обнулением handle'а без `DestroyWindow`. **Правка:**
    искать любое живое окно класса (`FindWindowExW`/`FindWindowW`), плюс
    `ASSERT_TRUE(win_find_debug_popup_noactivate())` после успешного retry —
    доказательство, что `widget_abandon` сохранил `headless`.

12. **#2: гигиена заказа.** Одноразовый заказ остаётся взведённым, если init
    вышел до целевого контрола (отказ класса/`F.self` или ранний `inited`).
    **Правка:** снимать `pending` на входе init, потреблять на создании
    контролов, гасить на любом выходе. Потоки/reentrancy не проблема:
    `make_control` зовётся только из `win_find_init`, тесты однопоточные.

13. **#1: формулировка.** «в тестах — destroy→init» — не экземпляр утечки:
    destroy освобождает handle'ы; утечке нужен «init отказал → init повторили».
    **Правка:** только обоснование, код верен.

14. **#6: баланс COM.** `ensure_ole` никогда не зовёт `CoUninitialize`: каждый
    успешный init оставляет ref на процесс. План это не ухудшает и не чинит —
    отметить, если пункт трогается.

## Без находок

- `win_find.c`: `F` 97-130, init 1193-1308, проверка контролов 1285-1289,
  destroy 1310-1319, гейт `prefs_save` 432-434 — точны. Tooltip создаётся с
  owner `F.self`; `DestroyWindow(F.self)` уносит tooltip и детей; единственный
  `return false` после создания `F.self` — проверка контролов; отказы
  font/tooltip не фатальны. Сохранять только `F.headless` верно:
  `F.parent`/`F.dpi` задаёт init, `g_avoid_occlusion` — отдельная статика.
- Новый тест различает именно сломанный код; фикстурный teardown уберёт
  частичный виджет при обрыве теста (таймеры гейтятся, `prefs_loaded`/`typed`
  false).
- #4: E13-1 полностью закрыт `2ab7e79f`; каждый `CreatePopupMenu` проверен,
  `menu_add_popup` уничтожает неприсоединённое, отказ `SetMenu` уничтожает бар
  и обнуляет глобалы; единственная молчаливая ветка меню — Edit append.
- Ссылки `app_shutdown`/ранних выходов/CLI/:1928 точны; `win_find_destroy`
  безопасен и идемпотентен на нулевом/частичном `F`.
- `utest.h`: teardown выполняется после тела и при возврате по `ASSERT`;
  провал setup пропускает teardown; helper с `int *utest_result` валиден;
  `UTEST_F(render, NAME)` регистрирует то же полное имя `render.NAME`, поэтому
  `--filter=render.sample_minified*`/`render.big_file*` продолжат работать.
- Гейтинг лога в render реален (`win_d2d_wrap.cpp:568` и уровни в
  `win_edit_renderer_d2d.c`); env-переменные render-тестов только читаются.
- Тестовые таргеты получают `FLO_DEBUG_MODE=2` безусловно (`CMakeLists.txt:344,845`),
  seam'ы компилируются и в Release; `win_dlg_system.cpp` — только app-таргет
  (`:794`); герметичность (скрытые окна, без `Sleep`/фокуса/клипа) не страдает.

## Внесено в план

Блокеры 1–2 и major 3–8, minor 9–14 внесены в
`plan_p3_h2_lifecycle_2026-12-13.md` (пункты #1–#11, разделы H2A–H2F, тесты,
риски). План после правок реализуем как есть.
