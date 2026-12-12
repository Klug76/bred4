# План этапа 4 — win32-пакет P2 и GUI-приёмка в Hyper-V VM (2026-12-12, ред. 2)

Источник: `docs/notes/handoff_audit_fixes_2026-12-12.md` (§ «Этап 4», пакет win32),
`docs/notes/handoff_audit_fixes_2026-12-12_mac.md` (§ «Дальше», п. 1), `docs/notes/audit_2026-12-11.md`
(раздел P2/Win32). Аудит плана — `docs/notes/audit_plan_stage4_win32_2026-12-12.md` (обязательные
поправки учтены). Mac-пакеты этапа 4 закрыты (`f226fa2`…`8b5ffba`), core-P2 (`BrdEditInfo.series`,
Backspace в TAB, UTF-8→Latin-1, `es_replace_tab_edit`, пустой paste-as-plain, `col_of_cell` OOM→0,
`wrap_sync`, TAB-rewrap, линейный поиск оценочной строки) и policy-харденинг (этап 5) — **не входят**.

Базовая линия после pull: `build.bat Debug` ок, `test.bat fast` 70/70, полный Debug 73/73. Гейт после
каждого коммита: `build.bat Debug` + `test.bat fast`; конец этапа — `gate.bat` + `build.bat DebugAsan`
+ `test.bat full Asan` (флейк `sample_minified_h_scroll_frames` известен). Release без указания не
собирается.

Порядок: prefs → find → D2D-геометрия → D2D-запись → печать → меню → GUI-приёмка в VM.

## 1. win_prefs_flush — PREF_PRINT в маску

`win_prefs.c:1048-1075`: `win_prefs_flush` повторяет маску `win_prefs_set` (`:1018-1041`), но без
`PREF_PRINT` (`:1039-1041`). После неудачного сохранения настроек печати (tmp занят/lock не взят)
`g_current` уже содержит новые значения, `g_loaded_values` — старые; flush маску не видит и на диск
ничего не пишет.

Фикс: добавить в flush сравнение `print_syntax_colors`/`print_page_numbers` → `PREF_PRINT`.

Тест `tests/test_prefs_win32.c`, `PrefsFixture.PrintChangeSurvivesFailedSaveFlush`: в начале —
`win_prefs_load()` (сброс process-global `g_loaded/g_current`), скопировать `*win_prefs_get()` и
менять только print-поля. `win_state_paths` строит tmp как `settings.ini.<pid>.tmp` — создать
**каталог** с этим именем, чтобы `win_file_write_bytes_direct` упал (`win_state_file.c:125-130`);
`win_prefs_set` → false, файла `settings.ini` нет; удалить каталог (и в teardown — guard на ранний
abort); `win_prefs_flush()` → true; `win_prefs_load()` → оба значения новые. Pre-fix flush ничего не
пишет, `load` даёт defaults (`false`/`true`) — тест красный. mtime-проверку «flush без изменений» не
делать (не различает pre/post, флейкует).

## 2. win_find — повторный Replace All из-под диалога подтверждения

`win_find.c:602-666`: `svc_dialog` (`:641`) модален к `g_main` (сервис ставит `hwndParent = g_main`,
`win_main.c:202-230`), но виджет — `WS_POPUP`, owned `g_main` (`:1205-1207`), и остаётся enabled,
когда owner disabled (проверено). `F.replacing` поднимается только вокруг
`win_edit_replace_matches` (`:652-656`), `F.self` не disabled → второй Replace All возможен, пока
первый ждёт подтверждения; второй собирает свой массив по тому же документу, затем оба применяют
устаревшие снимки.

Фикс:
- поле `F.confirming`; `do_replace_all` в начале — `if (F.replacing || F.confirming) return;`; тот же
  guard в `do_replace_one` (`:560`) — production-маршрута нет, но debug-шов есть;
- вокруг `svc_dialog` — `F.confirming = true`, `EnableWindow(F.self, FALSE)`; после диалога —
  `EnableWindow(F.self, TRUE)`, `F.confirming = false` (на всех путях, включая Cancel);
