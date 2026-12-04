# Журнал: Windows (bred4)

Хронология этой машины. Новая запись — в КОНЕЦ, заголовок
`## YYYY-MM-DD — тема`, тело — плотные абзацы с bold-lead-in.
Архив: `archive/memo-log-windows-2026-11-23.md` и далее по датам.

## 2026-12-02 — M8.5 срез 3: WinRT print frontend СДЕЛАНО

**Срез 3 закрыт по ритму план → аудит → реализация → gate** (печать
M8.5 собрана целиком: core срез 1 + painter срез 2 + frontend срез 3).
План `docs/notes/plan_m8_5_print_frontend_2026-12-02.md`, аудит
`audit_plan_m8_5_print_frontend_2026-12-02.md` (8 правок; главная —
page-массив спанов требует line-scoping: `BrdPrintSpanStyle` получил
`int32_t line` (`<0` = любая), painter фильтрует scratch'ем перед
бинарным поиском — иначе спаны чужих строк с теми же line-relative
байтами уезжали в чужие ряды).

**Импорт-гейт — решён через GetProcAddress, без delayimp**: фронтенду
нужны всего 5 функций combase (`RoInitialize`, `RoGetActivationFactory`,
`WindowsCreateString/DeleteString/GetStringRawBuffer`) — резолвятся у
`LoadLibraryW(L"combase.dll")` в `win_print_available()`; WRL-HString
обёртки не используются (зовут combase статически) — своя тонкая
`WString`. WRL `RuntimeClassFlags<WinRtClassicComMix |
InhibitRoOriginateError>` — иначе шаблоны тянут символ `RoOriginateError`
(статический импорт combase; NTDDI≥WINBLUE-гейт в implements.h).
Итог: `dumpbin /imports` bred4.exe и test_print_win32.exe — ноль
api-ms-win-core-winrt-*/combase/runtimeobject/documenttarget; Win7 грузит
exe как раньше, пункт печати серый (гейт ленивый, кэшируется, RoInitialize
не откатывается; `S_FALSE` от уже-STA (win_dlg_system) = успех).

**Контракт потоков реализован как в дизайне**: `PrintJobContext` на
shared_ptr (копия на входе колбэка, source держит weak_ptr), иммутабельный
стиль атомарной заменой (C++17 `std::atomic_load/store` на shared_ptr),
layout-кэш LRU≤3 с квантом 0.01 DIP, marshal — скрытое WS_CHILD-окно
`Bred4PrintCtl` (умирает с владельцем = дверь (b) бесплатно) + очередь
`std::function` + `PostMessage(WM_APP+20)`, блокирующий переснапшот с
таймаутом 1500 мс и inline-фолбэком по tid; mismatch-детект — 1 Гц таймер
сравнивает `doc->content_version` с версией снапшота → cancel + тост;
teardown по трём дверям, persist стиля на каждой (merge-механика prefs
не даёт дублей записей). Lex-спаны клона — `win_print_page_spans`
(pure C, в `bred4_print_objs`): строки ≤32K лексируются целиком раз на
страницу (dedupe по соседним рядам), мега-строки — per-slice как экран;
attach lex к клону делается в `brd_print_layout_create` (best-effort,
release в `brd_doc_close` — detach в destroy не нужен).

**Найден и исправлен латентный баг painter'а срез 2**: wrap-ряды
рисовали кластеры с АБСОЛЮТНЫМИ `first_cell` (left = first_cell·cell_w)
— второй и далее ряды строки уезжали за imageable (на экране то же
правило — «window-relative», win_edit_renderer_d2d.c:900). Фикс:
`build_draw_clusters(m, n, base_cell = row.start_cell)` — left
относительный; кластерный seam `brd_print_build_row` не менялся
(абсолютные клетки — правильные ДАННЫЕ, относительность — только в
draw-пути). Плюс пропущенный `dc->SetTarget(bmp)` в новом
`brd_print_machine_draw_preview` (EndDraw → 0x88990001).

**Тесты**: `test_print_win32` 12 → 15 кейсов (spans-from-lex с тождеством
`brd_lex_line_view` на клоне, wrap-row paint — цвет комментария на
КАЖДОМ ряду и «лексинг строки ровно один раз», preview texture smoke с
QI `IDXGISurface` и двойной отрисовкой), `test_prefs_win32` + PrintStyle
RoundTrip (`[print]` print_monochrome/print_page_numbers, корrupt-key →
дефолт). Ловушка: в C-тесте COM — через `lpVtbl` (`__uuidof` не
компилируется в C). Fast 57/57, gate 58/58 + perf 3/3.

**Меню/ prefs**: `File → Print…` (Ctrl+P, между Save As и Copy Path),
grey = `win_print_available() && win_session_has_text`; цвета печати из
`win_theme_init(g_ui.theme)` (footer = dim), `font_px = font_pt·96/72`;
A4-дефолт `put_MediaSize(IsoA4)` при каждом открытии UI, тумблеры
`bred4Monochrome`/`bred4PageNumbers` с `TrySetValue` из персистентного
стиля; диапазоны `CustomPageRanges` (INT32) читаются в MakeDocument.
Плановые остатки: `gate.bat release`, `test.bat full Asan`, GUI-приёмка
печати автором (диалоги интерактивны, exe — только по разрешению),
чек-лист с физическим принтером; mac-слайс — отдельно.


## 2026-12-02 — триаж p1.pdf: бледная печать (тёмная тема) + «поплывшие» CJK-квадраты

**Бледная печать — баг срез 3, исправлен**: `print_flow` брал текущую
экранную тему (`win_theme_init(&theme, g_ui.theme)`); при
`theme=auto` + системной тёмной ink = 0.831-серый → на белой бумаге всё
печатается бледно (p1.pdf от 02.12). Фикс: печать всегда строит
**светлую палитру** (`WIN_THEME_LIGHT`: ink = чистый чёрный, синт-цвета
для белого фона) — бумага всегда белая, вне зависимости от темы/HC.
`File → Print` после пересборки печатает чёрным.

**«Поплывшие» CJK-квадраты (Line 17: ㍿ ㋿ ㌀ ㍻) — НЕ баг рендера**,
полный разбор(headless-дампы через print-машину и screen-эквивалентный
путь на PNG-канве + эталоны WPF): фолбэк выбирает **Yu Gothic UI**, на
кластер приходит ровно ОДИН глиф (трейс: id 8056/24398/8050/8325,
advance 15), u16-текст корректен (337F/32FF/3300/337B, все 2 клетки);
нарисованные формы ПОБАЙТНО совпадают с дизайном глифов Yu Gothic UI
(сравнение с эталоном того же шрифта). Печать в мелком кегле делает их
визуально мутными (тонкие рамки квадратов исчезают), а p1.pdf их
дополнительно искажает — субсеттинг шрифта в PDF-пайплайне (poppler
рендерит фрагменты криво; в другом вьювере/на реальном принтере может
быть лучше). Отдельно: emoji ZWJ-последовательности в печати рисуются
монохромными фолбэк-глифами по частям (color-глифы в печати v1 не
рисуются — решение срез 2) — выглядит «разобранным» по сравнению с
экраном. Оба пункта — факты для GUI-приёмки печати, не дефекты срез 3.

Триаж-метод (пригодится): headless print-машиной рисуем проблемную
строку → replay → BMP → PNG (ffmpeg), сравниваем с (а) screen-эквивалентом
(отдельная D2D+DW фабрика + `win_edit_glyphs_build` + `draw_grid_text`
на `brd_png_canvas`, нужен `BRED4_RENDER_DIAGNOSTICS` и
`bred4_render_diag_objs` — PNG-canvas API под этим дефайном), (б) эталоном
шрифта (WPF FormattedText в PowerShell с нужным Typeface). Трейс ранов —
`GridGlyphRenderer::DrawGlyphRun` (`IDWriteFontFace3::GetFamilyNames` —
имя фолбэк-шрифта). Временный код из репо удалён, тестовый файл
восстановлен из HEAD.


## 2026-12-02 — CLI-печать: `--print <файл>` + `--print-exit`

**Решение автора**: трёхвариантную опцию палитры (black/light/dark) НЕ
делаем (dark для бумаги опасна); тумблеры как есть. Взамен — CLI-печать.
План `docs/notes/plan_m8_5_print_cli_2026-12-02.md` (аудит против кода
в процессе планирования; PostQuitMessage(0) → CLI-код выхода возвращается
отдельно; session_done под флагом done_fired — тик мог бы дёрнуть
дважды).

**Поверхность**: `bred4 --print <файл>` — открыть файл + открыть
print flyout после показа окна (`BRED4WM_CLI_PRINT` = WM_APP+16,
постится перед циклом сообщений); `--print-exit` — выйти после сеанса
(код 0 = PrintTaskCompletion_Submitted, 1 = отмена/срыв/нестарт).
`--print` перебивает argv[1]-открытие; порядок флагов любой; неизвестные
`--флаги` — warn + игнор. **Переадресация другому экземпляру
(`activate_existing`) при `--print` отключена** — IPC-печати между
экземплярами нет, иначе процесс закрылся бы до печати.

**ABI `win_print_show`**: `void` → `bool` (false = сеанс не начался:
gate/machine/шрифт/пусто/занят/сбой старта — CLI тогда exit(1) сразу) +
новый `session_done(ud, submitted)` (общий `ud` со style_changed).
Fires: тик-условие `task_done && ui_done` (как watchdog пробы B,
≤1 c), teardown-двери show cap / document changed / session timeout;
дверь (b) (закрытие окна) — нет. В ctx добавлены `completion` и
`done_fired`.

**Приёмка флагов — автором** (`--print foo4.txt --print-exit` → flyout →
Print → PDF → процесс вышел код 0; Cancel → 1; `--print` без exit →
живёт; файл уже открыт в другом экземпляре → печатает новый). fast
57/57, gate 58/58 + perf 3/3. Документы: REQUIREMENTS Т16, ARCHITECTURE
§13, PLAN M8.5.

**CLI-опции печати (02.12, в тот же день)**: `--bw`/`--no-bw` и
`--page-numbers`/`--no-page-numbers` — три-state (−1 = pref), задают
начальное состояние тумблеров flyout CLI-сеанса; переключение в flyout
персистится как в GUI. Изменения: парсинг в wWinMain, print_flow
читает g_cli_print.bw/nums; документы Т16/PLAN/план CLI дополнены.
fast 57/57. Приёмка — автором.

**Проверка BW на lex-файле (02.12)**: headless-проверка тумблера B&W на
реальном `assets/lex/programming/sample.cpp` (BRD_LANG_CPP, продакшн-
путь: `win_print_page_spans` с клона → painter → replay; 50 спанов на
страницу). BW — всё чисто чёрным (комментарии/`#include`/ключевые
слова одним ink); без BW — светлая палитра: комментарии зелёные,
препроцессор багровый, ключевые слова синие, типы teal. Разница
видна, тумблер работает end-to-end ниже WinRT-слоя (инициализация
тумблеров flyout из published style — код + приёмка автора).
Временный dump-кейс из test_print_win32 удалён, файл восстановлен из
HEAD; дампы в %TEMP% (lexbw0/1.bmp).

**`--printer` + `--out` — прямая печать (02.12)**: go автора на
probe-A-механику. `brd_print_job_begin_named` (фабрика CLSID-литерал +
`CreateDocumentPackageTargetForPrintJob(printer, job, outputStream,
ticket, …)`) и `win_print_direct` (без flyout; COM STA ensure обязателен
— прямой путь не проходит гейт с RoInitialize; out-файл из
jobOutputStream). **Три краша выловлены при приёмке** (запуски
разрешены автором): NULL-тикет роняет фабричный таргет;
`PTConvertDevModeToPrintTicket` — ПЯТЬ аргументов (cbDevmode вторым;
4-арг → IsValidDevmodeW(NULL+0x48)); минимальный psk-XML тикет тоже
роняет CreatePrintControl — нужен настоящий DEVMODE→ticket от prntvpt
(резолв в рантайме, импорт-таблица не меняется; winspool — дефолтные
MSVC-либы). Матрица приёмки: 4 PDF в `temp/print_check/`
(bw/color × nums/nonums) на sample.cpp — все exit=0, футер и цвета
проверены (pdftotext + рендеры). DBG-логи job target/created/
CreatePrintControl оставлены для триажа.

**`--pages A-B` + приёмка мультистраничного wrap (02.12)**: диапазон
для прямого пути ("A-B"/"A"/"A-", `BrdPrintPageRange` в
`win_print_direct`, кламп + пустой → false; футер абсолютный N/M).
Приёмка на сгенерённом `assets/acceptance/print_wrap_pages.txt` (3 абзаца-строки по
~5.2 КБ): 6 страниц, футеры 1/6..6/6, стык стр.1→2 без потерь
(lima297→mike298 через word-wrap границу), `--pages 2-2` → 1 страница
с футером 2/6. Файлы `temp/print_check/wrap_full.pdf`,
`wrap_range2.pdf`. fast 57/57.

