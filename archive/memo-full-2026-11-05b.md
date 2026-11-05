## 2026-11-05 — handoff Win7-тулбар/monkey

**Документ.** Создан `docs/notes/handoff_win7_toolbar_monkey_2026-11-05.md`: причина и фикс Win7-тулбара (`*out_icon = scaled`), разбор 54/200 падений monkey-сидов (is_range/split_col в undo, цепочка шагов и `BrdEditNote{steps,wrap}`, ядерный `brd_doc_col_step` для Del/Backspace, join-снап, чекпоинт сетки, BLOCK→stream), изменения тестов (snap_pos, `monkey_doc_snapshot`), результаты gate/ASan/свипов и список граблей. Код не менялся.
## 2026-11-05 — Win7-тулбар: ответ по Stretch; мерцание виджета поиска при drag окна

**Тулбар Win7 принят.** Автор проверил на Win7 (120 dpi): после `*out_icon = scaled` иконки в порядке. Stretch нужен: `LoadImageW(... LR_DEFAULTSIZE)` для `IMAGE_BITMAP` не масштабирует (флаг относится к курсорам/иконкам; при cx/cy = 0 берётся фактический размер ресурса), `res/tools24.bmp` — 528×24, поэтому при 120 dpi полоса растягивается 24→30, и `TB_SETBITMAPSIZE` обязан получить 30. Убрать StretchBlt можно только отказавшись от DPI-масштаба иконок (24 px на 120 dpi) или заведя отдельные полосы под DPI; текущий nearest-neighbour сознательно держит точный COLOR_BTNFACE для color-key.

**Мерцание виджета поиска при перетаскивании окна.** Причина: `WM_MOVE` главного окна → `win_find_layout` → `widget_relayout` безусловно делал `SetWindowPos` + `InvalidateRect(..., TRUE)` и `layout_controls` (12 `MoveWindow(..., TRUE)`) на каждый шаг drag; layered-popup перерисовывался целиком с частотой WM_MOVE. Owned-popup сам за владельцем не следует (проверено пробой: `SetWindowPos` владельца даёт delta 0,0 для popup), поэтому позиционирование на `WM_MOVE` нужно, а перерисовка — нет.

**Фикс.** `widget_relayout` стал идемпотентным: сравнивает целевой экранный прямоугольник и видимость с текущими (`GetWindowRect`/`IsWindowVisible`), вызывает `SetWindowPos` только при реальном сдвиге/размере/видимости; полный `InvalidateRect(TRUE)` и `layout_controls` — только при изменении размера, показе или смене `with_replace` (состояние `laid_out/laid_w/laid_h/laid_replace`). Чистый сдвиг двигает окно, дочерние контролы едут с ним и сохраняют пиксели.

**Проверка.** `gate.bat`: Debug 33/33 + 3/3 perf, Release 33/33 + 3/3 perf, `/WX` чисто. Ручная приёмка (открыть поиск, тащить окно за заголовок) — за автором; exe не запускался.
