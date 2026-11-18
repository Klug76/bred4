# Handoff: мульти-каретка Т14 (выровненная ось) и focus-фикс, 18.11.2026

Снимок состояния после этапа «мультикурсор Т14» и исправления утечки фокуса
в find-тестах. Предыдущие снимки: `handoff_state_2026-11-18.md` (общий этап
Convert/Trim + приёмка), `handoff_t14_clipboard_2026-11-17.md` (clipboard Т14),
план оси — `plan_multicursor_axis_2026-11-18.md`.

## 0. Что готово и проверено

- **Мульти-каретка Т14 (ось)** — поведение большой Visual Studio:
  `Alt+Shift+↑/↓` создаёт вертикальную ось, `Alt+Shift+←/→` расширяет её в
  прямоугольник. Короткие строки уходят в виртуальные клетки, общая колонка
  не разъезжается. Ввод, Backspace/Delete, Tab/Shift+Tab, Enter, End/Home и
  paste работают на всех строках; склейки/разрывы сохраняют текст и
  схлопывают ось в одну каретку. Детали и решения — `plan_multicursor_axis_2026-11-18.md`.
- **Focus-фикс** — headless find-popup создавался без `WS_EX_NOACTIVATE`
  (fixture вызывал `win_find_init` до `win_find_set_headless(true)`), из-за
  чего скрытый `Bred4FindWnd` иногда становился foreground. Теперь headless
  ставится до init, init сохраняет флаг, popup/tooltip получают
  `WS_EX_NOACTIVATE`, `win_find_set_headless` переключает exstyle и у уже
  созданных окон. Регресс-шов — `win_find_debug_popup_noactivate`.
- **Документация** — ARCHITECTURE §10, REQUIREMENTS Т14, PLAN, keys.md,
  `plan_multicursor_axis_2026-11-18.md`; факты — `memo/facts-windows.md`;
  журнал — `memo/log-windows.md`.
- **Верификация 18.11:** `test_edit_win32` — 320/320 (25 новых axis-кейсов),
  `test_render_win32` — 66/66, `test_find_win32` — 37/37, block-monkey с
  `BRED4_MONKEY_VALIDATE=1` — сиды 1–4. `gate.bat` — 52/52 + perf 3/3.
  Focus-проверка WinEvent-хуком `EVENT_SYSTEM_FOREGROUND` во время
  `test.bat full` и perf-прогонов — ни одного изменения foreground.
- **Не сделано:** ручная UI-приёмка оси (автор отложил: «проверим позже»);
  Release/ASan этого этапа не запускались (только по указанию автора).

## 1. Инварианты

- **Ось** — это `BLOCK` с `blk_c0 == blk_c1` и `blk_r0 < blk_r1`; отдельного
  массива кареток нет, carets выводятся из строк блока и общей клетки.
  Активная каретка — `caret_cell`; короткие строки виртуальны. Под wrap ось
  недоступна (как и BLOCK).
- **Отрисовка** — тонкий caret-bar на каждую видимую строку BLOCK, включая
  активную (блочной кареткой BLOCK не рисуется); у прямоугольника бар идёт по
  активному краю. Нулевая ширина не тратит слоты
  `BRD_FILL_SEL`.
- **Ввод/Tab** — одна series-правка `brd_doc_replace_spans`: tab внутри клетки
  режется (prefix spaces + payload + suffix spaces), wide-глиф не разрезается
  (вставка по ближайшей границе), за EOL — паддинг. Клетка оси сдвигается на
  ширину payload; ось сохраняется.
- **Backspace/Delete внутри строки** — одна серия по строкам: tab теряет одну
  клетку и становится пробелами, wide удаляется целиком. Backspace двигает
  клетку на `C-1`, Delete оставляет `C`. Если текста не было — только движение
  без undo.
- **Границы строк** — Backspace в col 0 склеивает каждую строку с предыдущей;
  Delete на EOL/за EOL — со следующей (снизу вверх, одна undo-группа). После
  склейки ось **схлопывается в одну активную каретку** (решение автора); post
  snapshot — без выделения.
- **Enter** — расщепляет каждую строку в общей клетке (tab предварительно
  режется), снизу вверх, одна undo; ось схлопывается в одну каретку.
- **End/Home** — схлопывают любое BLOCK-выделение в ось: End — реальный EOL
  активной строки, Home — первый непробельный символ, повторно col 0. Строки
  блока сохраняются, короткие остаются виртуальными.
- **Paste** — `N == M` или `N == 1`: сегмент в каждую строку; ось сохраняется,
  если все сегменты оканчиваются в одной клетке, иначе схлопывается.
  `N ≠ M` и `Ctrl+Shift+V` — full-дубль, затем схлопывание. Для full-дубля
  tab в клетке оси предварительно режется на пробелы.
- **Undo/redo** — формат `BrdOpSelSnap` не менялся: pre — zero-width BLOCK,
  post — ось или одна каретка. Undo восстанавливает ось; после структурного
  схлопывания набор кареток не восстанавливается (принято).
- **Focus-герметичность** — тестовые fixture'ы вызывают
  `win_find_set_headless(true)` до `win_find_init`; headless popup/tooltip
  имеют `WS_EX_NOACTIVATE`. Скрытый find-popup не должен становиться
  foreground.

