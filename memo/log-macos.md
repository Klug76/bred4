## 2026-12-14 — P3-H5M/H6M: mac-долги после аудита 2026-12-11

**Ритм.** План `docs/notes/plan_p3_h5m_h6m_mac_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_p3_h5m_h6m_mac_2026-12-14.md` (approve-with-changes: v2 ломает тестовый `setTime`, новый Swift-файл вне CMake, `force`=resign-active нельзя делать безлимитным, ложный win32-паритет, три недискриминирующих теста). Коммиты: `8ee8ab9` (план+аудит), `19d6d47` (CRC), `7444e30` (same-file guard), `40c6353` (BOM), `ff8af35` (INI-ключи), `fd1e7d1` (recovery-триггеры), `194706f` (Recent), `ec3313e` (active pane + PrintPainter).

**E22-2 (CRC контейнера).** `MCR4` v2: заголовок 32 байта, CRC32 в `[28,32)`, покрытие `[0,28)+[32,header_size)`; v1 (без CRC) читается. Core: `brd_crc32_update`/`brd_crc32_final`/`BRD_CRC32_INIT` в `brd_snapshot.{h,c}`, `snapshot_crc` переведён на них (формат снимка не изменился). Тесты: `HeaderCrcRejectsMetadata` (флип `time` ловится только CRC; снятие проверки дало `FAIL crc rejected/quarantined`), `V1ContainerStillLoads`; `setTime` пересчитывает CRC после патча. Чек-лист end-session обновлён на `MCR4 0200`.

**E22-3 (save-as identity).** Guard `saveChecked` — `MacFileStat.sameFile` (строка или `stat` dev+ino при `st_ino != 0`): case-вариант, симлинк и хардлинк считаются тем же файлом; wrapper добавлен в `check_fs_policy_mac.cmake` (caller `app/MacSession.swift`). Тест `SaveConflictAlias` (симлинк/хардлинк: `.changed`, затем `overwrite`); на старом `path == target` — `FAIL symlink/hardlink conflict detected`.

**E22-4 (BOM).** `SaveBomPolicy` (`io/SaveBomPolicy.swift`, в обоих списках CMake): `preferred` из `session.bom`, action обновляет только при enabled; UTF-16 LE/BE — on/disabled, UTF-8 — preferred, legacy — off/disabled; финальный `bom = on && hasBOM`. Тест: UTF-8 on → 866 → UTF-8 снова on (старая логика давала off).

**E22-5 (INI-ключи).** `SettingsStore`: `safeExtension` санирует control/`=` → `_`, пустое расширение → `untitled`; `storedExtension` дропает пустой/невалидный суффикс при загрузке; clamp/save фильтруют карты. Тест: имя файла с `\n` в расширении → ключ `tx_t` и round-trip; `vspace./syntax./diag.=` игнорируются; на старом `extKey` — 4 `FAIL settings …`.

**E22-6 (recovery на session end).** `MacRecoveryPolicy` по причине: periodic 16 MiB, background (resign-active/reload-failure) 64 MiB, sessionEnd без порога; `flushRecovery(trigger:)` вместо `force`. Тест `testRecoveryPolicy` (границы `<=`). Вызовы: `:211` background, `:236/:598/:603` sessionEnd, `:742` background.

**E22-7 (меню).** View-тоглы invisibles/crosshair читают активную панель (fallback `session.state`) и по-прежнему применяются ко всем панелям. Код-онли (`AppController` не входит в тест-таргет); дефект был латентный — все писатели уже синхронизировали панели.

**E22-8 (Recent).** `PrepareOutcome.failed(NSError)`, `FileErrors.isGone`/`MacRecentPolicy.forgets` — забывают только NOT_FOUND/PATH_NOT_FOUND; NETWORK/ACCESS_DENIED/DEVICE_NOT_READY/OTHER сохраняют запись. Тест `GoneClassifier`; проводка `openRecent` — код-онли.

**E24-1 (печать).** `PrintPainter` переиспользует `out16/raw/clusters/styles` на страницу; per-row CoreText-шейпинг не менялся. Perf `PrintPage` (sample_lang, 10 повторов): median 16.32–17.34 мс Debug (бюджет 150 мс), старый painter 17.00 мс — выигрыш ниже шума; остаток (per-cluster `CTLine`) — долг.

