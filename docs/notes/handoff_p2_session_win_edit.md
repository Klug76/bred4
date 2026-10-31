# Handoff: следующая задача — P2 (DocSession и разрез `win_edit.c`)

> Статус: **P1 полностью закрыт 2026-10-31** (3.1–3.10, тестовая инфраструктура,
> `/WX`, ASan). **P2, срез A (DocSession) выполнен 2026-10-31**: модуль
> `win_session.{h,c}` (структура `WinSession`, `WinDocMeta`), тест
> `test_session_win32`, ctest 31/31 в Debug и ASan. Уточнение к §4: чистый
> предикат dirty (`saved_once || hist.pos > 0`) сразу после Save даёт true
> (история не пуста) — это вернуло бы `*` в заголовке и prompt при закрытии
> сохранённого файла. Реализовано поле `dirty` с единственным писателем
> (install/save/note): правило 24.10 сохранено. **P2, срез B (разрез
> `win_edit.c`) выполнен 2026-10-31**: `win_edit_internal.h` +
> `win_edit_view/edit/input/ctl.c`, поведение и публичный `win_edit.h` не
> менялись, ctest 31/31 в Debug и ASan, `test_edit_win32` 119/119.
> **Разрез `win_main.c` выполнен 2026-10-31**: контроллер + `win_main_save.c`
> (save/new/reload), `win_main_menu.c` (меню/статус), `win_main_mru.c` (MRU UI),
> `win_main_recovery.c` (recovery orchestration), `win_main_internal.h`
> (extern-состояние и прототипы); ctest 31/31 в Debug и ASan.
> **Следующий — единый error contract (§6.3): план утверждён 2026-10-31 и
> выполнен 2026-10-31** (`handoff_p2_error_contract.md`, итог в §10); Debug и
> ASan — 31/31, `/W4 /WX` чисто. **§6.4 (renderer: typed handles, designated
> init, diagnostics seam, keyed/LRU-кэш, приоритет каретки) выполнен 2026-10-31**;
> остаются `DocSession` (§6.2) и дрейф документации (§10 аудита).
> Ниже — установленные факты и шаги (A и B оставлены как отчёт).

Дата: 2026-10-31. Debug и ASan — `ctest 30/30` (47.7 s / 67.3 s). Открытых
P0/P1-пунктов аудита нет.

## 1. Текущее состояние

- Закрыто: P0 1.1–1.6; P1 3.1–3.10; recovery 3.6 (карантин вместо удаления,
  liveness claim'ов, один handle); тестовая инфраструктура (block-boundary wrap,
  wrap в monkey, таймауты); `/WX`; ASan (`build.bat DebugAsan`).
- Тесты: 30 целей ctest; `test_edit_win32` 118, `test_brd_wrap` 30,
  `test_recovery_win32` 15, `test_brd_doc` 87, `test_render_win32` 40, оба
  monkey по 1. Валидированные стресс-циклы monkey: split 120, base 60 — чисто.
- `/W4 /WX` для всех целей, кроме `bred4_bench` (vendored `ubench.h`).
- Правила: SVN не трогать; `bred4.exe` не запускать без явного разрешения
  (тестовые exe — можно). Сборка из корня:
  `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`; полный ctest — ручной гейт:
  `"…/ctest.exe" --output-on-failure -j1` из `build/`.
- `memo.md` сейчас 37.3 КБ: следующая запись, скорее всего, требует ротации
  (перенести всё ниже `<!-- LOG -->` в `archive/memo-full-<дата>.md`).

## 2. Что дальше по аудиту

Аудит §6.2 (единый владелец состояния) и §6.1 (разрез god-модулей); порядок из
`archive/memo-full-2026-10-30.md:261`: сначала слияние
`DocMeta`/`BrdFile`/`BrdDoc`, затем разрез god objects (`win_edit.c` первым).
Оценки аудита: P2 — `DocSession`/error contract — L; разрез `win_edit.c` —
M–L. Фактически A ниже — S–M (извлечение состояния без изменения поведения),
B — M.

## 3. Установленные факты: три источника состояния