**Release + Asan гейты печати (02.12, по указанию автора)**: Release-гейт
(чистая `/WX`-сборка, полный набор, perf) с первого раза упал на
`test_print_win32/build_row_matches_glyphs_build` — `memcmp` по
стековой `BrdDisplayCluster` сравнивал паддинг: в Debug стек залит
0xCC одинаково, в Release мусор разный (Release-only
флейк). Фикс: `memset` обоих буферов перед сборкой (поля по-прежнему
сравниваются побайтово). После фикса — **Release 58/58 + perf 3/3**,
**DebugAsan full 58/58**. Артефакт приёмки `print_wrap_pages.txt`
перенесён из temp в `assets/acceptance/` (описан в acceptance/README).

## 2026-12-02 — CLI-печать: headless-only, win_cli, range-резолвер

**Решение автора**: CLI ценен как headless — flyout-режим CLI и `--print-exit` удалены; печать из меню GUI (flyout) не менялась. `--print <файл>` теперь требует `--printer <имя>` и всегда завершает процесс.

**Реализация**: новый `win_cli.{h,c}` — pure-C разбор (`WinCliOptions`/`WinCliParse`/issues, `win_cli_mode` editor/print/error), `test_cli_win32` (`fast;win32`) на грамматику, strict print-команды, `--`-терминатор, overflow/0/обратный диапазон, `--print-exit` как unknown. `brd_print_resolve_range` в core + тесты в `test_brd_print`: пустое пересечение (`first > count`) — ошибка, `A-B` с `B > count` режется, `A-` до конца. `wWinMain`: parse сразу после log/prefs/session/oom; ERROR → `app_shutdown` + exit 1; PRINT → `cli_print_direct` (`win_ui_init` только для `font_pt` → `doc_load_enc` → `print_build_colors` с CLI-overrides → `win_print_direct` → `app_shutdown`) до dark init, классов, окна и цикла; recovery/MRU/activation в CLI не участвуют. `--out` остаётся jobOutputStream-захватом (PDF без Save As), `--pages` — через резолвер; `--print` без `--printer`, print-only без `--print`, unknown flag в print-команде — exit 1 без окна.

**Удалено**: `g_cli_print`, `cli_print_session_done`, `exit_after`, `BRED4WM_CLI_PRINT` (`win_edit.h`), post-message, ветка выхода из цикла, print-mode спецкейсы startup; `win_print_show` потерял `session_done` и `task_done`/`completion`/`done_fired`-машинерию (`style_changed`/persist для меню остались). `--print-exit` в тестах/скриптах не встречался; temp не трогал. Документы: T16, ARCHITECTURE §13, PLAN M8.5, acceptance README; старый plan-note — исторический.

**Проверки**: Debug build; fast 58/58; gate 59/59 + perf 3/3. Ручная приёмка headless-печати (PDF через `--out`, физический принтер без `--out`, bad pages/пустой диапазон → exit 1, отсутствие окна) — за автором; exe без разрешения не запускался.

## 2026-12-02 — Аудит Win32-печати (frontend B)

**Область/метод**: статический разбор `core/brd_print`, `win_d2d_print`, `win_print_spans`, `win_print`, проводки `win_main`/`win_main_menu`/`win_main_save`/`win_cli` и prefs `[print]`; сверка с PLAN M8.5, ARCHITECTURE §13, `design_print_threading_2026-12-01.md`, отчётами проб A/B; Debug-сборка, `test.bat fast` 58/58, `ctest -R "print|cli"` 4/4 (не skip); импорт-аудит `build/bred4.exe` — нет `combase.dll`/`runtimeobject.dll`/`api-ms-win-core-winrt-*`/`documenttarget.dll`, новый статический импорт только `WINSPOOL.DRV`. GUI/flyout и принтер не запускались — exe без разрешения не стартовал.

**Итог**: отчёт `docs/notes/audit_print_win32_2026-12-02.md`, 19 находок. Ключевые: **A1 P0** — клон снапшота живёт в `doc->pool` (`brd_print.c:59`), а `win_pool_replace` уничтожает пул на New/Open/Reload/reload (`win_main.c:68-75,620`; `win_main_save.c:59,87`) → use-after-free: гарантированный крэш на выходе после «печать → открыть другой файл» (утечённый context освобождает layout по мёртвому пулу) и мгновенный AV, если задача ещё идёт. **A2 P1** — печать из пула и экранная отрисовка на UI делят `GridGlyphRenderer::g_target` и static scratch-векторы `win_d2d_wrap.cpp` (`322-326,482,519-522,1511-1545`) → глифы в чужой render target/порча heap. **A3 P1** — `print_session_teardown` не уничтожает `Bred4PrintCtl`, его `box` держит `PrintJobContext` (machine + до 3 клонов) до выхода; повторные печати копят блоки FloPool (фатальное исчерпание). **A4/A5 P1** — нет teardown на `Completed(Submitted)` (сеанс 10 с/5 мин, молча блокирует Ctrl+P, ложный тост на правку), `src_doc` сырой и читается таймером после замены документа → UAF (в т.ч. auto-reload). **A6 P1** — `brd_print_job_cancel` берёт machine-lock, который `Close` держит ~10 с → UI замирает в teardown (отмена по правке, выход). **A7 P1** — `brd_doc_close`/`flo_free` могут идти на пуле в общий FloPool (нет синхронизации), `app_shutdown` уничтожает пул без quiesce колбэка. **A8 P1** — direct-путь продолжает с NULL ticket после ошибки `brd_print_default_ticket` (по контракту заголовка — крэш драйвера). P2: direct всегда A4 (DEVMODE-бумага не читается), таймаут relayout 1500 мс → S_OK со старой геометрией (план требует ошибку), `win_log` без лока логирует из пула, параллельные `brd_print_row_at` (spans под work_mutex vs paint под machine-lock) пишут кэши клона, `preview.Reset()` без `layout_mutex`, нет автотестов на `win_print.cpp`. P3: no-op `0.5f+floorf` и UB при `body_h<0`, tab_size клона не из geom, утечки `rt`/`dc` в catch, мелочи (HR_OK, doc-комментарий spans, обрезка пути, `-`-значения CLI).

**Что в порядке**: core-пагинация/range и изоляция снапшота, painter (row-relative draw, footer N/M, mono/color, детерминированный replay, begin/add/close/cancel), spans (line scoping, whole-line/mega, plain fallback), CLI-грамматика и exit-коды, prefs `[print]`, меню/Ctrl+P, светлая палитра. **Приёмка добавить**: print → open/new/reload → exit без крэша и без LEAK; повторный Ctrl+P после Submitted и отсутствие ложного «Printing canceled»; отмена 100-стр. задачи без фриза UI; печать при активной прокрутке; direct на Letter-принтере и на принтере без ticket-провайдера (exit 1, не крэш).

## 2026-12-02 — Шаг 1 пост-аудита печати: приватный пул снапшота (A1+A7)

**Ритм**: правки идут шагами «план → аудит плана → реализация»; шаг 1 — `docs/notes/plan_print_fix_pool_2026-12-02.md`, `audit_plan_print_fix_pool_2026-12-02.md` (аудит против кода до реализации).

**Что сделано**: `brd_print_layout_create` получил обязательный `const VMemOps *vmem`; клон строится в приватном `FloPool` (`reserved = brd_doc_line_array_bytes(doc->line_count)`, `pool_mb = reserved/1MB + 2`), `own_pool` в `BrdPrintLayout` уничтожается в destroy после `brd_doc_close`; все пути отказа create освобождают пул; `vmem == NULL` — невалидные аргументы. `win_print.cpp` передаёт `win_vmem_ops()`; `win_vmem.h` получил `extern "C"`-гарды. Тесты: `make_layout`/`layout_of` через `test_vmem_ops()`, invalid-args + `vmem NULL`, новый `LayoutOutlivesDocumentPool` — документ и его пул уничтожаются до чтения layout'а (на старом коде здесь AV).

**Зачем**: A1 P0 — пул документа уничтожается на New/Open/Reload/auto-reload, а клон жил в нём → UAF и крэш на выходе; A7 — `flo_free` клона мог идти с потока печати в общий пул. Теперь снапшот независим от документа, разрушение с любого потока безопасно, `app_shutdown` не освобождает память клона.

**Проверки**: Debug-сборка; `test_brd_print` 15/15; `test.bat fast` 58/58. Release/Asan/gate — в конце серии шагов. Документация: ARCHITECTURE §13, PLAN M8.5, статусы A1/A7 в `audit_print_win32_2026-12-02.md`, факты обновлены.

**Дальше**: шаг 2 — A3+A4+A5 (уничтожение ctl-окна в teardown, teardown на `Completed(Submitted)`, отказ от сырого `src_doc` через хук замены документа).

## 2026-12-02 — Шаг 2 пост-аудита печати: время жизни сеанса (A3+A4+A5)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_lifetime_2026-12-02.md`, `audit_plan_print_fix_lifetime_2026-12-02.md` (аудит до реализации).

**Что сделано**: `print_session_teardown` теперь принимает контекст по значению (иначе `DestroyWindow` → `WM_DESTROY` → `delete box` оставляет висячую ссылку), ставит `closed`/`cancel`, вызывает `persist_style`, снимает подписки, уничтожает `Bred4PrintCtl` и чистит `cache`/`current` (и `preview` под `layout_mutex`). `PrintTask.Completed` — настоящая дверь teardown: `Submitted` помечает `submitted` и не отменяет job (`MakeDocument` дорабатывает `Close`); остальные статусы отменяют. Удалены `ui_done` и 10-секундный show-cap; completion `ShowPrintUI` остался только для лога, 5-минутный session-cap — страховка открытого flyout'а. `msg_wnd` стал `std::atomic<HWND>` (чтение с пула в `ensure_layout`, запись с UI). `closed` проверяется на входе `GetPreviewPageCollection`/`MakeDocument`/`Paginate`/`MakePage`, в `ensure_layout`, в queued-лямбде и `on_source_requested`. Для замены документа: шов `WinSessionReplaceHook` + `win_session_set_replace_hook`, вызов в `session_release` до `brd_doc_close`; `win_main.c` регистрирует адаптер → `win_print_session_abort()` (новый C ABI), поэтому таймер/`OptionChanged`/relayout не читают `src_doc` после освобождения. Новый тест `test_session_win32/ReplaceHookRunsBeforeClose` (хук видит ещё установленный старый документ).

**Зачем**: A3 — каждая печать оставляла machine (D3D11/D2D/WIC/DWrite) и до трёх клонов до конца процесса; A4 — сеанс висел 10 с/5 мин, повторный Ctrl+P молчал, первая правка после `Submitted` давала ложный тост; A5 — сырой `src_doc` читался после New/Open/Reload (UAF, в т.ч. auto-reload). Заодно закрыт A13 (preview под mutex, msg_wnd atomic).

**Проверки**: Debug-сборка; `test_session_win32` и `test_brd_print` зелёные; `test.bat fast` 58/58. GUI-приёмка (повторная печать, правка после Submitted, Open/Reload во время Close, отсутствие LEAK) — за автором; Release/Asan/gate — в конце серии.

**Дальше**: шаг 3 — A2 (потокобезопасность общего глифового движка: `g_target` + static scratch `win_d2d_wrap.cpp`).

## 2026-12-02 — Шаг 3 пост-аудита печати: потокобезопасный глифовый движок (A2)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_threadsafe_glyphs_2026-12-02.md`, `audit_plan_print_fix_threadsafe_glyphs_2026-12-02.md`.

**Что сделано**: в `win_d2d_wrap.cpp` пер-поточное состояние общего движка переведено в `thread_local`: `GridGlyphRenderer::g_target` (объявление и определение) и пять function-local scratch-векторов `DrawGlyphRun` (`adv`, `new_advances`, `new_offsets`, `glyph_pos`, `piece_anchor`); `static bool logged` в цветном пути заменён на `std::atomic<bool>` с `exchange`; добавлен `<atomic>`. Общий `g_grid_renderer` остался одним — у него нет полей. Новый кейс `test_print_win32/glyph_renderer_threads_isolated`: две машины и два разных документа/layout'а, эталон BMP на каждую машину, два потока по 24 итерации `paint_page`+`replay_page` одновременно, сравнение с эталоном побайтово. Кейс стабилен на трёх прогонах (~42–51 мс), `test_print_win32` 16/16, `test.bat fast` 58/58.

**Зачем**: A2 — экран на UI и печать из пула одновременно зовут `brd_dw_draw_grid_text`; общий `g_target` перетирался (глифы в чужой render target с чужого потока), а параллельные `assign`/`resize` одних scratch-векторов портили heap. Глобальный мьютекс не годится (остановил бы экран на время печати), thread_local даёт изоляцию без блокировок.

