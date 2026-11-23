# Аудит docs/notes/plan_t5_2_win32_w4_2026-11-23.md — 23.11.2026

Метод: сверка плана с `win_edit_clipboard.c`, `win_edit_block.c`,
`win_edit_edit.c`, `win_edit_view.c`, `win_edit_internal.h`, `CMakeLists.txt`,
core `brd_edit_state.c` и тестами (matrix Clipboard/block, monkey, перф).
Код не менялся.

**Вердикт.** W4 исполним двумя коммитами (W4a env+команды+удаление
движка, W4b удаление block.c). Движок block уже не имеет внешних
потребителей, кроме трёх clipboard-функций; EditTxn-машинерия — только
clipboard. P1: санитизация `brd_edit_paste_bytes` над fake-клипом,
guard `doc==NULL` в paste-команде, пустой клип/пустой copy-контракт.
P2: текст тоста, лог copy/cut, `clip_eol` vs `paste_eol`. Всё внесено в
план до реализации.

## Подтверждённые факты

1. **Внешние потребители block.c — три.** `win_block_copy_text`
   (`clipboard:439`), `win_block_delete` (`:542`),
   `win_block_paste_rows` (`:1083`); остальные `win_block_*` и
   `block_set_active`-пути уже мертвы после W1–W3 (block-правки идут
   через `brd_edit_*`). `win_block_is_axis`/axis/tab/replace не зовутся
   ни из src, ни из tests.
2. **Core-движок полный.** `brd_edit_copy/cut/paste/paste_bytes`
   (`core:4851/4873/5438/5419`), приватные `es_block_copy_text`
   (`:4244`), `es_block_delete`, `es_block_paste_rows`, `es_paste_ex`
   (`:5201`), `EsTxn`/`es_txn_*`, `es_delete_selection` (`:1814`).
   `es_block_copy_text` — построчный порт win (единственное отличие:
   `st->clip_eol` вместо `doc->paste_eol`).
3. **EditTxn — только clipboard.** `edit_txn_*` (`edit.c:285-355`),
   `delete_selection(_ops)` (`:78-126`), `win_edit_delete_selection`,
   `win_edit_after_edit`, `win_edit_notify_doc_changed` вызываются лишь
   из clipboard.c. `range_insert_bytes` — только clipboard
   (`clipboard:1211`). `range_ei*`/`range_delete_ei`/`notify_doc_changed`/
   `after_edit`/`sel_snap_of` нужны replace (W6) — остаются.
4. **`caret_cluster_strict`/`note_*`.** `caret_cluster_strict`
   (`edit.c:361`) — только paste-движок (`clipboard:1132`);
   `note_cell_at/note_caret_cell` (`view:167-182`) — только
   `delete_selection_ops` и paste-движок. После W4a мертвы.
5. **Env не подключён.** `win_edit_state_init` (`edit.c:45-63`) ставит
   только `on_caret`/`on_doc_note`; TTY-образец —
   `tty_clip_get/set` (`tty_clip.c:168-199`), fake-семантика win —
   `g_clip_fake_text/column`.
6. **Оракул паритета.** matrix `Clipboard` (`k_clipboard:766-801`:
   copy/cut inline/2line/no-sel, paste/no-sel/sel/empty/empty-sel/
   emoji, `D3` — CRLF); block-copy/paste-тесты используют CRLF-документы;
   `ClipboardUnitsMapEscapesToFffd` фиксирует политику клипа
   (escape→U+FFFD); fake-клип в тестах примируется пустым/текстом.

## Находки

### P1 (внесено в план)

1. **Санитизация в `brd_edit_paste_bytes` над fake-клипом.**
   `brd_sesc_sanitize_external` считает WTF-8-последовательности
   escape-кодов (U+DC00..DCFF, `brd_sesc.h:31-34`) невалидными
   (`brd_sesc.c:200`: surrogate → FFFD). Старый win-fake хранил
   внутренние байты и вставлял их без санитизации; core-путь превратит
   escape-байты в U+FFFD. Это совпадает с политикой OS-клипа
   (`ClipboardUnitsMapEscapesToFffd`) и не задевает matrix/block-тесты
   (там валидный текст), но дифф фиксируется осознанно.
2. **`doc == NULL` в paste-команде.** `brd_edit_paste` вернёт `false`;
   без guard'а `win_edit_can_paste` даст тост на пустом документе
   (старый код молчал). → в команде ранний `if (!doc) return;`.
3. **Пустой клип/пустой copy.** `paste-empty-sel` в matrix ждёт
   удаление выделения: `clip_get` обязан вернуть `true` с `len=0`.
   Обратно, `clip_set` с `len=0` не должен стирать клип (win не писал
   пустое выделение) → guard в set. Для fake set пустой guard
   сохраняет прежнее содержимое.

### P2 (учтено)

4. **Текст тоста paste.** env не различает OOM и сбой OpenClipboard;
   «Cannot paste: out of memory.» может соврать → нейтральное
   «Cannot paste.»; условие — `!ok && can_paste`.
5. **Лог copy/cut.** env не знает направления; лог — «clipboard: set …»;
   paste-превью и счётчики остаются в env get.
6. **`clip_eol` vs `doc->paste_eol`.** Блок-строки в core склеиваются
   `clip_eol` (CRLF, `core:5714`), win — `paste_eol`. На OS-клип разницы
   нет (`clip_units_of` печатает CRLF-пары для любого EOL), fake-клип
   видит CRLF; block-тесты и matrix — на CRLF-документах. Принято.
7. **`win_edit_can_paste`** остаётся как есть (fake/CF_UNICODETEXT);
   меню/тулбар не меняются.
8. **Уведомления/undo.** Core paste/cut зовут `env.on_doc_note` →
   прежний `notify_doc_note`/`BRED4WM_DOC_CHANGED`; `cut` больше не
   зовёт платформенный `after_edit` (core: `set_caret`+`finish_caret`).
9. **Perf.** Paste/cut целиком в core: `MegaPasteConversionCost`,
   paste-секции `MegaWrapCaretCost` — обязательный strict-прогон.

### P3 (учтено)

10. `OomKeystroke*` покрывает keystroke-пути, не paste; OOM-контракт
    копипасты — core-тесты + полный прогон.
11. Счётчики: `test_edit_win32` 332 → 333 (новый `ClipEnvRoundTrip`),
    matrix 225, `test_edit_state` 158.
12. После удаления block.c `/WX` не ловит extern'ы — обязательный grep
    `win_block_`/`win_edit_block`; CMake-строка и ARCHITECTURE-фраза.