- **`DocMeta g_meta`** (`src/platform/win32/win_main.c:60-71`): `path[MAX_PATH]`,
  `canon[MAX_PATH]` (кэш канонического пути на время «горячего» файла),
  `mru_encoding` (запрошенная кодировка или `BRD_MRU_ENC_AUTO`), `encoding`
  (save target), `bom`, `eol_policy` (`BRD_EOL_NONE` = as-is), `dirty`,
  `saved_once` («dirty становится sticky после первого сохранения»),
  `notified_changed` (один prompt/тост на состояние), `disk` (mtime/size
  загруженного файла).
- **`BrdFile`** (`src/core/brd_file.h:50-61`): `raw_buf/raw_size`,
  `encoding` (кодировка файла при загрузке), `bom_len` (0/2/3),
  `is_binary`, `odd_tail`, `escape_count`, `raw_lines`, `line_count`.
- **`BrdDoc`** (`src/core/brd_doc.h:95-118`): `file` (borrowed), `line_count`,
  `content_version`, `escape_count`, `max_cells*`, `hist`, `paste_eol`
  (EOL новых разрывов), `is_mixed_eol`, scratch-кэш.
- **Dirty** живёт отдельным полем и пересчитывается только по
  `BRED4WM_DOC_CHANGED` (`win_main.c:1592-1604`). Правило 24.10 —
  `doc_dirty_recheck` (`win_main.c:1244-1254`):
  `dirty = saved_once || doc->hist.pos > 0`. То есть до первого сохранения
  undo до нуля очищает dirty; после первого сохранения dirty sticky и
  снимается только save/load/new. Поле пишется вручную ещё в четырёх местах:
  `meta_after_load` (`:540-542`), `meta_after_new` (`:557-559`), успешное
  сохранение (`:849-851`, там же `saved_once = true`), `recovery_install`
  (`:358-360`, `dirty = true, saved_once = true`).
  `notified_changed` пишется в `meta_after_*`, при сохранении и в
  prompt внешних изменений (`:1396-1420`).
- **Кодировки**: три значения — `BrdFile.encoding` (как прочитан файл),
  `g_meta.encoding` (куда сохранять; меняется Save As), `g_meta.mru_encoding`
  (запрос/auto для MRU и Reload). Загрузка: `brd_file_from_mem_enc/force` →
  `meta_after_load` (`:516-547`). Сохранение: `g_meta.encoding = enc`,
  `mru_encoding = enc` (`:842-845`).
- **EOL**: реальные EOL — по строкам в `BrdLine`/`BrdFile`; `doc->paste_eol` —
  EOL новых Enter/paste; `doc->is_mixed_eol`; `g_meta.eol_policy` — override
  при сохранении. Сохранение с override обновляет `paste_eol`
  (`:846-847`); новый документ — UTF-8/no BOM/CRLF (`meta_after_new`).
