# План фиксов core по аудиту 2026-12-07

Источник: `docs/notes/audit_core_2026-12-07.md`.
Код не меняется этим документом. Приоритет — P1 (корректность),
затем дешёвые P2-расхождения, затем структурные разрезы, затем
гейты/гигиена. Каждая фаза заканчивается гейтом и отдельным
коммитом; Win32-часть проверяется на Windows-машине.

## 0. Решения, которые нужно зафиксировать до кода

| # | Вопрос | Предложение | Альтернатива |
|---|---|---|---|
| D1 | Предел размера редактируемого документа | `BRD_MAX_DOC_BYTES = 256 МиБ` **внутренних** байт, проверка до мутации, `false` + тост платформы. Обязательно проверить, что cap не блокирует законные загрузки: raw-файл 256 МиБ после декодирования может быть больше (escape'ы/CP1251/UTF-16); если блокирует — поднять до 384 МиБ | 384 МиБ (75 % пула) сразу — больше запас для загруженных файлов, меньше undo; 512 МиБ — без запаса |
| D2 | Обрезка undo | Резать только целые группы, **не переходя saved-baseline**; ввести `BrdHistory.base_state_id`; порог 80 % занятого пула, цель 60 %. Без save (`has_saved == 0`) резать свободно; при `saved_pos == 0` — не резать | Разрешить терять baseline с предупреждением (dirty перестанет очищаться) — не рекомендуется |
| D3 | Конвенция viewport | Сначала локальный фикс TTY (`cells+1` для reveal), затем поле `layout_cells` в `BrdEditViewport` и один конструктор на платформу | Оставить два конструктора (win/mac) как есть |
| D4 | Объём структурных работ | Механический разрез `brd_edit_state.c` + тег `BrdEditInfo`; полную декомпозицию состояния/pimpl `BrdDoc` отложить | Сразу подструктуры и pimpl — L, высокий churn |

D1 и D2 — продуктовые решения; без них фазы A2/A3 не начинать.
D3/D4 можно принять по умолчанию.

---

## Фаза A — P1: остановить порчу данных и abort

### A0. Замеры и фиксация D1/D2

- Замерить внутренний размер после декодирования для репрезентативных
  файлов у границы `BRD_MAX_FILE_SIZE`: UTF-8, CP1251/866 (рост в
  1–2×), UTF-16 (1.5×), битые байты (escape 3×). Выбрать
  `BRD_MAX_DOC_BYTES` так, чтобы законные загрузки не блокировались.
- Замерить занятость 512-МБ пула на 100-МБ документе после серии
  delete/replace-all; выбрать порог trim (80/60 %) и оценить, сколько
  групп реально освобождается.
- Написать мини-дизайн trim в 10–15 строк: saved_pos, `base_state_id`,
  поведение без save, ограничение «saved стал базой». Приложить в
  этот план (раздел A3) до кода.
- Подтвердить TTY off-by-one отдельным probe-тестом (см. B1) до
  фикса, чтобы не чинить гипотезу.

**Оценка:** S (0,5 дня). **Выход:** D1/D2 зафиксированы, числа
в плане; без них A2/A3 не начинать.

### A1. Guard результата Replace All

**Где.** `src/core/brd_doc_series.c` (`apply_series_common`,
`brd_doc_replace_matches`, `brd_doc_replace_spans`),
`src/core/brd_doc.h` (контракт), `src/core/brd_doc_series.c`
(`row_delta`).

**Что.**
1. В `apply_series_common` заменить `uint32_t removed/added/out_len`
   на `uint64_t`; перед `brd_malloc` проверить
   `out_len <= UINT32_MAX` и `out_len <= BRD_MAX_DOC_BYTES`.
2. В `brd_doc_replace_matches`/`replace_spans` считать результат
   `doc_text_bytes - Σold + count·new` в `uint64_t` до `apply` и
   отклонять при превышении `BRD_MAX_DOC_BYTES`; payload-размер тоже
   проверять на `UINT32_MAX` (в `replace_matches` сейчас нет).
3. `row_delta` считать в `int64_t`, `col_after` писать только после
   проверки диапазона `uint32_t`; иначе отказ до apply.
4. `brd_doc_replace_block` уже проверяет `need > UINT32_MAX`
   (`brd_doc_block.c:434-437`) — оставить, добавить тот же
   `BRD_MAX_DOC_BYTES`-guard по точному результату.

**Тесты.**
- `tests/test_brd_search.c` (`ReplaceAll*`): 50 тыс. совпадений
  × 100 КБ замены (логический результат ~5 ГБ, payload ~1 МБ) →
  `false`, документ и история не изменены, `brd_doc_validate`.
- Вариант с `doc->max_bytes`, выставленным в 6 ГБ (тестовый шов),
  должен дойти до `apply_series_common` и вернуть `false` по
  `out_len > UINT32_MAX`, не выделяя гигабайты.
- `test_brd_doc.c`: тот же кейс через `brd_doc_replace_matches`;
  undo/redo не появляются.
- Существующие `ReplaceAllSeries`, `ReplaceAllWithEmptyReplacement`,
  `ReplaceAllKeepsEscapeAccounting` должны остаться зелёными.

**Оценка:** S–M (0,5–1 день). **Риск:** средний — меняется контракт
`false` для слишком большой замены; платформе нужен внятный тост.

### A2. Бюджет документа: единая проверка роста

**Где.** `src/core/brd_doc.h/.c`, `brd_doc_series.c`,
`brd_doc_block.c`, `brd_edit_state.c` (paste/type), `brd_save.h`
(документация).

**Что.**
1. Добавить `uint64_t max_bytes` в `BrdDoc` (default
   `BRD_MAX_DOC_BYTES`); в `brd_doc_new`/`brd_doc_from_file`/
   `brd_doc_from_snapshot` — установка default. Тестовый шов
   `brd_doc_debug_set_max_bytes(doc, n)` (только для тестов).
2. **Не вызывать `brd_doc_text_bytes` на каждый ввод**: он
   пересчитывает O(строки) после каждой правки. Ввести инкрементальный
   `uint64_t text_bytes_live`, обновляемый в точках мутации (у них уже
   есть дельты/EI), либо обновлять сам `text_bytes` в `touch`-точках.
   `brd_doc_text_bytes` остаётся ленивым для save/lex/print; в debug
   `brd_doc_verify` сверяет `text_bytes_live` с полным пересчётом на
   load/save. Общий helper `brd_doc_can_grow(doc, extra_bytes)`:
   `text_bytes_live + extra <= max_bytes`; при отказе вернуть
   `false`; платформа показывает «Document is too large» по общему
   `false` от команды (или добавить `BrdDoc.last_edit_error` — см. п.4).
3. Проверить все точки роста:
   - `brd_doc_insert_cp`/`insert_bytes`/`overwrite_cp`;
   - `brd_doc_insert_block` (точная сумма pieces + EOL);
   - `brd_doc_replace_matches`/`spans`/`block` (точный результат);
   - `brd_doc_indent_range`/`convert_indent` (рост до `tab_size`
     на строку);
   - paste/block-paste идут через `insert_block` — покрываются.
4. Для UX: добавить в `BrdDoc` `uint8_t last_edit_error`
   (`BRD_DOC_ERR_NONE/SIZE/OOM/INVALID`) или публичный
   `brd_doc_last_error(const BrdDoc*)`; платформа читает после
   `false` и показывает причину. Минимальный вариант — только
   `BRD_DOC_ERR_SIZE` и общий тост в replace-all/paste.
5. `brd_save`/`brd_snapshot` не ограничивать этим лимитом: они
   читают существующий документ; лимит — только на рост.

**Тесты.**
- `test_brd_doc.c`: `max_bytes` маленький; вставка/замена/indent,
  пересекающие лимит, возвращают `false`, документ не изменён,
  undo/redo пустые.
- Рост ровно до лимита проходит; +1 байт — нет.
- Инкрементальный счётчик: после случайной серии
  insert/delete/enter/merge/series/block `text_bytes_live` равен
  `brd_doc_text_bytes` (debug-проверка; ловит забытую точку роста).
- `test_edit_state.c`: typing/paste за лимитом не шлют note,
  каретка/выделение не двигаются.
- Платформенный тест (`test_edit_win32`/`test_edit_mac`): тост
  или лог причины (где есть шов).

**Оценка:** M (1–1,5 дня). **Риск:** средний — точки роста легко
пропустить; нужен аудит всех вызовов `brd_doc_*`, меняющих текст.

### A3. Обрезка undo по бюджету пула

**Где.** `src/core/brd_history.h/.c`, `brd_doc_undo.c`,
`brd_doc.h`, `docs/notes/pool_budget.md`.

**Что.**
1. В `BrdHistory` добавить `uint64_t base_state_id` (состояние
   контента на позиции 0 после обрезки) и
   `uint64_t payload_bytes` (живой payload в пуле).
2. `brd_doc_state_id` возвращает `base_state_id` при `pos == 0`.
   `brd_history_init` — 0; `brd_history_free` — сброс.
3. `payload_bytes` обновлять в `push` (+= text_len), при
   coalesce (`flo_realloc` — на дельту), при drop redo-tail в `push`,
   `discard_redo`/`free`/`trim` (-= text_len). В debug сверять с
   суммой `text_len`.
4. `brd_history_trim(pool, h, target_bytes)`:
   - не работает при `group_depth > 0`;
   - режет только по `group_start` (целые группы);
   - `saved_pos`: `INT_MAX`, если `!has_saved`; 0, если
     `saved_state_id == 0` или `base_state_id == saved_state_id`;
     иначе индекс op с `state_id == saved_state_id` + 1; не найден →
     0 (trim запрещён);
   - `cut <= saved_pos`; при `has_saved && saved_pos == 0` обрезка
     запрещена;
   - `base_state_id = ops[cut-1].state_id`;
   - `flo_free` payload'ов, `memmove` ops, корректировка
     `pos/count/payload_bytes`; `state_seq` не трогать;
   - возвращает число освобождённых групп/байт.
   После trim, где saved стал базой, новые группы не режутся до
   следующего save — это осознанное ограничение (dirty не должен
   «залипать»); зафиксировать в комментарии.
5. Триггер: в начале мутации (до аллокаций), когда `flo_avail(pool)`
   ниже 20 %; цель — вернуть свободными ~40 %. Вызывать из
   `brd_doc_*` перед первой аллокацией, не из `brd_history_push`
   после мутации.
6. Если после тримминга бюджета не хватает — A2-helper отказывает
   росту (`false`), а не доводит до `flo_alloc` → `abort`.
7. Тост «Old undo steps were dropped» — платформа, по счётчику
   `trimmed_groups` из core (новый out-параметр/поле).

**Тесты.**
- `test_brd_history.c`: группы режутся целиком; `pos`/`count`/
  `state_seq`/redo-хвост корректны; payload освобождён.
- `test_brd_doc.c`: long edit run с большими payload'ами; после
  trim свободное место выросло, оставшиеся undo/redo работают.
- Saved-baseline: save в середине, trim не переходит saved_pos;
  undo до saved по-прежнему даёт clean (`brd_edit_dirty`).
- Saved в позиции 0 (новый/загруженный файл): trim ничего не режет.
- Trim при открытой группе — no-op.
- After-trim `brd_doc_state_id` в pos 0 == `base_state_id` ==
  state_id последнего удалённого op.
- Стресс: 100 МБ doc, повторные delete/replace-all, свободное место
  не уходит в ноль, процесс не abort'ится (ASan).

**Оценка:** M–L (2–3 дня). **Риск:** высокий — dirty/saved
семантика; сначала тесты и мини-дизайн в этом файле, потом код.

### A4. Гейт фазы A

- `./build.sh Debug`; `ctest --test-dir build/Debug -LE perf`.
- `./build.sh DebugAsan`; `ctest --test-dir build/DebugAsan -LE perf`
  (известный флейк `sample_minified_h_scroll_frames` не чинить здесь).
- Windows: `build.bat Debug`; `test.bat fast`; затем `test.bat full`.
- Release — только по указанию автора.
- Новые тесты A1–A3 в `fast`/`core`; стресс — `slow`.

**Выход фазы:** crafted replace-all не портит кучу; рост за лимит
даёт `false`, не abort; trim освобождает пул, не ломая dirty;
гейты зелёные.

---

## Фаза B — дешёвые P2-расхождения

### B1. TTY viewport: правый край

**Где.** `src/platform/tty/tty_app.c`, `tty_keys.c`, `tty_render.c`;
`tests/test_tty_app.c`; при необходимости `brd_edit_state.h`.

**Что.**
1. Сначала failing-тест: длинная строка, wrap off, каретка в
   последней видимой колонке — `h_scroll` должен остаться 0.
2. Развести viewport'ы, как win/mac: `a->vp[i]` — layout floor для
   `brd_edit_wrap_sync`; для `brd_edit_move`/`finish_caret`/`clamp`
   передавать `cells+1` (helper `tty_core_viewport`).
3. Проверить gutter: `vp.cells` уже вычтен; +1 применять после
   вычитания.
4. Средний срок: ввести `layout_cells` в `BrdEditViewport`
   (B5) и убрать helper.

**Тесты.** `test_tty_app`: правый край, `h_scroll`, caret CUP;
существующие mouse/wrap/split-кейсы.

**Оценка:** S (0,5–1 день). **Риск:** низкий; поведение видно
только на длинных строках.

### B2. `BrdLineBytes`: pool-guard и const-честность

**Где.** `src/core/brd_doc.c`, `brd_doc.h`, `brd_history.c`,
`flo_pool.h`.

**Что.**
1. В debug (`FLO_DEBUG_MODE > 0`) проверять
   `flo_is_ptr_in_area(doc->pool, src)` в `brd_doc_insert_bytes`,
   `brd_doc_insert_block`, `brd_history_push`; при попадании —
   `brd_oom_report` + `abort` (контракт нарушен) или `false` +
   `BRD_DOC_ERR_INVALID` (решить по месту; для внутренней ошибки
   лучше assert).
2. `brd_doc_validate`/`brd_doc_recount_escapes` принимают
   `BrdDoc*` (они и так мутируют scratch); обновить call sites,
   тесты и комментарии.
3. Документировать в `brd_doc.h`: `BrdLineBytes` — borrowed,
   только synchronous, не хранить между вызовами.

**Тесты.** Компиляция всех call sites; существующие
`test_brd_doc`/`test_brd_snapshot`/`test_brd_save`; отдельный
debug-кейс на `flo_is_ptr_in_area` (если проверка возвращает
`false`, а не abort).

**Оценка:** S (0,5–1 день). **Риск:** низкий.

### B3. Атомики и контракт потоков печати

**Где.** `src/core/brd_doc.c` (`g_doc_id`), `brd_print.h`,
`brd_lex_vm_blob.c`, `brd_lex_vm.c` (debug-счётчики).

**Что.**
1. `g_doc_id` → `_Atomic uint32_t` (`<stdatomic.h>`), генерация
   `atomic_fetch_add`.
2. В `brd_print.h` явно: creation/destruction сериализуются с
   UI-документами (или создаются только на UI); это соответствует
   текущему win/mac-коду.
3. Если решено делать creation потокобезопасным: `call_once`/
   мьютекс для `g_state/g_grammar`; per-`BrdLex` счётчики
   fast-path вместо глобалов.
4. `brd_lex_vm` debug-счётчики: per-VM или `_Atomic uint64_t`.

**Тесты.** Существующие print/lex; при выборе «thread-safe» —
TSan-прогон (mac clang) на двух потоках создания layout'ов;
иначе — статическая проверка и комментарий-контракт.

**Оценка:** S (0,5–1 день). **Риск:** низкий.

### B4. Find-кэши и static asserts

**Что.**
1. В `find_hit_valid`/`find_total_valid` добавить `doc_id`
   (как в `BrdFindCountCache`); сброс при несовпадении.
2. `_Static_assert`:
   - `sizeof(BrdLine) == 16 + 2*sizeof(void*)` (32 на x64,
     24 на 32-bit);
   - `sizeof(BrdOpSelSnap) == BRD_SEL_SNAP_BYTES`;
   - `offsetof`/`sizeof` для `SNAP_HEADER_SIZE` и ключевых
     полей `BrdEditInfo` — только если не ломает 32-bit.
3. `BrdDoc.paste_eol` — `brd_doc_set_paste_eol()` с проверкой
   `BRD_EOL_NONE..CRLF`; перевести win/tty/mac call sites.

**Тесты.** `test_edit_state` (find после swap_doc),
`test_brd_doc` (setter/валидность), сборка x64/32-bit (если есть).

**Оценка:** S (0,5 дня). **Риск:** низкий.

### B5. Viewport API (если принято D3)

Добавить `layout_cells` в `BrdEditViewport` (0 = `cells`) и
named-конструкторы `brd_edit_viewport_view/layout`; перевести
win/mac/tty, убрать `win_edit_wrap_viewport`/`wrapViewport`
дублирование по мере возможности. Тесты: существующие
`test_edit_state`, `test_render_win32`, `test_edit_mac`,
`test_tty_app`; новый кейс «TTY last column». Оценка S–M
(1 день). **Риск:** средний — много call sites.

---

## Фаза C — структурные разрезы

### C1. Разрез `brd_edit_state.c` по доменам

**Где.** `src/core/brd_edit_state.c` (6486 строк),
`brd_edit_state.h`, новый `brd_edit_state_internal.h`,
`CMakeLists.txt` (`BRED4_CORE_SOURCES`).

**Что.**
1. Вынести общие static-хелперы (`es_wrap_*`, `es_snap_*`,
   `edit_cell_of_col`, `caret_changed`, `es_txn_*`, `es_bb_*`)
   в internal header; структуры `EsTxn`/`EsByteBuf`/`EsSpanSet`/
   `EsBlockEdit` — туда же.
2. Разрезать по секциям:
   - `brd_edit_move.c` — movement/scroll/reveal/goal;
   - `brd_edit_block.c` — block/axis;
   - `brd_edit_clip.c` — clipboard/copy/cut/paste;
   - `brd_edit_find.c` — find/match/reveal;
   - `brd_edit_persist.c` — capture/restore/reload/view entry;
   - `brd_edit_wrap.c` — wrap management/anchor/scan-step;
   - `brd_edit_core.c` — typing/txn/commands/deletes/lifecycle.
3. Публичный API и порядок функций не меняются; `static`
   хелперы получают префиксы по файлам.
4. CMake: добавить файлы в `BRED4_CORE_SOURCES`; `core_pure`
   подхватит автоматически.

**Тесты.** Полный `test_edit_state` (173), `test_edit_replay`,
`test_edit_matrix_win32`, `test_edit_win32`, `test_tty_app`,
mac `test_edit_mac`. Оракул — байтовое равенство replay.
Никаких изменений поведения; diff — только перемещение.

**Оценка:** M (2–3 дня). **Риск:** средний — merge-конфликты;
делать в спокойном окне, одним механическим коммитом(ами).

### C2. `BrdEditInfo`: тег и валидатор

**Где.** `src/core/brd_doc.h`, `brd_view.c`, `brd_edit_state.c`,
`brd_doc.c`, `brd_doc_{undo,series,block}.c`, платформы.

**Что.**
1. Шаг 1 (без изменения структуры): конструкторы
   `brd_ei_single/range/series/block/prefix`, которые заполняют
   существующие bool-поля согласованно; `brd_ei_validate` в debug
   проверяет взаимоисключающие наборы bool'ов, `range_len_known`
   только с range/single, `series_count`/`block_run_count` и
   указатели, `line_deltas` только prefix, `next` без циклов.
   Убрать ручную сборку в `es_range_ei`/`win_edit_edit.c`.
2. Шаг 2: добавить `BrdEditKind kind` со значением
   `BRD_EI_LEGACY = 0` (derive из bool'ов); все новые конструкторы
   ставят явный kind; потребители постепенно переводятся на
   `switch (kind)`.
3. Шаг 3: после миграции убрать `LEGACY` (или запретить его
   валидатором) и удалить bool-зеркала; `kind` остаётся
   единственным тегом.
4. Валидатор вызывать в `notify_doc_note`/`brd_view_apply_edit`
   (debug) — до платформенного SendMessage.
5. Не менять payload'ы undo (series/block остаются в прежнем
   формате); EI — только эфемерное уведомление.

**Тесты.** По одному кейсу на kind (mapping точки, wrap-note,
undo/redo), негативные комбинации → `brd_ei_validate` false;
`test_edit_replay`/`test_edit_matrix_win32` как оракул.

**Оценка:** M (2–3 дня). **Риск:** средний — много потребителей;
bool-зеркала снижают риск.

### C3. TTY/win на core-жесты; скрытие полей

**Где.** `src/platform/tty/tty_keys.c`, `win_edit_view.c`,
`win_edit_edit.c`, `brd_edit_state.h`.

**Что.**
1. TTY: заменить `mouse_select_word/line` на
   `brd_edit_click(WORD/LINE)` с `BrdEditHit`; `pane_view_copy`
   — на `brd_edit_copy_view_from` (флаги — отдельно, как в win).
2. Win: `sel_snap_of`/`WinSelSnap` — на `brd_edit_sel_snap`;
   удалить дублирующий codec.
3. Поля `anchor_*`, `banchor_*`, `drag_mode`, `find_*`, `reload_*`
   перенести во внутреннюю часть (private struct/accessors) после
   миграции; на первом шаге — убрать прямые записи из платформ.
4. Тесты: TTY mouse word/line/drag, win selection/undo,
   mac block/axis; parity-кейсы должны остаться.

**Оценка:** M (1–2 дня). **Риск:** средний — семантика жестов;
сначала тесты на TTY.

### C4. `BrdDoc`: подструктуры и `set_paste_eol` (частично)

**Что.**
1. `BrdCellsScan`, `BrdScratch`, `BrdLexState`, `BrdDocSizes` —
   сгруппировать поля; поведение не менять.
2. `brd_doc_set_paste_eol` (см. B4) — здесь же завершить.
3. Полный pimpl/перенос машин в grid/lex — **не делать** в этом
   плане: слишком инвазивно; оставить как отдельный этап после v1.

**Оценка:** M (2–3 дня, если делать подструктуры; можно отложить).
**Риск:** средний; выигрыш — читаемость, не корректность.

---

## Фаза D — гейты и гигиена

### D1. Policy-тест слоёв

`tests/check_core_layers.cmake` по образцу `fs_policy`:
allowlist текущих рёбер (doc→grid/lex/diag и т.п.), запрет новых
циклов в `.c`; регистрация в ctest `core`/`policy`. Baseline —
текущий граф; после C1/C4 обновить allowlist.

### D2. UBSan

`BRED4_UBSAN` (clang/gcc, не MSVC) рядом с ASan:
`-fsanitize=undefined -fno-sanitize-recover=all`; mac-гейт
`ctest -LE perf`. Прогнать core+tty; найденные shift/overflow/
alignment чинить отдельными коммитами. Не включать в обычный
Debug-гейт, пока шум не оценён.

### D3. Soak/fuzz

P3.6c: `test_brd_soak` (50–200 корпусов, env
`BRED4_SOAK_ITERS`/`BRED4_SOAK_SEED`) decode→edit→save→reload
с проверкой `brd_doc_validate`. Первый шаг — детерминированный
seed-корпус с replace-all/indent/undo; полноценный fuzz — позже.

### D4. Документация и наблюдаемость

Обновить `brd_doc.h` (content_version-контракт, `BrdLineBytes`,
`max_bytes`), `brd_print.c` (комментарий про file ownership),
`ARCHITECTURE.md` §11 (63 ctest), `pool_budget.md` (статус trim),
`memo/log-*.md` по факту.

---

## Порядок и зависимости

```
A1 (overflow) ── A2 (budget) ── A3 (trim) ── A4 (gate)
        │              │
        └──── B1/B2/B3/B4 (параллельно, не трогают серии)
B5 (viewport API) — после B1
C1 (split) — после A1–A3 (меньше конфликтов)
C2 (EI tag) — после C1 (правки в уже разрезанных файлах)
C3 (TTY/win) — после C2
C4 (Doc substructs) — после A2, можно параллельно C3
D1–D4 — после C1–C4; UBSan можно включить сразу после A4
```

**Минимальный релиз:** A1 + A2 + A3 + A4 (~1,5 недели) закрывает
P1 аудита. B-фаза — ещё 2–3 дня; C — отдельный этап 7–10 дней.

## Критерии выхода

1. Нет `abort` на crafted replace-all/100-МБ сценариях; ASan чист.
2. Рост документа за лимит — `false` + понятная причина, без
   частичной мутации; undo/redo не появляется.
3. Trim освобождает пул, сохраняет saved-baseline и dirty-правило;
   undo оставшихся групп работает.
4. TTY правый край не скроллит; есть тест.
5. Разрез `brd_edit_state.c` и EI-тег не меняют поведение:
   replay/matrix/win32/mac зелёные.
6. UBSan/soak/policy — по факультативным гейтам; Release — только
   по указанию автора.

## Риски и откаты

- **D1/D2 продуктовые:** без решения автора не кодировать;
  fallback — только arithmetic-guard (A1) + trim без жёсткого cap.
- **Trim и dirty:** сначала тесты на saved-baseline; при
  неоднозначности — не резать, вернуть `false` на рост.
- **C1:** механический перенос; при конфликтах — по одному файлу,
  `git diff --color-moved`.
- **C2:** bool-зеркала позволяют мигрировать потребителей по
  одному; негативные тесты валидатора обязательны.
- **Win32:** правки win-снапшота/тостов проверяются на Windows;
  на mac они не компилируются — не считать mac-гейт доказательством.

## Что не входит

- Полная декомпозиция `BrdEditState` на подструктуры/pimpl
  `BrdDoc` — отдельный этап после v1.
- Per-line epoch/пересмотр `content_version` — perf-долг, отдельный
  профилировочный этап.
- Полный fuzz-корпус и Release-гейты — по указанию автора.
- Правки UI/UX вне тостов о лимите/trim.

## Статус реализации на 2026-12-07

- **A1 сделан:** `apply_series_common` считает `removed/added/out_len`
  в `uint64_t`; `replace_matches`/`replace_spans` проверяют результат
  и `payload_len`; `row_delta` в `int64_t` с проверкой `col_after`.
  Тест `ReplaceAllRejectsOversizedResult` (50 тыс. × 100 КБ).
- **A2 сделан (двухуровневый):** `BrdDoc.max_bytes` (256 МиБ),
  `pool_floor`, `doc_budget_exact`/`doc_budget_pool`; bulk-пути
  (`insert_block`, `replace_*`, `indent_range`) считают результат,
  одиночные правки — pool-guard. Тестовый шов
  `brd_doc_debug_set_budget`; тесты в `test_brd_doc`.
- **A3 сделан:** `BrdHistory.base_state_id`/`payload_bytes`/
  `trimmed_groups`, `brd_history_trim_to`, `brd_doc_trim_history`;
  saved-baseline и открытая группа защищены; `doc_budget_pool`
  вызывает trim при давлении на пул. Тесты: без save, saved-baseline,
  сохранение на позиции 0, открытая группа, redo-tail, частичный trim.
- **A4:** Debug `ctest -LE perf` 62/62; DebugAsan 50/50. Windows/Release
  не запускались — по правилам проекта.
- **B1 сделан:** в `BrdTtyApp` добавлен `vp_reveal[2]`
  (`cells = floor + 1`); caret/text/paste/finish/restore/apply_foreign
  используют его, wrap-sync/set_wrap остаются на layout-vp. Probe:
  `RightEdgeCaretStaysVisible` падал без `+1` и проходит с ним.
- **B2 сделан частично:** debug-проверка `flo_is_ptr_in_area` в
  `insert_bytes`/`insert_block`/`history_push` (source "api", abort);
  `brd_doc_validate`/`recount_escapes`/`verify` принимают `BrdDoc*`.
  Generation-токен для `BrdLineBytes` отложен (M).
- **B4 сделан:** find hit/total кэши проверяют `doc_id`; static asserts
  на `BrdLine`/`BrdOpSelSnap`; `brd_doc_set_paste_eol` + миграция
  win/tty/mac; тест сеттера.
- **B3** (`_Atomic`) не начат: нужна проверка MSVC/Windows. **B5**
  (viewport API) не начат — B1 закрыл симптом локально.
- **C2a сделан:** debug-валидатор `brd_edit_info_valid` (одна семья
  флагов, payload-указатели, ограниченная next-цепочка, циклы) и
  вызовы в `brd_view_apply_edit`/`apply_edit_point`; тесты валидных
  видов и негативных комбинаций. Конструкторы/`kind` — следующий шаг
  C2.
- Остались B3/B5, C1/C2b/C3/C4, D; приложение `bred4` не запускалось.