**Найдено попутно**: **A20** (P2) — `brd_dw_factory_create/release` мутируют глобальные `s_dw_factory`/`s_dw_factory_refs` без синхронизации; после шага 2 печатная machine может освобождаться на потоке пула. Записано в реестр аудита, фикс — шаг 7.

**Дальше**: шаг 4 — A6 (неблокирующий `brd_print_job_cancel` вне machine-lock).

## 2026-12-02 — Шаг 4 пост-аудита печати: неблокирующий Cancel (A6)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_cancel_2026-12-02.md`, `audit_plan_print_fix_cancel_2026-12-02.md`.

**Что сделано**: в `BrdPrintMachine` указатель `pkg` и флаг `job_open` вынесены под отдельный `cancel_mutex`; `brd_print_job_cancel` больше не берёт page-lock (`m->lock`), а под cancel_mutex зовёт `pkg->Cancel()` только для открытого job. `brd_print_job_begin`/`begin_named` публикуют новый pkg и `job_open = true` в критическом сечении; `brd_print_job_close` после возврата блокирующего `Close` (под m->lock) снимает `job_open` и отпускает pkg под cancel_mutex; `destroy` делает то же для pkg. Порядок локов — `m->lock` → `cancel_mutex` (begin/close), cancel берёт только cancel_mutex — инверсии нет. Контракт зафиксирован в `win_d2d_print.h`.

**Зачем**: A6 — teardown на UI (правка во время задачи, замена документа, закрытие окна) звал cancel, который ждал page-lock, удерживаемый `Close` (~10 с на 100 стр.); UI замирал. Probe A2 подтверждает: Cancel с другого потока во время Close возвращает S_OK за ~0.5 мс и валит job.

**Проверки**: компиляция объектов и `test_print_win32` 16/16 (job_cancel_and_reuse), `test.bat fast` 58/58. Полный линк exe не выполнен: на машине запущен чужой `bred4.exe` (PID 2820, LNK1168) — не закрывал; тестовые цели собраны отдельно. Ручной сценарий «правка во время 100 стр.» — в приёмку.

**Дальше**: шаг 5 — A8 (direct-путь: ошибка `brd_print_default_ticket` = exit 1, не NULL ticket).

## 2026-12-02 — Шаг 5 пост-аудита печати: NULL print ticket (A8)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_ticket_2026-12-02.md`, `audit_plan_print_fix_ticket_2026-12-02.md`.

**Что сделано**: `win_print_direct` при ошибке `brd_print_default_ticket` пишет hr, показывает тост и делает `return false` до `brd_print_job_begin_named` — NULL ticket больше не доходит до драйвера (CLI exit 1). Контракт машины ужесточён: `brd_print_job_begin_named` возвращает `E_POINTER` при NULL ticket, комментарий `win_d2d_print.h` обновлён («must not be NULL»). Новый assert в `test_print_win32/invalid_args_null` (фиктивное имя принтера + NULL ticket → E_POINTER).

**Зачем**: A8 — заголовок и probe A фиксируют крэш драйвера/package target без ticket; код лишь логировал ошибку и продолжал.

**Проверки**: пользователь закрыл запущенный `bred4.exe` (PID 2820) — полная Debug-сборка снова проходит; `test_print_win32` 16/16; `test.bat fast` 58/58. Приёмка на принтере без ticket-провайдера (exit 1) — за автором.

**Дальше**: шаг 6 — A9+A10 (геометрия direct из DEVMODE/DC; таймаут relayout → E_FAIL).

## 2026-12-02 — Шаг 6 пост-аудита печати: геометрия direct и таймаут relayout (A9+A10)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_direct_geom_2026-12-02.md`, `audit_plan_print_fix_direct_geom_2026-12-02.md`.

**Что сделано**: в `win_print.cpp` добавлен `printer_dims` — дефолтный `DEVMODEW` принтера (`OpenPrinterW`+`DocumentPropertiesW`), `CreateDCW(L"WINSPOOL", printer, NULL, dm)`, `GetDeviceCaps` (LOGPIXELS, PHYSICALWIDTH/HEIGHT, PHYSICALOFFSETX/Y, HORZRES/VERTRES) → page/imageable rect в DIP; кламп imageable к листу, вырожденный rect → полный лист, любой отказ → WARN и A4-фолбэк. `win_print_direct` строит layout по этой геометрии до `build_and_publish`, ticket — из того же дефолтного DEVMODE. `ensure_layout` на таймауте 1500 мс теперь возвращает NULL (комментарий обновлён), поэтому `Paginate` отвечает E_FAIL вместо печати старой геометрии.

**Зачем**: A9 — direct всегда был A4 при тикете из DEVMODE (Letter/иная бумага → расхождение и возможное масштабирование/обрезка); A10 — комментарий/план обещали ошибку Paginate, а код молча печатал старую геометрию.

**Проверки**: полная Debug-сборка, `test_print_win32` 16/16, `test.bat fast` 58/58. Ручная приёмка `--out` (размер листа = дефолт принтера; у MS Print to PDF на стенде probe A дефолт Letter — ожидаемо изменит прежний A4-PDF) и физического принтера — за автором.