- `EnableWindow(F.self, TRUE)` — **до** `find_set_focus(F.combo_find)` (`:167-175`).

Тест `tests/test_find_win32.c`, `FindFixture.ReplaceAllConfirmIgnoresReentry`: в
`dlg_buttons`-колбэке при взведённом флаге вызвать `win_find_debug_exec(WIN_FIND_CMD_REPLACE_ALL)`
(симуляция клика во время диалога). Внутри колбэка проверять **enabled виджета**, не кнопки:
`win_find_debug_enabled` (`:1543-1555`) смотрит `IsWindowEnabled(button)` и при disabled `F.self`
остаётся true — добавить `win_find_debug_widget_enabled()` (или явно отключать/восстанавливать
`F.btn_all`; проще первый). Вложенный вызов не должен породить второй диалог (`g_dlg_calls == 1`);
вне диалога: Cancel → документ не изменён; Replace → заменено ровно один раз, undo возвращает
исходник. Флаг reentry сбрасывать на тест, защита от бесконечной рекурсии. Pre-fix: вложенный вызов
проходит (второй диалог/повторное применение) — тест красный.

## 3. D2D — геометрия блока и оси каретки в double с клампом к вьюпорту

`render/win_edit_renderer_d2d.c:1605-1624` (ось каретки BLOCK) и `:1703-1714` (заливка блока):
`(float)view->caret_cell`, `(float)view->blk_c0`, `(float)view->h_scroll` — приведение **до**
вычитания. При клетках > 2²⁴ (лимит файла 256 МБ) float округляет слагаемые по отдельности и теряет
клетки в стартовой координате; ширина блока (`:1709`, `(float)(blk_c1 - blk_c0)`) считается в
`int32_t` и точна. Остальные дальние пути уже double (`:1414-1434`, `:897-905`, `:1068`, `:1104`).

Фикс: `xa`/`ax` считать в double (`(double)cell - (double)h_scroll`), клампить пересечение с
`[0, r->width]` (ось каретки — ещё и с `left_inset`) в double, в `BrdFillRect` класть уже
вьюпорт-локальные float; пустое пересечение не публиковать. Семантика заливки (в т.ч. возможный
заход в gutter у блока) не меняется — кламп только по клиенту. `origin_x` (`:239-245`) для wrap
умножает `h_scroll` в float; wrap-`h_scroll` ограничен шириной переноса
(`brd_edit_move.c:200-213`) — зафиксировать это комментарием/проверкой, отдельный перевод не нужен.

Тесты `tests/test_render_win32.c`:
- `selection_block_far_cells`: doc `"ab\r\nab"`, `blk_c0 = 16777219 (2²⁴+3)`, `blk_c1 = blk_c0+2`,
  `h_scroll = 16777214 (2²⁴−2)`; ожидание `x = pl + 5·cw`, `w = 2·cw`. Pre-fix float даёт
  `x = pl + 6·cw` (округление `blk_c0`), ширина точна — тест красный по x.
- `block_caret_axis_far_cells`: тот же сдвиг, `caret_cell = h_scroll + 7`, `sel_mode = BLOCK`,
  `has_selection = true`, `blk_r0/r1` задать явно; ожидание `BRD_FILL_CARET` с `x = pl + 7·cw`,
  `w = 2`. Pre-fix ось на `pl+6·cw` — красный.
- граница: блок целиком левее вьюпорта (`blk_c1 < h_scroll`) и целиком правее (`blk_c0` за `width`) —
  заливки нет; частичное пересечение — `x == 0`/`x+w == width` (NEAR 0.05); синтетические малые
  клетки, фильтр по `kind` и `row`.

## 4. D2D — отказ fill_draw_cl на пути записи

