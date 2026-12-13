# План: P3-гигиена, пакет H2 — утечки и жизненный цикл (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (раздел P3), рабочие заметки аудита
`%TEMP%\bred4_audit\notes.md` (E13-1/E13-2, E16-4, E6-11, E15-7, E18-5),
план этапа в шапке `plan_p3_h1_docs_dead_2026-12-13.md`, handoff
`handoff-2026-12-13-163043.md`. Независимый аудит плана —
`audit_plan_p3_h2_lifecycle_2026-12-13.md` (approve-with-changes; правки
внесены: no-arg шов вместо `FC_*`, `WM_CLOSE` вместо только
`app_shutdown`, `RPC_E_CHANGED_MODE` не кэшируется, порядок restore в
фикстурах, `win_log_init` в `main`, 8 кейсов render, chdir-контекст).
Ритм: план → независимый аудит плана → реализация пакета; поведение вне
отказов/ошибок не меняется.

## Принципы

- Чинится только **жизненный цикл**: частично созданные ресурсы освобождаются
  на месте отказа; выход из приложения идёт одним путём; глобальное состояние
  тестов восстанавливается независимо от того, прошли ли assert'ы.
- Пользовательское поведение при успешных путях не меняется. Отказные пути
  могут изменить только диагностику (появление строки лога), но не исход.
- В тестах restore ставится **до** assert'ов teardown'а: провалившийся assert
  не должен отменять восстановление.
- Доказательство — код + тест, где есть шов. Для путей без тестового шва
  (`ensure_ole`, `wWinMain`) доказательство — разбор кода; это фиксируется
  явно, а не выдаётся за покрытие.

