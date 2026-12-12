# План этапа 3 — checkpoint-гигиена производных кэшей (2026-12-12, ред. 2)

Источники: `docs/notes/handoff_audit_fixes_2026-12-12.md` (этап 3), `docs/notes/audit_2026-12-11.md`
(P2, три находки), `docs/notes/audit_plan_stage3_2026-12-12.md` (аудит этого плана). Ритм:
план → аудит плана → реализация с regression-тестами → гейт.

## Что уточнил аудит плана

- Однострочная вставка 1 байт/1 клетка перед checkpoint не портит пару (byte, cell) — нужен сдвиг
  клеток относительно байтов (TAB/wide). Контрпример — TAB ниже.
- `rebuild_map` (`brd_grid.c:164-169`) сеется из `d->ck_*` напрямую, минуя `brd_deriv_known_cell`:
  проверка в known_cell без правки rebuild оставляет обход.
- Для строк `<= 64K` `cells_bump` → `brd_grid_line_cells` пере-создаёт end-checkpoint: «checkpoint
  сброшен» тестом не проверяем.
- `d->tab_size` — это tab, на котором построена карта, а не на котором записаны landmarks; walks
  дописывают новые mark'и в старый массив. Схема «проверять tab_size» не закрывает реверс 8→4→8;
  нужна eager-очистка marks при смене tab.
- Предикат ZWJ после `a` не сливается (нужен ExtPict), `ck_byte == len` нельзя читать `cp_at`.

## Правка 1 — insert_range сбрасывает checkpoint хвоста

`insert_range_prepare` (`brd_doc.c:2249`), после проверки `col <= prep->lilen` и до извлечения
tail/создания gap'ов:

```c
uint32_t ck_byte, ck_cell;
if (brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell) && ck_byte >= col)
    brd_deriv_forget_cell(doc, row);
```

До мутаций: abort/повторный prepare после OOM оставляют только cache miss. Покрывает
`brd_doc_insert_block` (`:2525`) и undo/redo range-операций (`brd_doc_undo.c:145,197`). Checkpoint
строго до `col` остаётся (байты и клетки префикса не менялись). Хвост переезжает на новую строку без
deriv — там checkpoints нет.

Тесты (`tests/test_brd_grid.c`):
- `CheckpointInsertBlockForgetsShiftedTail`: строка `a^29998 + "\t" + a^10002` (40 001 байт), default
  tab 4, checkpoint `(30000, 30001)`, piece-format blob `"x"` в `col 29997` (локальный `make_blob`
  или байты `{1,0,0,0, 1,0,0,0, 'x', BRD_EOL_NONE}`) → `brd_grid_cell_of_col(doc,0,30000) == 30000`
  (на текущем коде 30001).
- undo/redo: после `brd_doc_undo` снова `brd_deriv_note_cell(doc,0,30000,30001)`, затем `redo`;
  `cell_of_col(30000)` снова 30000 (без фикса redo использует устаревшую пару).
- «Не переусердствовать»: checkpoint `(20000,20000)` при вставке в 29997 остаётся, `cell_of_col(20000)
  == 20000`.

## Правка 2 — junction-guard по кодовой точке, общий для known_cell и rebuild

`brd_deriv.c`, статический валидатор (имя условное):

```c
static bool ck_boundary_ok(const BrdDoc *doc, int row, const BrdDeriv *d,
                           uint32_t len)
{
    if (!d->ck_valid || d->ck_byte > len) return false;
    if (d->ck_byte == 0 || d->ck_byte == len) return true;
    BrdLineBytes lb = brd_doc_line_bytes((BrdDoc *)doc, row);
    if (!lb.ptr) return true;
    if ((lb.ptr[d->ck_byte] & 0xC0) == 0x80) return false;
    uint32_t cp = brd_sesc_cp_at(lb.ptr + d->ck_byte, lb.len - d->ck_byte);
    return !brd_cluster_cp_joins_left(cp);
}
```

`brd_deriv_known_cell` зовёт его и при false сбрасывает `d->ck_valid`. `rebuild_map` (`brd_grid.c`)
заменяет прямое `d->ck_valid && ...` ck-seed на `brd_deriv_known_cell(doc, row, &ck_byte, &ck_cell)`
(остальные условия — `ck_cell <= win_first && ck_cell > cell`). Continuation-ветка остаётся ради
escape-байтов; `ck_byte == 0` — валидная граница (в т.ч. ведущий Extend/RI).

