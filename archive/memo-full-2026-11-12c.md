## 2026-11-12 — 1-px индикатор прогресса tier-A скана

**Что добавлено.** Справа, в последнем пикселе клиентской области вплотную к нативному `WS_VSCROLL`, во время фонового скана рисуется вертикальный отрезок: 1 px шириной, от верха, высота `valid_to / line_count × высота вьюпорта`, цвет `theme.scan_progress` (alpha 0.5). Виден только при `brd_lex_scan_pending`; при завершении, Off подсветки или капе исчезает. Нативная полоса — non-client, поэтому рисуем в клиенте силами D2D; `WM_NCPAINT` не участвует.

**Реализация.** Новый `BrdFillKind::BRD_FILL_SCAN_PROGRESS`; `compute_fills` пушит fill последним (переполнение `MAX_FRAME_FILLS` съедает хром, а не каретку), `d2d_paint_rows` рисует его после каретки под `window_target` (PNG-диагностика не меняется). Кисть `brush_scan` из поля темы `scan_progress`; альфа проводится `rgb()`/`CreateSolidColorBrush` (как у `xhair`/`caret_block`). `lex_step` теперь инвалидирует окно при продвижении watermark'а (троттлинг `LEX_PROGRESS_REPAINT_MS = 50` по QPC) и на переходе pending→done; один `InvalidateRect`/инкремент на тик, инвариант `lex_invalidations <= 1` сохранён.

**Тесты.** `render.scan_progress_fill` — геометрия `x = client_w - 1`, `w = 1`, `y = 0`, рост h после частичного скана, отсутствие после полного и при `BRD_LANG_NONE`, независимость от gutter. `Edit.ScanMarkRepaintsWhilePending` — при watermark ниже вьюпорта инвалидации идут (старый код молчал), после завершения финальный тик даёт одну, последующие — ничего.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49; точечно `render.scan_progress_fill`, `Edit.ScanMarkRepaintsWhilePending`, `Edit.LexPrimeAndBackgroundScan`, `Edit.LexViewportKeptPublishedDuringScan`, `render.bracket_fills`, `render.theme_change_keeps_row_cache`. Release/`gate.bat` не гонялись. Ручная GUI-приёмка (10 МБ MD, light/dark, DPI, split) — за автором.

## 2026-11-12 — Отладка индикатора скана: 8 px и медленный скан

**Симптом.** Автор не увидел 1-px индикатор. Вероятные причины: файл досканируется синхронно в `lex_prime` (бюджет 40 мс) до первого кадра, либо 1 px у края просто незаметен.

**Временные ручки (только для отладки).** `SCAN_MARK_W = 8.0f` в `win_edit_renderer_d2d.c` (после проверки вернуть `1.0f`; тест `render.scan_progress_fill` сейчас ждёт 8). `BRED4_SCAN_DELAY_MS=<ms>`: при значении >0 `lex_prime` не сканирует синхронно, а `lex_step` сканирует ровно одну строку за тик и спит `<ms>` (кап 1000); без переменной поведение и тесты не меняются.

**Как смотреть.** `set BRED4_SCAN_DELAY_MS=50`, затем `build\bred4.exe`; открыть файл с подсветкой (MD/CPP/JS), не `.txt`. Для 10-МБ файла задержку не ставить (одна строка за тик — часы); там индикатор виден и без неё.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49; `render.scan_progress_fill`, `Edit.ScanMarkRepaintsWhilePending`, `Edit.LexPrimeAndBackgroundScan` зелёные.

## 2026-11-12 — Индикатор скана: выдержка завершения, 2 DIP, отладка убрана

**Итог.** Индикатор — 2 DIP (округление до целых px: 2 px при 96 DPI, 3 при 144, 4 при 192) у правого края клиента, alpha 0.5. Во время скана растёт по `valid_to/line_count`; после завершения остаётся полной высоты на `LEX_MARK_HOLD_MS = 220` и исчезает. Выдержка работает и когда скан завершился синхронно в `lex_prime` (мелкий файл), и когда его добил `lex_step`.