**Дальше**: шаг 7 — P2: A11 (`win_log` под локом), A12 (общий лок чтений layout'а), A20 (refcount `s_dw_factory`).

## 2026-12-02 — Шаг 7 пост-аудита печати: общее состояние (A11+A12+A20)

**Ритм**: план/аудит — `docs/notes/plan_print_fix_shared_state_2026-12-02.md`, `audit_plan_print_fix_shared_state_2026-12-02.md`.

**Что сделано**: (A11) `win_log` получил рекурсивную критическую секцию (`CRITICAL_SECTION` + `INIT_ONCE`): под локом идут запись, `g_size`, `ensure_file`/`rotate_file`, `fclose`; флаг `g_closed` отбрасывает логи после `win_log_shutdown`; crash-filter делает `fflush` под тем же локом; `g_level` стал `volatile` (дешёвый гейт без лока). (A12) `MakeDocument`/`MakePage` теперь держат `work_mutex` на spans+`fill_page`+`paint_page`; `draw_preview`/`add_page` — снаружи; порядок локов work_mutex → machine-lock, обратного нет; комментарии обновлены. (A20) глобальные `s_dw_factory`/`s_dw_factory_refs` в `win_d2d_wrap.cpp` — под `std::mutex s_dw_mutex` (create/release целиком), т.к. machine после шага 2 может освобождаться на потоке пула.

**Зачем**: A11 — логгер вызывается из пула, а `FILE*`/ротация/`g_size` не были защищены; A12 — `brd_print_row_at` из spans и paint писал кэши клона (`brd_cells_publish`) под разными локами; A20 — refcount общей DWrite-фабрики гонялся между UI и пулом.

**Проверки**: полная Debug-сборка; `test_print_win32` 16/16; `test_render_win32`/`test_session_win32`/`test_brd_print` зелёные; `test.bat fast` 58/58. Автотеста A11 нет осознанно (парсинг общего тест-лога был бы хрупким); DebugAsan/TRACE-стресс — в конце серии.

**Дальше**: шаг 8 — P3-гигиена (A14-A19): `0.5f+floorf`/UB, tab_size клона, утечки `rt`/`dc` в catch, broken HR_OK, doc-комментарии, `doc_name`/CLI-мелочи; A14/A15 — в приёмку/бэклог.

## 2026-12-02 — Шаг 8 пост-аудита печати: P3-гигиена (A16-A19), закрытие серии

**Ритм**: план/аудит — `docs/notes/plan_print_fix_p3_2026-12-02.md`, `audit_plan_print_fix_p3_2026-12-02.md`.

**Что сделано**: (A16) геометрия в `build_and_publish` считается в float и клампится до приведения — `0.5f+floorf` no-op и UB при `body_h<0` убраны. (A17) `brd_print_layout_create` выставляет клону `geom.tab_size` через `brd_doc_set_tab_size` до wrap/lex; новый тест `test_brd_print/CloneUsesGeomTabSize` (`"ab\t"`, tab 8 → `end_cell == 8`). (A18) `rt` в paint и `dc`/`render` в replay объявлены до `try`, обнуляются после штатного Release и освобождаются в catch. (A19) удалён неиспользуемый сломанный `HR_OK`; комментарий `win_print_spans.h` (пустая страница = успех с `{NULL,0}`); общий `doc_basename` с `\` и `/` в show/direct; `win_print_available` отклоняет любые `FAILED(RoInitialize)`, не только `RPC_E_CHANGED_MODE`.

**Принято без кода**: `take_value` и значения с `-`, MRU-кодировка в CLI, 5-минутный session-cap, relayout, снимающий новый контент при старом `snapshot_version`; A14 (preview с `CustomPageRanges`) — только приёмка; A15 (нет автотестов на `win_print.cpp`) — бэклог.

**Проверки**: полная Debug-сборка; `test_brd_print` 16/16 (новый кейс), `test_print_win32` 16/16; `test.bat fast` 58/58; **полный `gate.bat` — 59/59 + perf 3/3**. Импорт-аудит exe не изменился (WinRT через GetProcAddress, новый static import — `WINSPOOL.DRV`).

**Итог серии**: шаги 1-8 закрыли 17 из 20 находок полностью (A1-A13, A16-A18, A20), A19 — частично; остаток — A14/A15 и принятые мелочи A19. Release/Asan и GUI-приёмка (flyout, принтер, `--out` с бумагой по умолчанию, повторная печать, Open/Reload во время Close) — по указанию автора.

## 2026-12-02 — Шаг 9 (замечания автора): CLI `--encoding` и idle-cap сеанса

**Ритм**: план/аудит — `docs/notes/plan_print_fix_cli_encoding_idle_2026-12-02.md`, `audit_plan_print_fix_cli_encoding_idle_2026-12-02.md`.

**Что сделано**: (1) CLI получил `--encoding <name>` — явная кодировка входа вместо чтения MRU: `auto` (дефолт), `utf-8`/`utf8`, `utf-16le`, `utf-16be`, `windows-1251`/`cp1251`, `oem-866`/`cp866`, `koi8-r`/`koi8r` (регистр/`-`/`_`/пробел не важны); явная кодировка идёт в `doc_load_enc` → `brd_file_from_mem_force` (как ручной выбор в GUI), неизвестное имя — fatal (`WIN_CLI_ISSUE_BAD_ENCODING`), без `--print` — `OPTION_WITHOUT_PRINT`. (2) Фиксированный 5-минутный session-cap заменён на idle-timeout 15 мин: `last_activity` (`std::atomic<ULONGLONG>`) обновляется в `PrintTaskRequested`, `GetPreviewPageCollection`, `OptionChanged`, `Paginate`, `MakePage`, `MakeDocument`; 1-Гц таймер закрывает сеанс только после 15 мин без событий («session idle timeout»). `start_tick`/`kSessionCapMs` удалены.

**Зачем**: автор указал, что MRU-кодировка — ручной выбор пользователя, и для headless-скриптов явный аргумент предсказуемее (MRU не читаем, как и требует headless-контракт); фиксированные 5 минут обрывали активно используемый flyout, при этом полный отказ от cap оставлял machine/клоны при потерянном completion.

**Проверки**: Debug-сборка; `test_cli_win32` 18/18 (новый `EncodingFlag`), `test_print_win32` 16/16; `test.bat fast` 58/58; `test.bat full` 59/59; `gate.bat` — perf 3/3 (полный набор подтверждён отдельно). Ручная приёмка: `--encoding windows-1251` на cp1251-файле против GUI с ручной кодировкой; idle-сценарий (живой flyout не рвётся, потерянный completion освобождает ресурсы); preview с диапазонами — автор проверяет по чек-листу.

## 2026-12-02 — Чек-лист приёмки диапазонов печати

**Документ**: `docs/notes/checklist_print_ranges_2026-12-02.md` — пошаговая приёмка A14 (flyout, `CustomPageRanges`): окружение, baseline All для фактического M, сценарии 2-2/2-3/4-99/99/1-M/сброс на All/тумблер/бумага/100-страничный 50-51/Cancel, таблица записи (счётчик диалога, превью, PDF, футеры), жёсткие критерии (PDF = выбранные страницы; footer N абсолютный, M — весь документ), таблица трактовки расхождений и состав приложения при отклонении. Данные — `assets/acceptance/print_wrap_pages.txt` (~6 стр. на дефолте) или свой документ. Обновлены статусы A14 в аудите на чек-лист.

## 2026-12-02 — Handoff: снапшот-политика печати и остаток внешнего аудита

**Решение автора**: после старта `MakeDocument` правка документа больше не отменяет печать — печатается снапшот сеанса (клон уже приватный); до старта (flyout/preview) отмена с тостом сохраняется. `Completed(Submitted)` — teardown без cancel, job дорабатывает `Close`; системный Cancel/закрытие окна/замена документа по-прежнему останавливают job (замена — по умолчанию, открытый вопрос).

**Документ**: `docs/notes/handoff_print_snapshot_policy_2026-12-02.md` — план шагов 10–16: (10) `job_started` atomic + тик «лог без cancel» + удаление mismatch-блока из `option_handler` + T16/PLAN/аудит; (11) Cancel перед Close при ошибке paint/AddPage (flyout+direct), пустой диапазон → `E_INVALIDARG`, именованный `ERROR_PRINT_CANCELLED`; (12) ранний `add_Completed`, teardown при неудаче show, busy-replace при пустом `task`, revoke подписки на всех отказах, watchdog 2 мин только без задачи; (13) лог tid в control-plane handlers и маршалинг только по факту; (14) `ensure_layout` до 20–30 с с проверкой cancel/closed и `msg_wnd==NULL`, сверка геометрии в `MakeDocument`; (15) P3-гигиена (spans guard/retry, `LoadLibraryEx` для combase/prntvpt/dbghelp, fwrite/fclose, сообщения, preview Clear/white fill, explicit nullptr включая `FakeXpsTarget::factory_`, ветки/`<mutex>`); (16) spans в core — очередь до mac/tty. База — HEAD `7e6c975`, gate 59/59 + perf 3/3; Release/Asan — по указанию.
## 2026-12-02 — План серии: снапшот-политика и остаток аудита печати

**Документ**: `docs/notes/plan_print_snapshot_series_2026-12-02.md` — план шагов 10–15 по handoff `handoff_print_snapshot_policy_2026-12-02.md`; база HEAD `7e6c975`, gate 59/59 + perf 3/3. Очередь: (10) `job_started` + снапшот после старта `MakeDocument`, удаление mismatch-блока из `option_handler` (P1-баг: тик не отменял из-за уже выставленного `mismatch`), обновление T16/PLAN/ARCHITECTURE/design; (11) Cancel перед Close при ошибке paint/AddPage в flyout и direct, пустой диапазон → `E_INVALIDARG` до `begin`, `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)`; (12) ранний `add_Completed`, teardown при неудаче show, busy-replace при пустом `task`, revoke подписки на всех отказах после `add_PrintTaskRequested`, watchdog 2 мин только без задачи (backstop 60 мин — открытое решение автора); (13) лог tid в control-plane handlers и маршалинг только по факту; (14) `ensure_layout` до 30 с с проверкой `closed/cancel/msg_wnd`, сверка геометрии в `MakeDocument`; (15a) spans guard/retry с отделением «нет лексера» от hard-error, direct `fwrite/fclose`, preview `Clear`, явные nullptr включая `FakeXpsTarget::factory_`; (15b) `win_load_system_dll` через `GetSystemDirectoryW`+`LoadLibraryExW` для combase/prntvpt/dbghelp и импорт-аудит. Вне серии: шаг 16 (spans в core), A14/A15, mac/tty, Release/Asan по указанию. Проверки: после шага `build.bat Debug` + `test.bat fast`, в конце `gate.bat`; ручная приёмка — по сценариям handoff и чек-листу диапазонов.
## 2026-12-02 — Решения автора по плану серии печати

**Зафиксировано в плане** `docs/notes/plan_print_snapshot_series_2026-12-02.md`: (1) 60-минутный backstop включён — `kSessionBackstopMs = 60 * 60 * 1000`, teardown независимо от task/job_started; двухминутный idle остаётся только для сессии без задачи. (2) Замена документа во время job — abort остаётся (`win_print_session_abort`), снапшот-политику на замену не расширяем: так проще код, не нужно разделять жизненный цикл сессии и документа. (3) Spans API — вариант C: вместо `bool` возвращается `BrdPrintSpansResult` (`OK`/`NO_LEXER`/`ERROR`); `ERROR` логируется и печатается plain, страница не падает; `n == 0` на непустом слайсе — retry один раз, при повторе `ERROR`. Вариант с падением страницы отвергнут: спаны отвечают только за подсветку, текст не теряется.
## 2026-12-02 — Аудит плана серии печати (шаги 10–15)

**Документ**: `docs/notes/audit_plan_print_snapshot_series_2026-12-02.md`; план `docs/notes/plan_print_snapshot_series_2026-12-02.md` обновлён по 21 находке (PA1–PA21). **P1-правки**: (1) `n == 0` от `brd_lex_line_view` — нормальный plain-текст, а не сбой; retry/ERROR отменены, spans-вариант C остаётся с plain-fallback и `OK/NO_LEXER/ERROR`; (2) relayout сейчас клонирует живой `src_doc`, поэтому в шаг 10 добавлена заморозка снапшота (`ctx->snapshot` + `content_version` в `LayoutEntry`/ключе), иначе шаг 14 печатает правки после старта; (3) direct: `page_failed` сильнее успешного `Close`, частичный `--out` не пишется даже при позднем Cancel. **P2**: `job_started` ставится перед `job_begin` (не на входе), порядок MakeDocument options→relayout→page_count→ranges→empty→begin; busy/watchdog не используют `task == NULL` как мёртвую сессию; fatal только CreatePrintTask/get_Options/add_Completed/show; очередь с weak-capture и drain в teardown; `submitted` atomic; style снимается один раз; `GetPageDescription` — `JOB_PAGE_APPLICATION_DEFINED`; `ensure_layout` — hoisted future, проверка `msg_wnd`/PostMessage. **P3**: direct Seek/Read, `FakeXpsTarget::factory_` — реальный uninitialized-member, `BrdPrintMachine` — гигиена; LoadLibrary helper под `_DEBUG` для C4505, путь `third_party/darkmodelib/src/ModuleHelper.h`; лог `GetPreviewPageCollection`/очереди/таймера, MakePage rate-limit; doc-правки `win_print.h`, design §4/§7, ARCHITECTURE §13, чек-лист диапазонов; A21–A28 закреплены за шагами.
## 2026-12-02 — Шаг 10: снапшот-политика печати (A21)

**Что сделано**: в `PrintJobContext` добавлены `job_started` (`std::atomic<bool>`) и `snapshot` (первый `LayoutEntry` сеанса); `LayoutEntry` получил `version`, `build_and_publish` строит relayout'ы из `brd_print_layout_doc(ctx->snapshot->layout)`, а не из живого `src_doc`, и отвергает layout с версией != `snapshot_version`; `ensure_layout` ищет `current`/cache только с совпадающей версией. `job_started` ставится после успешного `brd_print_job_begin`; mismatch-блок из `option_handler` удалён; `print_session_tick` при правке после старта job пишет INFO «document changed during the job; printing the snapshot» и не отменяет, до старта — прежний тост + teardown. Обновлены `REQUIREMENTS` T16, `ARCHITECTURE` §13, `design_print_threading` §4, `win_print.h`, `PLAN` M8.5, аудит A21 и факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58. Ручная приёмка снапшот-политики (100 стр., правка во время MakeDocument/Close; правка+бумага до Print) — за автором, нужен запуск exe.
## 2026-12-02 — Шаг 11: усечённое задание и пустой диапазон (A22)

**Что сделано**: `MakeDocument` собирает `ranges`/`job_pages` до `brd_print_job_begin`; пустой список → WARN + `E_INVALIDARG` без begin. В цикле страниц введены `canceled`/`page_failed`: при ошибке paint/AddPage job отменяется (если teardown уже не выставил `ctx->cancel`), `page_failed` возвращает ошибку даже при успешном `Close`; неиспользованный `cl` освобождается. `win_print_direct`: `page_failed`, Cancel перед Close, `ok = SUCCEEDED(hr) && !page_failed`, при ошибке `--out` не пишется. Литерал `0x8007003F` заменён на `HRESULT_FROM_WIN32(ERROR_PRINT_CANCELLED)` в `win_d2d_print.cpp` и комментарии заголовка. Обновлены T16, чек-лист диапазонов, PLAN M8.5, аудит A22, факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58. Ручная приёмка пустого диапазона в flyout и direct-ошибки страницы — за автором.
## 2026-12-02 — Шаг 12: жизненный цикл сеанса и watchdog (A23)

**Что сделано**: `add_Completed` регистрируется сразу после `CreatePrintTask` (до options/toggles); fatal только `CreatePrintTask`/`get_Options`/`add_Completed`, optional details/toggle/media/range остаются best-effort. Добавлен `teardown_async`: UI — inline teardown, иначе weak-capture задача в `ctx->queue` + `PostMessage`, проверка результата; `print_session_teardown` имеет closed-guard, drain'ит очередь (разрешает promise) и снимает подписки через teardown. `submitted` стал `std::atomic<bool>`; task-handler вызывает `teardown_async`. Show-handler захватывает weak, проверяет `Callback.Get`/`put_Completed`, делает teardown при статусе != Completed/ошибке/`shown == FALSE`; `s_sess` ставится после подписки, `SetTimer` — только если окно живо. Busy-ветка не считает пустой `task` мёртвой сессией: живой flyout — busy, stale только `closed`/нет `show_action`. Watchdog: 2 мин idle без задачи + 60 мин backstop независимо от task. Обновлены design §7, ARCHITECTURE/PLAN M8.5, аудит A23, факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58. Ручная приёмка flyout/Cancel/повторного Ctrl+P — за автором.
## 2026-12-02 — Шаг 13: лог аффинности потоков печати (A24)

**Что сделано**: добавлен `log_tid` (`print: <what> tid=… ui=… is_ui=…`). Вызовы: `GetPreviewPageCollection`, `MakeDocument`, `Paginate`, первый `MakePage` (rate-limit), `SourceRequested`, `OptionChanged`, `Completed`, `ShowUI`, `PrintTaskRequested`, первый `kPrintDispatch`, первый `WM_TIMER`, `teardown`. Логи INFO, чтобы попасть в `bred4_dbg.log`. Обновлены аудит A24, план серии, PLAN M8.5 и факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58. Ручная проба (flyout, превью, тумблеры, Print, Cancel, закрытие окна) требует запуска `bred4.exe` и разрешения автора; решение по маршалингу — после лога.
## 2026-12-02 — Шаг 14: ensure_layout и сверка геометрии (A25)

**Что сделано**: `ensure_layout` вместо одного wait 1,5 с — цикл до 30 с с шагом 100 мс, `future` вынесен из цикла, проверяются `closed`/`cancel`, наличие `msg_wnd` и результат `PostMessage`; по таймауту — лог и NULL. `build_and_publish` после создания layout и перед публикацией проверяет `closed/cancel` под `layout_mutex`. Добавлен `dims_from_options` (`IPrintTaskOptionsCore::GetPageDescription` с `JOB_PAGE_APPLICATION_DEFINED`), используется в `Paginate` (A4-fallback) и `MakeDocument`; в `MakeDocument` при расхождении quant-key вызывается relayout из замороженного снапшота, затем перечитывается только `entry` (стиль остаётся снятым один раз), page count/ranges считаются после relayout. Обновлены аудит A25, план, PLAN M8.5, факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58. Ручная приёмка «большой документ + смена бумаги → сразу Print» — за автором.
## 2026-12-02 — Шаг 15a: spans, direct I/O, preview, мелочи (A26+A28)

**Что сделано**: `win_print_page_spans` переведён на `BrdPrintSpansResult` (`OK`/`NO_LEXER`/`ERROR`). Out-параметры проверяются до записи, `end <= start` отбрасывается, `n == 0` — нормальный plain/пустой результат, `NO_LEXER` — только `!doc->lex`, `ERROR` — NULL layout/out, page 0/out-of-range, OOM `push_span`. Call sites в `MakeDocument`/`MakePage`/direct разбирают результат: `ERROR` логируется, страница печатается plain. Direct проверяет `output->Seek`/`Read`, `--out` пишется через `win_file_write_atomic` (fs_policy запрещает прямой `_wremove`/`fwrite`; атомарная замена сама убирает temp). Layout-ошибка и пустой документ дают разные тосты. `brd_print_machine_draw_preview` делает белый `Clear`; `FakeXpsTarget::factory_` инициализирован `nullptr`; `BrdPrintMachine` — explicit nullptr; ветки `option_handler` слиты, `<mutex>` включён. Тесты `test_print_win32` обновлены: OK/NO_LEXER/ERROR, plain/tabs с лексером, NULL out-параметры. Обновлены аудит A26/A28, план, PLAN M8.5, факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58 (fs_policy поймал `_wremove` — переведено на `win_file_write_atomic`).
## 2026-12-02 — Шаг 15b: безопасная загрузка system DLL (A27)

**Что сделано**: добавлен header-only `src/platform/win32/win_dll.h` с `win_load_system_dll`: `GetSystemDirectoryW` → полный путь → `LoadLibraryExW(path, NULL, 0)` (Win7 без KB2533623, без поиска в cwd/PATH, проверка усечения `MAX_PATH`). Переведены три call site: combase (`win_print.cpp`), prntvpt (`win_d2d_print.cpp`), dbghelp (`win_log.c`, include под `_DEBUG`, чтобы Release `/WX` не дал C4505). Импорт-аудит `build/bred4.exe`: combase/runtimeobject/api-ms-win-core-winrt/documenttarget отсутствуют, `WINSPOOL.DRV` на месте, добавлен только `GetSystemDirectoryW`; `LoadLibraryExW` уже импортировался. Обновлены аудит A27, план, PLAN M8.5, факты.

**Проверки**: `build.bat Debug`; `test_print_win32` 16/16; `test.bat fast` 58/58; dumpbin import audit чист.
## 2026-12-02 — Итог серии печати: шаги 10–15b, гейт 59/59 + perf 3/3

**Сделано**: (10) замороженный снапшот (`ctx->snapshot`, relayout'ы из клона, `content_version` в `LayoutEntry`), `job_started` после `job_begin`, удалён mismatch-блок; (11) ranges/`job_pages` до `begin`, пустой диапазон → `E_INVALIDARG`, `page_failed` сильнее успешного `Close`, Cancel перед Close, `ERROR_PRINT_CANCELLED`; (12) ранний `add_Completed`, `teardown_async` (weak queue, drain), `submitted` atomic, show-failure teardown, busy не рвёт живой flyout, watchdog 2 мин без задачи + 60 мин backstop; (13) `log_tid` в control-plane/data/queue/timer/teardown; (14) `ensure_layout` 30 с с проверкой `closed/cancel/msg_wnd`/`PostMessage`, `dims_from_options` + relayout в `MakeDocument`, стиль один раз; (15a) `BrdPrintSpansResult` (`n == 0` = OK, plain fallback), direct `Seek`/`Read` + `win_file_write_atomic`, preview `Clear(white)`, `FakeXpsTarget::factory_ = nullptr`; (15b) `win_load_system_dll` по полному system32-пути для combase/prntvpt/dbghelp. Документация: T16, ARCHITECTURE §13, design §4/§7, `win_print.h`, PLAN M8.5, аудит A21–A28, план серии.

**Проверки**: финальный `gate.bat` — 59/59 + perf 3/3; `test_print_win32` 16/16 (spans OK/NO_LEXER/ERROR, plain/tabs, NULL out); dumpbin import audit чист. **Остаток**: ручные пробы (снапшот-политика, flyout/watchdog, tid-проба A24, большой документ + бумага, direct-ошибка страницы, чек-лист диапазонов) — только с разрешения автора на запуск exe; Release/Asan — по указанию.
## 2026-12-02 — GUI-проверка печати (computer use)

**Снапшот-политика — ПРОЙДЕНО.** 8000-строчный тест (187 стр. A4), Ctrl+P → Microsoft Print to PDF; после Save в редактор введён `EDITDURINGJOB` во время `MakeDocument`/`Close`. PDF: 187 страниц, маркера нет; лог: `document changed during the job; printing the snapshot`, `task completion 3` (`Submitted`), тоста нет.

**Жизненный цикл — ПРОЙДЕНО.** Flyout закрыт Cancel без печати → `task completion 1` (`Canceled`) + teardown; повторный Ctrl+P сразу открыл новый flyout (без `session already active`).

**Tid-проба A24 — ПРОЙДЕНО.** Control-plane (`PrintTaskRequested`, `SourceRequested`, `OptionChanged`, `Completed`, `ShowUI`, dispatch/timer/teardown) — UI (`is_ui=1`); data (`GetPreviewPageCollection`, `Paginate`, `MakePage`, `MakeDocument`) — поток пула (`is_ui=0`). Маршалинг не нужен; `teardown_async` остаётся страховкой.

**Бумага/relayout (A25) — ПРОЙДЕНО.** На 187-стр. документе снят «Let the app change my printing preferences», выбран Legal: preview пересчитался на 154 страницы, PDF — 154 страницы 612×1008 pt (Legal), `relayout wait timed out` в логе нет. Для диагностики добавлен DEBUG-лог `print: options page … imageable …` в `dims_from_options`.

**Direct `--out` — ПРОЙДЕНО.** `bred4 --print … --printer "Microsoft Print to PDF" --out …`: exit 0, PDF 4 страницы Letter, `out=52025`, запись через `win_file_write_atomic`.

**Остаток**: pre-start тост/отмена (в GUI недостижим: flyout модальный), системный Cancel во время job, 2-мин idle/60-мин backstop, чек-лист диапазонов, Release/Asan — по указанию автора. Приложение закрыто по PID, `flo exit: 0`.
## 2026-12-03 — Release-гейт и полный Asan после этапа печати

**Сделано**: закрытие этапа M8.5 во всех конфигурациях. `gate.bat release`: Debug-гейт 59/59 + perf 3/3, Release-сборка под `/WX` чистая (только vendored C4028 из `tests/ubench.h`), Release-набор 59/59 + perf 3/3. `build.bat DebugAsan` (тот же C4028), затем `test.bat full Asan` — 59/59 (fast 58, slow `test_brd_doc_stress` 19.3 с); ASan-репортов нет, известный флейк `sample_minified_h_scroll_frames` не проявился.

**Документация**: PLAN M8.5 — Release/Asan отмечены пройденными; в фактах Windows обновлён остаток печати (ручная приёмка: диапазоны, системный Cancel, watchdog, физический принтер).

**Проверки**: оба гейта exit 0; логи — `temp/gate_release.log`, `temp/build_asan.log`, `temp/test_asan.log` (каталог в `.gitignore`).
## 2026-12-03 — План mac-слайса печати

**Сделано**: написан `docs/notes/plan_print_mac_2026-12-03.md` — вход для mac-машины. Цель/границы: `NSPrintOperation` + `NSPrintPanel`, CoreText-painter поверх общего глифового движка, B&W/Page numbers, системные бумага/ориентация/диапазон, «Save as PDF»; без CLI-печати, выделения, номеров строк, Page Setup и tty. Решения: (1) перенос `BrdPrintSpanStyle`/`win_print_page_spans` из win в core `brd_print_spans.{h,c}` отдельным win-коммитом (дублировать сбор спанов в Swift нельзя; span-кейсы уходят в core-тест и попадают под Asan); (2) общий `CoreTextGrid`-хелпер, выделенный из `RowPainter` — один глифовый источник экрана и печати, `test_render_mac` как регресс; (3) геометрия из `NSPrintInfo.paperSize`/`imageablePageBounds` в пунктах (`GridMetrics` при scale 1), `columns = floor(imgW/cellW)`, `rows_per_page = floor((imgH−lineH−8)/lineH)`, footer-полоса резервируется всегда; (4) `PrintView` с `knowsPageRange`/`rectForPage`/`currentPage`, layout строится после финальной геометрии панели и кэшируется по `(paper, imageable, orientation)`; (5) модальность AppKit снимает win-threading (нет marshal/watchdog/teardown-дверей); (6) File → Print… (⌘P) после Save As, accessory B&W/номера, `[print]`-ключи в `SettingsStore`, пункт выключен без текста. Этапы: M0 проба (imageable/orientation, порядок панели и пагинации, pageRange 1-based, контекст draw, accessory, PDF, тайминги) → M1 core lift на Windows → M2 painter → M3 frontend → M4 диапазоны/края → M5 гейты (Debug/Release/Asan/strict perf) → M6 ручная приёмка. Тесты — `tests/test_print_mac.swift` (геометрия, пагинация, пиксели, mono/color, снапшот, view-контракт, настройки) + span-кейсы в `test_brd_print`; риски и открытые вопросы — в плане.

**Проверки**: план сверен с фактическим mac-кодом (`AppController.buildMenu`/`validateMenuItem`, `SettingsStore`, `RowPainter`/`GridMetrics`/`RowSource`, `MacSession`, y-up flip в `EditView.draw`, `BRED4_MAC_TEST_SOURCES`) и win-прецедентом (`win_print.cpp`, `win_d2d_print.cpp`, `win_print_spans.c`); PLAN M8.5 и ARCHITECTURE §13 получили ссылку на план.
## 2026-12-03 — Репозиторий переведён в public; чистка сторонних ассетов

**Сделано**: из tip убраны сторонние тексты, которые нельзя публиковать: `VIRLIST.TXT` (описание вирусов Dr.Web 3.15), `KOI8.TXT` (AIDSTEST) и `B_RTF.TXT` (описание RTF, не использовалось). Оригиналы скопированы в `local-assets/encodings/` (gitignored по правилу `.gitignore:45`, в истории git остаются — решение автора). Взамен: `assets/encodings/KOI8.TXT` — синтетический KOI8-R (~128 КБ), `assets/encodings/mixed_eol.txt` — UTF-8 с CRLF/LF/CR; генератор — `tools/gen_encoding_samples.py` (детерминированный, без сторонних текстов). Ссылки обновлены в `docs/notes/acceptance_m5.md`, `handoff_acceptance_m5_continue.md`, `assets/README.md`; политика зафиксирована в `docs/third_party.md` («Тестовые ассеты кодировок»). `PSEWDO1.TXT`/`Codepages.txt` оставлены: ASCII-art и таблица кодов — используются тестами, риск низкий.

**Проверки**: `build.bat Debug` чисто; `test_brd_detect` 28/28 (включая KOI8 на синтетике); `test.bat fast` 58/58 (20.4 с); коммит `6a0e1ed`, запушен.

**Публикация**: `gh repo edit Klug76/bred4 --visibility public --accept-visibility-change-consequences` — репозиторий PUBLIC (`isPrivate=false`, анонимный API видит). На момент перехода форков 0. GitHub автоматически включил secret scanning и push protection (оба `enabled`); non-provider patterns и validity checks оставлены по умолчанию выключенными. До публикации проверены: секретов в текущем дереве и в 851 коммите истории нет; workflows manual/tag-only, без `secrets` и `pull_request_target`; размер 124 MB, крупнейший объект 15.3 MB. Личный email автора в истории остаётся (выбранный вариант — без filter-repo). `local-assets/` в git не попадает; на mac-копии сторонние образцы доступны из истории.
## 2026-12-03 — Аудит плана mac-печати разобран, план ред. 2

**Сделано**: проверил `audit_print_mac_2026-12-03.md` по SDK-заголовкам AppKit (10.15 SDK) и коду. Подтверждено: `NSPrintPanelShowsPreview` (`1<<17`) — preview в панели существует, `draw` может идти до OK; `runOperationModalForWindow:delegate:didRunSelector:contextInfo:` возвращает void (async sheet), teardown только в callback/RAII; `NSPrintInfo` даёт margins/centering/pagination/`scalingFactor`, `imageablePageBounds` без scaling; `NSPrintPanelAccessorizing` (`localizedSummaryItems` обязателен, `keyPathsForValuesAffectingPreview` — для preview); page-range — `NSPrintFirstPage`/`NSPrintLastPage` (1-based) и `NSPrintJobSavingURL` для headless PDF; в `brd_print.c` `page_count = ceil(rows/rpp)` без трима, а `brd_doc_has_text` истинен для документа из одних EOL → `page_count == 0` после успешного create возможен. План переписан (ред. 2): preview и вызовы до OK; async sheet + RAII `PrintJob`; stripe-модель `rectForPage`; win-схема снапшота (первый layout до панели, relayout из клона, version check); LRU(3); safe-конверсия (`isFinite`/кламп до каста, `minY/maxY`); метрики на масштабе s=4 с `ctx.scaleBy(1/s)`, footer-gap 6 pt; цвет стиля только через `RowPainter.syntaxColor` (style−2); accessory через `NSPrintPanelAccessorizing`; e2e PDF-тест (`.save` + PDFKit); `mac_vmem`; открытый вопрос — трим пустых хвостовых страниц (меняет win, нужно решение автора). В план добавлен §10 — таблица ответов на аудит (принято/уточнено).

**Проверки**: изменения только в документации, код win/mac не менялся; аудит закоммичен рядом с планом.
## 2026-12-03 — M1 mac-плана: spans печати перенесены в core

**Сделано**: `BrdPrintSpanStyle`, `BrdPrintSpansResult` и сборщик спанов перенесены из `src/platform/win32/win_print_spans.{h,c}` в `src/core/brd_print_spans.{h,c}` (функция `brd_print_page_spans`; win-файлы удалены). `win_d2d_print.h` включает core-заголовок и больше не дублирует struct/enum; `win_print.cpp` (3 call sites) и `test_print_win32` переведены на новое имя; чистый span-кейс переехал в `test_brd_print/PageSpansFromLex` (core, 17 кейсов), в win-тесте остался только wrapped-row paint. CMake: `brd_print_spans.c` в `bred4_core`, `bred4_print_objs` — только `win_d2d_print.cpp`. Mac bridging-umbrella получил `brd_print.h`/`brd_print_spans.h`. Обновлены ARCHITECTURE §13, PLAN M8.5, план mac (M1 — сделано), факты Windows. Трим пустых хвостовых страниц не делался — ждёт решения автора (§9.1 плана).

**Проверки**: `build.bat Debug`; `test_brd_print` 17/17; `test_print_win32` 15/15; `test.bat fast` 58/58; `build.bat DebugAsan` и `test_brd_print` под ASan — 17/17, репортов нет.
## 2026-12-03 — Трим пустых хвостовых страниц печати

**Сделано**: по решению автора `brd_print_page_count` больше не чистый ceil: вычитаются хвостовые страницы, все ряды которых — пустые строки (пустая строка = ровно один визуальный ряд, поэтому хвост считается по длинам строк клона, без обхода wrap). Частичная страница с контентом остаётся. Контракт обновлён в `brd_print.h`; поведение общее для win/mac, правка только в core. Тесты: `TrailingEmptyRowDropsBlankPage` (a,b,c + EOL при rpp=3 → 1 страница), `TrailingEmptyRowsKeepPartialPage` (a,b,c,d + EOL при rpp=3 → 2 страницы, пустая строка на второй), `TrailingEmptyPagesDropped` (2 строки + 4 пустые при rpp=2 → 1 страница). Обновлены PLAN M8.5, ARCHITECTURE §13, план mac (§3.9/§9.1 закрыты), факты Windows.

**Проверки**: `build.bat Debug`; `test_brd_print` 20/20; `test_print_win32` 15/15; `test.bat fast` 58/58; `build.bat DebugAsan` и `test_brd_print` под ASan — 20/20, репортов нет.

## 2026-12-03 — Privacy policy для заявки SignPath

**Сделано**: добавлен `PRIVACY.md` (EN) — приложение не собирает и не передаёт данные, нет телеметрии и сетевых запросов, настройки/MRU/история поиска/сессия/recovery лежат локально (`%LOCALAPPDATA%\Bred4` на Windows), файлы и клипборд — только по действию пользователя; контакт — GitHub Issues. URL для формы: `https://github.com/Klug76/bred4/blob/main/PRIVACY.md`. **Download URL**: `https://github.com/Klug76/bred4/releases` — релизов и тегов в репозитории пока нет, поэтому прямая ссылка `releases/latest/download/...` была бы 404; после первого подписанного релиза её можно поставить.

