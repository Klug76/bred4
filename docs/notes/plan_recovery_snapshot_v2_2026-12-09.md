# План: recovery snapshot v2 и контракты ядра (этап 2 аудита)

Дата: 2026-12-09. Источник: `docs/notes/handoff_audit_fixes_2026-12-09.md`
(этап 2), аудит проекта 09.12 и аудит этого плана
(`docs/notes/audit_plan_recovery_snapshot_v2_2026-12-09.md`).
Ритм: план → аудит плана → реализация → гейты → живая приёмка recovery
с разрешения автора.

Редакция 2: учтены шесть блокеров аудита — формула `text_bytes`, два
потерянных multi-step note, `paste == BRD_EOL_NONE` в reader, контракт
нуля print-tab, double free при OOM wrap, неполный guard `from_file`.

## 1. Цель и границы

Закрыть целостность recovery-снимка и дефекты контрактов ядра,
найденные аудитом. Срез — `src/core` плюс сообщение в mac recovery-flow;
Win32-код не меняется (checksum живёт в ядре и достаётся обоим
контейнерам), Win32-приёмка — этап 4.

В срезе: checksum снимка, legacy-чтение v1, усиленная валидация,
`text_bytes` после restore, escape-счётчик в replace-spans, OOM в
`brd_wrap_line_edited`, контракты paste-EOL/find/print-layout/from_file,
потерянные multi-step note после удаления, понятное сообщение при битом
recovery.

Не входит: смена формата контейнеров `MCR4`/Win32 recovery, checksum
контейнерного заголовка (path/view/disk), новые диалоги, таймауты tty.

## 2. Решения

### 2.1 Снимок: checksum и legacy

1. **Версия формата остаётся 2.** Текущий код уже пишет v2
   (`BRD_SNAPSHOT_VERSION 2u`, 32-байтный заголовок с r192); v1 — это
   24-байтный заголовок без `odd_tail`/`escape_count`. Номер не
   поднимаем до 3: иначе все recovery-файлы текущей сборки перестали бы
   читаться без пользы для формата. Checksum занимает резервные байты
   v2-заголовка `[26,32)`, layout index/body не меняется.

   Раскладка trailer (v2): `26` — флаг checksum (`1`), `27` — 0,
   `28..31` — CRC32 LE. Старые v2-файлы имеют там шесть нулей: флаг 0
   означает legacy-v2 и проходит усиленную структурную валидацию.
   Флаг > 1, ненулевой `[27]` или ненулевые `[28..31]` при флаге 0 —
   reject. CRC считается по `[0,26)` + `[32, index_size + body_len)`;
   байты `[26,32)` в checksum не входят и патчатся после записи.

   Отличие от формулировки handoff («reader принимает v2 по checksum,
   v1 — по legacy») осознанное: legacy-путём идут и v1, и старый v2 без
   флага; checksum-путём — только новые v2.

2. **Legacy v1.** Reader принимает version 1 (header 24): те же
   `line_count/body_len/enc/bom/binary/paste/mixed` по смещениям v1,
   `odd=false`, `escape_count` пересчитывается из тела. Индекс и тело
   побайтно совместимы (проверено по r191). Усиленная валидация общая
   для v1 и v2. Потеря `odd_tail` у v1 — известное ограничение
   (диагностический тост Win не появится); фиксируется в комментарии и
   тесте.

3. **Усиленная валидация (оба пути).** До любых аллокаций:
   `line_count >= 1 && <= INT_MAX`; `index_size <= len`,
   `body_len <= len - index_size`; каждый `off` — граница внутреннего
   текста: `brd_sesc_audit()` по каждой строке (ловит разорванную
   UTF-8/escape-последовательность на стыке строк, чего общий аудит
   тела не видит), сумма `ta.escapes` идёт в `file->escape_count`;
   EOL: `NONE` только у последней строки, у остальных LF/CR/CRLF;
   `sum == body_len`; `paste` в `[LF, CRLF]`; `binary/mixed/odd <= 1`;
   `brd_enc_is_valid`. Битый снимок — `NULL` до `brd_doc_from_file`,
   без `abort`.

