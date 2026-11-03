# Handoff: чекпойнт `(byte, cell)`, гейт и приёмка wrap-раунда

Дата: 2026-11-03. Предыдущий хендофф: `handoff_wrap_perf.md` (раунд 11-01/02).
Следующий раунд: `docs/notes/handoff_range_lengths.md` (§4.2 — реальные длины
range-уведомлений и cells_bump).
Журнал: `memo.md` (записи 11-02/03), архив `archive/memo-full-2026-11-02b.md`.
Тестовый сценарий прежний: `assets/sample_minified.js` — одна строка 2 354 056 байт
(2 350 177 клеток, ~22 379 wrap-рядов при ширине 125), wrap включён, каретка в конце.

Статус: раунд закрыт. Сделаны чекпойнт `(byte,cell)`, медианные бюджеты кадров,
фикс меню Reload As и откат регрессии undo. Release-прогон отложен по решению автора.
Живая приёмка: A пройден, B — частично (B3 нашёл ограничение cell-based restore),
C–G не проверены.

## 1. Что сделано

### 1.1 Doc-ядро: чекпойнт `(byte, cell)`

`BrdDeriv` несёт `ck_byte/ck_cell/ck_valid` — row-local граница кластера с
абсолютной клеткой. `BrdLine` не вырос. Для длинных строк без deriv — минимальная
ленивая аллокация (`deriv_memo`, только `len > BRD_GRID_LINE_LIMIT`); malloc-фейл
молчаливый. Чекпойнт **не привязан к `version` карты**: `brd_grid_note_edit`
транслирует его до early-return по версии (иначе правка другой строки/пропущенная
правка его убивала), `cell_of_col` читает даже при stale-карте.

Правило трансляции: `ck <= edit_byte` — без изменений; внутри заменяемых байт —
invalid; после — `nb = ck + new_len − old_len`, клетка += `delta_cells` только при
`nb >= stable_byte` (stable в новых координатах), иначе invalid. Попутно исправлен
latent-баг marks: с `stable_byte` сравнивается `nb`, а не старый `b`.

Структурные операции сбрасывают чекпойнт: `split_line_at` (`ck >= split_col`),
`merge_lines_at` (`ck >= join_col`), `delete_range_content` (обе ветки, включая
same-row), `insert_range_content` (`ck >= col`), `indent_range`,
`apply_replace_series`. `activate_line` (DERIV_STALE без изменения контента) не трогает.

