# Аудит подсистемы печати — 2026-12-08 (машина windows)

Без правок кода. Область: core (`brd_print`, `brd_print_spans`, `brd_print_row`),
Win32 (`win_print.cpp` WinRT-фронтенд, `win_d2d_print` painter, `win_print.c`
диспетчер, `win_print_gdi*` + `win_gdi_page`), mac Swift-срез
(`src/platform/mac/print`, по чтению), покрытие тестами. Сверка с REQUIREMENTS
Т16, ARCHITECTURE §13, `design_print_threading_2026-12-01.md`. Верификация
состояния: `gate.bat` — Debug 67/67 + perf 4/4, `/WX`-чисто.

**Связь с параллельным аудитом mac-машины** (`docs/notes/audit_print_2026-12-08.md`,
тот же день, фокус память/потоки/гонки). Пересечения подтверждают находки:
H2 ≡ их F20 (`ensure_layout` отдаёт непроверенный `current`), H5 ≡ их F6
(гонка relayout-снапшота с pool-рисованием), H3 ≡ их F12/F16 (mac `abort()`
no-op, устаревший снапшот без проверки версии). Их находки, которых этот
аудит не касался (важные): F18 — teardown пишет `ctx->current = NULL`
присваиванием при `atomic_load` у читателей (рваный `shared_ptr` →
UAF/double-free `LayoutEntry`); F5 — подготовка раскладки держит blob + копию
тела (2× сверх клона, транзиент ~264 МиБ на 256-МиБ документе); F3 —
byte-budget wrap может молча оставить estimate и испортить пагинацию; F1/F2 —
измерение раскладки на UI без отмены; F9/F15/F17 — liveness GDI-сессии
(cancel не сбрасывается, бесконечный join на offline-драйвере, `s->style` по
указателю из воркера). Рекомендуемый порядок правок — в их разделе «Статус».

## Находки

### H1 (MEDIUM, win) — GDI-окно: гонка превью и job-потока на одном layout

`win_print_gdi_window.c`: `paint_preview` (UI-поток) и `job_thread` оба зовут
`win_print_gdi_paint_page` → `brd_print_page_spans` / `win_gdi_page_paint` на
одном `s->layout` (`start_job` передаёт `s->layout` в воркер,
`print_command` ~:407). `brd_print_spans.h` прямо требует «one thread at a
time»: лекс-скрэтч клона (`warm_lex_to_page` → `brd_lex_scan_to`,
`brd_lex_line_view`) мутируется. У `paint_preview` нет гейта `job_active`
(единственный защитник — `show_page`), а WM_PAINT во время задания реален:
`WM_SETTINGCHANGE` → `InvalidateRect(dlg, NULL, TRUE)` (dlg_proc), перетаскивание
окна, вскрытие. Следствие: data race на лекс-состоянии клона и счётчиках
обхода wrap — порча стилей превью или краш. Лечится либо гейтом превью на
`job_active`, либо общей блокировкой layout-доступа.

### H2 (MEDIUM, win) — `ensure_layout` маскирует сбой пересборки устаревшей геометрией

`win_print.cpp`: очередь-ламбда (~:581-590) игнорирует результат
`build_and_publish` и всегда `done->set_value(true)`; после `fut.get()` путь
возврата (~:609-610) отдаёт `atomic_load(&ctx->current)` без сверки ключа
геометрии. При неудаче пересборки (OOM релейаута) в `current` остаётся entry
старой геометрии: `MakeDocument` продолжит с ним (проверяется только
`version`, не `key_eq`), `AddPage` уйдёт с чужими `dims`; `Paginate` объявит
неверный `SetJobPageCount`. Тот же класс — `Paginate`/`MakePage` читают
`current` без ключевой сверки. Лечится: `set_value(entry != nullptr)` +
повторная проверка ключа после ожидания.

### H3 (MEDIUM, mac) — правка до старта задания не отменяет печать

Требование Т16 и `design_print_threading` §4: правка до старта `MakeDocument`
→ тихая отмена. В `PrintController.swift` (~:80-82, 96-99) единственный
гард версии логирует «printing snapshot» и продолжает. `abort()` — no-op,
хотя его комментарий утверждает обратное; смена документа достижима во время
sheet (drag&drop / открытие из Finder → `install()`). Задание печатает
заморозку предыдущего документа. Память безопасна (снапшот независим),
семантика требований нарушена.

### H4 (LOW, win) — мёртвый прогресс GDI-задания

`WM_APP_PRINT_PROGRESS` объявлен и обрабатывается
(`win_print_gdi_window.c:19`, ~:506, метка «Printing page X of Y»), но никто
не шлёт: `job_thread` постит только `WM_APP_PRINT_DONE`. Либо слать из воркера
по страницам, либо удалить обработчик.

### H5 (LOW, win) — `build_and_publish` читает снапшот-клон вне `work_mutex`

Relayout (UI) зовёт `brd_print_layout_create` по клону `ctx->snapshot`, пока
пул-колбэк может лексить тот же клон под `work_mutex` (MakePage). Трогаются
разные поля (байты строк vs лекс-состояние) — гонка формальная, но контракт
`brd_print.h` («use-функции — одна нитка за раз») не покрывает этот путь.
Тот же шов, что H1.

### H6 (LOW, mac) — `snapshotVersion` фиксируется до создания клона

`PrintJob.swift:32` читает `content_version` в `init`, а клон строится в
первом `update()`; авторитетное значение — `brd_print_content_version(layout)`.
Сейчас не достижимо (один main-поток), но инвариант в API закодирован неверно.