4. **`paste == NONE`.** Reader отвергает `paste < BRD_EOL_LF` и не
   присваивает `doc->paste_eol` напрямую, минуя контракт сеттера.
   Writer при `doc->paste_eol == NONE` (внутренний инвариант нарушен)
   пишет CRLF, чтобы не создать снимок, который сам не прочитает.
   Добавить `_Static_assert` на смещения `[21]/[22]/[26]` и
   `SNAP_HEADER_SIZE == 32`.

### 2.2 `text_bytes` после restore

5. **Формула.** При обычной загрузке `BrdFile.text_len` — это всё
   декодированное тело **включая EOL** (`brd_file.c:211`, индекс по
   тому же буферу), поэтому текущий `text_bytes = file->text_len`
   корректен. Занижен только синтетический `BrdFile` из
   `brd_doc_from_snapshot`/`brd_doc_clone_internal`, где `text_len` —
   сумма длин строк без EOL. Считать **всегда** по индексу:
   `text_bytes = Σ line_index[i].len + eol_units(eol)` в существующем
   цикле `brd_doc_from_file`; `file->text_len` для этого не
   использовать. Для обычной загрузки результат совпадает с прежним,
   для restore — включает EOL. Версии остаются равными 0 — кэш валиден.
   В `brd_doc_clone_internal` после копирования `content_version`
   выставить `text_bytes_version = content_version`, чтобы lex attach не
   делал лишний O(n)-проход.

### 2.3 Escape-счётчик в `apply_series_common`

6. Сейчас forward вычитает escapes старого региона и не добавляет
   escapes из replacement; undo добавляет escapes старого текста и не
   вычитает escapes заменённого. Считать обе стороны в обоих
   направлениях:
   `esc_removed += count_escapes_in(cur + at, rem)` (только при
   `rem > 0`), `esc_added += count_escapes_in(src, src_len)` (только при
   `src_len > 0`), затем один раз после успешной сборки
   `escapes_sub(esc_removed); escapes_add(esc_added)`. Чинит и
   `brd_doc_replace_spans`, и `brd_doc_replace_matches` (общий apply);
   `brd_doc_undo.c` своих счётчиков для этих ops не трогает — двойного
   учёта нет.

### 2.4 OOM в `brd_wrap_line_edited`

7. Отказ `wrap_walk`, `breaks_compose` или `block_set_breaks` сейчас
   оставляет старые breaks на изменённой строке — раскладка врёт до
   полного relayout. На всех трёх отказах вызывать только
   `brd_wrap_line_invalidate(w, line)` (как split/merge). `nb` **не**
   освобождать: при отказе `breaks_compose` он NULL, а
   `block_set_breaks` при отказе сам освобождает переданный список
   (`brd_wrap.c:307-315`). Строка становится estimate и досчитывается
   штатной `brd_wrap_ensure_line`.
   Шов для теста: `brd_wrap_debug_fail_edit(int stage)` (one-shot:
   1 — walk, 2 — compose, 3 — install; 0 — сброс) в debug-seams
   `brd_wrap.h`. `brd_alloc_fail_at` до wrap не достаёт (wrap использует
   libc malloc), поэтому шов оправдан.

### 2.5 Контракты

8. **`brd_doc_set_paste_eol`**: принимать только `LF/CR/CRLF`
   (`eol < BRD_EOL_LF` → false); комментарий в `brd_doc.h` обновить.
   Вызывающие уже исключают `NONE` (`MacSession.swift:88`,
   `win_session.c:344,406,423`, `tty_app.c:213`) — их не трогаем.

9. **`brd_find_search`/`brd_find_next`**: `!q` в guard до
   `clamp_search_from` (`brd_search.c:613` разыменовывает `q->range`).
   collect/count уже защищены через `matcher_init`.