**Проверки**: сетевых API (`WinHttp`/`WinInet`/`socket`/`curl`) и телеметрии в `src` нет; `CreateProcessW` — только локальный recovery-спавн; URL в `win_session.c` — фильтр `$schema`, сеть намеренно не фетчится. Форма SignPath заполняется, подпись ещё не настроена.

## 2026-12-03 — win-гейт после F6: сломанный include

**Проблема**: коммит `8f409b1` перенёс glyph-policy из `src/platform/win32/render/win_edit_glyphs.{h,c}` в `src/core/brd_glyphs.{h,c}`, но в `win_edit_renderer_d2d.c` остался include `"brd_glyphs.h"` без префикса `core/`; win-сборка падала C1083 на этом файле. Mac-гейт этого не видел — win-renderer там не компилируется, а аудит плана прямо оставлял win-гейт на после мержа.

**Сделано**: include заменён на `"core/brd_glyphs.h"` (b0bf096). Из закомментированных path-фильтров `.github/workflows/macos-core.yml` убраны две мёртвые строки со старым путём — `src/core/**` их уже покрывает (35957b0). Прочие ссылки на старый путь — исторические (`tests/test_edit_replay_data.c`, docs/notes, memo-логи) — не трогались.

**Проверки**: `build.bat Debug`; затем `gate.bat` — Debug 59/59, perf 3/3; `test_render_glyphs`, `test_print_win32`, `test_brd_print`, `core_pure` зелёные. Из handoff не закрыты ручные GUI-сценарии (правка→смена бумаги, дальняя страница с блочным комментарием) и реальный принтер Q10 — требуют запуска exe с разрешения автора.

