# Handoff: печать — решение frontend B, threading-контракт, M8.5 срез 1 — 01.12.2026

Состояние на конец дня: пробы A и B завершены (все стадии GO), решение
автора — **frontend B (WinRT print UI)**; production-документы обновлены
(ARCHITECTURE §13, PLAN M8.5, REQUIREMENTS Т16); **M8.5 срез 1 СДЕЛАНО**
(core `brd_print` + 11 тестов, fast 56/56). Следующий шаг — **срез 2
(A5 painter)**. Этот handoff заменяет `handoff_print_a2_2026-12-01.md`
целиком (там статусы проб; ниже сохранены ссылки). Пробы живут вне git:
`E:\cpp\work\print_probe1` (A), `E:\cpp\work\print_probe2` (B) —
артефакты в `out/`, код не коммитится, коммитятся только отчёты/планы.

## 1. Доказано пробами (коротко)

- **Probe A** (`print_probe_a_2026-12-01.md`): базовый D2D/XPS-путь
  PrintDlgEx→ticket→package target→Close; отмена, копии/диапазон,
  импорт-аудит (Win7-safe). Готов как запасной frontend и как источник
  таймингов (`Close` блокирующий, ~10–12 с на 100 стр.).
- **Probe B** (`print_probe_b_2026-12-01.md`): WinRT UI работает из
  unpackaged exe **без sparse package**; контракт preview классический
  (`Paginate`→`MakePage`→`DrawPage`) — «мёртвый MakePage» был нашим
  самодедлоком; тумблеры/A4/цвет end-to-end; 100 стр. — `AddPage` 284 мс
  total, ленивое превью.
- **Threading-факты**: task-колбэки (`PrintTaskRequested`/`SourceRequested`/
  `OptionChanged`/`Completed`) — UI/STA; data-колбэки
  (`Paginate`/`MakePage`/`MakeDocument`) — thread-pool, могут идти
  параллельно; `ShowPrintUIForWindowAsync` → `IAsyncOperation<bool>`
  (не `IAsyncAction`), завершается при показе UI; `Completed` может не
  прийти — teardown по трём дверям (Completed/закрытие окна/таймаут).

## 2. Решения автора (01.12)

- **Frontend B.** По критериям v3 §8; A остаётся аварийной запаской.
- **`File → Print Preview` удалён из плана** (не алиас системного UI —
  preview живёт в print flyout).
- **Threading-контракт** — `design_print_threading_2026-12-01.md` (v2):
  snapshot-модель как основа + точечный marshal для control-plane;
  `PrintJobContext` на shared_ptr (колбэк берёт локальную копию на входе,
  UI не делает join; cleanup — по ронянию всех ссылок); стиль иммутабельный
  (атомарная замена shared_ptr, копия на задачу/на вызов); единый токен
  отмены (системный Cancel + content_version mismatch + teardown); D2D —
  SINGLE_THREADED + print-мьютекс **на страницу** (не на задачу); порог
  «большого» документа — **по времени** (прогресс после ~300 мс); кэш
  снапшотов — квантование геометрии (~0.01 DIP), LRU 2–3; marshal —
  общая очередь UI-задач (`WM_APP`), таймаут в блокирующем ожидании,
  inline-фолбэк по `GetCurrentThreadId()`.

## 3. Production-документы (обновлены)

- **ARCHITECTURE §13**: слои, файловая раскладка (`src/core/brd_print.{h,c}`;
  `d2d_com/win_d2d_print.{h,cpp}` — D2D-машина печати БЕЗ WinRT, стиль
  `win_d2d_wrap`; `win_print.{h,cpp}` — WinRT frontend, стиль
  `win_dlg_system.cpp`; object libs `bred4_print_objs` /
  `bred4_print_fe_objs`; render-тесты и Win7-VM не должны линковать
  WinRT-импорты), non-goals v1.
- **PLAN M8.5**: срез 1 (СДЕЛАНО), срез 2 (painter A5), срез 3 (WinRT
  frontend); приёмка среза/гейты; mac slice — после win32.
- **REQUIREMENTS Т16**: полный набор требований (B&W/номера дефолт on,
  footer `N / M`, A4-default, рабочий поток, Win7 — пункты серые,
  non-goals). `keys.md` не менялся — хоткей печати не задан.

## 4. M8.5 срез 1 — СДЕЛАНО (`0797dbf`)

