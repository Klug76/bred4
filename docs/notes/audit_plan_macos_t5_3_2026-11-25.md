# Аудит плана T5.3 (mac → BrdEditState) — 25.11.2026

Метод: сверка каждого пункта `plan_macos_t5_3_2026-11-25.md` с кодом
(чтение/grep на 25.11), проверка ссылок, сигнатур и поведения; отдельно —
что план недооценивает. Код не менялся.

## 1. Подтверждено

- **Ноль миграции.** `grep -rn "brd_edit_" src/platform/mac` — 0
  (win — 84, tty — 59). `brd_edit_state.h` нет в umbrella
  (`bred4core.h:4-21`); `brd_edit_state.c` уже в `bred4_core`
  (`CMakeLists.txt:434-435`).
- **Объём и тесты.** `EditState*` = 3942 строки, `EditView*` = 2128;
  `test_edit_mac` 38 кейсов/920 проверок, monkey 3 цепочки, швы в
  `EditView+Debug.swift`. Цифры плана совпадают с кодом.
- **API ядра.** 63 функции, `BrdEditEnv` (4 колбэка),
  `BrdEditViewport`, `BrdEditHit`, `BrdEditCmd`, find/persist/reload/
  clipboard — всё на месте (`brd_edit_state.h`).
- **Дефолты init** (`brd_edit_state.c:5748-5763`): `clip_eol =
  BRD_EOL_CRLF`, `focused = true`, `brackets_enabled = true`.
- **`brd_edit_set_clip_eol`** есть (`brd_edit_state.h:374`); mac его не
  зовёт.
- **`blockPage`** — mac-only (`EditState+Block.swift:72-84`, вызовы
  `EditView.swift:1314/1321`), core-команды нет.
- **OOM-hook** в mac не ставится (grep пуст; win/tty ставят).
- **`brd_edit_copy`** отдаёт внутренние байты; stream-копия сохраняет
  EOL каждой строки (`brd_doc_get_text_range`, `brd_doc.h:549-551`).

## 2. Уточнения к плану

1. **P0 — блокер, а не «пробел».** `brd_history.h:72-79` называет
   `BrdOpSelSnap` непрозрачным, но core сам кодирует снимок
   (`sel_snap_of`, `brd_edit_state.c:1411-1427`) и декодирует его в
   undo/redo (`restore_sel_state`, `:1437`; вызов в `es_undo_redo`,
   `:3053`), а win переписан на этот layout (W1). Mac-кодек
   (`EditState+History.swift:169-321`) несовместим: без P0 **M2
   сломает block-undo и composition** — это первый срез после M0, а не
   «когда дойдём».
2. **Viewport: у mac floor.** `EditGeometry.visibleCells`
   (`EditGeometry.swift:35-38`) делает `Int(...)` — floor. Core для
   reveal/scroll/move ждёт `cells = floor + 1` (win `visible_cells`), для
   wrap-раскладки — floor. План верно вводит два хелпера; в аудите
   фиксируется, что **передавать `viewportCells` как есть нельзя** —
   сдвиг на клетку в reveal/End/клике за правым краем. Page-размер
   (`brd_edit_move PAGE_*`) станет на клетку больше текущего — принять
   как win-паритет.
3. **Copy-EOL станет видимым.** `brd_edit_copy` сохраняет EOL каждой
   строки документа, mac сегодня склеивает через `"\n"`. P3-декодер
   обязан нормализовать `CRLF`/`CR` → `LF`, иначе copy-EOL diff
   проявится на файлах с CRLF.
4. **Env копируется по значению** (`brd_edit_state.c:5756`). `ud` —
   `Unmanaged.passUnretained(EditState)`; владелец core-состояния —
   `EditState`, `close` в `deinit` до освобождения Swift-объекта. Не
   класть в `ud` AppController/View: они переживут/умрут независимо.
5. **Снимок — не только layout, но и семантика.** Mac
   `restoreSelection` клампит по-своему (wrap/BLOCK, cell под vspace);
   core `restore_sel_state` имеет свою логику углов BLOCK и anchor'а.
   P0-обёртки должны отдавать core-семантику; оракул — block-undo и
   composition-тесты, а не только roundtrip байтов.
6. **`set_focus`/`set_highlight_brackets` после init.** Иначе скобки не
   гаснут в неактивной панели (core default true) и wrap-sync считает
   CARET_VISIBLE для неактивной панели.
7. **`brd_edit_tick` vs `brd_doc_undo_seal`.** Composition/replace идут
   мимо core-команд и должны звать `brd_doc_undo_seal` сами; двойной
   seal идемпотентен (win W1).
8. **Find-семантика.** `FindController` сам считает restart/wrap
   (`FindController.swift:71-130`); core `brd_edit_find` принимает
   `backward/wrap/restart` и хранит hit. Нужна таблица «mac-событие →
   аргументы», иначе «Next после набора»/«Previous после Next» могут
   прыгнуть иначе. Оракул — `test_find_mac`, включая B2-спаны и
   Find-in-Selection.
