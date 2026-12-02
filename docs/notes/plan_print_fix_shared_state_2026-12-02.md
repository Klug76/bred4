# План шага 7: общее состояние печати (A11+A12+A20)

Дата: 2026-12-02. Основание: аудит
`audit_print_win32_2026-12-02.md`, находки **A11**, **A12**, **A20**.
Шаги 1–6 закрыты. Цель — убрать оставшиеся data race P2, появившиеся
из-за печати на пуле.

## 1. A11 — `win_log` без синхронизации

`win_log` (`win_log.c:273-306`) пишет в глобальный `FILE*`, меняет
`g_size`, может ротировать файл (`rotate_file`) без лока. Печать зовёт
его из пула (`print: MakeDocument`, `CreatePrintControl`, ошибки
страниц, `job close`), а UI одновременно логирует команды/клавиши:
гонка на `FILE*`, рваные строки, возможная утечка второго `FILE*` при
одновременном `ensure_file`, в худшем — крэш.

Решение:

- рекурсивная критическая секция (`CRITICAL_SECTION` + `INIT_ONCE`),
  потому что `win_log_shutdown` логирует exit-строку под локом, а
  crash-filter может войти в `win_log` повторно с того же потока;
- флаг `g_closed` под локом: после `win_log_shutdown` поздние логи
  (в т.ч. от пул-колбэка) отбрасываются, файл не переоткрывается;
- `win_log` берёт лок после дешёвого гейта уровня, весь ввод-вывод,
  `g_size`, ротация и `ensure_file` — под локом;
- crash-filter: финальный `fflush` под тем же локом;
- `g_level` — `volatile int` (выровненное чтение/запись; гейт остаётся
  без лока, чтобы TRACE/DEBUG не стоили блокировки).

## 2. A12 — параллельные чтения layout'а

`brd_print_row_at` вызывается из spans (под `work_mutex`) и из paint
(под machine-lock); для одиночной строки он идёт в
`brd_grid_line_cells` → `brd_cells_publish`, которая пишет
`line->cells/flags`, `doc->max_cells`. Два разных лока не сериализуют
это между MakeDocument и MakePage.

Решение: **один `work_mutex` на все обращения к layout'у** — spans и
paint страницы выполняются в одной критической секции:

- `MakeDocument`: spans → `fill_page` → `paint_page` под work_mutex;
  `free(spans)` там же; `job_add_page` (machine-lock) — снаружи.
- `MakePage`: spans → `fill_page` → `paint_page` под work_mutex;
  `draw_preview`/`DrawPage` (machine-lock, layout не нужен) — снаружи.
- Порядок локов: `work_mutex` → machine-lock (paint). Обратного
  (machine → work) нигде нет: `draw_preview`/`preview_texture`/
  `add_page` work_mutex не берут.
- `win_print_direct` однопоточный, не меняется.
- Комментарий `work_mutex` в контексте и в `win_print_spans.h`
  расширить: «layout + lex scratch».

Цена: paint (~мс) теперь сериализует spans/preview-страницы; machine-lock
и так сериализует paint, дополнительная задержка — только пересечение
spans↔paint между колбэками. Приемлемо.

## 3. A20 — refcount общей DWrite-фабрики

`brd_dw_factory_create/release` (`win_d2d_wrap.cpp:854-857,883-912`)
мутируют `s_dw_factory`/`s_dw_factory_refs` без синхронизации. После
шага 2 machine может разрушаться на потоке пула, а UI в это время
создаёт/рушит экранный renderer (split/закрытие панели) → гонка
refcount'а.

Решение: `static std::mutex s_dw_mutex;` вокруг тела create/release
(создание фабрики и изменение refs под локом; `f->Release()` при
refs==0 — тоже под локом, вызов не реентрантный). `s_d2d_factory`
печать не использует (у машины своя D2D-фабрика) — не трогаем.

## 4. Правки

- `src/platform/win32/win_log.c` — лок/`g_closed`, crash-filter.
- `src/platform/win32/win_print.cpp` — work_mutex вокруг spans+paint
  (MakeDocument, MakePage).
- `src/platform/win32/win_print_spans.h` — комментарий сериализации.
- `src/platform/win32/d2d_com/win_d2d_wrap.cpp` — `s_dw_mutex`.
- Документация: PLAN M8.5, аудит (A11/A12/A20), факты.

## 5. Проверки

Полная Debug-сборка, `test_print_win32` 16/16, `test_render_win32`
(общая DWrite-фабрика), `test.bat fast` 58/58. Дополнительно — стресс
печати с прокруткой (ручной) и DebugAsan в конце серии.

## 6. Риски

- **Лог-лок**: включается только при level ≤ текущего; при активном
  TRACE/DEBUG строки сериализуются. `OutputDebugStringW` под локом
  может задержать другие потоки при подключённом отладчике —
  приемлемо.
- **work_mutex на paint**: preview-страница может подождать
  документную (и наоборот) на время paint; machine-lock уже даёт
  такую сериализацию, дополнительная задержка мала.
- **A12 не покрыт автотестом** (нужен параллельный доступ к одному
  layout'у; frontend теперь его исключает). Стресс
  `glyph_renderer_threads_isolated` использует разные layout'ы и
  остаётся в силе.

## 7. Статус — СДЕЛАНО 2026-12-02

Лог-лок/`g_closed`/volatile level, единый `work_mutex` на spans+paint,
`s_dw_mutex` вокруг DWrite-фабрики внесены. Debug,
`test_print_win32` 16/16, `test_render_win32`/`test_session_win32`/
`test_brd_print` зелёные, fast 58/58. DebugAsan/ручной TRACE-стресс — в
конце серии; A15 (автотесты frontend) — шаг 8.