`src/core/brd_print.{h,c}` + `tests/test_brd_print.c` (11 кейсов,
метка fast/core). Контракт: `brd_print_layout_create(doc, geom, hooks)`
— **иммутабельная материализация**: клон `brd_doc_snapshot`→
`brd_doc_from_snapshot` (pool-колбэки никогда не трогают правящийся doc;
гонка снимается копией, не версионированием) + wrap-замер всех строк
через `brd_wrap_scan_step` (caps 256 строк / 65 536 кластеров на шаг;
хуки progress/cancelled с `ud` — между шагами); `rows` (0 для пустого —
пустота по Σ `brd_doc_line_len`, НЕ text_bytes — тот включает EOL),
`page_count = ceil(rows/rpp)`, `row_at` со строгими границами (последняя
страница — остаток; без clamp'а `brd_wrap_visual_to_row`).

**Аудит-находка, критическая** (`audit_plan_…`): `brd_doc_close` НЕ
освобождает `doc->file` — cleanup обязан взять `BrdFile *` до doc_close
и закрыть после; в cleanup-ветках create ловили живьём use-after-free на
Debug-CRT (freed-заливка 0xDDDD → `brd_file_close(мусор)` → AV;
недетерминизм от состояния кучи). В `brd_print_layout_destroy` file
живёт отдельным полем layout — безопасно. Оформлено хелпером
`create_cleanup(w, clone)`.

**Ловушки цикла** (memo/log-windows.md): utest прерывает тест на первом
ASSERT-провале → «утечки» в teardown = неуничтоженные объекты теста;
`BrdWrapRow.start_byte` — смещение ВНУТРИ строки, не по документу; core —
без stdio (диагностика в ядре ломает /WX; отлаживать в тесте, сверять
mtime exe); inline `python -c` с бэктиками запрещён правилами — дважды
напоминание; фильтры utest (`"*Name*"`) при `UTEST_MAIN()` в файле
игнорируются — гонять exe полным прогоном.

## 5. Следующие шаги

1. **Срез 2 (A5 painter)** — `d2d_com/win_d2d_print.{h,cpp}` (БЕЗ WinRT):
   print device на задачу, command list per page, painter-склейка с
   `render/win_edit_glyphs` + row/glyph engine (один источник глифов с
   экраном), `CreatePrintControl`/`AddPage`/`Close` против фейкового
   target; PNG-smoke сверка с экраном; mono/color; **плюс accessor**
   `brd_print_layout_line_bytes` (painter читает байты клона); escape-
   политика painter'а (внутренние байты с U+DCxx) — сверить с экраном.
   Проба-референс — probe1 `--a0` (command list → PNG) и
   `D2DPrintingFromDesktopApps` sample.
2. **Срез 3** — `win_print.{h,cpp}` (WinRT frontend): interop/task/source/
   collection/PrintJobContext по threading-документу §5; A4
   (`put_MediaSize(IsoA4)`), тумблеры (`CreateToggleOption`), диапазоны
   (`PageRangeOptions` allow + `CustomPageRanges` INT32), teardown по
   трём дверям; рантайм-гейт Win7/нет фабрики; Win7-safe импорт
   (`/DELAYLOAD` api-ms или GetProcAddress по образцу M8).
3. После среза 2–3: Release + Asan гейты (`gate.bat release` по указанию
   автора; DebugAsan полный набор), GUI-приёмка печати автором (диалоги
   интерактивны), чек-лист тестера с физическим принтером (margins/
   origin/v3-v4), mac slice — отдельный этап (handoff mac без него не
   начинаем).

## 6. Артефакты и индекс

- Коммиты дня: `27ae521` → `53af6a5` (A3-аудит, план/аудит/отчёт B,
  решения + design-документ, ARCHITECTURE/PLAN/REQUIREMENTS, срез 1 + лог).
- Отчёты: `print_probe_a_2026-12-01.md` (A0–A3),
  `print_probe_b_2026-12-01.md` (B0–B4).
- Планы: `plan_print_probes_2026-12-01.md` (v3, §12 — решение),
  `plan_print_probe_{a,b}_2026-12-01.md`, `plan_m8_5_print_core_2026-12-01.md`
  (+`audit_plan_…`).
- Дизайн: `design_print_threading_2026-12-01.md` (v2 — уточнения автора
  01.12: shared_ptr-контекст, иммутабельный стиль, параллельные колбэки,
  единый токен отмены, лок на страницу, time-порог, квантованный кэш,
  три двери teardown).
- Факты: `memo/facts-windows.md` — блоки «Print probe A0 — D2D pitfalls»
  (п. 1–15) и «Print probe B» (контракт + прогоны).
- Пробы: `E:\cpp\work\print_probe1` / `print_probe2` (вне git);
  `probe.exe --a0|--a1|--a2…`, `probe2.exe --render|--b0a|--b1|--b2|
  --b3 [--pages N]` (диалоги кликает автор).