### H7 (LOW, mac) — результат relayout игнорируется

`PrintController.swift:60-66, 84-85`: `_ = job.update(...)` — сбой молчит
(`success=false` без алерта, в отличие от пути ~:47); стартовый фрейм вида и
лог `g.description` берутся от первой геометрии, а не `operation.printInfo`.

### H8 (LOW, mac) — «LRU(2)» фактически FIFO с закреплённой базой

`PrintJob.swift:72-77, 97-100`: хиты не обновляют свежесть; горячая геометрия
может вытесняться холодной. Эффект — только повторный релейаут.

### I (INFO)

- A4-default на mac не ставится (`pageSetupInfo` копирует системный) —
  документированное решение `plan_print_mac_2026-12-03.md:200`; уточнить
  область Т16 («A4-default» описан для WinRT-пути).
- Потоковая безопасность mac держится конфигурацией
  (`canSpawnSeparateThread = false`), а не контрактом: у `PrintJob` нет
  синхронизации, `style` — мутабельный `var` (design §5.2 «immutable style»
  не закодирован).
- `warm_lex_to_page` (`brd_print_spans.c`) терминирован: `brd_lex_scan_to`
  по контракту двигает ≥1 строку за вызов.
- `job_pages`/`brd_print_resolve_range`: пустое пересечение — ошибка,
  частичное — кламп; переполнение UINT32 в цикле страниц учтено.

## Проверено и в порядке

Пагинация core (пустой документ → 0 страниц, хвостовые пустые страницы
режутся, частичная последняя остаётся, footer-полоса `line_h + 8` резервируется
всегда — тумблер номеров на пагинацию не влияет); `brd_print_resolve_range`
(кламп, пустое пересечение → false); `brd_print_geom_fit` (NaN/отрицательные →
1, кап `BRD_PRINT_FIT_MAX`). Жизненный цикл снапшота: приватный `FloPool` из
`vmem` вызывающего, `clone_file` переживает `brd_doc_close`, layout переживает
исходный документ и пул (`LayoutOutlivesDocumentPool`), relayout клонирует
заморозку сессии, LRU 3 записи с ключом квантованной геометрии. GDI job loop
(`win_print_gdi_job.c`): ровно один `abort_doc` после успешного `start_doc`
при любом исходе кроме полного успеха, сбой под отменой читается как
canceled — покрыто `Job.*`. Диспетчер бэкендов: выбор на процесс,
`BRED4_PRINT_BACKEND` форсит и не трогает второй бэкенд; `print_gdi_policy`
держит GDI-TU чистыми от DC-brush/D2D/WinRT. D2D-painter: монохром = NULL
syntax (единая точка решения), footer «N / M» с абсолютным N и M = весь
документ, командные списки, `cancel` не ждёт блокирующий `Close`, реплей
детерминирован (grayscale AA). WinRT-фронтенд: teardown-двери (Completed /
закрытие окна / таймауты / замена документа), submitted-job дорабатывает
`Close`, хендлеры держат `weak_ptr`, `src_doc` не читается после
`win_print_session_abort`. CLI direct: exit 0 = Close OK + непустой `--out`,
пустой диапазон — ошибка; `DOCINFO.lpszOutput` (GDI) и jobOutputStream
(WinRT) согласованы с Т16.

## Пробелы покрытия (топ, по убыванию)

1. Сквозной CLI-принт: ветка `wWinMain` direct + exit-коды не выполняются ни
   одним тестом.
2. Реальный `win_print_gdi_direct`/`direct_on_dc` (тесты подменяют ops
   моками).
3. Семантика `--out` (непустой файл, PDF от MS Print to PDF) на обоих
   бэкендах.
4. Контракт WinRT-фронтенда: `put_MediaSize(IsoA4)`, тумблеры
   `CreateToggleOption`, чтение `CustomPageRanges`.
5. Threading-политика правок во время задания (отмена до старта / заморозка
   после) — не покрыта; на mac и не реализована (H3).
6. Окно печати `IDD_PRINT` (навигация, флажки, `PrintDlgExW`, join) —
   полностью вне тестов (UI-слои по политике проекта не автоматизируются).
7. Пустой документ — серые пункты меню и headless-гарантия CLI (без окна и
   message loop).
8. Точное содержимое футера «N / M» на D2D-пути (проверяется только «есть
   чернила в футере»).
9. Импорт-политика `win_print.cpp` (ноль статических
   `api-ms-win-core-winrt-*`) — гейта нет; `print_gdi_policy` сканирует
   только GDI-TU.
10. Персист `BrdPrintStyle` (`[print]`) и бюджет `Close` (~10 с/100 стр.) —
    без утверждений.

## Рекомендации

1. Единый шов сериализации доступа к `BrdPrintLayout` (H1, H5): в WinRT это
   `work_mutex`, GDI-окну — свой мьютекс или гейт превью на время задания.
2. Честный результат relayout в `ensure_layout` + ключевая сверка (H2).
3. mac: до старта задания — отмена по расхождению `content_version`
   (по образцу WinRT-tick), `abort()` — реальный; H6-H8 заодно (H3).
4. Прогресс GDI-задания: `PostMessage` из воркера либо удаление обработчика
   (H4).
5. Тесты: пункты 1-5 пробелов; для окна печати — хотя бы ops-уровень
   (прогон `print_command` с фейковым `PrintDlgExW`).