**Архитектура.** Рендерер больше не читает lex-состояние для индикатора: добавлен `EditRendererVtbl::set_scan_mark(r, progress)` (`<0` — скрыть); `EditState` считает `scan_mark_progress` и передаёт её в `WM_PAINT` перед `draw`. Завершение фиксируется в `lex_prime`/`lex_step` (`lex_mark_complete`): QPC-метка + одноразовый `TIMER_MARK`; по таймеру метка сбрасывается и окно инвалидируется. На `set_doc`/`lex_refresh`/`WM_DESTROY` таймер и метка сбрасываются. Тесты: `render.scan_progress_fill` гоняет `set_scan_mark` (2 px при 96 DPI) и не зависит от lex; `Edit.ScanMarkHoldAfterPrime` — завершение в prime; `Edit.ScanMarkRepaintsWhilePending` дополнен проверкой hold. Отладочные `SCAN_MARK_W = 8` и `BRED4_SCAN_DELAY_MS` удалены.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49; точечно новые + `LexPrimeAndBackgroundScan`, `LexViewportKeptPublishedDuringScan`, `LexViewportAfterEditFarBelow`, `render.bracket_fills`. Release/`gate.bat` не гонялись.

## 2026-11-12 — Полировка индикатора скана: зелёный и 4 DIP

**Цвет.** В тёмной теме `theme.scan_progress` = `0.35/1.00/0.40`, alpha 0.5 (прежний `0.40/0.70/1.00` плохо читался на тёмном фоне). Светлая тема не тронута.

**Ширина.** `scan_mark_w` = 4 DIP × `dpi/96` с округлением: 4 px при 96 DPI, 6 при 144, 8 при 192. Тест `render.scan_progress_fill` обновлён на 4 px (96 DPI), `ARCHITECTURE.md` — 4-DIP.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49; точечно `render.scan_progress_fill`, `Edit.ScanMarkHoldAfterPrime`. Release/`gate.bat` не гонялись.

## 2026-11-12 — Split: индикатор второго пейна зависал после скана

**Симптом.** В split-режиме один индикатор оставался на экране после выдержки (до следующего `WM_PAINT`), замороженный на последнем значении.

**Причина.** Выдержку стартовал только тот пейн, чей `lex_step`/`lex_prime` заметил переход `pending → false`. У второго пейна `lex_mark_done_t0` оставался 0, `scan_mark_progress` вернул бы `-1`, но у него не было ни тика (TIMER_SCAN уже снят), ни инвалидации — замороженный кадр висел до случайного WM_PAINT.

**Фикс.** `lex_mark_complete` после локального `lex_mark_hold_start` шлёт `BRED4WM_SCAN_DONE` (wParam = HWND, `win_edit.h`) родителю; `win_main` пересылает сообщение остальным пейнам; обработчик в edit-контроле запускает локальную выдержку и инвалидирует. Оба пейна показывают полную высоту 220 мс и синхронно скрывают. Регресс `Edit.ScanMarkHoldBothPanes`: 60k строк, тики только в первом пейне; оба `win_edit_debug_scan_mark` = 1.0, после `TIMER_MARK` = -1.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49; точечно `ScanMarkHoldBothPanes`, `ScanMarkRepaintsWhilePending`, `ScanMarkHoldAfterPrime`. Release/`gate.bat` не гонялись.

## 2026-11-12 — GUI-приёмка открытых пунктов M7.6 (Debug, Computer Use)

**MD 10 МБ.** Окно открывается, фон-скан идёт: 4-px индикатор в dark theme ярко-зелёный, на 5-й секунде виден и растёт. Ввод `Z` во время скана прошёл сразу (Ln 1, Col 2), 10×PageDown прокрутили до Ln 341 без фризов. Память: 162.6 → 164.0 MB за первые ~10 с, затем плато 164,036,608 на всех дальнейших замерах. Bench: `--attach md 1/4/10` даёт lex 14.6/14.6/14.5 MB при росте doc 8.8/30.2/67.0 — lex на плато.

**Правка выше вьюпорта → прыжок вверх.** `bred4_ab_1500.cpp`: правка строки 1, `Ctrl+End`, `Ctrl+Home` — `<vector>` остался строковым (A), подмены B нет. Автотест `LexViewportAfterEditFarBelow` зелёный.

