# Аудит плана: recovery snapshot v2 и контракты ядра

Дата: 2026-12-09. Аудит плана
`docs/notes/plan_recovery_snapshot_v2_2026-12-09.md` против кода HEAD
`0d4fbb1` (рабочее дерево чистое, кроме untracked-файла плана). Read-only:
код и тесты не менялись, все замечания — к плану. История формата сверена
по `adda22d` (r191), `9a7b962` (r192), `f444cba` (r194) и текущему
`brd_snapshot.c`.

## Вердикт

План в текущей редакции не реализуем без правок. Проверяемая часть
формата состоятельна: версия уже 2, раскладка v1/v2 и размещение CRC
подтверждены, per-line audit действительно ловит разрыв UTF-8 на стыке
строк, escape-счётчик в `apply_series_common` описан верно, а
`brd_alloc_fail_at` до wrap не достаёт — отдельный шов оправдан. Но
формула `text_bytes` в п.4 неверна и удвоит EOL на обычной загрузке,
multi-step-пункт основан на ложном «код уже нотифицирует» и не покрывает
реальные пути paste, а кламп print-tab в заявленном виде конфликтует с
существующим контрактом нуля. Найдено шесть блокеров; после их учёта и
правок тестов срез реализуем.

## Проверено и подтверждено

- **Версия и заголовки.** `BRD_SNAPSHOT_VERSION` уже `2u`
  (`src/core/brd_snapshot.h:21`), writer пишет 32-байтный заголовок
  (`brd_snapshot.c:10,87-104`). v1 — 24 байта: magic u32, version u16,
  reserved u16, line_count u32, body_len u32, enc/bom/binary/paste/mixed
  по байту, pad 3 (r191, `adda22d`). v2 — те же поля в `[0,21)`, `odd` в
  `[21]`, `escape_count` в `[22,26)`, шесть нулей в `[26,32)`
  (`9a7b962`, формат не менялся до HEAD).
- **Index/body.** 8 байт на строку (`len u32 | eol u8 | pad 3`), тело —
  строки подряд без EOL; одинаково у v1 и v2. Претензия плана
  «индекс и тело побайтно совместимы» верна.
- **CRC.** Байты `[26,32)` во всех v2-писателях r192..HEAD нулевые,
  поэтому флаг `[26]==0` однозначно означает legacy-v2 и не ломает
  старые recovery. CRC по `[0,26) + [32, index_size + body_len)` корректен,
  не зависит от endianness, а `index_size + body_len <= len` уже
  проверено. Пустой CRC 0 допустим: флаг его отличает от legacy.
- **Per-line audit.** `brd_sesc_audit` по каждой строке действительно
  ловит UTF-8/escape, разрезанный границей строк: общий аудит тела видит
  `C3 A9` как валидный `é`, а аудит строки `C3` даёт
  «truncated sequence» (`brd_sesc.c:118-122`). Реальные документы не
  режут последовательности: границы строк строятся по ASCII CR/LF
  (`brd_file.c:96-146`), а модель держит последнюю строку `EOL_NONE`
  (`brd_file.h:18-20`). Правило «NONE только у последней» совместимо с
  инвариантом; валидный снимок отвергнут не будет.
- **Escape-счётчик.** Предложенная формула точна для обоих направлений:
  `rem` — байты, реально стоящие в текущей строке (`old_len` forward,
  `new_len` undo), `src` — вставляемые байты (replacement forward,
  old-байты undo). `esc_removed`/`esc_added` применяются один раз после
  успешной сборки всех gap'ов (`brd_doc_series.c:237-255`).
  `brd_doc_undo.c` для `BRD_OP_REPLACE_SERIES/SPANS` только вызывает
  `apply_*` (`:308-324`) и своих счётчиков не трогает — двойного учёта
  нет.
