# Открытие больших md: max_cells prime (2026-11-13)

Дата: 2026-11-13. Статус: сделано, Debug-гейт зелёный. Продолжение
`md_fence_fastpath_2026-11-13.md`; подсветка уже была ускорена, здесь — путь
открытия файла.

## Симптом и замер

md 10 МиБ (synthetic, `bench_lex --attach md 10`) открывался ~1.10 с Debug:

```
open 1096.4 ms (doc 227.1 + cells 840.2 + attach 29.0), full scan 4698.3 ms
```

Доминировал `brd_cells_recompute_max`: синхронный обход всех 1.35M строк с
кластерным (UTF-8/ширины) измерением `brd_grid_line_cells` на UI-потоке.
Attach A-грамматики (разжатие блоба + pad) — всего 29 мс, то есть не он.

## Фикс

`brd_cells_max_prime(doc)` (core):

- считает дешёвую верхнюю оценку `cells <= bytes + (BRD_TAB_SIZE-1)*tabs`
  по байтам строк (`memchr('\t')`, без UTF-8-декода);
- пишет её в `max_cells`/`max_cells_row` (рост разрешён, усадка — нет);
- взводит уже существующий инкрементальный проход
  `brd_doc_max_cells_scan_begin`, который таймер досканирует по
  `SCAN_STEP_ROWS=64` с бюджетом 2 мс на 15 мс тик.

Вызывается из `win_doc_build_from_mem` (load) и recovery; точный
`brd_cells_recompute_max` остаётся для тестов и явных полных пересчётов.
`bench_lex --attach` печатает фазу `prime` вместо `cells`.

## Числа (Debug)

| | было | стало |
|---|---:|---:|
| open md 10 МиБ | 1096.4 мс | **285.3 мс** |
| doc | 227.1 | 224.9 |
| cells/prime | 840.2 | **31.1** |
| attach | 29.0 | 29.3 |
| full scan | 4698.3 | 4805.4 (шум) |

Для realistic 10 МиБ (578k строк) оценка по пропорции: doc ~96 + prime ~31 +
attach ~29 ≈ **0.16 с** вместо ~0.49 с (cells ~360). GUI-лог `loaded ... %.1f ms`
показывает фактическое время; `max_cells` там — seed-оценка.

## Инварианты

1. Seed — верхняя оценка: один байт даёт не больше одной ячейки, таб — не
   больше `BRD_TAB_SIZE`; поэтому `cells <= bytes + (BRD_TAB_SIZE-1)*tabs`.
   Если оценка всё же окажется ниже точной, полный проход её поднимет
   (`max_scan_max >= max_cells` публикуется и без clean pass).
2. Точный проход публикует `max_cells` только после полного прохода; до этого
   горизонтальный скролл может быть шире точного (в безопасную сторону).
3. Правки во время прохода сохраняют grow-sync: максимум не уменьшается от
   частичного прохода; усадка — только полным проходом.
4. `max_cells_row` до публикации — argmax seed-оценки, после — истинный argmax
   (первый максимум, как в `brd_cells_recompute_max`).
5. Проход неблокирующий: он идёт тем же таймером, что и lex-скан (2 мс на тик),
   поэтому открытие не ждёт его; индикатор 1 px относится к lex-скану и не
   меняется.

## Тесты

- `DocFixture.MaxCellsPrimeSeedsUpperBound` — seed ≥ exact, для `"a\tb"`
  строго >, затем полный шаг даёт exact/argmax.
- `DocLoad.AutoDetectsAndComputesMaxCells` (вход `"ab\n\tc"`: seed = exact = 5)
  и `EmptyBufferYieldsOneEmptyLine` — без изменений.
- `test.bat fast` 49/49; `gate.bat` 50/50 + perf 3/3.

## Остаток

- `doc`-фаза 225 мс на 1.35M строк (заполнение `BrdLine[]` из `line_index`);
  bulk-transform/ленивый line-index — отдельная задача, не в этом фиксе.
- Фоновой точный проход 10 МиБ занимает ~6 с (2 мс/15 мс тик); это осознанно:
  UI остаётся отзывчивым, скролл-ширина уточняется по ходу.

## Файлы

- `src/core/brd_doc.c`, `src/core/brd_doc.h` — `brd_cells_max_prime`.
- `src/platform/win32/win_doc_load.c`, `win_main_recovery.c` — вызов на load.
- `tests/bench_lex.c` — фаза `prime`, замер через prime.
- `tests/test_brd_doc.c` — новый тест.
