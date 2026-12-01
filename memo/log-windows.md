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