- **OOM в wrap.** `brd_alloc_fail_at` перехватывает только
  `brd_malloc/calloc/realloc` (`brd_alloc.h:5-21`), а wrap использует
  libc `malloc/calloc/realloc`; шов `brd_wrap_debug_fail_edit` — верный
  подход и согласуется с секцией debug-seams (`brd_wrap.h:174-189`).
- **Paste-EOL call sites.** `MacSession.swift:88`, `win_session.c:344,406,423`
  и tty (`tty_app.c:213`) сами исключают `EOL_NONE`; запрет NONE в
  сеттере их не ломает. Прямые записи `doc->paste_eol` в тестах — только
  LF/CRLF.
- **Find NULL.** `clamp_search_from` разыменовывает `q->range`
  (`brd_search.c:613`) до `matcher_init` (`:650`/`:709`); у collect/count
  защита уже есть через `matcher_init` (`:457`). `!q` в guard search/next
  обязателен и достаточен.
- **Mac v1.** Контейнер требует `snapLen >= 32`
  (`RecoveryStore.swift:329`), но минимальный v1-blob — `24 + 8·1 = 32`
  (line_count >= 1), поэтому v1 core-поддержкой действительно достижим;
  Windows-проверка `snap_len < 32` (`win_recovery.c:592`) — та же
  арифметика.
- **Слои/гейты.** Новый код остаётся в core: CRC в `brd_snapshot.c`
  (layer 1), `flo_block_overhead` в `flo_pool` (layer 0); `core_layers`,
  `core_pure`, `fs_policy*` и `test_hermetic` входят в `ctest -LE perf`.
  Правка AppController не добавляет FS-токенов, `fs_policy_mac` не
  затрагивается; новые тесты используют debug-швы, а не фокус/настройки.

## Блокеры

1. **`text_bytes` в п.4 считается неверно и удвоит EOL на обычной
   загрузке.** `brd_file.c:211` кладёт в `BrdFile.text_len` длину всего
   декодированного тела, включая EOL: индекс строится по тому же буферу
   (`brd_file.c:138`). Поэтому `brd_doc.c:1090` для обычного load уже
   корректен: `"a\r\nb\r\nc"` даёт `file->text_len == 7` и
   `text_bytes == 7`; это же подтверждает `doc_bytes_equal` в
   `tests/test_brd_soak.c:109-118` (edited vs reloaded совпадает).
   Занижен только синтетический `BrdFile` из `brd_doc_from_snapshot`
   (`brd_snapshot.c:309`) и `brd_doc_clone_internal`
   (`brd_snapshot.c:201`), где `text_len == Σ len` без EOL. Предложенное
   `text_len + Σ eol_units` даст 11 для примера и сломает лимиты/lex на
   каждом обычном load. **Требуется:** в существующем цикле
   `brd_doc_from_file` (`brd_doc.c:1095-1101`) считать
   `text_bytes = Σ line_index[i].len + eol_units(eol)` и не использовать
   `file->text_len`; версии оставить равными. Тест 7 должен проверять
   именно restore (`snap_roundtrip`), а не только load: load-часть
   проходит и на старом коде.

2. **Multi-step после удаления: план неверно утверждает, что нотификация
   уже есть; два пути теряют фактическую дельту.** `es_type_cp`
   (`brd_edit_core.c:639-648`) и `es_handle_tab` действительно нотифицируют
   удаление, но:
   - `brd_edit_clip.c:285` удаляет выделение, затем при отказе
     `calloc(steps)` (`:295-302`) делает `es_txn_end` и `return false`
     без `es_txn_note_delete`/`es_txn_finish`; документ уже изменён, note
     нет;
   - `brd_edit_block.c:1377-1382` (`es_block_apply` с пустым payload)
     удаляет прямоугольник, затем при отказе `ins = calloc`
     (`:1384-1390`), `es_axis_split_tab_at` (`:1403-1408`),
     `es_paste_rows_blob` (`:1416-1420`) или `brd_doc_insert_block`
     (`:1426-1430`) функция возвращает false; уже применённые удаление и
     вставки не нотифицированы. `es_applied_group_ei` здесь не
     вызывается — он живёт в `es_delete_line` (`brd_edit_core.c:1580`).
   `docs/ARCHITECTURE.md:568-571` описывает, что шаги остаются и есть
   лог/тост, но не отменяет doc-note: без него sibling panes и wrap
   остаются со старым текстом/смещениями. **Требуется:** на всех путях
   после успешного удаления/частичных вставок собрать цепочку фактических
   `BrdEditInfo` (delete + применённые insert) и вызвать
   `es_txn_note_delete`/`es_notify_doc_changed`; для column — note до
   early return. Тест 13 в текущем виде этот дефект не видит (см. ниже).

