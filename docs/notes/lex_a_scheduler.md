# Планировщик яруса A: контракт и реализация

Дата: 2026-11-07. Относится к A6.2–A6.4. Код: `src/core/lex/brd_lex.{h,c}`,
`src/platform/win32/win_edit_{input,ctl}.c`, `src/platform/win32/win_main.c`.

## 1. Core API

| Функция | Контракт |
|---|---|
| `brd_lex_attach(doc, lang)` | совместимая обёртка; true ⇔ `attach_ex` вернул OK |
| `brd_lex_attach_ex(doc, lang)` | `OK / NO_TABLE / TOO_LARGE / OOM`; кап проверяется здесь |
| `brd_lex_off_reason(doc)` | причина, по которой A/B выключены (`BrdDoc.lex_off`) |
| `brd_lex_scan_to(doc, target, budget)` | скан до `target` включительно (`-1` = весь документ); минимум одна строка за вызов; true = цель/конец достигнуты |
| `brd_lex_scan_step(doc, budget)` | `scan_to(doc, -1, budget)` |
| `brd_lex_scan_next_row` | следующая строка, с которой продолжится скан |
| `brd_lex_scan_active` | пасс идёт (по последнему шагу) |
| `brd_lex_scan_pending` | есть непросканированные строки; false при `a_oom`/`lex == NULL` |
| `brd_lex_valid_to` | строки `[0, valid_to)` имеют достоверный `pad` |
| `brd_lex_doc_cap_check` | пересчитать размер и выключить A/B при превышении капа |
| `brd_lex_debug_set_doc_max` | тестовый шов: синтетический кап без 16 МБ |

`scan_to` детерминирован для фиксированного бюджета: последовательность
`lex_valid_to` повторяется на одинаковом документе (тест
`scan_step_budget_deterministic`).

## 2. Капы

**Строка > 32 КБ (`BRD_LEX_LINE_MAX`).** `a_scan_rows` не копирует и не
сканирует такую строку: `pad[row] = pad[row+1] = текущий стек`, watermark
двигается, бюджет не тратится, `a_converge` сбрасывается. `brd_lex_line`
отдаёт для неё B-срез. Это approximation: контекст, открытый/закрытый
**внутри** длинной строки, не учитывается; контекст, открытый выше и
закрытый ниже, сохраняется (тест `long_row_keeps_context`).

**Документ > 16 МБ (`BRD_LEX_DOC_MAX`).** При `attach_ex` (открытие,
Reload As, смена языка) документ измеряется точно. При превышении:
`doc->lex = NULL`, все `pad` обнуляются, watermark сбрасывается,
`lex_off = TOO_LARGE`. A и B выключены, рендер рисует plain.

Рост после открытия:

- `brd_doc_insert_bytes`/`brd_doc_insert_block` для вставок ≥ 4 КБ зовут
  `brd_lex_doc_cap_check` (крупный paste — единственный реалистичный путь
  пересечь кап);
- `brd_lex_note_content_change_range` дополнительно проверяет размер,
  когда кэш `doc->text_bytes` подошёл к капу ближе чем на
  `BRD_LEX_DOC_SLACK` (1 МБ). Проверка адаптивная: для маленьких
  документов O(lines) на каждую правку не выполняется.

Размер кэшируется `brd_doc_text_bytes()` по `content_version`;
`brd_doc_from_file` инициализирует кэш из `file->text_len` за O(1).

Снятие капа — только повторный `attach` после уменьшения документа
(например, Reload As). Платформа показывает тост один раз на документ
(`win_main.c: lex_off_notify`, ключ — `doc_id`).

## 3. Watermark и страховка версии

`lex_scan_version` пишется при attach/сбросе/шаге. Если мутация обошла
`brd_doc_touch_content` и версии разошлись, `a_version_guard` в
`scan_to`/`a_line_spans` возобновляет пасс от `lex_valid_to` со стеком
`pad[valid_to]`, сбрасывая `a_converge`. Штатный путь (все правки через
`touch_content`) guard не срабатывает.