`render/win_edit_renderer_d2d.c:2007-2019` (`d2d_record_row_glyphs_at`): `fill_draw_cl(r, c, seg)`
вызван без проверки (`:2010`), тогда как draw-путь проверяет и пропускает сегмент (`:1046-1047`).
При OOM роста `r->draw_cl` запись передаёт в `brd_dw_draw_grid_text_recorded` короткий/старый буфер и
`seg->cl_count` — чтение за буфером (diag-сборки). На NULL-буфере падения нет:
`GridGlyphRenderer::DrawGlyphRun` отвергает NULL-кластеры (`win_d2d_wrap.cpp:459-467`).

Фикс: `if (!fill_draw_cl(r, c, seg)) continue;`.

Тест `tests/test_render_win32.c`, `record_glyphs_survives_fill_failure`: шов
`debug_fail_fill_draw(EditRenderer*, int fail_from)` (BRED4_RENDER_DIAGNOSTICS): отказ всех вызовов с
индексом ≥ `fail_from`, `-1` — выключено; счётчик вызовов `fill_draw_cl` в `EditRenderer` под тем же
`#ifdef`. Многосегментная строка (`bug_www_one_baseline`: `"WWW 🎉 WWW✅"`), `fail_from = 1` → записан
только первый сегмент; `fail_from = 0` → 0 записей; сброс `-1` → снова > 0. `draw_cl` — явное
состояние (свежий renderer либо принудительный сброс), не наследовать от предыдущих тестов. Pre-fix
при валидном буфере отказ игнорируется (записи > ожидаемого) — красный; при NULL — тест не
вакуумный за счёт многосегментности/счётчика.

## 5. Печать — осиротевший воркер не течёт HANDLE/HDC

`win_print_gdi_window.c:309-317`: воркер, переживший окно, освобождает сессию через
`session_free` (`:343-356`), но `job_thread` и `job_hdc` закрываются только в `worker_finish`
(`:323-341`, путь успешного join). Каждая гонка отмены оставляет HANDLE потока и HDC принтера.

Фикс: вынести освобождение в идемпотентный хелпер
`win_print_gdi_session_res_release(HANDLE *thread, HDC *dc)` в `win_print_gdi_job.c` (объектная
библиотека линкуется и app, и тестами): `CloseHandle` + `DeleteDC`, поля в NULL. `worker_finish`
зовёт его после wait; `session_free` — всегда (на join-пути поля уже NULL, на orphan-пути закрывает
воркер, последний держатель). Освобождение **не** переносить до `orphaned`-exchange — была бы гонка
double-close с ещё ждущим UI; порядок безопасен: UI освобождает только после успешного wait (поля
NULL) или при CAS, увидевшем 2, которое воркер ставит после job loop/arg free/снятия cancel-hook.
`DeleteDC` из воркера легален (GDI-хендлы process-wide, задание уже завершено).

Тест `tests/test_print_gdi_win32.c`, `Res.orphan_release_closes_thread_and_dc`: `CreateEventW` +
`CreateCompatibleDC`, положить в структуру, release → событие закрыто (`WaitForSingleObject` =
`WAIT_FAILED`, `GetLastError` = `ERROR_INVALID_HANDLE`), DC удалён (`GetObjectType` = 0), поля NULL;
повторный вызов и `NULL`-поля — no-op. Это контрактный тест хелпера, не regression утечки; отдельный
тест-таргет `win_print_gdi_window.c` нецелесообразен (chrome/toast/print-front-end + ресурс диалога
+ стабы кадра). Integration-покрытие — VM S3 (стресс отмены с подсчётом HANDLE/GDI).

## 6. Меню — NULL-попапы и утечка при отказе SetMenu

`win_main_menu.c:225-368`: отказы `CreatePopupMenu` только логируются, но `AppendMenuW(...MF_POPUP,
NULL...)` выполняется (`g_recent_menu` `:243-246`, reload-sub `:248-251`, search/view/tools/help
`:286-345`); `AppendMenuW` с NULL-попапом реально добавляет пункт (проверено). При отказе `SetMenu`
(`:347-349`) `bar` не уничтожается и глобалы указывают на мёртвое меню.

Фикс:
- хелпер `menu_add_popup(HMENU parent, HMENU sub, const WCHAR *label)` — `false` при `!sub`, append
  только при успехе; `AppendMenuW` не забирает владение при отказе → при неудачном append
  `DestroyMenu(sub)`. Все MF_POPUP-вставки через него (включая convert-меню).
