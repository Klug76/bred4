# VM-префильтры tier A: `gstart`, `min_len`, nullable stopmask

Дата: 2026-11-12. Статус: сделано; блоб A-тира — **v2**.

## Проблема

Скан markdown был самым дорогим: 10 МБ (`build/acceptance/bred4_md_10mb.md`,
1.35 млн строк) — **29.87 с** Debug, 104 «медленных» ряда, worst 30 мс.
Профиль по типам строк (1 МБ каждый): пустые строки — **26.3 с**, fence — 2.44 с,
текст — 0.90 с, заголовки — 1.76 с.

Причина — корневое состояние md: 76 правил, у **75** first-mask = все 256 байт.
Почти все begin-паттерны начинаются с `(^|\G)`, а генератор `first_mask`
не умел проходить `\G` (assert `gstart`) и возвращал all-byte. `stopmask`
тоже был 256, поэтому `state_try_impl` пробовал десятки правил на каждой
позиции; на пустой строке (1 байт EOL) — все 76.

## Изменения

1. **`first_mask` проходит `\G`.** `assert gstart` — zero-width, как `bol`:
   переход по его target добавляет только возможные первые байты, не убирая
   существующие. Для md root first-mask стал `{пробел, таб, обратная кавычка,
   тильда}` у fence-правил; all-byte правил осталось 5 из 76.
2. **`min_len` — нижняя граница consumed-байт.** Генератор считает 0-1 BFS
   от `p.start` до `MATCH` по эмитированному байткоду: `CHAR` +1, остальные
   zero-width; `SPLIT` — обе ветви; `LOOK*` — продолжение `b`; `XML`/`SAVE`/
   `ASSERT`/`BACKREF` — 0. Если цель вне `[start, start+len)` или путь не
   найден — 0 (проверка отключается). Результат — `BrdLexVmProg.min_len`
   (`uint16_t`), блоб **v2**. `state_try_impl` пропускает правило, если
   `min_len > line_limit - pos`. На пустой строке это отсекает 67 из 76
   корневых правил.
3. **Nullability стала явной.** `can_match_empty` (0-стоимостная достижимость
   `MATCH`) выставляет `simple_kind & 0x80`; `first_ok` для такого правила
   всегда true. `compute_state_masks` для nullable-правил/`end`/`while`
   ставит `fmask`/`stopmask` = все байты, иначе stopmask-run-skip может
   перепрыгнуть zero-width match. Это исправило регрессию cpp, которую
   вскрыло сужение first-mask по `\G`: cpp golden снова 99.44/98.4.

Попытка также проходить lookahead в `first_mask` была проверена и
**откачена**: выигрыша нет (fence/json чуть хуже), риск для nullable-путей
не оправдан.

## Числа (Debug, `bench_lex --profile`)

| Метрика | До | После |
|---|---:|---:|
| md 10 МБ | 29.87 с | **10.78 с** |
| пустые строки, 1 МБ | 26.3 с | **1.30 с** |
| fence, 1 МБ | 2.44 с | **1.69 с** |
| `assets/bench/sample.cpp` | 515.7–525.6 мс | **433.6 мс** |
| `src/core/brd_doc.c` | 638.8 мс | **564.4 мс** |
| `highlighting-tests/python.py` | 4.04 мс | **3.26 мс** |

Release после V8 не пересобирался (по правилу — только по указанию автора);
ожидаемый выигрыш того же порядка (~2.5–2.8× на md).

## Инварианты

- **Блоб v3** (13.11; было v2): после правки генератора —
  `python -I tools/gen_lex_vm.py --all`, `--all --check`; старые блобы
  отвергаются по `BLOB_VERSION`.
- `min_len == 0` — «нет проверки», не «ноль байт»; так же помечаются
  nullable-программы и неизвестные пути.
- Nullable-правило гейтится `first_mask` (ALL, если есть zero-width путь к
  MATCH без байтового/lookahead-ограничения); `can_match_empty` и бит `0x80`
  остаются для virtual-EOL прохода nullable-end. `first_mask` проходит
  asserts/lookbehind; положительный lookahead даёт ограничение только при
  non-nullable под-программе; отрицательный lookahead и backref — ALL.
  `while` не входит в `stopmask`. Подробности и fence-family —
  `docs/notes/md_fence_fastpath_2026-11-13.md`.
- cpp/c_sample golden — канарейка корректности first-mask/nullability:
  при сужении масок они падают (FN/FP), даже если md/python зелёные.

## Файлы

`tools/gen_lex_vm.py` (`first_mask`, `can_match_empty`, `min_consumed`,
`compute_state_masks`, `BLOB_VERSION=2`, `_pack_progs`),
`src/core/lex/brd_lex_vm_tables.h` (`min_len`),
`src/core/lex/brd_lex_vm_blob.c` (`PACKED_PROG=64`, unpack, version),
`src/core/lex/brd_lex_vm.c` (`state_try_impl`).