On-demand: точный API `brd_lex_line` (`lexa_line_spans`) для строки
дальше watermark досканирует к ней окно ≤ `BRD_LEX_ONDEMAND_ROWS` = 64
строки / 8 КБ — им пользуются точечные запросы и тесты
(`md_fence_scrolled_first`). Путь отрисовки использует
`brd_lex_line_view` (`lexa_line_spans_view`): он **никогда** не сканирует,
строка за watermark отдаётся B-тиром, разрыв закрывает планировщик.
Причина: обход видимых строк сверху вниз с любым on-demand окном
каскадируется (после окна следующая строка снова в окне) и замораживал
PageDown на 81–332 мс на тяжёлых грамматиках.

## 4. Платформа

**Prime при открытии.** `win_edit_set_doc` (после `win_session_install_*`)
зовёт `lex_prime`: `brd_lex_scan_to(doc, низ_вьюпорта + 2 экрана, квант)`
в цикле с QPC-бюджетом 40 мс. Вторая панель с тем же документом
идемпотентна: watermark уже за целью, вызов мгновенный.

**Фон.** `scan_pending` взводит `TIMER_SCAN` (15 мс), пока
`brd_lex_scan_pending` истинно. В `scan_step_timer` lex-шаг идёт после
max_cells и до wrap:

- бюджет `LEX_SCAN_BUDGET_MS = 5 мс`; квант байт на вызов (`lex_chunk`)
  адаптивный: старт `LEX_SCAN_CHUNK_MIN` (64 Б), цель
  `LEX_SCAN_CALL_TARGET_MS` (3 мс) по замеру каждого вызова, потолок
  `LEX_SCAN_CHUNK_BYTES` (64 КБ); сбрасывается при смене документа и в
  `win_edit_lex_refresh`. Причина: ядро проверяет байтовый бюджет только
  между строками, и на тяжёлой грамматике фиксированные 64 КБ
  блокировали UI-поток на секунды. Измерено на `brd_doc.c` (73 КБ):
  `cpp` — ~0.9 с Release / ~4.5 с Debug против 40–70 мс у прочих
  A-языков; адаптивный квант ограничивает блокировку ~3–6 мс на вызов,
  суммарное досканирование идёт фоном;
- target: если `lex_valid_to < низ_вьюпорта` — низ + экран (gap-first),
  иначе `-1` (последовательный проход от watermark);
- каждая панель считает target по своему вьюпорту; состояние
  документа общее, поэтому два таймера не дублируют строки, а лишь
  делят бюджет.

**A6.4.** `InvalidateRect` выполняется не более одного раза за тик и
только если watermark пересёк видимые approx-строки:
`before < vbot && after > vtop`. Счётчики `lex_ticks` /
`lex_invalidations` доступны тесту через
`win_edit_debug_lex_stats`. Изменения на невидимых строках не вызывают
репейнт.

## 5. Инварианты

1. B не пишет `pad`; при выключенной подсветке (`lex == NULL`) `pad` не
   читается.
2. Длинная строка не меняет стек (approximation, см. §2).
3. `scan_step` совместим с `scan_to(-1)`; тесты A3 не менялись.
4. `pad` читается только `< lex_valid_to`; `0xFFFF` = unknown.
5. `lex_gen++` — ключ инвалидации рендер-кэшей; платформа репейнтит
   только при пересечении видимых approx-строк.
6. Кап — свойство документа: выключает и A, и B; причина хранится в
   `BrdDoc.lex_off`, а не в UI.

## 6. Тесты

- `test_brd_lex_a_doc`: `scan_to_target`, `long_row_keeps_context`,
  `doc_cap_disables_and_recovers`, `doc_cap_after_large_insert`,
  `scan_version_guard_resumes`, `scan_to_middle_stops_at_target`,
  `approx_b_keeps_pad_and_geometry` (19 кейсов).
- `test_edit_win32`: `LexPrimeAndBackgroundScan` — prime оставляет хвост,
  TIMER_SCAN доводит скан до `line_count`, инвалидаций ≤ 1 на тик.
- Golden: `html_small` заменён самостоятельным семплом; `--check`
  сообщает лишние `.gold` и отсутствующие oracle.

## 7. Открытые вопросы

- Две панели делят бюджет, но не координируют тики: суммарно до ~10 мс
  lex-работы на 15 мс при активном фоне. При необходимости — doc-level
  метка «в этом тике уже сканировали».
- Release-цифры не сняты (политика: Release только по указанию автора).
- Многострочные XML-теги остаются approximation (см. аудит F4).