10. **print-layout tab_size**: ноль остаётся reject (`!g->tab_size`);
    клампить только `> BRD_INDENT_TAB_SIZE_MAX` до
    `brd_doc_set_tab_size`/`brd_wrap_set_tab_size`. `measure` сохраняет
    **клампнутый** geom в `l->geom` (его читает
    `brd_print_row_clusters`, `brd_print_row.c:18-22`), иначе строки
    режутся не тем табом, что clone/wrap. `create` передаёт клампнутый
    geom в snapshot-настройку и measure; равенство с
    `snapshot->tab_size` проверяется после клампа.

11. **`brd_doc_from_file` guard**: до `file->line_count` проверить
    `file`, `pool`, `line_count >= 1`, `line_index`, `text_buf` при
    `text_len > 0`; проверить `off + len <= text_len`, монотонность
    `off`, последнюю строку `EOL_NONE`. Pool-guard — по **немедленной**
    аллокации: `need + flo_block_overhead(need) <= flo_avail(pool)`, а
    не по `reserved` (headroom не является условием допуска; 13 МБ
    pool / 400001 строка — старый guard отказывает, новый обязан
    принять). `flo_block_overhead(size_t)` — новый публичный helper
    рядом с `flo_avail`, возвращает `ROUND2(size + sizeof(FloHeader)) -
    size`. Комментарий `brd_doc.h:269-272` уточнить.

12. **Multi-step после удаления.** Нотификация фактической дельты уже
    есть в `es_type_cp`/`es_handle_tab`, но теряется в двух путях:
    - `es_paste_column` (`brd_edit_clip.c:285-302`): выделение удалено,
      `calloc(steps)` упал → `return false` без `es_txn_note_delete`/
      `es_txn_finish`; sibling panes и wrap не знают об удалении.
      Исправить: `es_txn_end`, `es_txn_note_delete`, `es_txn_finish`
      (как в общем выходе `:564-567`), затем `false`. Для теста
      инъекции перевести это `calloc` на `brd_calloc` (шов
      `brd_alloc_fail_at`) и расширить комментарий `brd_alloc.h`.
    - `es_block_paste_rows` dup-путь (`brd_edit_block.c:1372-1437`):
      после успешного `es_block_apply` (удаление прямоугольника) отказ
      `calloc(ins)`, `es_axis_split_tab_at`, `es_paste_rows_blob` или
      `brd_doc_insert_block` делает `return false` без note. Собрать
      фактическую цепочку `be.ei` (delete) + применённые `ins[]` и
      вызвать `es_notify_doc_changed` на общем fail-выходе; для теста
      вставить отказ через `brd_doc_debug_set_budget` (удаление
      проходит, вставка нет).
    Частичное применение без rollback остаётся (multi-step-конвенция,
    `ARCHITECTURE §10`), но note обязателен: «применённые шаги остаются
    и нотифицируют фактическую дельту».

### 2.6 Recovery-flow (mac)

13. `RecoveryStore.load` при битом снимке возвращает nil,
    `AppController.recover` карантинит файл, но пользователь не видит
    причины. Добавить alert + `MacLog.event`: «the recovered buffer
    could not be restored; the container was set aside» с фактическим
    результатом `quarantine` (имя `.bad`/`.bad.N`, либо нейтральная
    формулировка при неудаче). `load` уже логирует
    `recovery: snapshot rejected by core` — второй event только с
    результатом карантина, без дублирования. Формат контейнера не
    меняется; headless-тесты проверяют `store.load == nil` и отсутствие
    карантина на этом шаге (карантин — политика AppController).

## 3. Файлы