- **Путь/диск**: `path` (показ), `canon` (identity, MRU, recovery; пусто у
  NoName), `disk` сравнивается в `doc_open_with_recovery` (`:665-674`).
  `meta_after_load` нормализует `/` → `\` в path.
- **Владение**: `free_doc` закрывает doc, затем file
  (`win_main.c:137-147`); `BrdDoc.file` только borrowed. `doc_new`
  создаёт новый doc до освобождения старого (`:737-758`); порог пула даёт
  предсказуемый отказ. Recovery-загрузка сама заполняет `g_meta` из
  `RecoveryInfo` (`recovery_install`, `:328-387`), а pending view/placement
  остаются в `win_main`.
- `win_main.c` **не входит ни в одну тест-цель** — поэтому состояние надо
  выносить в отдельный TU, иначе его нельзя покрыть юнит-тестами.
- `win_edit.c` сейчас 3733 строки, 131 определение верхнего уровня,
  `EditState` — 39 полей (`win_edit.c:44-87`), `edit_proc` ~475 строк
  (`:2732-3207`). В `CMakeLists.txt` `win_edit.c` компилируется напрямую в
  четырёх целях: `test_edit_win32`, `test_edit_matrix_win32`,
  `test_monkey_win32`, `test_monkey_split_win32` (`:152-213`); любое
  разбиение требует обновить все четыре списка.

## 4. Вариант A (рекомендуется первым): `DocSession`

**Где.** Новый модуль `src/platform/win32/win_session.{h,c}` — в platform, не в
core: он владеет путями/кодировками/статистикой диска (`WinFileStat`) и позже
стыкуется с recovery, а core должен остаться без `windows.h` (проверяется
`core_pure`).

**Что внутри.** Одна структура `WinSession` (можно оставить имя `DocMeta` и
вложить в неё) с инвариантами:

- владеет `BrdFile *file` и `BrdDoc *doc`; `doc->file == file`; освобождение
  строго doc → file; замена только через `install_*`-функции, которые
  создают новое до освобождения старого (как `doc_new` уже делает);
- поля `path/canon/mru_encoding/encoding/bom/eol_policy/disk`;
- dirty не хранится как независимый bool: один предикат
  `win_session_dirty(s)` = `saved_once || (doc && doc->hist.pos > 0)`
  (сохранить поведение 24.10), `saved_once` сбрасывается в `install_new`,
  `install_file`, `save_committed`, ставится в `install_recovery` и
  `save_committed`;
- `notified_changed` остаётся полем сессии;
- API-набросок: `win_session_new`, `win_session_install_file(s, file, path,
  enc, bom)`, `win_session_install_recovery(s, …)` (поля `RecoveryInfo` без
  pending view/placement), `win_session_save_committed(s, path, enc, bom, eol)`,
  `win_session_dirty`, `win_session_note_doc_changed` (пересчёт + «изменилось
  ли» для title), `win_session_disk_matches`, `win_session_fill_recovery_info`,
  `win_session_mru_encoding`.

**Шаги (каждый — сборка + целевые тесты):**

1. Скелет `win_session.{h,c}` + новый `tests/test_session_win32.c` (без HWND,
   линкуется с `win_session.c` + `VMEM_SRC`; в CMake — `bred4_add_test` +
   таймаут, всего целей станет 31). Покрыть: new → dirty=false; правка →
   true; undo до нуля до первого save → false; save_committed → false;
   правка после save → true; undo до нуля после save → true (sticky);
   install_file заполняет path/enc/bom/disk и делает clean; install_recovery
   → dirty=true при `hist.pos == 0`; `fill_recovery_info` ↔ install
   round-trip; `disk_matches` true/false; destroy освобождает doc+file
   (`flo_live_state` = 0).
2. Перевести `meta_after_load`/`meta_after_new` и успешное сохранение на
   сессию. Для механического перехода допустим временный алиас
   `#define g_meta (g_session.meta)`; `#define g_doc (g_session.doc)` тоже
   работает как lvalue, но лучше сразу заменить чтения на аксессоры.
3. Перевести `recovery_install` (`:347-360`) и `recovery_write_if_dirty`
   (`:406-435`) на `install_recovery`/`fill_recovery_info`; pending view/
   placement остаются в `win_main`.
4. Убрать `g_file`/`g_doc`/`g_meta`, оставить `static WinSession g_session`;
   `panes_set_doc(g_session.doc)` вызывается контроллером после install.
5. Проверить поведение: title `*`, меню Save enabled, prompt внешних
   изменений, recovery на session end, Save As, Reload As, New, MRU.
6. Полный ctest + ASan.

**Решения внутри A (нужны от автора):**

- dirty: оставить sticky-правило 24.10 (рекомендация — да, нулевой риск) или
  сделать точное «undo к сохранённому состоянию очищает dirty» через
  `saved_hist_pos` (история не триммится, `pos` стабилен; после Save
  запоминать `hist.pos`, dirty = `pos != saved_pos`, для recovery —
  sentinel «никогда не сохранён»). Это изменение поведения, его надо
  отдельным решением.
- `DocMeta` переименовать в `WinDocMeta` и перенести в `win_session.h`
  (рекомендация) или оставить в `win_main.c` как поле.
- API: конкретная структура + free-функции (рекомендация для C-проекта) или
  opaque handle.