- Глобалы присваивать **после** успешного append родителя; на ветках skip/destroy — NULL.
  `g_file_menu` (`:240`), `g_recent_menu` (`:243`), `g_edit_menu` (`:281`), `g_search_menu`
  (`:289`), `g_view_menu` (`:316`), `g_syntax_menu` (`:326`) — сейчас часть присваивается до вставки;
  `syntax_menu_update_state` (`:85`) разыменовывает `g_syntax_menu` (вызовы `win_main.c:166,471,935`).
- `SetMenuItemInfoW` для convert- и reload-меню (`:132-145`, `:261-267`) — только при успешном
  append, иначе он перенацеливает предыдущий пункт/сепаратор.
- Отказ верхнего File-popup — abort всей полосы (как сейчас: `DestroyMenu(bar)`, return); отказ
  search/view/tools/help — пункт пропускается, остальное строится.
- При отказе `SetMenu`: `DestroyMenu(bar)`, обнулить все шесть глобалов (включая `g_syntax_menu`,
  `g_recent_menu`); акселераторы создаются как раньше (меню и клавиши независимы).

Юнит-теста нет: `win_main_menu.c` компилируется только в `bred4`; отдельный таргет потребовал бы
стабов `g_session`/`g_main`/`g_mru`/`win_print_available`/`win_edit_*`/`win_session_*` и инъекций в
`CreateMenu`/`CreatePopupMenu`/`AppendMenuW`/`SetMenu` — нецелесообразно. Покрытие — code review +
VM S1 (успешный путь: все шесть меню, пункты, команды); OOM-путь в VM не воспроизводится.

## 7. GUI-приёмка в Hyper-V VM (vm-ui-test)

Лаба: golden `C:\HyperV\WinRT\base\win11-24h2\golden.vhdx` (readonly, VM off), клоны на differencing
дисках, WinAppDriver 1.2.1 в golden. Скилл: `C:\Users\admin\.zcode\skills\vm-ui-test\SKILL.md`
(Workflow A/B), скрипты — `<skill>\scripts`, WAD-библиотека — `wad-lib.ps1`. Путь к скиллу передавать
явным параметром `-SkillDir` (в elevated-сессии `$env:USERPROFILE` может быть другим). Все
Hyper-V-команды elevated; файлы host→guest — чанками байт через `Invoke-Command` (256 КБ);
скриншоты — scheduled task в интерактивной сессии гостя; чужие песочницы/VM не трогать; в конце
`06_cleanup_clones.ps1`.

**Разрешение на запуск `bred4.exe`.** Получено 12.12 через `AskUserQuestion`: выбран первый прогон
«L0 + smoke» (старт `bred4.exe` в одноразовом клоне, окно/меню/скриншоты/выход). Записать в
`memo/log-windows.md`. S2–S4 (Replace/печать/настройки) — вторым прогоном после успешного smoke.

**Решения по необкатанным местам.** Fallback с WAD на `keybd_event`/`WM_COMMAND` из интерактивной
сессии внутри VM разрешён; в отчёте фиксировать, где WAD не сработал. Принтер: preflight в госте,
решение (skip S3 или включение Print to PDF в golden) — по факту, golden без отдельного согласия не
трогать.

Сборка для VM: `build.bat DebugStatic` (static CRT, чистая машина без VC debug DLL) →
`build/DebugStatic/bred4.exe`. Клон: `04_make_clone.ps1 -Project bred4win32` (одноразовый, имена
`bred4win32-<runid>-01`).

Харнесс — в репо, `tools/accept_vm/`:
- `run-acceptance.ps1` (host, elevated): проверка лабы → клон → деплой exe и фикстур → запуск
  guest-драйвера → сбор `result.json`/скриншотов/логов → cleanup; параметры `-SkillDir`, `-Project
  bred4win32`, `-Config DebugStatic`.