3. **Reader принимает `paste == BRD_EOL_NONE`.** План оставляет
   `paste <= CRLF` (`plan:55`; сейчас `brd_snapshot.c:249`) и присваивает
   `doc->paste_eol` напрямую (`:323`), минуя setter. После запрета NONE в
   `brd_doc_set_paste_eol` (`brd_doc.c:665-670`) восстановленный документ
   всё равно может получить NONE; первый Enter (`brd_doc.c:2780`) создаст
   не-последнюю строку с `EOL_NONE`, save склеит строки, а следующий
   snapshot будет отвергнут новым валидатором. **Требуется:** reject
   `paste < BRD_EOL_LF` (или нормализовать в CRLF через setter) для v1 и
   v2; добавить тест «legacy blob с paste=0 -> NULL». Writer при
   `paste_eol == NONE` тоже должен писать валидное значение (CRLF), иначе
   получит файл, который сам не прочитает.

4. **Кламп print-tab в `[1, MAX]` ломает контракт нуля и не клампит
   сохраняемую геометрию.** `brd_print_layout_create` явно отвергает
   `!g->tab_size` (`brd_print.c:234-235`), и
   `tests/test_brd_print.c:719-720` ждёт NULL для `tab_size = 0`; кламп
   0→1 сделает тест красным. Кроме того `brd_print_layout_measure`
   сохраняет `l->geom = *g` (`brd_print.c:222`), а
   `brd_print_row_clusters` берёт таб из `l->geom`
   (`brd_print_row.c:18-22`): при `17..UINT32_MAX` строки режутся не тем
   табом, что clone/wrap. **Требуется:** клампить только `> MAX`, 0
   оставить reject; в measure сохранять уже клампнутый geom (и
   `snapshot->tab_size`), в create передавать клампнутый geom в
   `brd_doc_set_tab_size`/`brd_wrap_set_tab_size`.

5. **Указание «на любом отказе … освобождая nb» даёт double free на
   стадии install.** `block_set_breaks` при отказе сам освобождает
   переданный список (`brd_wrap.c:307-315`); `breaks_compose` при отказе
   возвращает `nb == NULL` (аллокация не удалась, `:551-552`). Значит:
   при отказе `wrap_walk`/`breaks_compose` освобождать нечего, а после
   неуспешного `block_set_breaks` `nb` уже освобождён, и повторный
   `breaks_free(nb)` — double free. **Требуется:** на всех трёх отказах
   только `brd_wrap_line_invalidate(w, line)`; `nb` после неуспешного
   `block_set_breaks` не освобождать.

