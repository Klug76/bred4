# План шага 1: приватный пул печатного снапшота (A1+A7)

Дата: 2026-12-02. Основание: аудит
`docs/notes/audit_print_win32_2026-12-02.md`, находки **A1 (P0)** и
**A7 (P1)**. Цель шага — снять use-after-free печатного снапшота при
замене/уничтожении пула документа и убрать освобождение блоков общего
FloPool с потока пула. Остальные находки аудита — следующие шаги.

## 1. Проблема

`brd_print_layout_create` клонирует документ в **пул источника**
(`brd_doc_from_snapshot(blob, len, doc->pool)`, `brd_print.c:59`).
`brd_doc_close` клона освобождает `BrdLine[]`/историю через
`flo_free(doc->pool, ...)` (`brd_doc.c:781-789`), а приложение уничтожает
этот пул на каждом File → New/Open/Reload/auto-reload
(`win_pool_replace`, `win_main.c:68-75`; вызовы `win_main.c:620`,
`win_main_save.c:59,87`). В результате:

- задача печати, ещё идущая на пуле, читает клон из освобождённого VA;
- утечённый (A3) `PrintJobContext` держит layout до выхода, и его
  деструктор вызывает `flo_free` по мёртвому пулу;
- layout может разрушаться на потоке пула, освобождая блоки в общий пул,
  параллельно с правками/аллокациями UI (FloPool не потокобезопасен).

## 2. Решение

**Клон живёт в собственном `FloPool` layout'а**, созданном при
`brd_print_layout_create` и уничтожаемом в `brd_print_layout_destroy`.
Свой пул исключает оба сценария: он не связан с пулом документа и не
имеет других пользователей, поэтому разрушение с любого потока
безопасно.

Рассмотренные альтернативы:

- **Refcount пула документа** (layout держит ссылку, `win_pool_replace`
  отпускает) — тоже закрывает A1, но требует реестра пулов в
  платформе, а разрушение общего пула на потоке пула всё равно
  пересекается с UI-аллокациями в том же пуле (A7 остаётся).
- **Malloc-снапшот без FloPool** — большее изменение ядра
  (`brd_doc_from_file` требует пул для `BrdLine[]`), не в этом шаге.
- **Запрет замены документа во время печати** — лечит симптом, не
  архитектуру, и не закрывает A7.

## 3. Контракт и API

`brd_print_layout_create` получает обязательный параметр `vmem`:

```c
/* vmem — VM-примитивы платформы (core/flo_pool.h). Клон строится в
 * приватном FloPool layout'а; источник и его пул после создания не
 * нужны. NULL vmem — невалидные аргументы. */
BrdPrintLayout *brd_print_layout_create(BrdDoc *doc,
                                        const BrdPrintGeom *g,
                                        const BrdPrintHooks *hooks,
                                        const VMemOps *vmem);
```

Fallback «vmem == NULL → doc->pool» **не делаем**: он оставляет P0-путь
живым и требует отдельной ветки в тестах. Все вызовы обновляются.

Размер приватного пула: `brd_doc_line_array_bytes(doc->line_count)`
(публичный помощник, `brd_doc.c:716-722`) + запас, в MB:

```c
size_t need = brd_doc_line_array_bytes(doc->line_count);
size_t mb   = need / (1024u * 1024u) + 2u;   /* +2 MB: заголовки/округление */
```

Обоснование достаточности: `brd_doc_from_file` выделяет из пула ровно
один блок — `BrdLine[]` (`brd_doc.c:752-763`), история при создании не
аллоцирует (`brd_history_init`), gap'ы/deriv появляются только при
правках (клон read-only), lex живёт на malloc/realloc
(`brd_lex_spans.c`, `brd_lex_b.c`). `brd_doc_from_file` сам проверяет
`reserved > flo_avail(pool)` и возвращает NULL — при недоборе пул не
абортит процесс, а create честно падает.

Владение:

- `struct BrdPrintLayout` += `FloPool *own_pool`;
- `brd_print_layout_destroy`: `brd_wrap_destroy` → `brd_file_close` →
  `brd_doc_close(clone)` (освобождает блоки в own_pool) →
  `flo_pool_destroy(own_pool)` → `free(l)`;
- `create_cleanup` получает пул и уничтожает его после `brd_doc_close`
  на всех путях отказа (wrap create/reset/width/tab, OOM/cancel скана,
  `calloc` layout);
- пустой документ (rows == 0) тоже владеет пулом; destroy его освободит.

## 4. Правки по файлам

1. `src/core/include`-часть: `src/core/brd_print.h` — сигнатура, контракт
   (приватный пул, разрушение с любого потока, обновление комментария
   «one thread at a time» только для использования, не для destroy).
2. `src/core/brd_print.c` — создание пула до клона, `own_pool` в структуре,
   `create_cleanup`, destroy; лог не добавляем (ядро без платформы).