| Файл | Изменение |
|---|---|
| `src/core/brd_snapshot.h/.c` | checksum v2, legacy v1/v2, общий валидатор, paste-EOL reject, `brd_snapshot_line_count` v1+v2, `_Static_assert` |
| `src/core/brd_doc.c` | `text_bytes` по индексу в `from_file`; полный guard; `set_paste_eol` без NONE |
| `src/core/brd_doc.h` | комментарии `set_paste_eol`/`text_bytes`/`from_file` |
| `src/core/brd_doc_series.c` | оба направления escape-счётчика, без `NULL+0` |
| `src/core/brd_wrap.h/.c` | инвалидация при OOM без double free + шов `fail_edit` |
| `src/core/brd_search.c` | `!q` в search/next |
| `src/core/brd_print.c` | кламп tab > MAX, клампнутый `l->geom` |
| `src/core/flo_pool.h/.c` | `flo_block_overhead(size_t)` |
| `src/core/brd_edit_clip.c` | note удаления в column-fail; `steps` через `brd_calloc` |
| `src/core/brd_edit_block.c` | fail-выход dup-пути нотифицирует delete + применённые insert |
| `src/core/brd_alloc.h` | комментарий о шве в edit paste |
| `src/platform/mac/app/AppController.swift` | сообщение о битом recovery + результат карантина |
| `tests/test_brd_snapshot.c` | checksum, legacy v2/v1, границы строк, paste=NONE, line_count v1 |
| `tests/test_brd_doc.c` | restore `text_bytes`, paste-EOL, escape replace-spans/replace-all, from_file guard |
| `tests/test_brd_wrap.c` | три стадии OOM → estimate |
| `tests/test_brd_search.c` | NULL query |
| `tests/test_brd_print.c` | кламп tab + `brd_print_row_clusters` |
| `tests/test_edit_state.c` | block dup delete+insert fail и column delete+steps fail → фактическая дельта |
| `tests/test_recovery_mac.swift` | helper разбора контейнера, битый snapshot-блоб |
| `docs/ARCHITECTURE.md`, `memo/facts-common.md`, `memo/facts-macos.md` | формат v2/legacy, checksum, note-конвенция |

## 4. Формат снимка

```
v1 header 24:  magic u32 | version u16 | rsv u16 | line_count u32 |
               body_len u32 | enc u8 | bom u8 | binary u8 | paste u8 |
               mixed u8 | pad 3
v2 header 32:  v1-поля + odd u8 | escape_count u32 | trailer 6
trailer:       [26]=1 (checksum), [27]=0, [28..31]=crc32 LE, иначе нули
index line 8:  len u32 | eol u8 | pad 3          (line_count записей)
body:          строки подряд без EOL
```

CRC32 (IEEE, nibble-таблица 16×u32) по всему блобу, кроме
`[26,32)`; считается после записи index/body и патчится в trailer.
Пустой CRC допустим. `index_size + body_len` может быть меньше `len`
(хвост игнорируется, как и раньше).

## 5. Потоки чтения

```
from_snapshot:
  magic/version/header_size по версии       -> reject
  прочитать line_count/body_len и флаги     -> range reject
  index_size <= len, body_len <= len - index_size
  v2: trailer[26]==0 -> legacy (требуем нули [27..32))
      trailer[26]==1 -> CRC32 == trailer crc   -> иначе reject
  для каждой строки:
      off + n <= body_len; EOL-правила;
      brd_sesc_audit(line); escapes += ta.escapes  -> reject
  sum == body_len
  аллокация file/lines/raw, копирование, brd_doc_from_file
```

`brd_doc_clone_internal` не меняется по формату: он идёт через
`brd_doc_from_file`, получает исправленный `text_bytes` и проверяет ту
же форму (last line `EOL_NONE`) до копирования.

## 6. Тесты

`test_brd_snapshot`:

1. `ChecksumRejectsFlip` — flips только на значения, которые старый код
   принимает: header `paste` LF↔CRLF, index pad/EOL в другой валидный
   тип, body ASCII `a→b`, checksum `[28]` → NULL.