6. **Guard `brd_doc_from_file` неполон; `flo_block_overhead` надо
   специфицировать.** План перечисляет `file`, `line_count >= 1`,
   `line_index`, `text_buf/text_len` (`plan:101-105`), но:
   `file == NULL` падает на `file->line_count` (`brd_doc.c:1085`);
   `pool == NULL` — на `flo_avail(pool)` (`:1105`, `flo_pool.c:947`);
   `line_count < 1` даёт документ с нулём строк; `text_buf == NULL &&
   text_len > 0` падает в `brd_doc_line_bytes`; нет проверок
   `off + len <= text_len`, монотонности и last-EOL == NONE. По API:
   `FloHeader` — 48 байт на x64 (28 на 32-bit), `flo_try_alloc_kind`
   использует `ROUND2(size + sizeof(FloHeader))` (`:826`), поэтому
   `flo_block_overhead()` как `sizeof(FloHeader)` достаточен для этого
   вызова (BrdLine 32 байта на x64, `need` кратен 8,
   `brd_doc_line_array_bytes`, `brd_doc.c:1066-1072`), но публичный
   helper лучше возвращать округлённый used size, иначе на другом
   `size` проверка может пропустить до `_Alignof-1` байт. `brd_doc_new`
   резервирует `need + 64*sizeof(BrdLine)` (`:1050-1053`), что равно
   `brd_doc_line_array_bytes(1)` — менять не нужно. **Требуется:** полный
   guard (`pool`, `file`, `line_count`, `line_index`, `text_buf` при
   `text_len > 0`, границы span'ов, last EOL) и тест на ложный отказ:
   pool 13 МБ, 400001 строка (`need ≈ 12.8 МБ`, `reserved ≈ 14.4 МБ`) —
   старый guard отказывает, новый обязан принять.

## Неблокирующие замечания

- **`brd_snapshot_line_count`.** Для v1 нужно принимать версию 1 и
  заголовок 24; комментарий «current format version» станет неверным.
  Минимум v1-blob 32 байта, поэтому `len >= SNAP_HEADER_SIZE` можно
  сохранить, но версию разбирать до проверки.
- **Downgrade CRC.** Флаг `1→0` — осознанный downgrade; структурная
  валидация остаётся. Если хочется его ловить, можно reject'ить
  ненулевые `[28,32)` при флаге 0; старые файлы там нулевые. Уточнить в
  плане, что такое «ненулевой reserved» — только `[27]` или весь
  `[27,32)`.
- **Per-line audit и escape_count.** Если общий аудит тела заменяется
  построчным, `file->escape_count` надо взять из суммы `ta.escapes`;
  иначе счётчик восстановления обнулится. Если оба аудита оставить —
  лишний линейный проход.
- **Debug и split UTF-8.** Старый код в Debug не «загрузит» снимок с
  разрывом: `brd_doc_from_file` вызывает `brd_doc_verify`
  (`brd_doc.c:1131`), который отвергает строку с truncated sequence и
  делает `abort`. Тест 5 всё равно красный на старом коде, но падением,
  а не возвратом non-NULL; это стоит зафиксировать в комментарии теста.
- **v1 `odd_tail` теряется.** r191 не хранил флаг; после v1-restore
  `file->odd_tail == false`. Для save это не смертельно (escape
  кодируется обратно), но диагностический тост Win
  (`win_main.c:637`) не появится. Задокументировать как ограничение v1.
- **`count_escapes_in(cur + at, rem)` при `rem == 0` и `cur == NULL`.**
  Арифметика `NULL + 0` формально UB; в новом коде стоит писать
  `rem ? count_escapes_in(cur + at, rem) : 0` и аналогично для `src_len`.
- **`brd_doc_clone_internal`.** После `brd_doc_from_file` он присваивает
  `content_version`, но не `text_bytes_version`; при
  `content_version != 0` первый `brd_doc_text_bytes` (lex attach) снова
  делает O(n)-проход. После исправления формулы можно сразу выставить
  `text_bytes_version = content_version` — не обязательно, но дешевле.
- **Win-диагностика после guard.** `win_main.c:593` и
  `win_recovery.c:617` по-прежнему сравнивают `brd_doc_line_array_bytes`
  (reserved) с `flo_avail`; после смены guard'а на `need + overhead` эти
  сообщения могут сказать «line index не влезает», хотя массив влезает.
  Это этап 4, но помнить о расхождении.
- **Mac alert.** `recover` карантинит при любом отказе `load`
  (`AppController.swift:426-433`), включая OOM пула и unreadable, не
  только порчу. Текст «set aside as `<name>.bad`» может быть неверным:
  `quarantine` пробует `.bad`, `.bad.1`, … и может не сработать
  (`RecoveryStore.swift:216-227`); использовать результат или
  нейтральную формулировку. `RecoveryStore.load` уже пишет
  `MacLog.event("recovery: snapshot rejected by core")` — второй event в
  AppController может дублировать.
- **Mac-приёмка.** Для v1-restore нужен способ получить v1-blob (фикстура
  или генератор); в плане он не описан.
- **`_Static_assert`.** Для смещений `[21]/[22]/[26]` и размера 32 стоит
  добавить статические проверки (ср. `plan_core_fixes_2026-12-07.md`,
  B4): сейчас корректность держится на комментариях.
- **`brd_doc.h:269-272`.** Комментарий обещает отказ, если массив строк
  «не влезает в свободное место»; после смены метрики на
  `need + overhead` уточнить, что headroom (`reserved`) не является
  условием допуска.
- **Swift-гейты.** `test_recovery_mac` — Swift-цель; в деревьях
  DebugAsan/UBSan/TSan её нет (см. AGENTS: Swift-таргеты в Asan-дерево не
  создаются). Core-часть покрывается sanitizer'ами, но новый mac-путь
  (v1/CRC/alert) — только Debug-сборкой и живой приёмкой; это надо
  учитывать в оценке гейтов.
- **`brd_wrap_set_tab_size`.** Верхнего клампа нет (`brd_wrap.c:727-736`);
  print-код теперь клампит сам, но защитный кламп в wrap закрыл бы класс
  ошибок для будущих вызывающих.
- **Документация.** Помимо ARCHITECTURE/facts-macos, стоит обновить
  `docs/ARCHITECTURE.md:568-571`: частичное применение обязано не только
  оставлять шаги, но и нотифицировать фактическую дельту. Формат снимка —
  кросс-платформенный факт, ему место в `memo/facts-common.md`, а не
  только в facts-macos. Утверждение
  `docs/notes/plan_print_f5_direct_clone_2026-12-08.md:43-56` о
  body-only `text_bytes` снапшот-клона станет историческим — план
  трогать не нужно, но ARCHITECTURE/факты должны отражать новое
  поведение.

## Тестовые корректировки

- **Тест 1 (ChecksumRejectsFlip).** Чтобы быть регрессией, flips должны
  выбирать байты, которые старый код принимает: header — paste
  LF↔CRLF (значение должно реально отличаться); index — padding-байт или
  EOL в другой валидный тип (flip длины отвергнет и старый код); body —
  ASCII `a→b`, сохраняя валидный UTF-8; checksum — байт `[28]`.
- **Тест 2 (LegacyV2Loads).** На старом коде проходит (trailer
  игнорируется) — это compatibility-control, а не регрессия. Для
  проверки recount брать документ с escape'ами и сравнивать с
  `brd_doc_recount_escapes`, а не с заголовком.
- **Тест 3 (LegacyV1Loads).** Нужен ручной builder v1 (сдвиг
  index/body на −8, version=1); обнулить `[21..23]` (v1 pad), иначе
  escape_count v2 попадёт в pad. Проверить `odd_tail == false` и
  `text_bytes` восстановленного документа; зафиксировать потерю
  odd-флага.
- **Тест 4 (RejectsMidLineEolNone).** Годится: старый код такой блоб
  загружает, тест красный. Убедиться, что `paste` в блобе валиден.
- **Тест 5 (RejectsSplitUtf8AtLineBoundary).** Годится, но на старом
  Debug-коде будет `abort` в `brd_doc_verify`, а не non-NULL; тест
  красный по падению. Отразить это в комментарии/имени.
- **Тест 6 (обновление существующих).** Как в плане: мутации header
  escape_count и body проверять на legacy-копии (trailer = 0), иначе
  их отвергает CRC, а не аудит. Для `RejectsCorrupt:281-284` (non-last
  EOL LF) тоже нужна legacy-копия.
- **Тест 7 (LoadCountsEolBytes).** Load-часть (`== 7`) проходит на
  старом коде и регрессией не является; после правки она должна
  остаться 7. Регрессия — restored-документ: `snap_roundtrip` сейчас
  даёт `body_len` (3 до вставки, 4 после), а не 7/8. Проверять
  load → edit → restore.
- **Тест 8 (PasteEolSetterValidates).** Годится: старый сеттер вернёт
  true и запишет NONE; тест красный. Добавить в существующий
  `test_brd_doc.c:4401-4412`.
- **Тест 9 (ReplaceSpansTracksEscapes).** Forward-вставка escape'а
  красная на старом коде; обратный случай (escape→текст) на старом коде
  проходит в обе стороны — это control. Добавить `brd_doc_replace_matches`
  (replace-all) с shared replacement и хотя бы двумя матчами: план
  чинит и его, а тест 9 покрывает только spans. После каждого шага —
  `brd_doc_validate`, не `verify`.
- **Тест 10 (edited_oom_invalidates_line).** Со швом красный на старом
  коде. Для стадии 3 (install) брать сначала exact-строку в один ряд,
  затем правку, делающую её многострочной: при уже существующем
  `blk->breaks` `block_set_breaks` не может отказать. Помнить, что
  `nb` после отказа install уже освобождён. `assert_matches_fresh` в
  `test_brd_wrap.c:67-75` уже есть.
- **Тест 11 (NULL query).** Для search/next старый код падает
  (segfault) — тест красный; collect/count уже возвращают false, это
  control.
- **Тест 12 (LayoutClampsTabSize).** Обязателен документ с табом:
  иначе старая и новая раскладки совпадут. Ноль должен по-прежнему
  давать NULL (`test_brd_print.c:719-720`). Полезно проверить
  `brd_print_row_clusters` на строке с табом: старый код берёт
  `l->geom.tab_size` (UINT32_MAX), новый — 16. Часть «measure с чужим
  tab → NULL» проходит и на старом коде — control.
- **Тест 13 (OomSelectionDeleteThenInsertNotesDelete).** В текущем виде
  проходит на старом коде: `es_type_cp` уже нотифицирует фактическую
  дельту, а `brd_alloc_fail_at` не достаёт до `calloc` в edit-слое.
  `EsEnv` (`tests/test_edit_state.c:22-38,66-76`) считает только число
  note и не сохраняет дельту первого шага. Нужно: (а) блок-вставка с
  dup-путём и `brd_doc_debug_set_budget`, где удаление прямоугольника
  проходит, а `brd_doc_insert_block` падает — старый код меняет документ
  без note; (б) column-paste, где отказ `steps`/`ins` инжектится через
  `brd_calloc` (расширить `brd_alloc.h`) или отдельный edit-seam;
  (в) сохранять в `EsEnv` первый `delta_rows/delta_cols` и проверять
  фактически удалённые байты.
- **Тест 14 (testCorruptSnapshot).** Нужен helper, разбирающий контейнер:
  `headerSize` по смещению 8, `snapLen` — 12, тело снимка начинается с
  `headerSize`; иначе «испортить байт тела» негде. Flip — ASCII
  `a→b` (валидный UTF-8), иначе старый Debug упадёт в verify, а не
  загрузит. `newest() != nil` и отсутствие `.bad` — верные ожидания:
  `store.load` не карантинит.
- **Недостающие тесты:** ложный отказ `brd_doc_from_file`
  (13 МБ/400001 строка), null-guard'ы `from_file`, reject `paste=NONE`
  в снимке, `brd_snapshot_line_count` для v1, replace-all с escape'ами,
  `brd_print_row_clusters` при клампнутом табе.

## Итог

`Plan needs corrections: six blockers`. Формат v2/CRC, legacy v1,
построчная валидация и escape-счётчик подтверждены и не блокируют;
`text_bytes`, multi-step paste, paste=NONE, print-tab, wrap-OOM и
`from_file`-guard требуют правок плана до реализации. После них и
перечисленных тестовых корректировок срез реализуем.