9. **`&view` в Swift.** `view` станет computed над
   `core.pointee.view`; C-вызовы с адресом (`brd_view_*`, ~61 место)
   переходят на `&core.pointee.view`. Механическая, но массовая правка;
   её надо сделать в M0 одним срезом, иначе смесь адресов и копий.
10. **Дубль `replaceSpan`** (`EditState+Editing.swift:157` с optional
    `caretCell`, `:493` без) — свести к одной сигнатуре при переносе;
    иначе при замене вызовов легко взять не ту.
11. **`brd_edit_apply_foreign`** есть и используется tty
    (`tty_app.c:69`), win — нет (inline). Mac берёт tty-образец; колбэк
    `on_doc_note` синхронный, note живёт только на время вызова.
12. **Split через `brd_edit_copy_view_from`** требует один и тот же
    `BrdDoc` (`brd_edit_state.c:6073-6074`) — новая панель создаётся
    после загрузки сессии; порядок «copy view → install» зафиксировать.

## 3. Что план недооценивает

- **Composition (IME) и core-caret.** Вставки composition идут
  doc-примитивами; caret после них ставится `setCaret` (после M1 —
  `brd_edit_set_caret`), но **не** `finish_caret`: reveal/scroll/seal
  должны вызываться явно, иначе IME-ввод перестанет прокручивать и
  армить seal. Нужен отдельный тест composition+wrap+scroll в M2.
- **`blockStarted` ≠ `drag_mode`.** Mac-флаг означает «BLOCK начат»;
  core хранит `sel_mode == BLOCK` + `banchor_*` + `drag_mode` (мышь).
  При переносе нельзя маппить `blockStarted` в `drag_mode` — только в
  `sel_mode`/anchor; `dropBlock`-семантика vspace остаётся обёрткой.
- **Dirty на две панели.** После M6 `dirty` — функция от `doc` и
  `savedOnce`; `DocumentDirty` остаётся один на документ, оба
  `EditState` должны читать один и тот же `savedOnce`, иначе панели
  разойдутся в заголовке окна.
- **Reentrancy fan-out.** `on_doc_note` → AppController → sibling
  `brd_edit_apply_foreign`; у соседа сработает `on_caret`, но не
  `on_doc_note` (apply_foreign не эмитит note — проверить тестом, что
  нет рекурсии).
- **Таймеры.** Seal → `brd_edit_tick`; scan → цикл
  `brd_edit_scan_step` в бюджете с `brd_edit_wrap_scan_pending`;
  `brd_edit_scan_step` без wrap шагает max_cells-скан — публикацию
  (renderer/max_cells) платформа обязана заметить сама.
- **Производительность.** Каждый keystroke получает C-вызовы вместо
  Swift-кода; `test_perf_mac_strict` — обязательный гейт M2/M6, иначе
  регресс всплывёт только на приёмке.
- **Find-in-Selection под B2.** Спаны B2 в диапазоне должны
  выделяться через core `select_match` (уже умеет multi-row); при
  переходе `FindController` на `brd_edit_find` проверить, что range
  уходит в `BrdFindQuery` без потерь.

## 4. Решения автора (до M1)

1. **Copy-EOL mac** — LF (рекомендация) или EOL документа (win-стиль).
2. **`blockPage`** — core-команда `BLOCK_PAGE_UP/DOWN` (рекомендация)
   или mac-only.
3. **Dirty** — core-правило (рекомендация; undo к точке сохранения
   становится чистым) или сохранить текущую mac-семантику обёрткой.
4. **Split** — `copy_view_from` (рекомендация, win-паритет) или старт
   второй панели с начала документа.

## 5. Оценка и порядок

M0 0.5–1 сессия; M1 0.5; M2 1 (риск P0/IME); M3 0.5–1; M4 1
(escape/EOL); M5 0.5; M6 0.5–1; M7 0.5; M8 0.5. Итого 5–6 сессий с
гейтами. Первый коммит — M0+m0.5 (только оболочка, поведение не
меняется), дальше по одному срезу; M2 и M4 — отдельные планы/аудиты
(`plan_macos_t5_3_m2_*` и т.п.), как было у win.

## 6. Проверяемость

Каждый срез: `./build.sh Debug` → `ctest --test-dir build -LE perf
--output-on-failure` → профильные mac-бинарники (`test_edit_mac`,
`test_view_mac`, `test_find_mac`, `test_session_mac`,
`test_monkey_mac`). M2/M6 — `test_perf_mac` + `test_perf_mac_strict`.
M8 — Release, strict perf, ASan `test_edit_state`, живая приёмка бандла
(только с разрешения автора).