**Верификация долгов.** H1: `-L policy` 11/11 + `test_print_tty`; H4: `test_find_mac`; H8: `test_flo_pool`, `test_brd_doc_threads`, `mac_vmem` 16 KiB; H6-ядро: `test_brd_doc`/`test_brd_wrap`/`test_brd_lex` — всё зелёное на mac после pull.

**Гейты.** `./build.sh Debug` зелёный; блокирующий ctest **76/76** (fast 73, policy 11, tty 11, slow 3); strict-perf 2/2 (`--repeat until-pass:3`; `print_page` 16.32 мс, `lex_scan` 210 мс). Лог mac ротирован в `archive/memo-log-macos-2026-12-14.md`.

**Дальше.** Хвосты H1–H8 из handoff 2026-12-14: E7-6/E7-7 (pin-слоты, `a_oom`), A1-2/A1-7/A1-9, полнота policy-списков, CI slow/perf/sanitizer, рост replay-корпуса, E15-2/3/5 (win32-рендер), E7-4 (golden-полы), E24-1 per-cluster. Release/Asan на mac — по указанию.
## 2026-12-14 — T1: core-хвосты P3 (pin LRU, a_oom, слоты пула, policy)

**Ритм.** План `docs/notes/plan_t1_core_tails_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_t1_core_tails_2026-12-14.md` (approve-with-changes: E7-7 не собирался в Release из-за debug-only `brd_lex_vm_debug_cap_oom`, ретрай cap/stack дал бы полный перескан на правку, тесты A1-2 не ловили повторную выдачу слота, policy-кейсы неполны). Коммиты: `6573181` (план+аудит), `0dd974f` (E7-6/E7-7), `35d8dc7` (A1-2/A1-7), `e60a9b9` (policy + notice), `acf2c69` (sentinel вне size-override).

**E7-6.** `BrdLexPin.seq` + `BrdLex.a_pin_seq`; `a_pin_slot` при отсутствии free/owner-слота вытесняет LRU, а не `a_pins[0]`; `lexa_pin_rows_for` штампует seq. Тест `pin_fifth_owner_evicts_oldest`: 3000 строк, пины 0..4, повторный пин 0 — вытесняется owner1 (строки 300-309), owner4 (1200-1209) жив; на старом коде `FAIL` (owner1 жив, owner4 вытеснен).

**E7-7.** `a_oom_retry` ставится только на отказ `a_buf_ensure` (scan/publish); `n < 0` и `st == 0xFFFF` остаются latch (cap/stack), VM-классификация не используется. `brd_lex_note_content_change_range` снимает пару на правке; `lexa_release` сбрасывает. Шов `brd_lex_debug_fail_a_buf(bool)` под `FLO_DEBUG_MODE` (production Release — no-op, test-objs всегда 2), сброс в `DocFixture` setup/teardown. Тест `a_oom_retry_after_edit`: `scan_failed` → правка → `!scan_failed` + `pending` → доскан, `row_spans_ready(0)`, `valid_to >= line_count`; на старом коде `FAIL`.

**A1-2.** `FLO_SLOT_RESERVED` (`(void*)1`) в `flo_alloc_static`; `flo_live_state_kind` пропускает sentinel; `flo_free_handle` освобождает неиспользованный reserved-слот. Тесты: reserved non-NULL + live_state 0/1, `StaticSlotIsNotReused` (≥4096 резервов — заворот `current_pp`; старый NULL-слот `FAIL`), `StaticSlotCanBeReleased`. API сохранён (H1 §18). Sentinel вынесен из `#ifndef FLO_MAX_STATIC_CAP` — иначе `test_flo_pool_silent` (`-DFLO_MAX_STATIC_CAP=4`) не собирался.