## 2026-12-03 — ручная приёмка win-печати (handoff F6/Q6)

**Сценарий 1 (правка → смена бумаги/orientation).** `edit-before-print.txt` (40 строк): правка внесена (title `*`, Save/Undo enabled), затем Ctrl+P. В диалоге печати (UWP `PrintDialog.exe`, окно `ApplicationFrameWindow` под explorer — CUA его не захватывает) смена Orientation Portrait → Landscape перестроила preview: было 1/1, стало 1/2, страница расширилась. В логе `print: OptionChanged` → `Paginate` → `options page 1056.0x816.0`; ошибок и NULL layout нет.

**Сценарий 2 (дальняя страница с блочным комментарием).** `far-page-lex.c` — 3500 строк, `/*` с первой строки, `*/` на 3401. Preview: страница 1/88 с зелёным комментарием; переход Next page до 60/88 — строки 2561+ (внутри комментария) зелёные, warm-up сработал; возврат на 1/88 — цвет на месте. Лог без ошибок.

**Особенность инструментов.** CUA не может захватить UWP-диалоги печати и нативный Open (`#32770`): `getAXState`/capture даёт `invalid_target`, хотя keyboard-ввод через explorer-привязку доходит. Для таких окон обзор делался скриншотом всего экрана (PowerShell + System.Drawing), ввод — только клавиатурой CUA (Tab/Return/стрелки/Alt+Down).

**Завершение.** Приложение закрыто по PID (`taskkill //PID`, без `/F`), `flo exit: 0 live blocks, 0 bytes`. Q10 на реальном принтере (ColorSwitch, media list, hardware margins, landscape) остаётся — нет оборудования.

## 2026-12-03 — Краш Release на Win7: ABI std::mutex и ReleaseStatic

**Симптом**: WER APPCRASH на Win7 SP1 — модуль MSVCP140.dll 14.10.25008.0, код c0000005, смещение 0x18644, AV read at 0; в `bred4_dbg.log` три раза `=== CRASH: code 0xC0000005` + `AV: read at address 0000000000000000`. PE timestamp приложения 6b1072b7 совпал с `build\Release\bred4.exe` от 02.12 23:34 — упал именно этот Release, не DebugStatic.

**Причина**: с VS 2022 17.10 (тулсет 14.40) STL делает `std::mutex`/`condition_variable` constexpr-конструируемыми: объект инициализируется прямо в хедере (`_Mtx_storage._Critical_section = {}`, `_Thread_id = -1`, `_Count = 0`), а `_Mtx_init_in_situ`/`_Cnd_init_in_situ` больше не вызываются. Старый msvcp140 (≤ 14.39) в `_Mtx_lock`/`_Cnd_*` идёт через vptr, который новый хедер оставляет NULL → AV read at 0 в msvcp140. В bred4 первый `std::mutex::lock` на старте — `brd_dw_factory_create` (`s_dw_mutex` в `win_d2d_wrap.cpp`), поэтому падение выглядело как краш при запуске. Официально redist должен быть не старее тулсета, а VC++ redist v14 из VS 2026 поддерживает только Windows 10/11 — на Win7 подходящего нового рантайма нет.

**Доказательство**: изолированный пробник в `%TEMP%\mtx_probe` (`std::mutex::lock`) собран 14.51 /MD: с System32-рантаймом работает, с app-local msvcp140 14.16 падает точно так же (`MSVCP140!Cnd_wait+0x140`, `mov rax,[rax]`, rax=0). С `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` тот же пробник с 14.16 печатает `locked ok`.

**Правки**: в CMake для MSVC — глобальный `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR` (возвращает in-situ init, совместимость с рантаймами 14.00+) и новая конфигурация `ReleaseStatic` (static CRT + Release-флаги, каталог `build\ReleaseStatic`) — самодостаточная поставляемая сборка для Win7/чистых машин; `test.bat` получил mapping `ReleaseStatic`; README/README_RU — список конфигураций и назначение ReleaseStatic.

**Проверки**: `build.bat Debug` + `test.bat fast` 58/58; `build.bat ReleaseStatic` + `test.bat full ReleaseStatic` 59/59 (включая slow); `build.bat Release` + `test.bat fast Release` 58/58; Release-импорты msvcp140 теперь содержат `_Mtx_init_in_situ`/`_Cnd_init_in_situ`; `test_render_win32` 69/69 и `test_print_win32` 15/15 в Release с app-local msvcp140 14.16; `dumpbin /dependents` ReleaseStatic — без msvcp/vcruntime/api-ms-win, импорт-аудит Win8+/Win10+-API чист (`GetTickCount64` — Vista+).