**Риски.** Recovery-путь вручную выставляет `saved_once/dirty` — при переносе
не потерять «восстановленный буфер грязный»; `doc_reload_preserve_view` и
`mru_capture_view` завязаны на панели и остаются в `win_main`; внешние
изменения файла читают `disk`; `doc_id` документа должен меняться при каждом
install (от этого зависит wrap-раскладка панелей); MRU хранит path/encoding
отдельно — сессия лишь отдаёт значения.

## 5. Вариант B (после A): разрез `win_edit.c`

Цель — механический перенос без изменения поведения и публичного API
(`win_edit.h` не трогаем). Внутренний заголовок
`src/platform/win32/win_edit_internal.h`: `EditState`, константы, прототипы
функций, общих для нескольких TU.

Естественные швы (текущие строки):

| Файл | Содержимое | Строки |
|---|---|---|
| `win_edit_view.c` | geometry/scroll, wrap layout glue, caret/goal, selection, wrap invalidation after an edit | 102-809 |
| `win_edit_edit.c` | delete-selection ops, tail of an edit, cross-pane notification, typing, delete, undo/redo, clipboard/paste, movement, block moves, command execution | 810-2452 |
| `win_edit_input.c` | mouse, timers, `edit_proc` | 2453-2648, 2649-2731, 2732-3207 |
| `win_edit_ctl.c` | регистрация/создание, `set_doc`, DPI/wrap, публичный API, debug-швы | 3208-3733 |

Порядок: (1) вынести только internal header, ничего не двигая; (2) по одному
переносить секции; после каждого шага — сборка и целевые тесты; (3) обновить
списки источников во всех четырёх CMake-целях; (4) финальный полный ctest +
ASan. Приёмка: `test_edit_win32` 118/118, matrix 9/9, оба monkey, render 40/40
без изменений.

Риски: статические функции используются в нескольких секциях (прототипы в
internal header); `EditRendererVtbl` и `EditRenderer` остаются непрозрачными
(из `win_edit_renderer.h`); `EditState` не менять по layout; макросы/константы
файла нужно разделить; `edit_proc` переносится целиком.

`win_main.c` (2001 строка, секции save/new/reload 704-944, menus 945-1127,
layout 1128-1189, main window 1190-1269, MRU 1270-2001) разрезается после
`win_edit.c`: session (уже вынесен вариантом A), save flow, recovery
orchestration, menus/status, window. Не совмещать с A в одном шаге.

## 6. Решения для автора

1. Первый срез: A (`DocSession`, рекомендация) или сразу B.
2. Dirty: sticky 24.10 (рекомендация) или точное `saved_hist_pos`.
3. `DocSession` — platform-модуль (рекомендация) или попытка в core.
4. Переименовывать `DocMeta` → `WinDocMeta` (рекомендация) или оставить имя.
5. Делить ли `win_main.c` в том же проходе (рекомендация — нет).

## 7. Проверка

```
cd E:/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
```

Полный ctest из `build/`:

```
"C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --output-on-failure -j1
```

Ожидание: 30/30 (31/31 после `test_session_win32`), без предупреждений (`/WX`).
ASan:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat DebugAsan
```

затем тот же ctest из `build/DebugAsan` (рантайм ASan уже рядом с exe).

Целевые для A: `test_session_win32`, `test_recovery_win32`,
`test_edit_win32`, `test_edit_matrix_win32`, `test_monkey_split_win32`.
Целевые для B: `test_edit_win32`, `test_edit_matrix_win32`, оба monkey,
`test_render_win32`.

## 8. Ссылки

- Аудит: `docs/notes/audit_2026-10-30.md` §6.1 (god-модули), §6.2 (владелец
  состояния), §6.3 (контракт ошибок), §9 (P2).
- Порядок и мотивы: `archive/memo-full-2026-10-30.md:261`; текущее «Дежурное»
  в `memo.md` (Recovery, пул, статус вех).
- Документация модели: `docs/ARCHITECTURE.md` (слои `BrdFile → BrdDoc →
  BrdView`), `docs/PLAN.md`.
- Тестовые швы: `WIN_LOG_TEST`, `WIN_TOAST_TEST`, `BRED4_TEST_ASSETS_DIR`,
  `BRED4_MONKEY_VALIDATE/TRACE`, `BRED4_RECOVERY_DIR` — см. `memo.md`
  («Инструменты»).