## H2A. `win_find_init`: частичный отказ

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/platform/win32/win_find.c:1193-1308` | после `memset(&F,0,...)` создаются popup (`F.self`), шрифт, tooltip и 14 контролов; при отказе любого контрола (`:1285-1289`) функция возвращает `false` | `F.self` (с owned tooltip и дочерними контролами) и `F.font` остаются живыми при `F.inited == false`. Утечка материализуется на сценарии «init отказал → init повторили»: повторный вход начинает с `memset` и теряет handle'ы; `win_find_destroy` снимет только последнее состояние. `destroy→init` (как в тестах) утечкой не является — destroy освобождает | добавить `static void widget_abandon(void)`: отменить таймеры, `DestroyWindow(F.self)` (уносит tooltip и контролы), `DeleteObject(F.font)`, `memset(&F,0,...)`, сохранив `F.headless`; вызывать на отказе контролов (единственная точка после создания `F.self`) и вернуть `false`. `F.parent`/`F.dpi` повторно задаёт init, `g_avoid_occlusion` — отдельная статика |
| 2 | `src/platform/win32/win_find.h:73-135` (секция test seams) | нет способа вызвать отказ | без инъекции отказной путь не проверить; enum `FC_*` (`win_find.c:78-93`) приватен и из теста не называем | два шва: `void win_find_debug_fail_init_once(void)` — отказ следующего `make_control` (идёт `FC_EXPAND`), и `bool win_find_debug_widget_alive(void)` — поиск любого живого окна класса `FIND_WND_CLASS` (`FindWindowW`), а не только `F.self`: иначе «починили» обнулением handle'а без `DestroyWindow` пройдёт тест. Гигиена заказа: на входе init `pending` снимается в локальный `fail_once`, перед созданием контролов он превращается в `g_init_failing`, который гасится на первом `make_control` и на любом выходе init; заказ не переезжает в следующий вызов |
| 3 | `tests/test_find_win32.c` | покрыт только успешный init/destroy и рестарт | утечка на retry не наблюдаема | новый кейс `FindFixture.PartialInitFailureIsCleanedUp`: `win_find_destroy()`, `win_find_set_headless(true)`, `win_find_debug_fail_init_once()`, `ASSERT_FALSE(win_find_init(...))`, `ASSERT_FALSE(win_find_debug_widget_alive())`; затем init без заказа — `ASSERT_TRUE`, `ASSERT_TRUE(win_find_debug_widget_alive())` и `ASSERT_TRUE(win_find_debug_popup_noactivate())` (доказывает, что `widget_abandon` сохранил `headless`); фикстурный teardown закрывает виджет |

Не входит: `win_find_init` не логирует, какой именно контрол не создался —
полезно, но к lifecycle не относится; не трогаем.

## H2B. `build_menus`: отказы popup'ов и `SetMenu`

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 4 | `src/platform/win32/win_main_menu.c:230-425` | каждый `CreatePopupMenu` проверяется; `menu_add_popup` уничтожает неприсоединённое подменю; при отказе `SetMenu` бар уничтожается и глобальные указатели обнуляются (`:400-406`) | **пункт E13-1 уже закрыт** коммитом `2ab7e79f` (2026-12-12, последнее изменение файла): NULL-handle'ов в `AppendMenuW` нет, утечки бара нет | правок не требуется; фиксируется как проверенное |
| 5 | `src/platform/win32/win_main_menu.c:313-316` | `HMENU edit = build_edit_popup(); if (edit && menu_add_popup(...)) g_edit_menu = edit;` | при отказе `menu_add_popup` подменю уничтожается молча — единственный отказ меню без строки лога (остальные ветки логируют) | `if (edit) { if (menu_add_popup(...)) ... else win_log(WIN_LOG_ERROR, "menu: edit append failed"); }` — не логировать «append failed», когда `edit == NULL`: этот отказ уже залогирован в `build_edit_popup` (`:118-120`) |

## H2C. `ensure_ole`: залипание отказа

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 6 | `src/platform/win32/win_dlg_system.cpp:50-66` | `static bool tried` ставится при первом вызове, `static HRESULT hr` кэширует любой результат | любой `FAILED(hr)` кэшируется навсегда: разовый сбой (`E_OUTOFMEMORY` и т.п.) или `RPC_E_CHANGED_MODE` отключают системные диалоги до конца процесса. `IFileDialog` — STA-компонент, как `PrintDlgExW` (`win_print_gdi_window.c:947-953`) и WinRT-печать (`win_print.cpp:1900-1905`), которые `RPC_E_CHANGED_MODE` считают отказом; толерантность `ensure_wic` (`win_d2d_wrap.cpp:1623-1628`) — WIC-специфична и прецедентом для диалогов не является | кэшировать только успех (`SUCCEEDED`, включая `S_FALSE`); при любом отказе, включая `RPC_E_CHANGED_MODE`, вернуть `false` **без защёлкивания** и повторить попытку на следующем вызове; лог — один раз (static `logged`). Баланс `CoUninitialize` не меняется: `ensure_ole` и сейчас не освобождает init-ref (существующая особенность, не в scope) |

Теста нет: `win_dlg_system.cpp` входит только в app-таргет (`CMakeLists.txt:794`),
не в тестовые. Проверка — разбор кода + Debug-гейт; живая приёмка системных
диалогов — за автором (нужен рабочий стол).

## H2D. `win_find_destroy` на путях закрытия

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 7 | `src/platform/win32/win_main.c:1325` (`WM_CLOSE`), `:1802-1806`, `:1820-1823`, `:1928` | `win_find_destroy()` вызывается только после цикла сообщений (`:1928`); `WM_CLOSE` делает `DestroyWindow(wnd)` (`:1325`), `WM_DESTROY` обнуляет `g_main` (`:1517`); ранние выходы зовут `app_shutdown()` напрямую | **пользовательский баг:** при обычном закрытии popup — owned-окно `g_main` и умирает в `DestroyWindow(wnd)`; `win_find_destroy` на `:1928` затем читает уже мёртвый `F.combo_find` в `remember_find` (`win_find.c:346-350`) — набранный в live-режиме запрос теряется из истории. На ранних выходах popup уносит `DestroyWindow(g_main)` внутри `app_shutdown`; реально остаётся только HFONT (и `prefs_loaded`/`typed` там false, потери истории нет). Handle-переиспользование: `DestroyWindow` по протухшему `F.self` после смерти owner'а — потенциально чужое окно | `win_find_destroy()` в `WM_CLOSE` непосредственно перед `DestroyWindow(wnd)` (после успешного `prompt_save_changes`), плюс в начале `app_shutdown()` до `DestroyWindow(g_main)` для ранних выходов; вызов `:1928` убрать. Повторный вызов безопасен: после первого `F` обнулён, `prefs_save` гейтится `F.prefs_loaded`. CLI-пути (`:1670`,`:1675`) зовут `app_shutdown` до init — no-op. Штатная последовательность становится «виджет умирает раньше owner'а» на всех путях; отдельный `WM_NCDESTROY`-сброс handle'ов в `find_proc` не нужен |

Теста нет: `win_main.c` не входит в тестовые таргеты. Проверка — разбор кода,
`gate.bat` (в т.ч. `test_find_win32`, где `win_find_destroy` уже вызывается).

## H2E. Восстановление глобального состояния в тестах

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 8 | `tests/test_tty_app.c:4709-4744` (`TtyApp.RelativeSpellingsShareOneMruEntry`) | `chdir(td.dir)` и `XDG_CONFIG_HOME` восстанавливаются в конце тела, после assert'ов | при любом провалившемся `ASSERT` (включая `ASSERT_EQ(0, chdir(...))`) процесс остаётся в temp-каталоге и с чужим `XDG_CONFIG_HOME` — последующие тесты того же бинаря идут по неверным путям | capture `cwd`/`have_cwd` и старый `XDG_CONFIG_HOME` **до первого assert**; тело вынести в `static void relative_spellings_case(int *utest_result)`; после вызова безусловно восстановить env и `chdir`, затем `ASSERT_EQ(0, rc)` для chdir. `tty_app_close` при assert внутри тела по-прежнему пропускается — утечка фикстуры, класс H8 |
| 9 | `tests/test_brd_lex.c:31-42` (teardown `LexFixture`) | debug-тогглы `rev`/`ws_run` возвращаются в дефолт только в конце тел (`:1961-1982`, `:2008-2013`) | assert-выход оставляет тоггл выключенным на весь остаток бинаря и меняет результаты последующих тестов (тогглы глобальные, `brd_lex_vm.c:33-50`) | в начале `UTEST_F_TEARDOWN(LexFixture)` **до** `ASSERT_EQ` о live-блоках — `brd_lex_vm_debug_set_rev(true); brd_lex_vm_debug_set_ws_run(true);` под `#if defined(FLO_DEBUG_MODE) && FLO_DEBUG_MODE > 0` (дефолт — «включено»; сброс счётчиков ок) |
| 10 | `tests/test_brd_lex_a.c:1199-1263` (`lex_a_flat.md_fence_family_preserves_spans`) | то же для `fence`: `set_fence(false)` в середине, `set_fence(true)` в конце | assert-выход оставляет fence-путь выключенным; фикстуры в файле нет | вынести тело в `static void md_fence_family_case(int *utest_result)`, в `UTEST` вызвать и затем безусловно `brd_lex_vm_debug_set_fence(true)` |
| 11 | `tests/test_render_win32.c` — **8 кейсов, 9 вызовов**: `:423` `foo_asset_clusters`, `:560` `combining_not_widened`, `:590` `foo3_asset_rows`, `:652` `eol_marker_follows_content`, `:1426` `png_dump_when_requested`, `:1507`+`:1544` `lang_jp_line_click_mapping` (дважды), `:1701` `sample_minified_h_scroll_frames`, `:3342` `sample_minified_wrap_frames` (`h_scroll_cjk_click_mapping`, 1570, уровень не трогает) | `win_log_set_level(...)` меняется и не восстанавливается | уровень лога — не только вывод: часть диагностики рендера гейтится `WIN_LOG_DEBUG` (`win_d2d_wrap.cpp:568`, advance-sum; `win_edit_renderer_d2d.c`), утёкший `WIN_LOG_OFF`/`TRACE` меняет поведение следующих тестов | `main` теста не зовёт `win_log_init` (в отличие от `tests/test_find_win32.c:1383`), поэтому до первого `ensure_renderer` уровень — `WIN_LOG_OFF` (`win_log.c:16`), а `ensure_renderer` инициализирует лог сам (`test_render_win32.c:71`). Добавить `win_log_init()` в `main` **до** `utest_main`; затем фикстура `struct render { WinLogLevel level; }` с setup «запомнить `win_log_get_level()`» и teardown «восстановить»; перевести 8 кейсов на `UTEST_F(render, ...)`. Имя набора `render` сохранено намеренно: `--filter=render.sample_minified*`/`render.big_file*` (`CMakeLists.txt:1102-1105`, `--fail-on-empty`) матчат полное имя `FIXTURE.NAME`, имена не меняются. В телах добавить `(void)utest_fixture;` |

