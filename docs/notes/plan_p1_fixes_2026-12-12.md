# План правок P1 — 2026-12-12

Утверждённый план первого этапа после аудита 2026-12-11 (docs/notes/audit_2026-12-11.md).
Ритм: план → аудит плана → реализация с regression-тестами → гейт.

## Уточнения к аудиту (важно)

- **A3-1 (снимки → replace_block), P1 остаётся, механизм уточнён.** `brd_doc_insert_bytes` вставляет
  сырые байты без разрезки, поэтому «строка с LF внутри» — легальное состояние API (diag-тесты создают
  его намеренно: test_brd_diag.c:423/443/567). Читатель снимков остаётся принимающим (отказ сломал бы
  recovery и diag-фаззи). Корень переполнения — сам `brd_doc_replace_block`: проход расчёта размера
  считает LF только в тексте замены, сборка режет `out` на каждом LF, включая LF из байтов строки.
- **E9-1 (bat `^`-продолжения), P1 → P2, механизм исправлен.** Первичный трейс (мой) был неверен:
  `bat_row_end` сбрасывает `s->len` безусловно, аккумуляции нет, «усечение до последней физической
  строки» — мёртвый код. Реальный дефект: cont-строка пропускается целиком, следующая разбирается
  отдельно → ложные STRAY_CLOSE / ELSE_WITHOUT_IF / UNCLOSED_BLOCK и пропуски диагностик.
- **E4-1/K3-1 (tty-детект), P1** — без изменений.

## Правка 1 — brd_doc_replace_block: точный учёт LF

`src/core/brd_doc_block.c` (:399-456):
- Проход 1 (runs): `new_count` = 1 на строку (без слагаемого nm*lf).
- Проход 2 (size): на строку `lf_line` (memchr '\n' по lb), `lf_removed` (memchr по диапазонам
  совпадений), `lf_out = lf_line - lf_removed + nm*lf_rep`;
  `need += out_len - lf_out + (1 + lf_out) * 5`; `r->new_count += (int32_t)lf_out`.
  Итог на строку сборки: `w + 4*lf_out + 5` — совпадает с проходом сборки (режет `out` на каждом LF).
- CR в байтах строки не режется (split только по '\n'), rep отказывает на '\r' — как сейчас.

Тесты (tests/test_brd_doc.c): LF-строка через insert_bytes → replace_block с многострочной заменой
(структура/undo/redo); совпадение поверх LF-байта; снимок с LF-телом → from_snapshot → replace_block
(регрессия исходного ASan-overflow).

## Правка 2 — tty: детект кодировки без BOM

`src/platform/tty/tty_session.c:203`: ветка из tty_cli.c:197-201 —
`brd_detect_no_bom(raw, min(len, BRD_DETECT_SLICE), brd_file_hint_for_path(path))` → `from_mem_enc`.
Тест (test_tty_app.c): cp1251-образец → CP1251/escapes 0/без тоста; UTF-16 LE без BOM → UTF16_LE.

## Правка 3 — bat: аккумуляция `^`-продолжений

`src/core/diag/brd_diag_bat.c`: cont → копить (без сброса); на конце — парсить полный буфер с клампом
спанов по длине текущей строки (образец docker_add); bat_eof разбирает ожидающий буфер;
`bat_parse_line/if/for` принимают row_len. Тесты: блок if + `) else (` после cont → 0 диагностик;
for без закрытия через cont-строки → UNCLOSED_BLOCK; FOR %x в cont-строке; файл с cont в конце.

## Гейт

После каждого коммита build.bat Debug + test.bat fast. В конце: gate.bat, затем DebugAsan +
test.bat full Asan.