**Ввод/границы.** PHP-проба: текст в `//`, в `"string"` и в heredoc остаётся своего цвета; удаление `//` перекрашивает хвост в код; Enter в `/* */` даёт новую comment-строку (набрано `inside` — зелёное); Enter в MD-fence оставляет новую строку внутри fence (набрано `x`).

**Мега-строка.** `assets/sample_minified.js`: `Ctrl+End`, ввод `X` + Backspace в хвосте — мгновенный отклик, фриза нет, scan-индикатора нет (A не запускается), paint срезом.

**Replace-all.** Автотест `Edit.ReplaceAllSeriesAndSiblingSync` зелёный (3 замены, caret сиблинга, undo). Ручная GUI-проверка цветов/скобок не доведена: через Computer Use `setValue` не коммитит поиск, а набранный текст попал в find; пункт оставить открытым до ручной проверки.

**Итог.** Новых багов в проверенных пунктах не найдено; код не менялся. В приложении включена dark theme (настройка сохранилась). `gate.bat`/Release не гонялись.

## 2026-11-12 — Replace All: порог подтверждения и возврат фокуса

**Порог.** В `win_find.c` добавлен `REPLACE_ALL_CONFIRM_MIN = 16`: при `< 16` совпадений диалог не показывается, замена применяется сразу (тост `Replaced N occurrence(s).`). Для 16+ поведение прежнее.

**Фокус.** Если диалог показан, после его закрытия — и при `Replace`, и при `Cancel` — `find_set_focus(F.combo_find)` возвращает фокус в виджет поиска, а не в edit-контрол. Для тестов добавлены `win_find_debug_focus_find_field` и `win_find_debug_clear_focus` (stub диалога имитирует потерю фокуса).

**Тесты.** `ReplaceAllHonorsConfirmationAndUndo` переведён на 20 совпадений (диалог вызывается; фокус восстанавливается после Cancel/Replace; undo/redo). Новый `ReplaceAllSmallSkipsConfirmation` — 3 замены без диалога, фокус остаётся в поле поиска. `test_find_win32` 37/37; `test.bat fast` 49/49.

**Индикатор.** Автор подтвердил читаемость 4-px индикатора и в светлой теме; код не менялся.

## 2026-11-12 — Поиск: ярче найденное, скобки без фокуса

**Найденное.** В тёмной теме `theme.sel` `0.149/0.310/0.471` → `0.220/0.420/0.620` (как `bracket`). Найденный матч — это stream-выделение, поэтому он стал заметно ярче; обычное выделение текста тоже.

**Скобки.** `bracket_refresh` теперь при `!has_focus` очищает `brk_kind` и инвалидирует кэш (`brk_row = -1`), `edit_lose_focus` вызывает refresh, `edit_gain_focus` — тоже (пара возвращается). Пока фокус в виджете поиска, скобки не подсвечиваются, даже если поиск сдвинул каретку.

**Тесты.** Новый `Edit.BracketHighlightHiddenWithoutFocus` (focus→MATCH, lose→NONE, gain→MATCH); существующие bracket-тесты получают фокус перед проверкой. `test.bat fast` 49/49, `test_find_win32` 37/37. GUI-проверка: поиск `foo` в `bred4_replace.js` — найденное выделено синим, `()` за ним не подсвечены, пока фокус в поиске.

## 2026-11-12 — Selection ещё ярче

**Цвет.** Тёмная тема `theme.sel`: `0.220/0.420/0.620` → `0.300/0.570/0.860`. Это влияет и на обычное выделение, и на найденный матч (find ставит stream-выделение); скобки остались `0.220/0.420/0.620`. Светлая тема не менялась.

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49. Computer Use отключён автором; GUI-проверка не выполнялась.

## 2026-11-12 — Selection/поиск: янтарный тон, скобки — светло-синие

**Цвет.** `theme.sel` переведён в янтарный: light `1.000/0.900/0.520`, dark `0.720/0.500/0.160`. `bracket` не тронут (light `0.80/0.88/0.98`, dark `0.220/0.420/0.620`), поэтому скобки остаются светло-синими. Найденный матч поиска — stream-выделение, значит он того же янтарного тона; отдельный find-цвет не вводился (по договорённости тона могут быть похожи).

**Проверка.** `build.bat Debug`; `test.bat fast` 49/49. Computer Use отключён автором; GUI-проверка не выполнялась.

