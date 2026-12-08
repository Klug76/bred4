# Аудит плана F5 (прямой клон печати) — 2026-12-08

Объект: `plan_print_f5_direct_clone_2026-12-08.md` (стадия S2.2).
Независимый аудит по коду (субагент, read-only), база `7150c36`.
Вердикт: **дизайн безопасен и правилен по форме; блокеров нет**.
План в исходной редакции нельзя было принимать как есть: одно HIGH
(фактически неверный инвариант `text_bytes`), два MEDIUM без
зафиксированного решения (`escape_count`, last-EOL) и пробелы тестов.
Все находки учтены в плане (редакция после аудита, §соответствия
ниже). Альтернатив, строго лучше по памяти/безопасности, аудит не
нашёл.

## Находки и решения

**HIGH 1. `text_bytes` пересчитывается с EOL — исходный §2 врал.**
`brd_doc_from_file` ставит `text_bytes = file->text_len` и
`text_bytes_version = 0` (`brd_doc.c:1090`); после копирования
`content_version` источника первый `brd_doc_text_bytes` пересчитывает
сумму строк **включая EOL** (`brd_doc.c:2826-2838`). «Body-only»
верно только при `content_version == 0`. Исключение EOL из тела всё
равно обязательно — ради байтовой идентичности blob'ов, а не ради
lex-cap-guard. **Решение:** §2 переписан: кэш не «ремонтировать».
Уточнение при внедрении: буквальное `text_bytes(clone) ==
text_bytes(src)` неверно при `content_version == 0` (у источника кэш —
`file->text_len` с EOL, у клона — тело); oracle сравнивает с
эталонным snapshot-клоном после выравнивания версии (§5.1).

**MEDIUM 2. `escape_count`: round-trip пересчитывает, прямой клон —
нет.** `brd_doc_snapshot` пишет live-счётчик, `brd_doc_from_snapshot`
его игнорирует и пересчитывает (`brd_snapshot.c:90,191-218`).
**Решение:** доверяем live-счётчику (источник внутренний, invariant
`brd_doc_validate` требует равенства, Debug `brd_doc_verify` в
`brd_doc_from_file` это доказывает); пересчёт в Release — ровно тот
O(T)-проход, который убираем. Отклонение задокументировано, тест
добавляет явный `brd_doc_recount_escapes(clone) == escape_count`.

**MEDIUM 3. Last-EOL: restore отвергает не-NONE, прямой клон бы
пропустил.** **Решение:** дешёвая проверка последней строки в прямом
клоне — паритет поведения `brd_doc_from_snapshot`
(`brd_snapshot.c:166-168`). Валидация encoding/BOM/bools не
дублируется: источник — доверенные внутренние поля загрузчика.

**MEDIUM 4. Override `paste_eol`/`is_mixed_eol` не покрыт кейсом.**
`brd_doc_from_file` выводит оба поля из индекса, а клон обязан
перезаписать их полями источника; расхождение бывает: `is_mixed_eol`
обновляется только при загрузке/restore, не при правках.
**Решение:** кейс (f) в §5.1 — LF-файл → `set_paste_eol(CRLF)` →
`enter`: индекс смешанный, флаг источника false; blob-сравнение ловит
забытый override.

**MEDIUM 5. `LayoutCloneMatchesSnapshot` не доказывает смену пути.**
Blob-путь даёт тот же снапшот, тест зелёный до фикса.
**Решение:** шов `brd_snapshot_debug_write_count()` (pattern
`brd_print_debug_wrap_budget`) + проверка `delta == 0` вокруг
`brd_print_layout_create`. Это даёт настоящий red до фикса и
подтверждает, что печать пошла через прямой клон.

**MEDIUM 6. Oracle не видит не-blob состояние.** **Решение:** §5.1
перечисляет явные проверки: `line_count`, `file->text_len`,
encoding/BOM/binary/odd_tail, `content_version`, `tab_size`,
`paste_eol`, `is_mixed_eol`, `text_bytes`, `validate`, отсутствие
`BRD_LF_ACTIVE`, построчные len/bytes/eol.

**MEDIUM 7. Release-путь (`FLO_DEBUG_MODE=0`) не покрыт гейтами.**
Тестовое ядро всегда `FLO_DEBUG_MODE=2` (`CMakeLists.txt:313-316`).
**Решение:** Release/ReleaseStatic не запускаются без явного указания
автора (правило AGENTS.md); в §6 предложено закрыть Release в конце
S2. Риск зафиксирован.

**MEDIUM 8. Red-green только compile-level у oracle.** Принято S0.3
общего плана. **Решение:** §5.1 фиксирует compile-red; §5.2 даёт
настоящий runtime-red через счётчик; API и тесты — один коммит.

**LOW 9–15.** OOM-репорт для всех трёх аллокаций; контракт владения
(`doc` + `doc->file`, пул — только массив строк) в шапке API;
`SIZE_MAX`-проверки симметрично snapshot; дублирование двухпроходного
обхода с `brd_doc_snapshot` принято (общий helper — возможный
follow-up, не блокер); риск-текст §7 исправлен (validate не проверяет
смещения/last-EOL — их ловит oracle); обновляются шапки
`brd_print.{c,h}`, `ARCHITECTURE.md:1164`, `test_brd_print.c`.

## Подтверждено аудитом (не меняем)

- Тело blob'а EOL не содержит (`brd_snapshot.c:98-120`); `off/len/eol`
  из индекса — прямой клон воспроизводим.
- `brd_doc_from_file` ставит все нужные поля, берёт пул как
  `brd_doc_line_array_bytes(line_count)`, не освобождает `file` при
  отказе — `brd_file_close` после NULL корректен.
- `doc_line_len_fast` и `brd_doc_line_bytes` для ACTIVE-строк сходятся
  (gap len), OOM-флэттен паркует gap без смены длины; fileless-строка
  с `len == 0` не разыменовывает `file`.
- Единственный whole-body audit в Release-пути печати —
  `brd_doc_from_snapshot`; `brd_doc_validate` достигается только через
  Debug-only `brd_doc_verify`.
- Никакой печатный/рисующий код не читает `clone->file->text_len` или
  `text_bytes`; их читает только lex attach, и значения не меняются.
- Эрмитичность новых core-тестов не нарушается; soak уже имеет
  8-МиБ пул, `FLO_DEBUG_MODE=2`, метку `slow;core` и Asan-env; один
  клон на 8-ю итерацию по времени незначим.
- Альтернатива `brd_file_from_mem` не годится: передекодирует
  внутренний UTF-8 (ломает escapes/CP1251/UTF-16) и заново строит
  EOL; «взять тело blob'а без копии» требует новой схемы владения и
  сохраняет blob+audit.