**Уточнение при реализации:** тест emoji-ZWJ показал, что границу кластера теряет не только
checkpoint, но и landmark: `cell_of_col` до вставки записывает mark `(2,4)`, `note_edit` сохраняет его
(`b <= edit_byte`), после вставки ZWJ+emoji mark остаётся. Поэтому предикат вынесен в
`brd_deriv_boundary_at(lb, byte)`, и его проверяют оба потребителя landmarks — `brd_deriv_seed`
(поиск по byte) и `mark_seed` в `rebuild_map` (поиск по cell) — с откатом к предыдущей метке.
Валидность границы нужна и checkpoint'у, и marks.

Тесты (`tests/test_brd_grid.c`, каждый подкейс заново нотит checkpoint или на свежем документе):
- `CheckpointJoiningMarkInvalidates`: строка 40k `a`, checkpoint `(20000,20000)`,
  `brd_doc_insert_bytes` в 20000:
  - U+0301 `\xCC\x81` → `known_cell == false`, `cell_of_col(20002) == 20000`;
  - VS16 `\xEF\xB8\x8F` → то же (20003 → 20000);
  - emoji-ZWJ: `😀` в начале, checkpoint после него, вставка `\xE2\x80\x8D😀` → checkpoint внутри
    GB11-кластера, `cell_of_col` возвращает клетку начала кластера;
  - RI-пара: первый RI, checkpoint после него, вставка второго RI → `known_cell == false`.
- `CheckpointRebuildSeedValidated`: U+0301 в 20000, затем `brd_grid_ensure_map(doc,0,25000,100)`,
  затем `cell_of_col(26000) == 25998` (без правки rebuild — 25999).
- `CheckpointLineEndNoRead`: checkpoint на `len` (через `brd_grid_line_cells`) остаётся валидным и
  не читает за буфером; `known_cell(0,0)` на строке с ведущим Extend валиден.

## Правка 3 — marks сбрасываются при смене tab (eager), плюс defense-проверки

- Новый API `void brd_deriv_forget_marks(BrdDoc *doc, int row)` (`brd_deriv.c/.h`): `mark_count = 0`.
- `brd_doc_set_tab_size` (`brd_doc.c:640`): рядом с `brd_deriv_forget_cell` зовёт `forget_marks`.
- Defense: `brd_deriv_seed` требует `map->tab_size == doc->tab_size` для marks; `rebuild_map` чистит
  marks при mismatch версии **или** tab_size; комментарий `brd_grid.c:178-183` дополняется.
- `content_version` не двигаем (метрика, не контент).

Тесты (`tests/test_brd_grid.c`):
- `TabChangeDropsLandmarks`: строка `a\t` × 20 000 (40k байт), `brd_doc_set_tab_size(doc,8)`,
  `brd_grid_ensure_map(doc,0,150000,100)` (assert `mark_count > 0`), затем `set_tab_size(doc,4)`:
  - `brd_grid_cell_of_col(doc,0,39000) == 78000` (текущий код ≈143544);
  - `ensure_map(doc,0,70000,100)`: запись с `byte_off == 35000` имеет `first_cell == 70000`;
  - `brd_grid_line_cells(doc,0) == 80000`; `content_version` не изменился.
- `TabRevertDropsMarks`: после 8→4 сделать запрос (запишет tab-4 marks) → `set_tab_size(doc,8)` →
  `cell_of_col(39000)` равен tab-8 истине; `ensure_map` после реверса не сеется от смешанных marks.

## Контракты и комментарии

- `brd_deriv.h`: `known_cell` — false также когда checkpoint не на границе кластера
  (Extend/ZWJ/RI в `ck_byte`); `note_edit` — landmarks не переживают смену tab без очистки;
  marks/seed — пара (content_version, tab_size).
- `brd_grid.c:178-183` — добавить tab_size.
- `brd_doc.h` `brd_doc_set_tab_size` — сбрасывает checkpoint'ы и landmarks.

## Риски и деградация

- After forget/консервативного false positive на mega-line (`>64K`) `brd_grid_cell_of_col_bounded`
  может вернуть false до фонового скана: это «unknown», а не неверная клетка; тестами не пиним.
- Junction-предикат консервативен (старт RI/флага) — цена пересчёт.
- `insert_range_prepare` сбрасывает checkpoint до аллокаций; aborted prepare — только cache miss.

## Гейт

`./build.sh Debug` + `ctest --test-dir build -LE perf`; затем DebugAsan + полный набор; коммиты по
правкам, запись в `memo/log-macos.md`.