2. `LegacyV2Loads` — обнулить trailer у снимка с escape'ами → load OK,
   `escape_count` равен `brd_doc_recount_escapes`, EOL/содержимое
   совпадают (compatibility-control).
3. `LegacyV1Loads` — ручной builder v1 24 байта (version 1, сдвиг
   index/body на −8, обнулить v1 pad `[21..24)`); load OK,
   `odd_tail == false`, escapes пересчитаны, `text_bytes` включает EOL.
4. `RejectsMidLineEolNone` — legacy-блоб с `EOL_NONE` у не-последней
   строки → NULL (старый код грузит).
5. `RejectsSplitUtf8AtLineBoundary` — тело `C3 A9` как две строки,
   line0 `EOL_LF` → NULL (в Debug старый код падает в `brd_doc_verify`;
   отметить в комментарии).
6. `RejectsSnapshotPasteNone` — legacy-блоб с `paste=0` → NULL.
7. `LineCountRecognizesV1` — `brd_snapshot_line_count` для v1-блоба.
8. Обновить `RecountsHeaderEscapes`/`RejectsCorrupt`/`RejectsInvalidBody`:
   checksummed-копии теперь reject; untrusted-header, «валидный escape»
   и non-last EOL LF проверяются на legacy-копиях (trailer = 0).

`test_brd_doc`:

9. `TextBytesAfterRestore` — load `"a\r\nb\r\nc"` даёт 7 (control);
   `snap_roundtrip` до правки тоже 7 (регрессия: старый код 3), после
   правки 8; lazy-пересчёт совпадает.
10. `PasteEolSetterValidates` — `BRD_EOL_NONE` → false, значение не
    меняется.
11. `ReplaceSpansTracksEscapes` — forward вставляет escape (+1), undo 0,
    redo +1; обратный случай 1→0→1; `brd_doc_validate` после каждого
    шага.
12. `ReplaceMatchesTracksEscapes` — replace-all с общим replacement,
    содержащим escape, два матча: +2, undo 0, redo +2.
13. `FromFileGuards` — NULL file/pool, `line_count < 1`, NULL index,
    `text_buf == NULL && text_len > 0`, span за `text_len`, last EOL не
    NONE → NULL без падения; ложный отказ: pool 13 МБ, 400001 строка —
    документ создаётся.

`test_brd_wrap`:

14. `edited_oom_invalidates_line` — точная строка в один ряд, затем
    `brd_wrap_debug_fail_edit(1|2|3)`, реальная правка (для стадии 3 —
    делающая строку многострочной), `brd_wrap_line_edited` →
    `!brd_wrap_line_exact`, одна оценка, total rows скорректирован;
    `brd_wrap_ensure_line` даёт раскладку, равную свежей
    (`assert_matches_fresh` уже есть).

`test_brd_search`:

15. NULL query для `brd_find_search`/`brd_find_next` (старый код
    падает) и collect/count (control) → false без падения.

`test_brd_print`:

16. `LayoutClampsTabSize` — документ с табом; `tab_size = UINT32_MAX`
    даёт ту же раскладку, что `BRD_INDENT_TAB_SIZE_MAX`;
    `brd_print_row_clusters` режет клампнутым табом; `tab_size = 0` →
    NULL (существующее ожидание); measure с чужим tab → NULL (control).

`test_edit_state`:

17. `BlockPasteDeleteThenInsertFailNotesDelete` — dup-путь блочной
    вставки, `brd_doc_debug_set_budget` ниже текущего текста: удаление
    прямоугольника проходит, `brd_doc_insert_block` падает; документ
    изменён, note есть, первый шаг — фактическое удаление; `EsEnv`
    сохраняет `delta_rows/delta_cols` первого шага.
18. `ColumnPasteDeleteThenStepsFailNotesDelete` — column-paste с
    выделением, `brd_alloc_fail_at` на `brd_calloc(steps)`; note
    удаления есть, документ соответствует удалению, validate зелёный.