**Осталось**: прогон на Win7-VM за автором — `build\ReleaseStatic\bred4.exe` (+ `assets\`) должен запуститься без краха; альтернатива — `build\Release\bred4.exe` с уже установленным старым redist.

## 2026-12-03 — Win7 принята, релиз отдаёт один self-contained ассет

**Приёмка**: автор проверил `ReleaseStatic` на Win7 SP1 — приложение работает, `flo exit: 0` (0 leaks). Значит static CRT из тулсета 14.51 на Win7 живой, отдельный старый тулсет не нужен.

**Релиз**: вопрос «как тестеру понять, что для Win7 нужен именно этот файл» решён отменой выбора — `release.yml` теперь собирает `ReleaseStatic` (multi-config VS-генератор, `ReleaseStatic` добавлен в `CMAKE_CONFIGURATION_TYPES`) и публикует единственный Windows-ассет `bred4-<version>-windows-x64.exe`; тесты в workflow идут с `-C ReleaseStatic`. Тело релиза начинается строкой «Windows 7 SP1 and later; no Visual C++ Redistributable is needed» (при `generate_release_notes: true` GitHub дописывает авто-заметки после него). Версия берётся из тега (`v*` → без `v`) или из `workflow_dispatch`-входа, как в `macos-release.yml`. В README/README_RU добавлен раздел «Download/Загрузка» с требованиями.

**Проверки**: `cmake -G "Visual Studio 18 2026" -A x64` + `--config ReleaseStatic --target bred4` — собирается (`build\vs\ReleaseStatic\bred4.exe`), т.е. CI-путь MSBuild валиден; локальные Debug/Release/ReleaseStatic наборы зелёные (58/58, 58/58, 59/59).

## 2026-12-03 — Релиз 0.2.0: единая версия и первый тег беты

**Версия**: единый источник — `project(bred4 VERSION 0.2.0)` в CMake; Windows получает `BRED4_PRODUCT_VERSION` compile-definition, `APP_VERSION` в `win_main_internal.h` — wide-stringize (fallback `L"dev"` для тестовых TU), заголовок `NoName - Bred4 0.2.0`, About — `Version 0.2.0`. Добавлен `VERSIONINFO` в `res/bred4.rc` (FileVersion/ProductVersion 0.2.0, ProductName/OriginalFilename): шаблон `res/bred4_version.h.in` → `${CMAKE_CURRENT_BINARY_DIR}/bred4_version.h`. macOS/tty берут `BRED4_APP_VERSION` = `${PROJECT_VERSION}`; tag-override — cache `BRED4_APP_VERSION_OVERRIDE` (его передаёт `macos-release.yml`). Старый cache-дефолт `BRED4_APP_VERSION` убран, поэтому существующие `build\*` не застревают на 0.1.0.

**Релиз**: `release.yml` — заголовок `Bred4 <version>`, `prerelease: true` для 0.x, тело на английском (first public beta, Windows 7 SP1+ self-contained без redist, печать Win10 1803+, предупреждение о нестабильных форматах, ссылка на Issues); auto-generated notes отключены (на первом теге вывалилась бы вся история); добавлен guard — для tag-запусков версия тега сверяется с `PROJECT_VERSION` из CMakeLists. macOS остаётся только Actions-артефактом (в Releases не попадает), Linux не тронут. README/README_RU: Status → публичная бета, в Download — ограничение печати.

**Проверки**: `build.bat Debug` + `test.bat fast` — 58/58; `build.bat ReleaseStatic` + `test.bat full ReleaseStatic` — 59/59; VS-генератор (`--config ReleaseStatic`) собирается (RC/`configure_file` путь тот же, что в CI). `VersionInfo` собранного exe: FileVersion/ProductVersion `0.2.0`, строки `NoName - Bred4 0.2.0` и `Version 0.2.0` в бинаре. Тег `v0.2.0` и прогон CI/релиз — после push.

**Осталось**: прогон `ReleaseStatic` 0.2.0 на Win7 VM за автором; проверка опубликованного релиза (title/prerelease/body, единственный ассет, macOS — только артефакт).

## 2026-12-04 — Релиз v0.2.0 опубликован

**Что вышло**: GitHub Release `Bred4 0.2.0` (prerelease) — единственный ассет `bred4-0.2.0-windows-x64.exe` (5.88 МБ); тело содержит версию, «first public beta», требования Windows 7 SP1+/self-contained без redist, ограничение печати (Win10 1803+, на Win7 пункты Print неактивны) и предупреждение о нестабильных форматах. URL: `https://github.com/Klug76/bred4/releases/tag/v0.2.0`.

**Проверки**: Windows-workflow `Release` (47190669895) — success за 2m42s (tag-guard версии прошёл, `ReleaseStatic` собран, core/policy-тесты зелёные); скачанный с релиза exe — FileVersion/ProductVersion 0.2.0, FileDescription «Bred4 text editor». macOS-run (47190669762) стоит в очереди и публикует только Actions-артефакт — в релизе macOS-файлов нет; Linux по тегу не запускался.

**Осталось**: прогон автором 0.2.0 на Win7 VM и раздача тестерам.

## 2026-12-04 — Витрина репозитория под бету

**Сделано**: у репозитория задано описание («A from-scratch Windows text editor — a Notepad replacement. Windows 7+, one self-contained exe, no telemetry»), homepage на страницу релизов и topics `text-editor, notepad, win32, direct2d, windows, windows-7, c, desktop-app, syntax-highlighting, unicode`; включены Discussions (`has_discussions=true`). Добавлены `.github/ISSUE_TEMPLATE/beta_feedback.yml` (форма: версия Bred4, версия Windows, область, шаги, лог/скриншоты, чек-лист) и `config.yml` со ссылками на Discussions и последний релиз; в README/README_RU в Status добавлены ссылки на Issues/Discussions. Коммит `ee102a2`, запушен.

**Осталось**: hero-скриншот и GIF от автора — сохранить как `docs/images/bred4-beta.gif` (GIF: 800 px, 12–15 fps, 8–12 с, ≤8 МБ) и PNG-скриншот; после появления файлов добавить изображение в начало README. В заголовке окна на скриншоте не должно быть локального пути (`e:\cpp\work\bred4\...`) — лучше открыть нейтральный файл вроде `C:\Users\Public\demo.cpp`.

## 2026-12-04 — Скриншоты и hero-изображение в README

**Ассеты**: `docs/images/bred4-beta.gif` (904×773, 251 кадр, ~1.0 МБ) и `docs/images/bred4-beta.png` (986×693, 82 КБ) — от автора, тёмная тема, реальный C++-код с подсветкой, в заголовке без локального пути. GIF вставлен hero-изображением в начало `README.md` и `README_RU.md`; PNG добавлен в тело релиза v0.2.0 и в шаблон тела `release.yml` (raw.githubusercontent.com, абсолютный URL). `bred4-beta0.2.mp4` (0.53 МБ) в репозиторий не коммитится — он для загрузки в Reddit/Discord нативно. Старый скриншот в репозиторий никогда не попадал, удалять было нечего.

**Проверки**: raw-URL PNG отдаёт 200 (83 996 байт); в git только эти два изображения; коммит `6ac0382`, запушен; тело релиза обновлено через `gh release edit` и содержит картинку.
## 2026-12-04 — SystemVerilog, Tcl, Surfer и диагностика

**Языки**: добавлены SystemVerilog (`sv/svh/v/vh`), Tcl (`tcl/tk/tm`, shebang `tclsh/wish`) и Surfer Script (`sucl/scr`, head-sniff по `variable_add`/`scope_select`/`item_focus`/`load_file`/`run_command_file`). SystemVerilog и Tcl — полноценные A+B: вендорены `systemverilog/systemverilog.tmLanguage.json` и `tcl/tcl.tmLanguage.json` из `mshr-h/vscode-verilog-hdl-support` (MIT, commit `0d80d252`), upstream-лицензии eirikpre и Digital-IDE лежат рядом. В SV-грамматике scope compiler-директив заменён `string.regexp.systemverilog` → `keyword.control.preprocessor.systemverilog` (иначе `` `include ``/`` `ifdef `` красились как строки), в Tcl открывающая `[` получила `(?<!\\)` (иначе `\[` в именах сигналов считался command substitution). Обе правки записаны в `conversion` манифеста, `source_sha256` хранит исходник. Surfer — B-тир на существующем CONF-сканере: первое слово KEYWORD, `#` комментарий, `;` разделитель, аргументы plain; отдельный сканер не понадобился. Итог: A-языков 30, B — 40; `gen_lex_vm.py --all --check`, `gen_lang_table.py --check`, `gen_lex_tables.py --check` зелёные.

**Keyword-пары**: `BrdLangBracketPair.comment_delim` переименован в `flags`, добавлен `BRD_BRACKET_PAIR_WORD`; `brd_bracket.c` проверяет границы идентификатора (`[A-Za-z0-9_$]`) при поиске литерала и в forward/backward-скане. В langdefs SystemVerilog получил 29 пар: символы + `module/endmodule`, `macromodule/endmodule`, `begin/end`, `case*/endcase`, `fork/join*`, `function/endfunction`, `generate/endgenerate`, `class/endclass` и т.д. Курсор внутри закрывающего литерала (`endmodule`, `endfunction`) корректно матчится назад; `module` внутри `module_x`/`endmodule` не считается открывающим.

**Диагностика**: `BRD_DIAG_SYSTEMVERILOG` (`brd_diag_sv.c`) — баланс блоков (`module`, `begin`, `case/casex/casez/randcase`, `generate`, `fork` с `join/join_any/join_none`), скобок `()[]{}`, блочных комментариев и строк; preprocessor-строки (включая `\`-продолжения) и escaped identifiers пропускаются. `BRD_DIAG_TCL` (`brd_diag_tcl.c`) — braced words, command substitutions и quoted words с учётом Tcl-правил старта слова, комментариев `#` в начале команды и `\`-экранирования. Оба валидатора умеют чекпоинты (80 кадров в blob ≤1024 Б), `state_clean` отключает снапшот в середине токена; мега-строчный бюджет 1 байт даёт те же спаны, что 4 КиБ. Коды и сообщения добавлены в `brd_diag_message`; mapping есть в win/tty/mac. Валидатор SV после первого прогона ловил разрыв идентификаторов между чанками — добавлены carry-буфер идентификатора, `pending_slash` и `pp_check`; без этого budget-1 терял спаны.

**Тесты**: синтетические `tests/assets/lex_a/src/corpus/systemverilog.sv` и `tcl.tcl` (примеры из `lex_probe1` в репозиторий не добавлялись), oracle снят `vscode-textmate` через локальный VS Code, gold пересобран. Golden: systemverilog 100.00/100.0, tcl 100.00/100.0; фикстур 32, кейсов 67. Добавлены тесты `test_brd_lex` (детект, sniff, B-тир SV/Tcl/Surfer), `test_brd_bracket` (keyword-пары и границы), `test_brd_diag` (valid/errors/budget для SV и Tcl), `test_brd_lex_a_tables`. Гейт: 59/59 blocking + 3/3 perf.

**Окружение**: VS Code на этой машине установлен в версионную подпапку (`.../Microsoft VS Code/661626d0e7/resources/app`), поэтому `gen_lex_a_oracle.js` требует `BRED4_VSCODE_APP=.../661626d0e7` и запуска корневого `Code.exe`; заметка добавлена в `tests/assets/lex_a/README.md`.

**Коммит**: `149e7c6`, запушен в main. Docs обновлены: README/README_RU (около 40 языков, диагностика), ARCHITECTURE §12 (30/40, keyword-флаги, SV/Tcl-валидаторы, 67/67), PLAN/REQUIREMENTS, `third_party.md`, `tests/assets/lex_a/README.md`, `memo/facts-common.md`.

## 2026-12-04 — Тоггл wrap сохраняет off-screen каретку

**Причина**: `brd_edit_set_wrap` в конце безусловно звал `ensure_caret_visible`, а `win_edit_set_wrap` повторял reveal с reveal-шириной. Включение переноса по словам (Alt+Z) при каретке, уведённой скроллом, возвращало вид к каретке; ресайз и зум уже следовали политике «не раскрывать off-screen каретку» через `caret_in_viewport` до смены метрик.

**Что сделано**: core сэмплирует `brd_edit_caret_in_viewport` до перекладки и раскрывает каретку только если она была в кадре; win сэмплирует `caret_in_viewport` до `brd_edit_set_wrap` и повторяет reveal (floor+1) только при этом условии; mac `setWordWrap` делает `caretInViewport` до тоггла, при отсутствии reveal — `syncWrap` + `clampScroll` вместо `finishCaret`; tty получает поведение из core. Контракт записан в `brd_edit_state.h`; ARCHITECTURE §wrap: ресайз и тоггл не раскрывают ушедшую из вида каретку, видимая раскрывается.

**Тесты**: `EditState.SetWrapKeepsOffscreenCaretParked` (core: v_scroll=5, вкл/выкл wrap сохраняет верхнюю строку 5 и off-screen каретку) и `Edit.WrapToggleKeepsOffscreenCaretParked` (Win32: DOC_END, 5×PageUp, вкл/выкл wrap сохраняет top line и v_scroll). Оба падают на старом коде, зелены с правкой. `test.bat fast` 58/58; `gate.bat` 59/59 + perf 3/3; Release/Asan не запускались, mac-правка на этой машине не собиралась.

**Коммит**: `5d13c24`, запушен в main.

## 2026-12-04 — Ensure visible только для каретки на экране

**Причина**: возврат фокуса в панель (`WM_SETFOCUS`) безусловно звал `ensure_caret_visible`. Поэтому закрытие Settings/диалога или возврат с тулбар-дропдауна (в т.ч. после переключения подсветки) возвращало вид к каретке, которую пользователь увёл скроллом. Аудит остальных вызовов нашёл ещё безусловные reveal: гуттер (`set_line_numbers`), DPI, tab size, max-cells publish и core `set_vspace`.

**Что сделано**: в `EditState` добавлен `focus_reveal` — видимость каретки в момент потери фокуса; `edit_gain_focus` раскрывает каретку только при нём (F6-сценарий с кареткой, уведённой правками соседа, сохраняется), на mac аналогичный `revealCaretOnFocus`. `win_edit_set_line_numbers`/`set_dpi`/`set_tab_size` сэмплируют `caret_in_viewport` до перестройки; `BRED4WM_SCAN_PUBLISHED` восстанавливает только каретку с видимым вертикальным рядом (`caret_row_in_viewport` — горизонтальное восстановление mega-paste сохранено); `brd_edit_set_vspace` раскрывает только видимую каретку. Оставлены обоснованные пути: движение/правка каретки, F6 при видимой на момент потери фокуса каретке, restore view (MRU/recovery/reload), wrapped copy-view handover. Политика записана в ARCHITECTURE §wrap.

**Тесты**: `Edit.FocusReturnKeepsOffscreenCaretParked` (проверено: падает на старом безусловном ensure), `LineNumbersToggleKeepsOffscreenCaretParked`, `MetricsChangesKeepOffscreenCaretParked`, `ScanPublishKeepsOffscreenCaretParked`, `EditState.VspaceToggleKeepsOffscreenCaretParked`; существующие `SplitKeyboardFocusRevealsPulledCaret`, `SetDpiRevealsFocusedCaretAtBottomEdge`, `SplitPasteMegaClipRevealsWhenMeasured` подтверждают сохранение нужных reveal-путей. `test.bat fast` 58/58, `gate.bat` 59/59 + perf 3/3; mac-правка на этой машине не собиралась.

**Коммит**: `84baaf3`, запушен в main.
## 2026-12-04 — Релиз 0.2.1: фиксы каретки и EDA-языки

**Что вошло**: тег `v0.2.1` на `ab1d700` (`Release 0.2.1: caret fixes and EDA languages`) охватывает всё после `v0.2.0`: EDA-языки и диагностика (`149e7c6`), wrap-фикс (`5d13c247`), reveal-фикс (`84baaf3`). Версия поднята в единственном источнике — `project(bred4 VERSION 0.2.1)`; из неё обновились RC/`VERSIONINFO`, title/About и macOS bundle. Отдельного `CHANGELOG.md` в проекте нет и не заводили: тело GitHub Release + этот журнал.

**Release notes**: `.github/workflows/release.yml` — тело переписано с «first public beta» на «beta update» с блоком «In this build»: добавленные SystemVerilog/Verilog, Tcl, Surfer Script и структурная диагностика SV/Tcl; фикс каретки, которая после закрытия диалога/возврата фокуса, wrap/line-number/DPI/tab-size/scan publish прыгала к off-screen позиции. Requirements/Printing/beta-предупреждение сохранены; auto-generated notes по-прежнему выключены. README/README_RU alt-текст hero приведён к `Bred4 beta`; issue-template пример версии — `0.2.1`; факт «Версия и релиз» в `memo/facts-windows.md` обновлён.

**Проверки**: `gate.bat release` — Debug 59/59 + perf 3/3, Release 59/59 + perf 3/3; отдельно `build.bat ReleaseStatic` + `test.bat full ReleaseStatic` — 59/59. `VersionInfo` локального `build/ReleaseStatic/bred4.exe`: FileVersion/ProductVersion `0.2.1`, FileDescription «Bred4 text editor». Приложение не запускалось.

**CI и публикация**: Windows `Release` run `47208194581` — success за 2m2s (tag-guard версии прошёл, ReleaseStatic собран, core/policy-тесты зелёные), GitHub Release `Bred4 0.2.1` (prerelease) с единственным ассетом `bred4-0.2.1-windows-x64.exe` (5 929 984 байт); скачанный ассет — FileVersion/ProductVersion `0.2.1`, FileDescription «Bred4 text editor». URL: `https://github.com/Klug76/bred4/releases/tag/v0.2.1`. macOS run `47208194532` — success за 2m2s, только Actions-артефакт `bred4-0.2.1-macos` (4 990 592 байт), в Releases не публикуется.

**Осталось**: ручная приёмка 0.2.1 на Win7 VM и раздача тестерам — за автором.
## 2026-12-04 — Скриншот убран из 0.2.1 и шаблона релиза

**Причина**: на странице Releases скриншот дублировал hero-изображение README и выглядел лишним; для 0.2.1 и будущих релизов решили его не показывать.

**Сделано**: из inline-тела `.github/workflows/release.yml` удалена строка `![Bred4 screenshot](.../bred4-beta.png)` — будущие тег-релизы будут без картинки. У уже опубликованного `v0.2.1` тело отредактировано через `gh release edit --notes-file` (title/prerelease/ассет не менялись). `v0.2.0` оставлен как был, со скриншотом.

**Проверки**: `gh release view v0.2.1 --json body | grep -c bred4-beta.png` → 0; `v0.2.0` → 1. `docs/images/bred4-beta.png` оставлен в репозитории — добавим картинку в тело только явно, если понадобится.
## 2026-12-04 — Skill для выпуска Windows-тега

**Что сделано**: добавлен project-skill `.agents/skills/release-windows-tag/SKILL.md` (`.zcode/` в gitignore, а `.agents/skills/` — штатное project-scope место, общее для ZCode и других агентов). В skill — чек-лист выпуска: preflight (чистое дерево, `main == origin/main`, отсутствие тега), выбор patch/minor, единственный источник версии `CMakeLists.txt:9`, tag-guard, обновляемые файлы, шаблон release notes без скриншота, локальные гейты (`gate.bat release`, затем `build.bat ReleaseStatic` + `test.bat full ReleaseStatic` — первая команда ReleaseStatic не собирает), проверка `VersionInfo`, annotated tag/push, CI-проверка Windows/macOS, `gh release download` + VersionInfo, memo-запись. Отдельно зафиксированы грабли: не переписывать опубликованные теги, не запускать exe без разрешения, не включать auto-generated notes, не добавлять CHANGELOG, скриншот — только по явной просьбе.

**Доступность**: ZCode подхватил skill сразу (появился в списке доступных); в `memo/facts-windows.md` в факт «Версия и релиз» добавлен указатель на runbook, чтобы он находился и без автотриггера.
## 2026-12-04 — Проба GDI-печати Win7 (print_probe3)

**Что проверено**: `E:\cpp\work\print_probe3` — GDI-печать цветного моноширинного текста напрямую на printer HDC (план `PLAN_print_win7_gdi.md`). Собрано VS18/MSVC 19.51 (Debug и Release). Release переведён на static CRT (`CMAKE_MSVC_RUNTIME_LIBRARY`): импорты только KERNEL32/USER32/GDI32/COMDLG32/ole32, 157 КБ; Debug тянет `ucrtbased.dll`/`VCRUNTIME140D.dll` и для чистой Win7 не годится. В KERNEL32 нет Win8+-функций (`GetSystemTimePreciseAsFileTime` и т.п. отсутствуют).

**Найдено и исправлено**: на Microsoft Print to PDF страница 2 (сетка) выходила с красными заливками — `SetDCBrushColor` + `FillRect(DC_BRUSH)` разрешается драйвером поздно, все заливки страницы получают цвет последней риски; заменено на `CreateSolidBrush`/`DeleteObject` с кэшем по `Rgb` (комментарий в `canvas_gdi.c`). После фикса: фон 150,150,150, риски 255,0,0; в mono — фон 140, риски 76. Попутно: переполнение `buf[n]` лога на 1 байт, `wcsncpy` C4996, физическая геометрия 0 → фолбэк, лимит 256 символов в `emit` (теперь malloc), косметика заголовка, фактическое имя шрифта `GetTextFaceW` в логе, `EndPage`-отмена → `PRINT_RESULT_CANCELED`.

**Результаты (Windows 11, Microsoft Print to PDF, 600 dpi, Letter)**: metrics совпали — printer cell 46x97, memory DC 46x97; grid 110x68; риски каждые 10 колонок ровно через 460 px, все 110 ячеек с текстом, дрейфа нет; CJK стоит по 92 px (2 ячейки), псевдографика непрерывна, символы извлекаются текстом; 23 страницы color 7,7 с / mono 6,0 с, PDF ≈282 КБ; landscape 6600x5100, grid 143x52, range 1-3 = 3/3. PDF-writer отдаёт `off=0, phys=area`, поэтому рамка лежит на краю листа (полштриха клипается); на реальном принтере будет видно по offset.

**Осталось**: реальная Win7 SP1 (Release exe, `probe.log` рядом), XPS Document Writer, лазерный/струйный принтер, копии/дуплекс, отмена, 32-битная сборка; локально не проверялись. Вывод: GDI-бэкенд жизнеспособен, ключевой риск с `DC_BRUSH` снят.
## 2026-12-04 — Emoji-кластеры в пробе GDI-печати (print_probe3)

**Что добавлено**: на страницу 1 пробы добавлены строки foo4 L06 Emoji, L12 Chinese idiom, L18 Emoji ZWJ; в `painter.c` — span для surrogate pairs (2/0), ZWJ/ZWNJ/VS15/16 и combining (0). В `print_job.c` — лог `print: page N/M`; в `canvas_gdi.c` — для печатных ранов с суррогатами строка `run cluster` с кодовыми единицами, span, natural advance GDI и принудительной сеткой.

**Что вышло**: GDI не шейпит кластеры. L06: cells=56, natural=2285, grid=2576; флаги — отдельные RI-буквы `J P C N ...`; L12: cells=50, natural=2267, grid=2300; L18: cells=49, natural=1724, grid=2254, семья — отдельные люди, ZWJ/VS16 нулевой ширины; текст-слой PDF теряет почти все emoji (извлекается только ☢). PDF одной страницы 4,18 МБ: `pdfimages` картинок не находит, драйвер встраивает весь Segoe UI Emoji (7 802 132 байта, 62 213 глифов, COLR/CPAL); без emoji 23 страницы — 282 КБ. Вывод: ExtTextOut не подходит для ZWJ/RI; для редактора нужен отдельный shaping (DirectWrite/Uniscribe) или растр, а размер спула с emoji надо мерить на реальном драйвере/Win7 (там Segoe UI Emoji может отсутствовать).
## 2026-12-04 — Win7-прогон пробы GDI-печати (XPS Writer)

**Что запускалось**: пользователь прогнал Release-пробу `print_probe3` на Win7 SP1 x64 без физического принтера, печать в Microsoft XPS Document Writer; отчёт `E:\cpp\work\print_probe3\win7_report\` (`probe.log`, `probe1.xps`, скриншот). 23 страницы, `result=1`; printer cell `46x97` = memory DC `46x97`; natural advance в превью под MM_ANISOTROPIC 50 против forced 46 (на Win11 44) — на экране возможен лёгкий зазор/перекрытие, на бумаге 46.

**XPS**: 302 КБ на 23 страницы; шрифты вложены целыми файлами — Consolas 4 стиля (2731 глиф), PMingLiU 34046, Gulim 40194, MS UI Gothic 22213, Microsoft Sans Serif 3077. Стр. 2: 34 фона `#969696`, чёрная рамка, красные риски `#FF0000`; стр. 1: цвета и фоны верные — фикс `DC_BRUSH` → `CreateSolidBrush` подтверждён на Win7.

**Emoji**: GDI подставил Microsoft Sans Serif; в его cmap нет ни одного codepoint из L06/L12/L18, все `Indices` = glyph 0 (`.notdef`) → на бумаге тофу. XPS `UnicodeString` сохраняет кластеры, но визуально это боксы; Segoe UI Emoji на Win7 отсутствует. Natural advance кластеров: L06 1992, L12 2126, L18 1947 (Win11: 2285/2267/1724), сетка 2576/2300/2254 та же — раскладку нельзя строить на natural-метриках.

**Вывод**: GDI-бэкенд на Win7 печатает обычный цветной моноширинный текст, рамку, сетку и CJK корректно; emoji требуют отдельного пути (встроенный emoji-шрифт + shaping/raster, либо осознанная замена/тофу). Спул XPS с emoji-тофу мал, но при встраивании большого emoji-шрифта XPS, как и PDF, вкладывает файл целиком — ожидаем рост на несколько МБ. Осталось: реальные лазерный/струйный принтеры, landscape/mono/range/cancel/copies на Win7, 32-bit.
## 2026-12-04 — Win7 XPS Viewer: non-BMP ломал page 1, fallback emoji-boxes

**Симптом**: `probe2.xps` (landscape/mono/range 1-2) на Win7 — страница 1 «This page cannot be displayed», страница 2 открывается.

**Диагноз**: оригинал не загружается и WPF-загрузчиком XPS; варианты `probe2_noemoji.xps` (удалены Glyphs с codepoint >0xFFFF) и `probe2_consolas.xps` (только Consolas) загружаются и рендерятся. Значит, страницу ломают non-BMP emoji-раны GDI; CJK/рамка/цвета валидны. В probe2 на странице 1 emoji шли в Microsoft Sans Serif с `Indices` glyph 0, и XPS Viewer падал на non-BMP.

**Фикс**: режим `emoji-boxes` (по умолчанию) — non-BMP → BMP `□` U+25A1 (2 клетки), ZWJ/VS/combining выбрасываются; raw переключается клавишей `B`; в лог добавлен `emoji_boxes`, в заголовок/подпись — режим. `probe3.xps` (2 стр., 216 КБ, `emoji_boxes=1`, range 1-2, portrait color) открывается, non-BMP ранов 0, emoji — квадратики; BMP `✅❌⚠☢` остаются. Пользователь подтвердил: `probe2_noemoji.xps` и `probe2_consolas.xps` открываются, `probe3.xps` — нормально.

**Итог**: для Win7 принимаем квадратики; встроенный emoji-шрифт — backlog; raw emoji на Win7 оставлен только для диагностики. Landscape/mono/range на Win7 проверены пользователем.
## 2026-12-04 — Второй Win7: A4, 23 страницы, emoji-boxes

**Что проверено**: вторая Win7, Release-проба, XPS Document Writer, A4 (4961x7016), 23 страницы, `emoji_boxes=1`, `result=1`; `probe.log` и `rrrr.xps` в `win7_report/4/`.

**Результат**: XPS 329 КБ; страница 1 — 13,8 КБ, non-BMP ранов 0, открывается и рендерится с квадратиками U+25A1; страница 2 — 36 фонов `#969696`, чёрная рамка, красные риски; CJK/рамка/цвета корректны. Шрифты те же 8: Consolas 4 стиля, Microsoft Sans Serif, PMingLiU, Gulim, MS UI Gothic. Natural advance L06/L12/L18 = 1940/2114/1878 (первая Win7: 1992/2126/1947; Win11: 2285/2267/1724) — межмашинная разница, сетка стабильна.

**Вывод**: fallback `emoji-boxes` воспроизводится на второй Win7; GDI-бэкенд печатает A4/Letter, portrait/landscape, mono/color, range и CJK. Осталось: реальные принтеры, cancel/copies, 32-bit.
## 2026-12-04 — Handoff Win7 GDI-печати

**Что сделано**: написан `docs/notes/handoff_win7_gdi_print_2026-12-04.md` — вход в следующий слайс после закрытия пробы `print_probe3`. Зафиксированы: решение (Win7 — GDI на printer HDC, Win10+ — текущий D2D/`ID2D1PrintControl`, XPS OM не нужен), доказанные результаты (метрики 46x97, сетка без дрейфа, Letter/A4, portrait/landscape, color/mono, range; XPS 302/329 КБ; PDF 282 КБ), обязательные находки (`DC_BRUSH` запрещён, non-BMP ломает XPS Viewer → BMP `□` U+25A1, emoji-шрифт раздувает спул, natural advance зависит от OS/машины), текущие точки подключения (`win_print_available`, `print_flow`, `cli_print_direct`, `file_menu_update_state`), целевые модули (`win_gdi_canvas`, `win_gdi_page`, `win_print_gdi`), порядок работ, тесты и открытые вопросы.

**Решение автора**: тестов через пробу достаточно; приёмка на реальных принтерах/32-bit остаётся в production-слайсе, не блокирует интеграцию. Emoji на Win7 — квадратики; встроенный шрифт — backlog.