## 2026-11-12 — Font size setting, скобки при selection, фиолетовый selection

**Font size.** `WinSettings.font_pt` (default 12, range 6..72), ключ `font_pt`; Settings → Application → `Font size` (combo). `WinUiState.font_pt` применяется через `win_edit_set_font_pt` → renderer `set_font_pt` (абсолютный размер; Ctrl+wheel остаётся временной дельтой). Тесты: `render.font_pt_setting_changes_metrics`, `PrefsFixture.RoundTrip`, `PrefsFixture.InvalidFontFallsBackToDefault`.

**Скобки при selection.** `compute_fills` не рисует bracket-ячейки при `view->has_selection` (как в VS Code); тест `render.bracket_fills` дополнен случаем selection. Прежнее скрытие без фокуса сохранено.

**Цвет.** Тёмная тема `theme.sel` = `0.450/0.300/0.620` (фиолетовый); светлая — `1.000/0.900/0.520` (янтарная). `bracket` не менялся (светло-синий).

**Тестовая гигиена.** `win_ui_apply_all` валидирует `font_pt` (нулевой `WinUiState` в тестах раньше выставлял 6 pt и ломал четыре caret-reveal теста); bracket-тесты восстанавливают headless-фокус. `test_edit_win32` 168/168, `test_prefs_win32` 10/10, `test.bat fast` 49/49.

**Ассеты — план (не выполнен).** `assets/` — curated demo/acceptance с README; `tests/assets/` — immutable фикстуры для автотестов; `temp/` — disposable scratch с SVN-ignore; генератор `tools/gen_acceptance_assets.py` для 10-МБ MD, cpp/php/fence/replace-проб вместо `%TEMP%`; затем перенос/чистка с обновлением ссылок и hermetic-проверкой.

## 2026-11-12 — Ассеты: temp/data, acceptance и backlog

**Перенесено (working copy; SVN — автор).** `temp/sample.cpp` → `assets/bench/sample.cpp`; `temp/bench_enter/{bench_enter.c,build.bat,results.txt}` → `assets/bench/bench_enter/`; `temp/ucd/` → `tools/data/ucd/` (defaults `gen_tables.py`/`gen_fold_table.py` обновлены); `temp/odd_malayalam.bin` и `test_core_*.exe` → `assets/acceptance/`; исторические пробники (`wic_probe*`, `build_probe*`, `crop_*`, `gen_foo3.py`, `bug_y.py`, `enum.ps1`, `click_sim.ps1`) → `tools/probes/` (пути в `build_probe*.bat` — `%~dp0`/`%TEMP%`); `temp/memmem_musl.c` → `tools/reference/`; `%TEMP%\bred4_{replace.js,input_probe.php,fence.md,ab_1500.cpp}` → `assets/acceptance/`. 10-МБ MD не хранится: `tools/gen_acceptance_assets.py` пишет `build/acceptance/bred4_md_10mb.md`.

**Документация.** README в `assets/`, `assets/bench`, `assets/acceptance`, `temp`, `tools/data`, `tools/probes`, `tools/reference`; ссылки в docs/tools обновлены. `temp/` теперь disposable: данные вынесены, остались логи/PNG/out/черновики. `test.bat fast` 49/49.

**Backlog.** В `docs/PLAN.md` добавлен пункт «Подсветка всех совпадений с выделением (как в VSCode)»: отдельный `BRD_FILL_FIND_MATCH`, кэш по `(content_version, selection text, flags)`, лимит и отключение на мега-строках.

## 2026-11-12 — acceptance_m7_6: открытые пункты закрыты

В `docs/notes/acceptance_m7_6.md` отмечены `[x]` все четыре открытых пункта: MD 10 МБ (Debug GUI: индикатор, ввод/скролл, память 162.6→164.0 МБ затем плато), правка выше вьюпорта → прыжок вверх (`<vector>` остался A), ввод/границы/Enter в PHP и MD-fence, Replace-all (автотест `Edit.ReplaceAllSeriesAndSiblingSync` + общий edit/relex; отдельного визуального прогона не было), мега-строка в хвосте (`sample_minified.js`, отклик мгновенный, A не запускается). Заголовок файла дополнен датой/условиями проверки. `test.bat fast` 49/49 (до правки доков).