## H2F. Тот же класс, отложено в H8

Не входят в H2 (тестовая инфраструктура — пакет H8), но фиксируются, чтобы не
потерялись: `brd_alloc_fail_at` (`test_brd_doc.c:3561`, `test_brd_history.c:80`);
`brd_wrap_debug_fail_edit` (`test_brd_wrap.c:820`); blob provider
(`test_brd_lex_a_tables.c:489-519`); `brd_deriv_debug_set_watermark`
(`test_brd_doc_stress.c:347`); `brd_render_set_backend`
(`test_render_win32.c:3596-3627`; геттера нет, дефолт suite — D2D).
Там же — утечки фикстур при провале assert (E11-5, E14-5) и пропуск
`tty_app_close` из #8.

## Проверено и не входит

- `build_menus`/`SetMenu` (E13-1) — закрыто `2ab7e79f`; см. #4.
- `win_find_store`/`prefs_save` — `prefs_loaded`-гейт реален; записей дефолтов
  при разрушении неинициализированного виджета нет.
- `win_find_destroy` идемпотентен для нулевого `F`; `remember_find` читает
  только combo, панели не трогает.
- Ранние возвраты `wWinMain` до создания окна (`:1716-1734`) не покрываются:
  процесс выходит, объекты забирает ОС; перенос их на `app_shutdown` —
  отдельная тема (диагностика/флаш логов), не lifecycle-утечка.
