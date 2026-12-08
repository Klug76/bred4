# План F5: прямой клон печати без blob и аудита — 2026-12-08

Стадия S2.2 общего плана `plan_print_fixes_2026-12-08.md`. Вход:
аудит `audit_print_2026-12-08.md` §F5 (пункт §6 аудита аллокаций),
`handoff_print_fixes_2026-12-08.md` §2.1. База: `7150c36` (F7-остаток
`brd_grid.c` закоммичен, fast 65/65). План прошёл независимый аудит
(находки учтены: `audit_plan_print_f5_direct_clone_2026-12-08.md`).
Код в этом плане не меняется.

## 1. Задача

Убрать транзиент blob'а из подготовки печати. Сейчас
`brd_print_layout_create` строит клон через
`brd_doc_snapshot` (malloc `32 + 8·L + T`) → `brd_doc_from_snapshot`
(ещё malloc `T`, `memcpy` из blob'а, `brd_sesc_audit` по всему телу).
Пик на 256-МиБ документе: источник + blob (~264 МиБ) + тело клона
(~256 МиБ); после создания остаётся клон. Нужен прямой клон прямо из
живого документа: один O(T)-проход копирования, без промежуточного
blob'а и без `brd_sesc_audit` в Release. Blob-формат остаётся для
recovery/session (`win_recovery.c`) и не меняется.

## 2. Инвариант «клон как из snapshot'а»

Прямой клон обязан совпадать с клоном из snapshot-раундтрипа по
наблюдаемому состоянию:

- `BrdFile.text_buf` — конкатенация строк **без EOL** (тело blob'а EOL
  не содержит, EOL живёт в индексе), `text_len = Σ len`, плюс 2 нулевых
  байта запаса;
- `BrdFileLine[]`: `off` — накопительный, `len`, `eol` — из
  `BrdLine.eol` источника; `file->line_count = doc->line_count`;
- `encoding`/`bom_len`/`is_binary`/`odd_tail` — из `doc->file`; при
  `file == NULL` — дефолты snapshot'а (UTF-8, BOM 0, false, false);
- `escape_count` — `doc->escape_count` (live-счётчик, **без пересчёта**:
  источник доверенный, Debug-инвариант проверяет равенство строке;
  snapshot-раундтрип пересчитывает потому, что blob — внешний ввод);
- строки клона чистые (`BRD_LF_ACTIVE` снят, `cells = UNKNOWN`),
  `text_off/text_len` смотрят в тело — это даёт `brd_doc_from_file`;
- `content_version`, `paste_eol`, `is_mixed_eol`, `tab_size` — из
  источника (snapshot переносит первые три через заголовок; `tab_size`
  в blob не входит, но прямой клон — клон документа, а не формата).

**`text_bytes` не «ремонтировать».** `brd_doc_from_file` кладёт
`text_bytes = file->text_len` и `text_bytes_version = 0`
(`brd_doc.c:1090`, `brd_doc.h:246-250`). После присваивания
`content_version` из источника первый `brd_doc_text_bytes` (lex attach)
пересчитывает сумму **с EOL** (`brd_doc.c:2826-2838`). Прямой клон
должен вести себя как snapshot-клон: при `content_version == 0` его
кэш равен телу (без EOL), а у живого источника — `file->text_len`
(с EOL); при `> 0` оба пересчитываются с EOL. Поэтому oracle
сравнивает `brd_doc_text_bytes(clone)` с **эталонным snapshot-клоном**
после выравнивания `content_version`, а не напрямую с источником.

EOL в тело не входят по двум причинам: так устроен snapshot-клон
(байтовая идентичность blob'ов) и `file->text_len` клона остаётся
прежним (наблюдаемое значение для будущих потребителей).

## 3. API

`src/core/brd_snapshot.h` (рядом с `brd_doc_from_snapshot`):

```c
/* Materializes the live document's internal text as a private clone with
 * clean lines: no blob and no whole-body audit (the source is trusted
 * internal bytes), one O(T) copy pass. escape_count is carried from the
 * live counter; content_version/paste_eol/is_mixed_eol/tab_size are
 * copied as document state. Used by print; the blob stays the
 * recovery/session format. The caller owns the returned doc AND doc->file
 * (brd_doc_close never frees file); pool receives the line array only. */
BrdDoc *brd_doc_clone_internal(BrdDoc *doc, FloPool *pool);
```

`doc` — не `const`: активная строка флэттенится через
`brd_doc_line_bytes` (scratch документа), как в `brd_doc_snapshot`.
`pool` — пул линии клона (у печати уже есть приватный `own_pool`).
Возврат `NULL`: невалидные аргументы, `line_count < 1`, переполнение
`uint32` по телу / `size_t` по индексу, OOM, рассогласование
`doc_line_len_fast` и `brd_doc_line_bytes`, не-NONE EOL последней
строки (паритет с `brd_doc_from_snapshot`, `brd_snapshot.c:166-168`),
отказ `brd_doc_from_file`.

## 4. Реализация (`src/core/brd_snapshot.c`)

Переиспользовать статический `doc_line_len_fast`. Два прохода, как у
`brd_doc_snapshot`, но без записи blob'а:

1. `brd_doc_verify(doc, "clone")` (Debug-only); проверка последней
   строки; проход 1 — `body_len`; отказ при `> UINT32_MAX`; проверки
   `SIZE_MAX` для `line_count * sizeof(BrdFileLine)` и `body_len + 2`.
2. Аллокации: `BrdFile` (calloc), `BrdFileLine[line_count]`, тело
   `body_len + 2`; при отказе — освободить всё и `brd_oom_report` с
   именем отказавшей аллокации (`brd_snapshot.clone`).
3. Проход 2: на строку — `expected = doc_line_len_fast`,
   `b = brd_doc_line_bytes`; если `b.len != expected` или `b.len && !b.ptr`
   — освободить и вернуть `NULL` (дыра недопустима, как в snapshot);
   `memcpy` в тело, заполнить `off/len/eol`.
4. Заполнить `BrdFile` (поля §2), `text[body_len..+2] = 0`,
   `brd_doc_from_file(file, pool)`; при отказе — `brd_file_close(file)`
   (from_file не забирает file при отказе).
5. Скопировать `content_version`, `paste_eol`, `is_mixed_eol`;
   `tab_size` — через `brd_doc_set_tab_size` (свежий клон). Ветку
   `escape_count` не пересчитывать.

`brd_doc_snapshot`/`brd_doc_from_snapshot` не трогаются (тестовая
развязка — счётчик §5.2). В Debug/Asan `brd_doc_from_file` по-прежнему
зовёт `brd_doc_verify` (полная проверка) — отладочная, из Release
вырезана; цель «без аудита» достигается в production-сборке.

`src/core/brd_print.c`: на месте строк 73–97 — `own_pool` +
`brd_doc_clone_internal(doc, own_pool)`; убрать `blob`/`blob_len`,
`free(blob)`, присваивание `clone->content_version` (клон его несёт).
`create_cleanup`/destroy не меняются; комментарий «cannot happen:
snapshot requires it» (`:94`) заменить на инвариант источника. Шапки
`brd_print.c`/`brd_print.h`, `ARCHITECTURE.md` §«Core» (`:1164`) —
«прямой внутренний клон; blob — recovery/session».

## 5. Тесты

1. **`tests/test_brd_snapshot.c` — `SnapFixture.DirectCloneMatchesSnapshot`**
   (основной oracle). Для каждого кейса: `blob_src` =
   `brd_doc_snapshot(src)`, `clone` = `brd_doc_clone_internal(src,
   pool)`, `expect` = `brd_doc_from_snapshot(blob_src)` (эталонный
   snapshot-клон, `content_version` выровнен с источником),
   `blob_clone` = `brd_doc_snapshot(clone)`; равенство длины и байт
   blob'ов; явные проверки против `expect`/источника: `line_count`,
   `file->text_len`, `file->encoding/bom_len/is_binary/odd_tail`,
   `escape_count` = источник и `brd_doc_recount_escapes(clone)`,
   `content_version`, `tab_size` (у `expect` его нет — проверка с
   источником), `paste_eol`, `is_mixed_eol`,
   `brd_doc_text_bytes(clone) == brd_doc_text_bytes(expect)`,
   `brd_doc_validate(clone)`, все строки без `BRD_LF_ACTIVE`,
   построчное равенство len/bytes/eol.
   Кейсы: (a) mixed EOL `a\r\nb\nc\rd` + правка; (b) CP1251-ассет
   `f2e5.txt` с escape и вставкой; (c) UTF-16LE с `odd_tail`; (d)
   fileless `brd_doc_new` с вставками (активная строка/gap) и явным
   `paste_eol = LF`; (e) пустой fileless-документ; (f) **override-кейс**:
   LF-файл → `brd_doc_set_paste_eol(doc, CRLF)` → `brd_doc_enter` →
   индекс смешанный, а `doc->is_mixed_eol` остаётся false (`brd_doc.c`
   обновляет флаг только при загрузке/restore) — клон обязан сохранить
   `paste_eol=CRLF`, `is_mixed_eol=false`, и blob-сравнение это ловит.
   Red-фаза oracle: до фикса API нет — тест не компилируется
   (поведенческий red невозможен без фиктивного API; S0 это допускает,
   см. `plan_print_fixes_2026-12-08.md` S0.3).
2. **Счётчик snapshot'ов + интеграционный тест.** Шов
   `brd_snapshot_debug_write_count()` в `brd_snapshot.c/h` (по образцу
   `brd_print_debug_wrap_budget`): инкремент в `brd_doc_snapshot`.
   `tests/test_brd_print.c — PrintFixture.LayoutCloneMatchesSnapshot`:
   до создания layout зафиксировать счётчик, после — `delta == 0`
   (**red до фикса**: сегодня layout зовёт snapshot; red-прогон
   подтвердить локально); плюс `brd_doc_snapshot(layout_doc)` равен
   `brd_doc_snapshot(doc)`, `brd_print_content_version` = версия
   источника. Это доказывает, что печать ходит через прямой клон, а не
   только что клон корректен.
3. **`tests/test_brd_soak.c` — soak прямого клона**: на каждой 8-й
   итерации (рядом с `soak_roundtrip`) клон в приватный 8-МиБ пул:
   построчное равенство len/bytes/eol, `escape_count`, `paste_eol`,
   `is_mixed_eol`, `content_version`, `brd_doc_validate`;
   закрытие `file`+`doc`, `flo_live_state` = 0; отдельный `op`-id для
   диагностики отказа клона. Гоняет случайные состояния после
   insert/delete/enter/undo (включая активные gap'ы).
4. Шапка `test_brd_print.c` («brd_doc_snapshot path») и шапка
   `test_brd_snapshot.c` — обновить под прямой клон.

## 6. Гейты

- `build.bat Debug`; `test.bat fast` (65/65);
- точечно `test_brd_print`, `test_brd_snapshot`, `test_brd_soak`;
- `test.bat slow` (slow-набор; soak с клоном);
- `build.bat DebugAsan` + `test.bat full Asan` (67/67) — обязателен по
  F5; известный флейк `sample_minified_h_scroll_frames` перепроверить;
- конец стадии — `gate.bat` (Debug 67/67 + perf 4/4);
- Release/ReleaseStatic — только по явному указанию автора (правило
  AGENTS.md); предложить в конце S2, т.к. новый Release-путь
  (`FLO_DEBUG_MODE=0`) ни одним тестовым гейтом не покрыт — тестовое
  ядро всегда `FLO_DEBUG_MODE=2` (`CMakeLists.txt:313-316`);
- **mac-прогон обязателен**: `brd_snapshot.c` — общий TU. На этой
  машине не выполняется; F5 добавляется в mac-хендофф (S5-партия +
  прогон S2-правок). После pull с mac — обязательный win-прогон.

## 7. Риски и откат

- **Данные**: клон обязан быть байт-в-байт равен snapshot-клону —
  oracle §5.1. `brd_doc_validate` проверяет текст/escape-счётчик/клетки,
  но не смещения и не last-EOL; их ловит blob-сравнение и построчный
  oracle.
- **Активные строки**: `doc_line_len_fast` (gap len) и
  `brd_doc_line_bytes` (флэттен) должны сойтись; расхождение — отказ
  `NULL`, а не дыра. OOM при флэттене паркует gap (контракт
  `brd_doc_line_bytes`) — длина не меняется.
- **fileless-документ**: `doc->file == NULL` — дефолты snapshot'а;
  покрыто кейсами (d)/(e).
- **`escape_count`**: доверяем live-счётчику; расхождение ловит
  Debug `brd_doc_verify` (validate в from_file) и явный
  `brd_doc_recount_escapes` в тесте. В Release пересчёта нет — это
  намеренная часть выигрыша.
- **Last-EOL/поля заголовка**: last-EOL проверяется как у restore;
  encoding/BOM/bools не валидируются — источник внутренний.
- **Поведение**: пользовательского изменения нет (пагинация/рендер не
  меняются); `text_bytes`/lex-cap-guard ведут себя как сегодня.
- **Откат**: один коммит; blob-путь жив и не менялся, revert
  возвращает его вызов.

## 8. Вне объёма

F4 (общий immutable-клон, S6), формат snapshot/recovery, session,
вызовы mac/WinRT/GDI (они получают клон через тот же
`brd_print_layout_create`), F10-контракт `brd_print.h` (S7).