Потребители: `brd_grid_cell_of_col` (seed из лучшего из ck/mark, обновление после
walk, конец строки без `line_cells`), `brd_doc_snap_col` (seed/update, счётчики
`snap_calls/snap_clusters`), `brd_grid_line_cells` (заполняет ck только если он ещё
не задан — иначе `cells_before` каждой правки затирал mid-line seed'ы), `rebuild_map`
(seed окна от ck). Новые швы: `brd_grid_note_cell/known_cell/forget_cell`,
`brd_wrap_snap_byte` (byte→cell→cluster-start), `win_edit_cell_of_col` (reload).

Платформа: `note_cell_at` — только wrap + exact layout, snap → граница; вызывается
перед правками (type_cp/type_enter/backspace/delete_fwd/delete_word, оба конца
`delete_selection_ops`, paste после удаления выделения). `snap_col_here` — wrap-snap
+ `ensure_line`, иначе `brd_doc_snap_col`; используется в `win_edit_restore_view` и
`win_edit_debug_set_selection`. `restore_view_at_cell` — wrap
`ensure_line` + `brd_wrap_cell_col` + seed; `banchor_cell` — wrap-aware
`edit_cell_of_col`; `doc_reload_preserve_view` — `win_edit_cell_of_col`.

### 1.2 ASan-флейк закрыт

Бюджеты полных отрисовок переведены на медиану (`frames_median` в
`test_render_win32.c`): `render.sample_minified_h_scroll_frames` (12 кадров) и прыжки
`render.sample_minified_wrap_frames` (5 кадров), порог 100 мс сохранён, worst остался в
печати. Одиночный выброс кадра (ASan full-suite 109–117 мс) больше не роняет тест;
устойчивая деградация ловится. Debug-медиана 33 мс, ASan 52–67 мс.

### 1.3 Баги живой приёмки

- **Reload As грейдился после первого reload.** `doc_reload_preserve_view` передаёт
  `g_session.meta.path` в `doc_load_enc`, а `win_session_install_file` делал
  `memset(&s->meta)` до копирования `path` — копировался обнулённый буфер. Путь
  терялся, меню грейдилось, Ctrl+S уходил в Save As. Фикс: копия пути в локальный
  буфер до сброса meta; тест `SessionFixture.InstallFileAcceptsSelfPath`.
  Тот же путь чинит перечитывание после внешнего изменения файла.
- **Undo «не работал».** Регрессия от преждевременной оптимизации: same-row range
  пускался в `brd_wrap_line_edited`, но `range_ei` несёт только **знак**
  `delta_cols` (`±1`, контракт `brd_view.c:149`), не длины. Раскладка сдвигалась на
  1 байт вместо реальных 418/24; документ восстанавливался, экран — нет. Откатано:
  `if (ei->is_range)` снова ведёт в `brd_wrap_line_invalidate`. Правильный быстрый
  путь — передать реальные длины (план §4.2).

## 2. Замеры

Headless Debug, `Edit.MegaWrapCaretCost` (sample_minified, 22 379 рядов):

| Операция | До раунда | Сейчас |
|---|---|---|
| Постановка каретки (2× snap) | 463 мс | **0,1 мс** |
| Тоггл wrap (1 walk) | 250–310 мс | 280–330 мс (не трогали) |
| Ввод 5 символов | 3,6–4,6 мс | 4,7 мс |
| Стрелки | 0,03–0,14 мс | 0,04–0,08 мс |
| sel-delete (range note) | — | 337,9 мс + полный walk/measure (известная цена §4.2) |

Живой прогон (Debug, A): `insert` 0,3 мс, `type_cp` 1,3–1,6, `after_edit` 0,5,
undo ввода 2,4; `cellofcol 0` везде. Del 255 мс, paste 270 мс (без выделения),
paste поверх выделения 447 мс, undo 258–268 мс — все известные range-цены §4.2;
после второй отмены текст и выделение восстановлены, `flo exit: 0`.

## 3. Приёмка: статус

- **A (база + Del/paste/undo)** — пройдена функционально (позиции/текст/выделение
  верны). Медленные шаги — известные range-цены, не регрессии.
- **B (Reload As)** — B1/B2 пройдены: меню остаётся активным, путь в заголовке
  сохраняется, reload повторяемый, лог `reload-as: <путь> enc -1`.
  **B3:** UTF-16 LE reload работает, но возврат в Auto ставит каретку на 21 598
  клеток (~170 рядов) до конца вместо самого конца. Это не регрессия: восстановление
  идёт по клетке, а UTF-16-декодирование дало 2 328 579 клеток против 2 350 177;
  запрос клетки больше новой строки клампится в её конец, обратно возвращается уже
  эта уменьшенная клетка. Позиции в разных декодированиях логически не совпадают;
  закрыто байтовым якорем (§4.1): якорь — абсолютные source-offsets в файле, а не
  клетка.
- **C–G** — не проверялись: внешнее изменение файла, сплит, тоггл, ресайз-baseline,
  финальный `flo exit`.

## 4. План следующего раунда

### 4.1 Байтовый якорь Reload As/MRU/recovery (сделано 2026-11-03)

Reload As перечитывает те же байты: якорь — абсолютные offsets в файле,
`(src_off, line_off, at_eol, affinity)`. `brd_doc_source_offsets` (зеркалит
`emit_line`) даёт offset каретки и начала её строки; `brd_file_source_point`/
`brd_file_source_line_start` + `brd_sesc_source_to_text` отображают их обратно
(floor до начала unit'а, EOL → конец строки). `at_eol` восстанавливается по
`line_off` (конец соответствующей новой строки), поэтому пустые/последние строки
не уезжают на предыдущую; `affinity` хранит сторону wrap-разрыва. Sticky per pane
(`win_edit_capture/restore_reload_anchor`) переиспользует offsets, пока каретка не
двигалась (`doc_id`/`content_version`/row/col); сбрасывается на `set_doc` и при
смене save target (encoding/EOL/BOM), но не на same-target save (Save As с теми же
настройками; Ctrl+S в UI доступен только для dirty — clean после Reload As).
Anchor применяется безусловно: если файл изменился, offset дрейфует и клампится,
контекстных привязок нет. MRU v5 хранит те же offsets (v4 не читается, список и
история поиска сбрасываются один раз), recovery v2 хранит `caret_affinity`;
`win_edit_restore_view` больше не форсирует START. Тесты:
`Edit.ReloadSourceAnchor*`, `SaveFixture.SourceOffsetsMatchSerializedImage`,
`sesc.SourceLenMatchesEncode/SourceToTextFloorsUnit`,
`file.SourcePointBomEol/SourceLineStartEmptyLine`; MRU/recovery round-trip.

### 4.2 Реальные длины в range-уведомлениях (главный perf-хвост)

Сейчас `range_ei` несёт только знак `delta_cols`, поэтому Del/paste/undo на
мега-строке инвалидируют строку и перемеряют её целиком (255–447 мс), плюс
`cells_bump` при same-row delete делает полный `linecells`-проход (~180 мс).

План: добавить в `BrdEditInfo` реальные old/new byte-длины (или отдельные поля
`range_old_len/range_new_len`, заполняемые только там, где они известны:
`delete_selection_ops` отдаёт `ei` из `brd_doc_delete_range`; `cmd_paste` уже имеет
`ei` от `brd_doc_insert_block`; undo-группы могут вычислить длину из blob). В
`wrap_note_edit_apply` вернуть точный `brd_wrap_line_edited` **только** при
известных длинах; иначе — `line_invalidate`. Отдельно: для same-row delete_range
считать клетки удалённого текста, а не делать полный `linecells`-обход
(`cells_bump(doc, r0, 0)` → `cells_bump(doc, r0, -cells_walk(blob))`).

### 4.3 Дебаунс live-resize

Каждый `WM_SIZE` со сменой ширины в клетках делает `set_width` (все EST) +
`wrap_measure_viewport`; при видимой мега-строке это полный замер на каждый шаг
(~250 мс Debug / ~113 мс Release). Пропускать reflow во время `WM_ENTERSIZEMOVE`,
применять один раз на `WM_EXITSIZEMOVE` (или по таймеру 150–200 мс). Закрывает
known issue из статуса M6.

### 4.4 Дозавершить приёмку и Release

- B3 после §4.1; C (внешнее изменение → перечитывание); D (сплит Ctrl+F6, порядок
  wrap/copy_view от 02.11 живьём не проверялся); E (тоггл: первый ~250–320 мс, OFF
  дёшево, повторный ON при той же ширине быстрый); F (ресайз-baseline до §4.3);
  G (`flo exit: 0`, нет `cellofcol` с миллионами).
- Release: `gate.bat` (Debug + Release build + ctest) запустить по решению автора
  перед следующей вехой. **Код чекпойнта и правок приёмки в Release ещё не
  компилировался** — это первое, что проверить при возобновлении Release-гейта.

### 4.5 Backlog

- Partial layout (§6.1 старого хендоффа) — только если целевой станет строка 10 МБ;
  напоминание: конец строки она не спасает, сначала §4.3.
- No-wrap: первый глубокий запрос на свежем документе и no-wrap reload — O(col);
  find/replace не сеет чекпойнт (hit.col может быть серединой кластера).
- `prof:` в Release не печатается (`win_log_init` ставит `WIN_LOG_OFF`) — если
  понадобится живой Release-профиль, поднимать уровень при `BRED4_PROFILE=1`.
- ~~Стартовые `ERR unexpected SetIncrementalTabStop: hr=0x80070057`~~ **Закрыто
  2026-11-03**: DWrite требует положительный шаг, `0.0f` даёт `E_INVALIDARG`;
  вызов убран, формат остаётся с дефолтным tab stop (табы раскладываются
  cell-map). Заодно превью Open-диалога не читает каталог (`GetFileAttributes`
  + `empty_preview`), WRN `open-dlg: read failed` для папки исчез.

## 5. Контракты, которые нельзя ломать

- Чекпойнт в `BrdDeriv` row-local и **не** привязан к `version` карты: правка другой
  строки не должна его убивать; `note_edit` транслирует до early-return. Seed —
  только границы кластеров (`brd_grid_note_cell` зовут `note_cell_at`/`snap_col`/
  `cell_of_col`); структурные операции обязаны сбрасывать, иначе следующий запрос
  получит неверную клетку.
- `brd_grid_line_cells` заполняет чекпойнт только если он не задан — иначе
  `cells_before` каждой правки затирает mid-line seed'ы (это ловилось тестом).
- `range_ei`/`BrdGroupRange` несут только знак `delta_cols`; использовать их для
  точного wrap-реалайна нельзя (см. §4.2).
- `brd_wrap_snap_byte` — false для EST/однорядной строки; при неудаче вызывающий
  падает на `brd_doc_snap_col`.
- `win_session_install_file` принимает `s->meta.path` (self-path) — копия до
  `memset`; не убирать.
- `win_edit_set_doc(hwnd, NULL)` выключает wrap у панели; `split_reveal_pane`
  применяет wrap до `copy_view` при включении (старый контракт).

## 6. Щупы и гейты

`BRED4_PROFILE=1` → `prof:` в `bred4_dbg.log` (рядом с exe). Формат walks теперь
включает `snap <cl> / <calls>`; счётчики — `brd_grid_debug_walk_stats`
(cellofcol/rebuild/linecells/snap) и `brd_wrap_debug_walk_stats`.

INF-строки для живой приёмки (без `BRED4_PROFILE`): `reload: pane <n> old
<row>:<bytecol> anchor src=... line=... eol=... aff=... source=... sticky=...
cell=... -> new <row>:<bytecol>`; `reload anchor: cleared (save target
enc A->B eol A->B bom A->B)`; `mru: capture/touch/open ...` (source/src/line/
eol/aff/caret/ok) и `recovery: view stored ... cell=... aff=... -> ... aff=...`.

Гейт раунда (Release пока не собираем по решению автора):

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
"C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --test-dir build --output-on-failure -j1
MSYS_NO_PATHCONV=1 cmd /c build.bat DebugAsan
... ctest --test-dir build\DebugAsan ...
```

`gate.bat` (Debug + Release + ctest) — для возобновления Release-проверки.

Новые тесты: `test_brd_grid` — `CheckpointSurvivesUnrelatedEdit`,
`CheckpointTranslatesTabEdit`, `CheckpointStructuralInvalidation`,
`NoteEditDropsStaleMarkBeforeStable`; `test_brd_doc` — `TabEditUsesCheckpoint`,
`SnapColUsesCheckpoint`; `test_brd_wrap` — `wrap_snap_matches_grid`;
`test_session_win32` — `InstallFileAcceptsSelfPath`; диагностика
`Edit.MegaWrapCaretCost` — фаза sel-delete; `test_render_win32` — медианные
бюджеты. Новые: `test_brd_sesc` — `SourceLenMatchesEncode`,
`SourceToTextFloorsUnit`; `test_brd_file` — `SourcePointBomEol`,
`SourceLineStartEmptyLine`; `test_brd_save` — `SourceOffsetsMatchSerializedImage`;
`test_edit_win32` — `ReloadSourceAnchorRoundTrip/Eol/EolEmptyLine/
WrapBreakAffinity/ClampsPastEnd/FallsBackToCell`; `test_brd_mru`/`test_mru_win32` —
v5 offsets/at_eol/affinity; `test_recovery_win32` — v2 affinity.

## 7. Файлы и швы

Core: `src/core/brd_grid.{h,c}` (ck, note_cell/known/forget, note_edit,
cell_of_col, line_cells, snap-счётчики), `brd_doc.c` (snap_col, инвалидация),
`brd_wrap.{h,c}` (`brd_wrap_snap_byte`), `brd_sesc.{h,c}`
(`brd_sesc_source_len/source_to_text`), `brd_file.{h,c}`
(`brd_file_source_point/source_line_start`), `brd_save.{h,c}`
(`BrdSourceOffsets`, `brd_doc_source_offsets`).
Платформа: `win_edit_view.c` (`note_cell_at`, `note_caret_cell`, `edit_cell_of_col`,
`win_edit_cell_of_col`, wrap-ноты), `win_edit_edit.c` (seed перед правками),
`win_edit_ctl.c` (`snap_col_here`, restore_view/at_cell, debug_set_selection,
banchor, capture/restore_reload_anchor, affinity), `win_edit.h`/
`win_edit_internal.h`, `win_main_save.c` (`doc_reload_preserve_view`,
`target_changed`), `win_mru.c`/`win_main_mru.c` (v5), `win_recovery.c`/
`win_main_recovery.c` (v2), `win_session.c` (self-path), `win_main_menu.c`
(грейд по `meta.path[0]`).
Тесты: `test_brd_grid/doc/wrap/session_win32/edit_win32/render_win32.c`,
`test_brd_sesc/file/save/mru/recovery`.
Доки: `docs/notes/handoff_wrap_perf.md` (§3/§4/§6), `docs/ARCHITECTURE.md` §8/§11.

## 8. Риски и известные остатки

- Первый глубокий запрос на свежем документе без чекпойнта (no-wrap reload) — O(col).
- Find/replace в глубине мега-строки — O(offset) (hit.col может быть серединой
  кластера, seed не делаем).
- Del/paste/undo на мега-строке — 250–450 мс, пока не сделан §4.2.
- Live-resize с видимой мега-строкой — фризы на каждый шаг, пока не сделан §4.3.
- Release-сборка после этого раунда не проверялась.
- Байтовый якорь Reload As/MRU применяется безусловно: при изменении файла
  offset дрейфует и клампится к концу строки; контекстных привязок нет.
- Sticky инвалидируется на `set_doc` и при смене save target (encoding/EOL/BOM);
  same-target save (Save As с теми же настройками; Ctrl+S доступен только для
  dirty) байт-точен и sticky сохраняет.
- MRU v5 не читает v4 (список и история find/replace сбрасываются один раз);
  recovery v2 не читает v1 (старые файлы остаются foreign и не восстанавливаются).
- `caret_cell` в recovery остаётся block-only/dormant; affinity добавлена в v2.
- ASan-флейк `sample_minified_h_scroll_frames` закрыт медианой; при новых кадрах смотреть
  медиану, not worst.