- `test_brd_lex_a` `cap_limit` — per-VM, не глобальное состояние;
  `BRED4_*`-переменные в render-тестах только читаются.

## Тесты и гейты

- `build.bat Debug` + `test.bat fast` (включая `test_find_win32` и
  `test_render_win32`), затем `gate.bat` (Debug 74/74 + skip-check + perf 4/4).
- Perf-кейсы `test_render_win32_perf*` — обязательная проверка, что фикстура
  `render` и `win_log_init` в `main` не сломали фильтры/имена и не изменили
  базовый уровень лога для perf-кейсов.
- Asan/Release не нужны: правки — отказные пути и тестовая гигиена; новых
  аллокаций/арифметики нет. Release — только по указанию автора.
- `test_tty_app` на Windows не собирается: правку #8 гонять в WSL
  (`cmake -S /mnt/e/cpp/work/bred4 -B /tmp/<dir> -G "Unix Makefiles"`,
  `--target test_tty_app`).

## Риски

- #6: отказ `RPC_E_CHANGED_MODE` сохраняется как отказ (STA-требование
  `IFileDialog`), меняется только залипание: следующий вызов пробует снова.
  Если чужой MTA держится весь процесс — диалоги недоступны, как и сейчас,
  но без необратимости.
- #7: порядок «виджет раньше owner'а» обязателен; вызов после
  `DestroyWindow(g_main)` не ставим ни на одном пути. Find-prefs пишутся в
  свой store (`win_find_store_save`), порядок с `win_prefs_flush` не важен.
- #11: переименование фикстуры/набора сломает `--filter=render.sample_minified*`
  и `render.big_file*`; `win_log_init` в `main` должен идти до `utest_main`,
  иначе setup первой выбранной perf-фильтром кейс запомнит `OFF`.
- #2: швы компилируются всегда (как соседние `win_find_debug_*`), в продукте
  не задействованы; `make_control` получает одну ветку на флаг.
- #9/#10: возврат тогглов в «включено» — дефолт статических атомиков
  (`*_off` инициализированы нулём); тесты, которым нужен выключенный режим,
  выставляют его сами.