`test_recovery_mac`:

19. `testCorruptSnapshot` — helper разбирает контейнер (`headerSize` по
    смещению 8, `snapLen` — 12, тело снимка с `headerSize`), flip ASCII
    `a→b`: `store.load == nil`, `newest() != nil`, `.bad` нет
    (карантин — политика AppController).
20. `testV1SnapshotContainer` — контейнер с v1-снимком (фикстура) грузится
    (если фикстура остаётся дешёвой; иначе покрытие v1 — только core).

## 7. Гейты

```sh
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
ctest --test-dir build -L perf --repeat until-pass:3 --output-on-failure
./build.sh DebugAsan && ctest --test-dir build/DebugAsan -LE perf
./build.sh UBSan   && ctest --test-dir build/UBSan -LE perf
./build.sh TSan    && ctest --test-dir build/TSan -LE perf
```

`fs_policy` (core/mac), `test_hermetic`, `test_recovery_mac` — в общем
наборе. Swift-цели есть только в Debug-дереве: v1/CRC/alert на mac
покрываются Debug-сборкой и живой приёмкой, core-часть — санитайзерами.
Живая приёмка: испортить байт recovery-файла, проверить сообщение и
карантин; v1-снимок восстанавливается. Запуск app — только с разрешения
автора (AskUserQuestion).

## 8. Риски

| Риск | Мера |
|---|---|
| Старые v2-файлы ломаются из-за checksum | флаг 0 → legacy-путь; тест 2 |
| CRC на 768 МБ тормозит recovery-запись | nibble-таблица, один линейный проход |
| Split UTF-8 на стыке строк проходит | по-строчный `brd_sesc_audit`, тест 5 |
| v1-заголовок принят за v2 (или наоборот) | header_size по версии; v1 без odd/escapes |
| checksum отключается порчей флага 1→0 | это downgrade, не security; структурная валидация остаётся; ненулевые `[28..32)` при флаге 0 reject |
| `text_bytes` меняет бюджеты | формула по индексу даёт прежнее значение на load; тест 9 |
| инвалидация wrap после OOM двигает скролл | строка становится estimate и досчитывается; fresh-layout тест |
| double free `nb` при install-отказе | на всех трёх отказах только invalidate; тест 14 |
| кламп print-tab ломает нулевой контракт | 0 остаётся reject; тест 16 |
| `from_file` guard ложно отказывает большим докам | условие только по `need + overhead`; тест 13 (13 МБ) |
| note после частичной вставки двигает sibling не туда | цепочка фактических `BrdEditInfo`, как в success-пути |
| alert врёт про `.bad` | использовать результат `quarantine`/нейтральный текст |

## 9. Приёмка

- [ ] Снимок с испорченным header/index/body/checksum отвергается без
      abort; recovery-файл карантинится, пользователь видит сообщение.
- [ ] Старый v2 без checksum и v1 грузятся; содержимое/EOL/escapes
      совпадают, потеря v1 `odd_tail` задокументирована.
- [ ] `brd_doc_text_bytes` после load и restore включает EOL и совпадает
      после правки и lazy-пересчёта.
- [ ] replace-spans/replace-all держат `escape_count` в обе стороны;
      `brd_doc_validate` зелёный.
- [ ] OOM в `brd_wrap_line_edited` оставляет строку estimate, раскладка
      после `ensure_line` точная, double free нет.
- [ ] paste-EOL не принимает NONE (setter и reader); NULL query в find
      безопасен; print-layout клампит tab; `from_file` валидирует вход
      и принимает большой документ.
- [ ] Частичный multi-step paste после удаления нотифицирует фактическую
      дельту (block dup и column).
- [ ] Debug/Asan/UBSan/TSan зелёные; `fs_policy`, `test_hermetic` — зелёные.
- [ ] Живая приёмка recovery (с разрешения автора); `flo exit: 0`.