## 2. Точки в дереве

- **Ось:** `src/platform/win32/win_edit_block.c` — `axis_row_insert_span`,
  `axis_split_tab_at`, `axis_delete_row_span`, `axis_apply_row_delete`,
  `win_block_axis_insert/backspace/delete/enter`, `axis_commit`,
  `axis_collapse`, `win_block_collapse_to_cell`, `win_block_paste_rows`;
  `span_set_apply` выделен из `block_apply`.
- **Точки входа:** `win_edit_edit.c` — `type_cp`, `type_enter`, ветки
  Backspace/Delete в `edit_exec`, `win_block_tab`; `win_edit_move.c` —
  `first_nonspace_cell`, ветка End/Home для BLOCK.
- **Отрисовка:** `src/platform/win32/render/win_edit_renderer_d2d.c` —
  `compute_fills`, caret-bar по строкам оси, пропуск нулевых selection-fill.
- **Focus:** `src/platform/win32/win_find.c/h` — сохранение `F.headless` в
  `win_find_init`, `WS_EX_NOACTIVATE` для popup/tooltip, переключение exstyle
  в `win_find_set_headless`, `win_find_debug_popup_noactivate`.
- **Тесты:** `tests/test_edit_win32.c` (25 `Edit.Axis*`),
  `tests/test_render_win32.c` (`zero_width_block_emits_caret_per_row`),
  `tests/test_find_win32.c` (headless no-activate), `tests/monkey_common.c`
  (нулевая ширина блока в block-monkey).
- **Доки:** `docs/notes/plan_multicursor_axis_2026-11-18.md`,
  ARCHITECTURE §10, REQUIREMENTS Т14, PLAN, keys.md,
  `memo/facts-windows.md`, `memo/log-windows.md`.

## 3. Зафиксированные решения

- Поведение — большая Visual Studio, не VS Code: ось выровнена, без
  desync-End/Home и без «рассыпания» за EOL по X.
- Создание кареток — только блочная ось (`Alt+Shift`); `Alt+click`,
  `Ctrl+Alt+↓`, `Ctrl+D` и меню Multiple Carets не делались.
- Структурные правки (склейка, Enter, full-дубль paste) сохраняют текст, но
  схлопывают набор кареток в одну.
- Copy/cut с нулевой оси недоступны; блочный copy/cut ширины > 0 не менялся.
- Classic N≠M (прямоугольник удаляется, N строк сверху, хвост M−N теряет
  текст) — отдельный backlog.
- Undo-снимки не расширялись; точность для сохранённой оси достаточна,
  post-состояние после схлопывания — одна каретка.
- Коммиты и push — автоматически по завершении работы, без обсуждения в чате
  (правило проекта обновлено в AGENTS.md).

## 4. Что осталось

1. **Ручная UI-приёмка оси** — запуск `bred4.exe` с разрешения автора:
   `Alt+Shift+↑/↓`, каретки на строках, ввод за EOL, Backspace/Delete на
   границах, End/Home на коротких строках, Enter, paste N==M/N≠M; проверить
   `X`-выравнивание и `flo exit: 0` в `build/bred4_dbg.log`.
2. **Release/ASan** этого этапа — только по явному указанию автора
   (`gate.bat release`, `build.bat DebugAsan` + `test.bat full Asan`).
3. **Backlog Т14:** Classic N≠M, независимые каретки (`Alt+click`,
   `Ctrl+Alt+↑/↓`, `Ctrl+D`/next occurrence), меню Multiple Carets, copy с
   нулевой оси, умный Home для одиночной каретки.
4. **Дальше по backlog:** тёмная тема UI (Auto/Light/Dark), остальные пункты
   PLAN.md.
5. **macOS:** предыдущий снимок фиксировал заморозку, но в remote пришли
   M9-коммиты другой копии (Swift GUI walk skeleton, baseline fix); линия
   снова активна на macOS-машине. В этой копии macOS не трогать без отдельного
   решения.

## 5. Верификация

Из корня Windows:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c test.bat full
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Точечно:

```
build/test_edit_win32.exe --filter=Edit.Axis*
build/test_render_win32.exe --filter=render.zero_width_block_emits_caret_per_row
build/test_find_win32.exe
```

Block-monkey:

```
BRED4_MONKEY_VALIDATE=1 BRED4_MONKEY_SEED=<n> build/test_monkey_block_win32.exe
```

Focus-проверка — WinEvent-хук `EVENT_SYSTEM_FOREGROUND` во время прогона
(временный PowerShell-скрипт вне репозитория); ожидается пустой лог.
Release/ASan — по указанию.

## 6. Git

Ветка `main`, HEAD `065b2e3 Keep headless find popup out of the foreground`;
предыдущий коммит этапа — `3a26f91 Add aligned multi-caret axis`. Рабочее
дерево чистое, `main` синхронизирован с `origin/main`. В remote также лежат
macOS-коммиты `e34d9c4 Fix mac row baseline`, `3cb88fd Add mac GUI walk
skeleton`, `d2e3c20 Wire Swift into the mac build`.