**A1-7.** Четыре сайта `brd_alloc_fail_at(k) → ASSERT → 0` переупорядочены в «результат → disarm → ASSERT» (`test_brd_doc.c:3635/3661`, `test_brd_history.c:80`, `test_brd_view.c:741`); контракт шва (process-global, one-shot, разоружать до assert'ов) записан в `brd_alloc.h`.

**Policy-полнота.** Win: `SHCreateItemFromParsingName(` + owner `win_dlg_system.cpp` (system-диалоги — панель, как `win_dlg_open/save.c`), `GetFileInformationByHandle(`. Mac: `resourceValues(` в read_calls (RecoveryStore — state owner). TTY: `fsync(`, `flock(`. `fcntl`/`fdatasync`/`attributesOfItem` не добавлялись (не используются/overbroad). `policy_selftest` — 10 pass/fail-кейсов; снятие токена роняет соответствующий кейс (проверено win/mac/tty).

**Контракты.** `brd_lex.h`: LRU-пины и `scan_failed` (allocation-отказ ретраится правкой, cap/stack — latch); таблица `lex_a_scheduler.md`; `win_lex_notice` сбрасывает `fail_doc`, когда скан не failed (после восстановления реальный предел снова даёт тост); новый Windows-кейс `scan_limit_notice_reappears_after_recovery` — на Windows-гейте.

**Гейты.** `./build.sh Debug` зелёный; блокирующий ctest **76/76** (policy 11/11, tty 11/11); strict-perf 2/2 (`--repeat until-pass:3`); `./build.sh Release` — 540 шагов, зелёный (Release-only блокер снят). ctest-счётчик не изменился (новые UTEST внутри существующих бинарников).

**Дальше.** Windows-гейт после pull (policy-кейсы system-диалогов, `test_lex_notice_win32`, общий прогон). Остатки: A1-9 ownership (print-воркер), E15-2/3/5 (win32-рендер), CI slow/perf/sanitizer, E7-4 golden-полы, рост replay-корпуса, E24-1 per-cluster.
## 2026-12-14 — C1: CI slow/perf/sanitizer

**Ритм.** План `docs/notes/plan_c1_ci_gates_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_c1_ci_gates_2026-12-14.md` (approve-with-changes: dispatch без push/ref-check мог прогнать старый YAML; `continue-on-error` на job вместо шага; mac-часть трижды пересобирала 491 цель; `ubuntu-latest` уже 26.04 при обещанном glibc 2.34; policy-счётчики). Коммиты: `4970516` (план+аудит), `52cb330` (split), `20400e8` (GCC truncation), `3fcbc26` (UBSan-гарды), `20b7c98` (pthread-шим теста), `f5326e9` (pthread-кэш под TSan).

**Linux.** `.github/workflows/linux-core.yml` — `ubuntu-24.04` (пин ради glibc 2.34), dispatch-only, concurrency cancel-in-progress; джобы `core` (61: core+policy+tty, артефакт `br4-linux-x64`), `slow` (3), `perf` (1, `--repeat until-pass:3`, `continue-on-error` на шаге), `sanitizers` matrix asan/ubsan/tsan (по 64, slow входит, perf исключён). Workflow был `disabled_manually` с 28.11 — включён (`gh workflow enable "Linux core"`), автозапусков нет. Финальный прогон **49272849207 — 6/6 success 3m04s** (core 32 с, slow 2m18, perf 22 с, asan 2m14, ubsan 2m14, tsan 2m59).

**Что вскрыли гейты.** GCC 13 — pre-existing `-Werror=format-truncation` в `tests/test_tty_file_io.c` (snprintf пути в 300-байтные буферы; заменено на `td_path`). UBSan — `memcpy`/`memcmp` с NULL и длиной 0 (`tty_session.c:358`, `test_brd_doc.c:1097`; гарды `if (take)`/`if (lb.len)`). ASan и perf — зелёные сразу.

**TSan-слепая зона glibc.** Первые прогоны падали SEGV в `__tsan_func_entry`/`clone3` (24.04 gcc 13 и clang 18, 22.04 gcc 11 — одинаково); gdb-проба показала, что новый поток входит в инструментированный `doc_id_worker` без TSan-состояния. Причина: C11 `thrd_create`/`call_once`/`mtx_*` в glibc зовут внутренние `__pthread_*`, мимо перехватчиков TSan. Под `__SANITIZE_THREAD__` `brd_lex_vm_blob.c` использует pthread напрямую (production Linux — C11 threads), а `test_brd_doc` собирается с `BRED4_TEST_PTHREAD_SHIM=1` (pthread-шим `test_threads.h`). После этого TSan увидел синхронизацию; реальных гонок нет.

**macOS.** `.github/workflows/macos-core.yml` — один job (491 цель один раз): блокирующий `ctest -LE perf` (76) и non-blocking perf-шаг (2, `--repeat until-pass:3`, `continue-on-error` на шаге, `if: always()`); промах бюджета — красный шаг при зелёном job/run. Прогоны 49265315109 и 49273453634 (текущий HEAD) — success; очередь ~5 мин, job ~4m24s. Push/PR по-прежнему выключены.

**Локальные гейты.** Debug 76/76 + strict perf 2/2; DebugAsan 65/65, UBSan 65/65, TSan 65/65 (после фиксов); `./build.sh Release` зелёный.

**Дальше.** Linux CI остаётся enabled для dispatch; push/PR не включались. Windows CI (win32-тесты, MSVC ASan, `gate.bat`-эквивалент) — отдельный фронт; остатки этапов — A1-9, E15-2/3/5, E7-4, replay-корпус, E24-1.
## 2026-12-14 — Ревью C1 (внешнее): закрытие находок

**Ревью.** `docs/notes/review_c1_ci_gates_2026-12-14.md` (диапазон `c0691a0d..20400e88`, две независимые оси Standards/Spec) поймало промежуточное состояние: C1D-документация не обновлена, sanitizer-джобы красные, mac не перепрогнан на HEAD, `td_path` без проверки `snprintf`.

**Закрыто после диапазона.** Док-правки — `e18fc36` (`facts-macos`/`facts-common`, `BUILD_LINUX.md`, запись C1); UBSan/TSan — `3fcbc26`, `20b7c98`, `f5326e9` (гарды NULL+0; pthread-шимы для glibc C11-threads); финальные прогоны: Linux **49272849207 — 6/6 success**, macOS **49273453634 (HEAD) — success**; локально ASan/UBSan/TSan по 65/65. Факты больше не противоречат воркфлоу.

**По замечаниям ревью.** `5592566`: `td_path` теперь отклоняет усечение (пустой путь вместо молчаливого обрезания). Дубли Checkout/Configure/Build и perf-политики оставлены осознанно: composite actions аудит запрещал, а два места политики безвредны. Текст аудита про три mac-джоба историчен — план и реализация используют один job; аудит-файлы не переписываются.
## 2026-12-14 — E24-1: кэш формы кластера в печати mac

**Ритм.** План `docs/notes/plan_e24_1_print_shape_cache_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_e24_1_print_shape_cache_2026-12-14.md` (approve-with-changes: профильный порог по `CTLineCreate` считал 13–16 % вместо 47–80 % inclusive; абсолютные 8/60 мс привязаны к протухшей базе; нет pixel-parity и интеграционного теста; `PrintPageProse` нереализуем с path-only `DocFixture`; tuple-ключ не `Hashable`; Release одновременно обязателен и «только по указанию»). Коммиты: `029a2eb` (план+аудит), `328079e` (реализация).

**Реализация.** `CoreTextGrid.UnitShape` (глифы/advances/runs), `makeShape`/`drawShape`; `ShapeKey { ObjectIdentifier(font); [UniChar] }` — только владеющий массив; `UnitShapeCache` (internal, cap 8192, закрывается при переполнении); `drawClusters`/`drawUnit` — `cache: …? = nil`; `PrintPainter.drawPage(ctx:context:)` создаёт кэш на страницу, внутренний overload `cache: nil` для parity/A-B. Экранный `RowPainter` остался на `nil`-пути, отдельного кэша нет.

**Fallback и CJK.** Fallback-кластеры (CTRun-шрифт ≠ базовому `CFEqual`) не кэшируются: удержание тысяч per-line `CTFont` дороже повторного шейпинга. CJK/all-unique: 10.5 мс cached против 10.2 uncached (0.97×, нейтрально); первый замер дал 86 мс, потому что первый рисунок страницы платит разрешение fallback-шрифтов — в perf-кейс добавлен per-page warm-up, иначе измерялся не кэш.

**Числа (Debug).** `print_page` 5.14–5.20 против 13.56–13.79 без кэша — 2.6×; `print_page_prose` (2000 разных строк) 7.9 против 21.3–21.6 — 2.7×; production PDF `testFullPDFBaseline` 9.1 мс/страница против 15.7 в базе аудита (~1.7×). Экран: hscroll 10.1–10.8 (база 10.45), vscroll 22.8–23.5 (база 22.4) — шум.

**Тесты.** `ShapeCacheHitsAndCap` (make-вызовы, cap, закрытие), `ShapeCacheFallbackBypass` (CJK не кэшируется), `ShapeCacheIntegration` (`drawPage` реально смотрит в кэш, `count == 1`), `PainterCacheParity` (побайтовое совпадение unicode и styled страниц с nil-кэшем); `test_perf_mac` — ratio `cached ≤ 0.75 × uncached` в strict, бюджеты 12/30/100 мс, CJK — baseline без ratio. Гейт: `./build.sh Debug`, `ctest -LE perf` **76/76**, strict perf 2/2.

**Дальше.** Release-замер (по указанию), реальная печать/приёмка, кросс-страничный кэш (шрифт пересоздаётся на страницу) и батчинг `CTFontDrawGlyphs` для PDF-draw-доминанты — возможные следующие шаги; Windows/D2D/GDI не трогались.
## 2026-12-14 — E24-2: батчинг глифов в печати mac

**Ритм.** План `docs/notes/plan_e24_2_print_draw_batch_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_e24_2_print_draw_batch_2026-12-14.md` (approve-with-changes: в perf A/B один свежий кэш на оба замера мерил бы кэш E24-1 вместо батчинга; bitmap-порог 15 % не обоснован профилем — PDF основной критерий; тесты без точных границ/GB11 ZWJ/multi-run; неявная семантика overload'ов `drawPage`; PDF-extraction без проверки пробелов). Коммиты: `3125e31` (план+аудит), `cfbc0f1` (реализация).

**Реализация.** `CoreTextGrid.GlyphBatch` (internal, page-local): переиспользуемые `[CGGlyph]`/`[CGPoint]`/scratch, single-glyph fast path, позиции по формуле `drawShape` для всех глифов `UnitShape`, срезы позиций по тем же индексам на каждый run, `ObjectIdentifier` + `CFEqual` для шрифтов, `flush` пустой — no-op и не растит счётчики `drawCalls`/`glyphCount`. `drawClusters`/`drawUnit` — `batch: GlyphBatch? = nil`; при смене style `batch?.flush` до `setFillColor`; `nil`-путь экрана (`RowPainter`) не трогался. `PrintPainter`: 2-арг и 3-арг (`cache:`) создают свежий `GlyphBatch`; 4-арг `drawPage(ctx:context:cache:batch:)` с `batch: nil` — legacy для A/B; финальный `batch?.flush` безусловно после строк и до `drawFooter`.

**Тесты.** `test_print_mac`: `GlyphBatchParity` — полная матрица cache × batch, побайтовое равенство (unicode, ZWJ GB11 `👨‍👩‍👧`, styled, rows-footer с `pageNumbers`); `GlyphBatchSplits` — mono 1 вызов/10 глифов, blank-row/2 строки, styled 16 глифов и вызовов между 1 и 16, GB11 `glyphCount > 1`, синтетические сегменты стиля (1 затем 2 вызова), пустой flush; `GlyphBatchMultiRun` — двух-рунный `UnitShape`, пиксели совпадают с прямыми per-run вызовами; `GlyphBatchPDFExtraction` — PDFKit-строка legacy == batched, слова/пробелы `int a = 42` целы. `test_perf_mac`: paired A/B (свой свежий `UnitShapeCache()` внутри каждого замера, чередование порядка, 10 итераций) + `testPrintPagePDF` (`CGPDFContext`, страница 1, `endPDFPage` внутри замера, 6 итераций).

**Числа (Debug, strict-прогон).** Bitmap `print_page` batched 3.52 против legacy 5.38 мс (**1.53×**, paired 0.66), cached/uncached 3.46/11.62 (**3.36×**); `print_page_prose` 5.23/8.28 (**1.58×**, paired 0.65), cached/uncached 5.33/18.03 (**3.38×**); `print_page_cjk` 9.19/10.82 (**1.18×**, paired 0.84), cached/uncached 0.99× — нейтрально; `print_page_pdf` 5.70/19.61 мс (**3.44×**, paired 0.29); production `testFullPDFBaseline` **3.9 мс/стр** (146.0 мс/37) против 9.4–12.4 до. `sample` production PDF: `CTFontDrawGlyphs` 12 из 71 сэмпла ветки `drawPage` (~17 %) против 213 из 311 (~68 %) до. Экран: `render_hscroll` 10.48, `render_vscroll` 23.58 — шум (база 10.45/22.4).

**Гейты.** `./build.sh Debug`; `ctest --test-dir build -LE perf` **76/76**; strict perf `ctest --test-dir build -L perf --repeat until-pass:3` **2/2** (3.45 с); strict пороги: bitmap `paired ≤ 0.90`, PDF `paired ≤ 0.85`, PDF batched median ≤ 30 мс; кэш ratio `≤ 0.75` и бюджеты 12/30/100 сохранены. CMake и ctest-счётчик 78 не менялись.

**Дальше.** Остатки фронта mac: E7-4 (golden-полы, нужен Node/VS Code-оракул), рост replay-корпуса, mac live GUI-приёмка (IME/NSAlert/logout — нужен автор), Release-замер E24-1/E24-2 — по указанию; Windows — pull общего HEAD и `gate.bat`.
## 2026-12-14 — E24-2: живая приёмка печати mac

**Объём.** С разрешения автора запущен `build/bred4.app` (`open -n … --args <file>`); печать через NSPrintPanel → PDF, `Dummy_PDF_Printer`, настройки по умолчанию (18 pt, page numbers). Фикстуры: `assets/acceptance/print_wrap_pages.txt` (многостраничный wrap) и временный `mixed.c` (ASCII, кириллица, CJK, ZWJ-emoji, C-синтаксис; в панели включены `Print syntax colors`). PDF проверялись `pdfinfo`/`pdftotext`, страница `mixed` отрендерена в PNG и просмотрена визуально; приложение закрыто через меню Quit, журнал — `/usr/bin/log show --predicate 'subsystem == "com.bred4.app"'`.

**Результаты.** `wrap`: PDF 10 страниц A4, footer на каждой `1 / 10`…`10 / 10`, маркеры `page boundary check marker A/B` на месте; лог `print: start pages=10 … columns 51 rows 36`, `print: done success=true`. `mixed`: PDF 1 страница A4, `pdftotext` извлекает текст (кириллица/слова), рендер PNG показывает корректные глифы, цвета синтаксиса, CJK/emoji и footer `1 / 1`; лог `print: done success=true`. PDFKit/pdftotext вставляет пробелы между CJK-кластерами/компонентами ZWJ — известное поведение (не регресс E24-2, визуально корректно). После Quit обоих запусков — `flo exit: 0 live blocks, 0 bytes`, процессов `bred4` не осталось; временные PDF/PNG удалены.

**Итог.** Живая приёмка E24-2 пройдена; замечаний по печати и жизненному циклу нет.
## 2026-12-14 — Живая GUI-приёмка mac: IME-кандидаты, Not now, logout

**Объём.** С разрешения автора `build/bred4.app`; все сценарии — в изолированных `BRED4_RECOVERY_DIR` + `CFFIXED_USER_HOME`, реальный `~/Library/Application Support/Bred4/Recovery` остался пуст. Фикстуры и стенд удалены после прогона.

**IME-кандидаты.** Японская раскладка (Kotoeri RomajiTyping, режим Hiragana) временно включена/выбрана TIS API; после приёмки восстановлена исходная `Russian – PC`, Japanese Romaji и добавленный панельный `50onPaletteIM` отключены — `AppleEnabledInputSources`/`AppleSelectedInputSources` совпадают с исходными (ABC, CharacterPaletteIM, RussianWin). `ime2.txt` (1 строка): после ввода `kanji` + пробел окно кандидатов (`感じ`, `漢字`, …) появилось под строкой 1 рядом с кареткой; `ime3.txt` (30 строк, каретка на строке 25): окно кандидатов у строки 25 (не зеркально в верх/низ). Ввод/состав работают, отмена/коммит штатные; приложение закрыто, процессов не осталось.

**NSAlert «Not now» (Cancel).** `live.txt` → правка `MARKER-NOTNOW-1` → через 3 с контейнер `rec-19977-….brd` (217 Б); kill -9; диск изменён на `DISK-CHANGED`; relaunch с путём → alert с Restore Buffer / Open from Disk / Cancel; Cancel → `recovery: retired rec-19977-….brd.notnow`, открыта дисковая копия (`U+0044`); следующий запуск с тем же путём — без диалога, открыта дисковая копия, `.notnow` на месте, новых `recovery:` строк нет; оба Quit — `flo exit: 0 live blocks, 0 bytes`.

**Session-end и реальный logout.** Шов `BRED4_QUIT_REASON=rlgo` на dirty-буфере: без диалога, `quit reason: logout session-ending=true`, контейнер записан, `flo exit: 0`; relaunch → Restore → маркер `SESSION-END-MARKERBASE` восстановлен, Quit → Don't Save удалил контейнер. Реальный logout (Apple-меню, вручную, автор): dirty-буфер маркер `MARKER-LOGOUT-E24-2` (snapshot 236 Б в persistent-каталоге `/Users/gladiator/bred4-logout-accept/rec`, диск — `BASE`); после входа в логе `workspace: power off` → `quit reason: none session-ending=true (workspace power off)` → `flo exit: 0 live blocks, 0 bytes`, контейнер пережил logout, диск не изменён; relaunch → Restore → `MARKER-LOGOUT-E24-2BASE` → Save: файл получил маркер, контейнер удалён, `recovery: restored /Users/gladiator/bred4-logout-accept/live.txt`, Quit → `flo exit: 0 live blocks, 0 bytes`.

**Итог.** Все три живучих GUI-остатка закрыты; реальный `kAEQuitAll` по-прежнему остаётся за автором. Временные каталоги, PDF/PNG и пробы удалены, рабочее дерево чисто.
## 2026-12-14 — kAEQuitAll: системный logout его не присылает

**Справка.** `docs/notes/macos-quit-events.md` (найдено автором): для обычных Cocoa-приложений logout/restart/shutdown присылают `NSWorkspace.willPowerOffNotification` и стандартный quit AppleEvent без атрибута причины (`reason == nil`); `kAEQuitAll` (`'quia'`) в `applicationShouldTerminate` не приходит (исторический код для системных компонентов/кастомного обработчика `NSAppleEventManager`). `AERegistry.h:602` перечисляет возможные значения `kAEQuitReason`: `kAEQuitAll`, `kAEShutDown`, `kAERestart`, `kAEReallyLogOut`.

**Закрытие.** Наша реализация уже использует канонический путь (`powerOffPending` по `willPowerOffNotification` + reason-fallback `rlgo`/`shut`/`rest`); реальный logout 14.12 подтвердил `reason == nil` + `workspace: power off`. Пункт чек-листа §8 «реальный kAEQuitAll» закрыт как не требующий системного триггера; шов `BRED4_QUIT_REASON=quia` остаётся проверкой классификатора. Факты и `docs/notes/checklist_mac_end_session_2026-11-30.md` обновлены.
## 2026-12-15 — DnD файла в окно bred4 на macOS

**Ритм.** План `docs/notes/plan_macos_file_drop_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_macos_file_drop_2026-12-14.md` (approve-with-changes: `required init?(coder:)`/`override` в `FileDropView`; guard модалок/сессии и очередь drop'ов; stat на каждом `draggingUpdated`; same-file drop поднимает свой recovery-контейнер; ambiguity политики и cast `[URL]`; точность ссылок). Реализация: `FileDropPolicy`, `FileDropView`, проводка `AppController`.

**Код.** `FileDropView` — contentView окна, `[.fileURL]`, `onDropFile`/`canAcceptDrop`, `wantsPeriodicDraggingUpdates=false`, `.copy` только при source mask, `numberOfValidItemsForDrop=1`, `acceptDropURLs` — единая точка политики. `FileDropPolicy`: `firstFileURL` (первый локальный не-каталог), `firstDropURL` (каталог тоже, чтобы drop папки дал alert), `targetsCurrent` (`MacFileStat.sameFile`). `AppController`: `onDropFile` через `DispatchQueue.main.async`, guard `session`/видимость окна/печать/`NSApp.modalWindow`; `openRequested` выделен из `openDocument` (Open без изменений); `openDroppedFile`: same-file → `reloadDocument`, иначе Open; лог `drop:`/`open dropped:`; `showError` активирует приложение перед `NSAlert`. CMake app/test-списки и `wrap_MacFileStat.isDirectory`/`sameFile` owners обновлены.

**Тесты.** `test_session_mac` — `firstFileURL`/`firstDropURL`/`targetsCurrent`: файлы/каталоги/симлинки/percent URL/non-local host/порядок; `test_view_mac` — регистрация `.fileURL`, `[folder,file]`→file, first of multiple, folder→callback для alert, пусто/non-file/`canAcceptDrop=false`/`onDropFile=nil`. Гейт Debug **76/76**, strict perf **2/2**; ctest-счётчик 78 не изменился.

**Живая приёмка.** Автор, изолированные env. `b.txt` → `open dropped: b.txt enc UTF-8`; тройной drop → `open dropped: a.txt` (первый); dirty a + drop c → Save/Cancel/Don't Save (Cancel оставил a/`EDIT-A`, Don't Save открыл c); повторный drop c на clean → `reload: c.txt`; drop папки сначала молча игнорировался — по замечанию автора добавлен `firstDropURL` и alert `Could not open “folder”.` (плюс активация перед `NSAlert`, иначе окно оставалось позади Finder); dirty c + drop c → Save → `flo exit: 0` + `reload: c.txt` (свежий диск, не stale). Временный `/tmp/bred4-drop-accept` исчез уже после Save (внешняя уборка), поэтому файл после Save не перепроверялся; reload-лог подтверждает успешное чтение сохранённой копии, лишних процессов/контейнеров нет.

**Дальше.** Multi-drop на mac сейчас — только первый файл (win parity); когда на Windows будет готов UX multi-drop, отдельный этап согласования (вкладки/окна/очередь, dirty/recovery для нескольких файлов). Остатки mac-фронта: E7-4, replay-корпус, Release-замер по указанию.
## 2026-12-15 — mac DnD фаза 1: N=1 parity

**Реализация.** `FileDropPolicy.Selection`/`select`/`hasLocalFileURL` (сканирует весь список, local-check до stat, первый не-каталог — файл, каталоги считаются); `FileDropView` — один `onDrop(Selection)`, stat-free `prepare`, folder-only → true; `EditView.showNotice` (+`noticeSeconds`) вместо OOM-only; `MacDropSameFileAlert` 2×2 (литеральный `current == session.disk`); `AppController` — `handleDrop` (notice папок → файл), `showDroppedFolders` (notice + активация), `sameFileDrop`, safe `runDiskPrompt` (Keep первым, `keyEquivalent` действия очищен — Esc больше не запускает Reload/Discard и в activation-алертах), `recordRecent:false` в `reloadDocument`/`install` (MRU не бампается). Same-file разбор идёт до `NSApp.activate`.

**Находка приёмки.** На mac clean-файл при активации приложения перечитывается молча (`reload on activate`, Windows AUTO parity), поэтому drop changed-clean виден только если диск изменился при уже активном окне, а same-file разбор обязан идти до явной активации — иначе активация успевает перечитать файл и drop показывает «unchanged». Симптом «залипшего» drag в Finder после info-алерта (drag не инициировался, перезапуск Finder не помогал) ушёл после перестановки same-file до activate + fresh app/Finder; однозначная причина не установлена, повторные drag'и стабильны.

**Приёмка (автор, изолированные `CFFIXED_USER_HOME`/`BRED4_RECOVERY_DIR`, PID 30096).** N=1 другой файл; folder-only notice; folder+file открывает файл + notice; folder+текущий — notice + same-file alert; folder-only на dirty без Save-промпта; N≥2 (a+b, a текущий) — только первый. Same-file: clean/unchanged info; dirty/unchanged info, undo цел; clean/changed Keep Current оставил буфер, Reload перечитал (`drop: same file reloaded`, без `reload on activate`); dirty/changed Esc инертен, Keep Current сохранил правки + `changed on disk`, второго диалога нет, Reload and Discard перечитал. MRU при drop-reload не бампался (14:11 — штамп 15, 14:29 — без роста; 16/17 — activation-reload, 18 — quit). `flo exit: 0 live blocks, 0 bytes`; оба Recovery-каталога пусты; стенд удалён.

**Гейт.** `./build.sh Debug`; `ctest -LE perf` **76/76**; strict perf **2/2**. Release не запускался.