3. `src/platform/win32/win_print.cpp` — `build_and_publish` передаёт
   `win_vmem_ops()` (включает `platform/win32/win_vmem.h`; добавить
   `extern "C"`-гарды в самый заголовок, как в `win_log.h`).
4. `tests/test_brd_print.c` — все вызовы += `test_vmem_ops()`;
   `InvalidArgsNull` += кейс `vmem == NULL`.
5. `tests/test_print_win32.c` — `layout_of` += `test_vmem_ops()`; добавить
   кейс «layout переживает документ и его пул» (см. §5).

## 5. Тесты

Новый регрессионный кейс в `test_brd_print.c` (детерминированно ловит A1):

```c
FloPool *pool = flo_pool_create(4, test_vmem_ops());
BrdDoc *doc = doc_from_text(pool, "alpha\nbeta\ngamma\n");
BrdPrintLayout *l = brd_print_layout_create(doc, &g, NULL, test_vmem_ops());
close_doc(doc);            /* освобождает документ в pool */
flo_pool_destroy(pool);    /* старый код: здесь умирает клон layout'а */
/* layout обязан остаться работоспособным: */
brd_print_layout_rows(l) == 3; brd_print_row_at(...); line_bytes(...);
brd_print_layout_destroy(l);
```

На старом коде кейс падает/крэшит (ctest — fail), на новом — зелёный.
Проверить также, что пустой документ (`""`) с приватным пулом создаётся,
даёт 0 страниц и корректно разрушается.

## 6. Документация

- `docs/ARCHITECTURE.md` §13: core-пункт — снапшот в приватном пуле
  layout'а; пул документа к нему отношения не имеет.
- `docs/PLAN.md` M8.5: отметить шаг 1 пост-аудита (A1+A7) и ссылку на
  этот план/аудит.
- `docs/notes/audit_print_win32_2026-12-02.md`: статусы A1/A7.
- `memo/log-windows.md` — запись шага; `memo/facts-windows.md` — убрать
  A1/A7 из блока известных проблем.

## 7. Проверки

- `build.bat Debug` (из корня: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`).
- `test.bat fast` (ожидание: 58/58 — число ctest-целей не меняется, новый
  UTEST-кейс входит в `test_brd_print`).
- Отдельно `ctest -R "print"` — печать/спаны/painter.
- Release/Asan и `gate.bat` — в конце серии шагов, не здесь.

## 8. Не входит в шаг

A3 (утечка окна/контекста), A4 (teardown на `Completed`), A5 (сырой
`src_doc`), A2 (статики глифового движка), A6 (блокирующий Cancel),
A8 (NULL ticket), A9/A10 и P2/P3. После шага 1 A1/A7 закрыты, но окно
сеанса до 10 с/5 мин (A4) и утечка контекста (A3) остаются — их лечит шаг 2.

## 9. Риски

- **VA/commit на клон**: приватный пул резервирует и коммитит тот же
  объём `BrdLine[]`, что уже занимает документ; для очень больших
  документов физическая память удваивается (раньше клон мог не влезть в
  общий 512-MB пул и печать отказывала). Приемлемо: печать 3.6M-строчного
  файла уже была приёмкой (line array ~130 MB); отметить в фактах.
- **Новая точка отказа** `flo_pool_create` (VA reserve) — create
  возвращает NULL; frontend логирует «layout create failed» и показывает
  текущий тост. Отдельный текст ошибки — вне шага.
- **Размер пула**: если `brd_doc_line_array_bytes` окажется мало (будущие
  pool-аллокации клона), `brd_doc_from_file` вернёт NULL (graceful), а не
  аборт; при появлении таких аллокаций размер пересмотреть.

## 10. Статус — СДЕЛАНО 2026-12-02

Реализовано по плану с правками аудита: `brd_print_layout_create` получил
обязательный `const VMemOps *vmem`, клон строится в приватном `FloPool`
(`reserved = brd_doc_line_array_bytes(doc->line_count)`,
`pool_mb = reserved/1MB + 2`), `own_pool` уничтожается в
`brd_print_layout_destroy` после `brd_doc_close`; все пути отказа create
освобождают пул. Обновлены `win_print.cpp` (`win_vmem_ops()`), тесты
(`test_vmem_ops()`, invalid-args `vmem == NULL`), `win_vmem.h` получил
`extern "C"`-гарды. Новый регрессионный кейс
`test_brd_print/LayoutOutlivesDocumentPool` (пул документа уничтожается
до чтения layout'а) — 15/15; `test.bat fast` 58/58. Документация:
ARCHITECTURE §13, PLAN M8.5, `audit_print_win32_2026-12-02.md` (статусы
A1/A7), memo. Release/Asan/gate — в конце серии шагов.