- `guest/driver.ps1` — интерактивная scheduled-task сессия: сценарии ниже, пишет `result.json`.
- `guest/capture.ps1` — скриншот рабочего стола (как в `08_ui_test.ps1`).
- `guest/keys.ps1` — `keybd_event`/`SendInput` + act→verify→retry (в `wad-lib.ps1` хелпера ввода нет).

Сценарии (реальные клики WAD там, где элементы адресуемы; нативные меню/ускорения —
`WM_COMMAND`/`keybd_event` из интерактивной сессии, выбор фиксируется в отчёте). Первый прогон:
L0 + S1 + S5 (smoke, обкатка харнесса); S2–S4 — вторым клоном после зелёного smoke.
- **L0 лаб-проба:** `05_run_probe.ps1` (или `04_make_clone.ps1 -Project probe` → `08_ui_test.ps1
  -VmName <clone> -Project probe -User ciadmin -Password C1-Testing-VM` → cleanup) — PASS×2, иначе
  дальше не идти. Клон `probe` и клон `bred4win32` — разные.
- **S1 старт и меню:** `bred4.exe C:\testshare\doc.txt` (guest `Start-Process`, иначе
  `New-WadSession` без `appArguments` файл не откроет; attach по классу `Bred4MainWnd`); скриншот;
  каждое из File/Edit/Search/View/Tools/Help открыть (клик или `keybd_event`+verify), скриншот,
  структурная проверка пунктов через `GetMenuItemInfoW` (Print..., Replace..., Line Numbers, About);
  Esc. Меню WAD надёжно не адресует — падение шага ретраить, окончательный выбор зафиксировать.
- **S2 Replace All:** Ctrl+H → ввод `a`/`b` (WAD value или `keys.ps1`) → Replace All → диалог
  подтверждения (класс `#32770`, заголовок `"Bred4"`, owner/содержимое; 20 совпадений) → во время
  диалога повторный клик по Replace All: popup `Bred4FindWnd` disabled, второй диалог не появляется →
  Cancel → документ не изменён; снова Replace All → Replace → тост `Replaced 20 occurrence(s).` →
  Ctrl+Z возвращает исходник. Содержимое проверять сохранением в temp-файл и чтением байт через PS
  Direct (UIA-текста у кастомного редактора нет); скриншоты до/после.
- **S3 печать:** preflight `Get-Printer`/`GetDefaultPrinterW`; нет принтера — S3 skip (или отдельное
  изменение golden). Ctrl+P → окно печати и превью видны (скриншот) → «Print...» → системный диалог →
  Cancel → закрыть окно; прогрев + 5 циклов; до/после — `HandleCount` и
  `GetGuiResources(GR_GDIOBJECTS)`: суммарный рост ≤ 4 HANDLE и ≤ 4 GDI (poll до завершения воркера).
  Print to PDF — файл непустой; полный xref-парсер в VM не заводим (покрыт `test_print_pdf`/mac).
- **S4 настройки:** View → Line Numbers (сохраняется через `win_prefs_set`), выход штатным
  WM_CLOSE; повторный запуск — галочка на месте; `settings.ini` содержит `print_syntax_colors`/
  `print_page_numbers`.
- **S5 выход:** WM_CLOSE, ожидание `flo exit: 0 live blocks, 0 bytes` в `bred4_dbg.log` (рядом с
  exe), нет `LEAK`/assert; не `Stop-Process`.

Артефакты: `C:\HyperV\WinRT\projects\bred4win32\results\<clone>\` (result.json, screenshots, логи) +
memo-запись. Приёмка не входит в ctest (не герметична by design); при падении сценария — разбор по
логу, фикс, повторный клон.

## Гейт

После пакетов 1–6: `build.bat Debug` + `test.bat fast`; конец этапа: `gate.bat` (Debug full + perf),
`build.bat DebugAsan` + `test.bat full Asan`, `build.bat DebugStatic` для VM. Обновить
`memo/log-windows.md`, `memo/facts-windows.md` (DebugStatic для VM), статусы handoff/audit; push
(`git pull --rebase`).
