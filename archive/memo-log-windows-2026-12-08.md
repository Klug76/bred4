# Журнал: Windows (bred4)

Хронология этой машины. Новая запись — в КОНЕЦ, заголовок
`## YYYY-MM-DD — тема`, тело — плотные абзацы с bold-lead-in.
Архив: `archive/memo-log-windows-2026-12-04b.md` и далее по датам.

## 2026-12-04 — Win7 GDI-печать, S3: диспетчер, цикл задания, прямая печать

**Что сделано**: коммит `7a3d553`. Диспетчер `src/platform/win32/win_print.c` (в `bred4_print_fe_objs`): четыре публичных имени маршрутизируются на бэкенд, выбранный раз на процесс (слот `LONG` через `InterlockedCompareExchange`); `BRED4_PRINT_BACKEND=gdi|winrt` (любой регистр) форсирует, иначе WinRT, если его гейт доступен, иначе GDI. Выбор — чистая `win_print_forced_backend(setting, &out)`; форсированный бэкенд не трогает другой (гейт WinRT не спрашивается). `win_print_session_abort` зовёт оба бэкенда. Шов `win_print_debug_reset_backend` для тестов. WinRT-TU — только переименование четырёх определений в `win_print_winrt_*` и внутреннего вызова гейта; в `win_print.h` — новый комментарий заголовка и прототипы бэкенда. **Промежуточное состояние по плану (§6): `win_print_available()` для GDI-бэкенда возвращает `false`, `win_print_gdi_show` — заглушка с записью в лог; меню на Win7 остаётся серым до S4.** `win_print_dialog_message` не заводился — придёт в S4 вместе с окном.

**Отступление от плана в пользу архитектуры**: цикл задания вынесен в отдельный TU `win_print_gdi_job.c` без единой зависимости (только типы Windows); план держал его внутри `win_print_gdi.c`. Причина: сеансный TU тянет тосты, лог и vmem, с ним hermetic-тест невозможен, а библиотеку объектов тест линкует целиком. Раскладка CMake: `bred4_print_gdi_objs` = canvas + page + цикл задания («чистая», тест-linkable); сеансный `win_print_gdi.c` компилируется прямо в `bred4`, как прочие UI-файлы платформы; `win_print.c` в тесте компилируется отдельно, бэкенды подменены фейками на счётчиках.

**Цикл задания** — `win_print_job_run(job, doc_name, output, first, last)`: `WinPrintJobOps {start_doc, start_page, end_page, end_doc, abort_doc}`, `paint_page(ud, page)`, `cancel` (`const volatile LONG *`, читается между страницами). После успешного `start_doc` любой исход, кроме полного успеха, — ровно один `abort_doc`: отмена между страницами, отказ `start_page`/`end_page`/`end_doc`, отказ рисования (такая страница не закрывается `end_page`). Сбой при поднятом флаге отмены читается как отмена — спулер заваливает вызовы задания, остановленного abort-процедурой. Неполные ops, страница 0 и пустой диапазон — отказ до всяких вызовов.

**Прямая печать** `win_print_gdi_direct` (синхронно в вызывающем потоке): `OpenPrinterW` → `DocumentPropertiesW(DM_OUT_BUFFER)` → `CreateDCW(WINSPOOL)`; ячейка меряется на самом printer HDC (`setup_from_hdc`: canvas + `win_gdi_geom_from_hdc` + `win_gdi_page_setup`), `pt_x10 = round(font_px·7.5)`; раскладка с C-версией хуков прогресса WinRT (тост после 300 мс, лог каждые 200 тыс. строк); `page_count == 0` → «Nothing to print», пустой `brd_print_resolve_range` → «Nothing to print for the page range»; задание — через цикл с production-ops (`StartDocW`/`StartPage`/`EndPage`/`EndDoc`/`AbortDoc`, каждый сбой логируется с `GetLastError`); имя документа «Bred4 - <файл>»; `--out` → `DOCINFO.lpszOutput`, после успеха файл проверяется через `win_file_stat` (существует и непуст). Общий тост «Printing failed» показывается только когда задание реально выполнялось — первая версия гасила им конкретные тосты ранних отказов в `done:`.

**Тесты** (`test_print_gdi_win32` 30 → 44). `Job.*` 8 на счётчиках: успех (диапазон 2..5 → четыре страницы, `end_page`×4, `end_doc`, имя и выход дошли до `start_doc`); отмена между страницами (флаг поднимается при рисовании страницы 2: страница 2 закрыта, 3+ не рисовались, `abort_doc` ровно один, `end_doc` не зван); отмена до первой страницы; сбои `start_page`/`end_page`/paint (по одному `abort_doc`, страница без paint не закрывается); сбой `end_doc`; сбой `start_doc` (ничего, кроме него); сбой под отменой = отмена; невалидные аргументы (NULL, страница 0, пустой диапазон, каждый из пяти ops и `paint_page` по очереди NULL). `Dispatch.*` 6: таблица форса; маршруты при `=gdi`, `=winrt`, без значения и с неизвестным значением; счётчики вызовов по бэкендам (abort зовёт оба, гейт спрашивается только без форса и один раз за выбор); выбор делается один раз — смена переменной после выбора маршрут не меняет.

**Мутации**: при неуспехе `abort_doc` заменён на `end_doc` → 5 кейсов; отмена не проверяется между страницами → 2; сбойная страница всё равно рисуется и закрывается → 1; диспетчер не запоминает выбор → 3. Все возвращены, контрольный прогон 44/44.

**Мои промахи в тестах**: диапазон `3..6` включительно — четыре страницы, а не три (ожидал три); сравнение указателя с литералом в ассертах маршрутов (в Debug литералы не сливаются) — заменено на `wcscmp`.

**Гейт**: `build.bat Debug` чист под `/W4 /WX`, приложение собрано с новым TU; `test_print_gdi_win32` 44/44; `print_gdi_policy` зелёный (новые файлы попадают в glob); fast 60/60; `gate.bat` 61/61 + perf 3/3. Новые импорты — только Vista+-API: `winspool.drv!OpenPrinterW`, `comdlg32!DocumentPropertiesW`, `gdi32!StartDocW/StartPage/EndPage/EndDoc/AbortDoc/CreateDCW`. **Ручной гейт плана (Win11: `BRED4_PRINT_BACKEND=gdi` + Microsoft Print to PDF) требует запуска `bred4.exe` — выполнен только с разрешения пользователя, результат отдельной записью ниже.** Лог ротирован до этой записи: предыдущий ушёл в `archive/memo-log-windows-2026-12-04b.md` (35 КБ; с записью S3 превысил бы лимит).

## 2026-12-04 — Win7 GDI-печать, S3: ручной гейт Win11 пройден

**Условия**: разрешение пользователя на запуск `bred4.exe` получено; Debug-сборка `7a3d553`, headless CLI без окна, принтер Microsoft Print to PDF (Letter 612×792 по настройкам по умолчанию, печатная область = весь лист), документы — копии `win_gdi_page.c` (263 строки) и `win_print.cpp` (1829 строки) в `%TEMP%`.

**Прогоны**: (1) `BRED4_PRINT_BACKEND=gdi`, цвет, весь `win_gdi_page.c` → exit 0, PDF 87 КБ, 7 страниц; в логе `print: backend gdi`, гейт WinRT не спрашивался, `flo exit: 0`. Визуально: моноширинная сетка, подсветка (директивы, ключевые слова, типы, числа, строки), колонтитул «1 / 7» справа. (2) `=gdi`, `--bw --no-page-numbers --pages 2-3`, весь `win_print.cpp` → exit 0, PDF 58 КБ, 2 страницы; проверено скриптом (`pdf_pages.py`/`pdf_colors.py` в `%TEMP%`, вне git): все заливки `rg` серые/чёрные, содержание — середина файла, колонтитула нет. (3) Без переменной (регресс диспетчера) → маршрут WinRT (`print: direct` без `gdi`, D2D job target), exit 0, 8 страниц тем же файлом — разные ячейки D2D и GDI дают разную разбивку, обе внутренне согласованные (покрыто `Page.cross_check_d2d`).

**Наблюдения**: самый левый текстовый `Tm` x = 0.0 — у PDF-writer'а печатная область = весь лист (известное поведение пробы «рамка на краю листа»); глиф первой колонки стоит вплотную к краю, у реального принтера origin сдвинут на `off_x/off_y`. Размер шрифта берётся из настроек приложения (крупный) — ~78 колонок, переносы по словам; это конфигурация пользователя, не бэкенд.

**Вывод**: гейт среза S3 из плана (§6) выполнен; CLI `--print` работает через GDI-бэкенд и через WinRT. Отклонений нет.

## 2026-12-04 — Win7 GDI-печать, S4: окно печати, клавиатура, документация

**Что сделано** (коммит `3b73649`): ресурсы `res/dlg_ids.h` (после блока goto — `IDD_PRINT` 2180 и семь `IDC_PRINT_*` 2181–2187), `res/bred4.rc` (`IDD_PRINT`: превью-контрол класса `Bred4PrintPreview`, `<<`/поле страницы/«of M»/`>>`, флажки Black and white и Page numbers, DEFPUSHBUTTON «Print...» = IDOK, «Close» = IDCANCEL; DS_SETFONT|DS_CENTER без DS_MODALFRAME). `src/platform/win32/win_print_gdi_window.c` — немодальный диалог-сессия: превью страницы (серый фон, белый лист, `MM_ANISOTROPIC` по печатной области, canvas с принудительной принтерной ячейкой — лучший вид, доступный на screen DC); навигация «<<»/«>>», поле номера (`EN_CHANGE` под guard'ом), PgUp/PgDn/Home/End из `win_print_dialog_message`; флажки пишут `style_changed` на каждый клик и перерисовывают превью. `Print...` → `PrintDlgExW` владельцем ГЛАВНОГО окна (`PD_RETURNDC|PD_USEDEVMODECOPIESANDCOLLATE|PD_NOSELECTION|PD_NOCURRENTPAGE|PD_HIDEPRINTTOFILE`, `nMaxPageRanges=1`, диапазон `{1, M}`) → ключ геометрии HDC против превьюного (`win_gdi_page_setup_changed`): равен — задание сразу, иначе пересчёт от клона превьюной раскладки с тостом «Print: preparing the layout...» и логом `relayout`; диапазон `PD_PAGENUMS` → `brd_print_resolve_range`, пусто — тост и возврат в превью. Задание — на рабочем потоке (создаётся `CREATE_SUSPENDED`: handle успевает сохраниться до первого PostMessage; HDC, раскладка и GDI-скретч принадлежат потоку, прогресс/итог — только `PostMessage`), `SetAbortProc` с атомарным флагом (SP_OUTOFDISK → FALSE), `IDOK` во время задания = «Cancel», Close/Esc/крестик — отмена и закрытие после остановки; `WM_APP_PRINT_DONE` сначала join (`WaitForSingleObject`, >2 с — warn в лог), потом `DeleteDC`/освобождение на UI-потоке; успех закрывает окно, отмена/сбой оставляют в превью (сбой — тост); `WM_DESTROY` → teardown с join (сюда попадает `DestroyWindow(g_main)` при выходе). `win_print_gdi_session_abort` (замена документа) — флаг + закрытие после задания; бельт-проверка после `PrintDlgExW`: `g_sess != s` проверяется ДО разыменования `s`.

**Диспетчер**: `win_print_available()` для GDI-бэкенда теперь `true` (таблица §4.2 — «всегда доступен»; меню на Win7 активируется); `win_print_dialog_message(MSG*)` маршрутизируется в GDI и `false` у WinRT; в цикл `wWinMain` добавлена строка перед `win_find_dialog_message`. Общие куски двух путей подняты в `win_print_gdi.c` (`win_print_gdi_{pt_x10,tab_size,setup_from_hdc,layout_open,paint_page,paint_thunk,job_name_new}`), production-ops документа — в цикл задания (`win_print_gdi_dc_ops`, `win_print_gdi_dc_start_doc` — общий для direct и окна, у окна обёртка с `SetAbortProc`). CMake: окно компилируется прямо в `bred4` рядом с `win_print_gdi.c`.

**Тесты**: `Dispatch.*` дополнены маршрутом `dialog_message` (фейк в тесте) и пересчитанными счётчиками (GDI-маршрут 4 вызова: show/direct/dialog/abort; WinRT 3 + гейт; `available` для GDI без гейта). 44/44. Мутации S3 перепроверены ранее; новая логика S4 — UI-поток, hermetic-тестами не гоняется (по плану §7 окно не тестируется).

**Мои промахи при написании**: в первом варианте окна — выдуманные имена (`win_print_gdi_job_run_doc`, `tab_size_of(s)`), двойные `GlobalUnlock` в ветке отказа, порядок `g_sess != s || s->closing` разыменовывал освобождённую сессию (переставлено, проверка указателя без разыменования первой), не было guard'а повторного `Print...` из открытого классического диалога (`in_dialog`), `show_page` без guard'а при задании. `/WX`: C4090 дважды — `const WinPrintGdiPaint` в `void* paint_ud` и `const WinPrintJob` с полями-указателями на неконстантное (убраны лишние `const`). Тест диспетчера: сначала неверно посчитал вызовы (`dialog_message` на WinRT не зовёт фейк — возвращает false сразу), 5/4 вместо 6/5.

**Документация §9**: README, `release.yml`, `SKILL.md` — «печать на Win10 1803+; на Win7 встроенное окно печати с классическим диалогом (без цветных emoji)»; REQUIREMENTS Т16 — Win7: то же меню активно, GDI-бэкенд, `handoff_print_win7_gdi_plan_2026-12-04.md`; «GDI/EMF как основной путь» → «как основной путь Win10+ (GDI — только бэкенд Win7)»; PLAN — слои и M8.6 (диспетчер + второй бэкенд); ARCHITECTURE — слой Win32-frontend разведён на диспетчер, WinRT и GDI, в «не в v1» убран Win7-пункт, добавлен блок Win7 GDI-бэкенда; `res/app.manifest` — комментарий про Win7 DPI исправлен (элемент неизвестен, процесс DPI-unaware, окно масштабирует система).

**Гейт**: `build.bat Debug` чист под `/W4 /WX`; `test_print_gdi_win32` 44/44; `print_gdi_policy` зелёный; fast 60/60; `gate.bat` 61/61 + perf 3/3 (дважды — до и после правок документации/манифеста). `gate.bat release` не запускался (только по указанию). `bred4.exe` в S4 не запускался: интерактивная приёмка окна — S5 (§8), работа автора.

**Осталось после S4**: S5 — приёмка §8 (Win11 интерактивно: окно, Print, отмена, Tab/Esc, смена принтера → relayout, колонки/строки против WinRT; Win7 VM ×2 на ReleaseStatic: XPS, A4/Letter, landscape, диапазон, отмена, emoji-санитайз; реальные принтеры), `gate.bat release` — по указанию; и ожидающий mac-прогон S0 (`./build.sh Debug` + `ctest -LE perf` на mac-машине).

## 2026-12-05 — Win7 GDI-печать: интерактивная приёмка S5 (Win11) и доводка окна

**Приёмка через computer use** (с разрешения автора): `BRED4_PRINT_BACKEND=gdi` + `gdi_gate_page.c`, Ctrl+P → окно печати, «of 7»; навигация, ч/б, клик «Print...» → системный `PrintDlgExW` показался (подтверждено автором), диалог владельцем главное окно (на время диалога владелец disabled — это же объясняет `win_main`-guard «close: ignored, modal popup raised»). Ограничения хелпера: окно commdlg-диалога не перечисляется, скриншот нашего `#32770` не снимается (`capture_app: invalid_target`) — визуальную оценку давал автор.

**Находка: `PD_RETURNDEFAULT` не работает**. `PrintDlgExW(PD_RETURNDEFAULT)` возвращает E_HANDLE (0x80070006) и в приложении, и в чистом STA-процессе (PowerShell-проба) — ветка плана «DEVMODE/DEVNAMES принтера по умолчанию через PrintDlgExW» нежизнеспособна. Добавлен fallback: `GetDefaultPrinterW` → `win_print_gdi_printer_dc` (OpenPrinterW/DocumentPropertiesW/CreateDCW — цепочка direct-пути). Превью строится от принтера по умолчанию: 600 dpi, лист 5100×6600, 7 страниц; номинал A4 — последний фолбэк. Каждая ветка `measure_default` логируется (hr, devmode/devnames, err, найденная геометрия) — молчаливый уход на номинал больше невозможен.

**Дизайн окна** (итерации по замечаниям автора): окно 388×400 dlu, превью 372×346 (было 372×213); кнопки навигации/действий 16 dlu, поле номера 14 dlu (нативного v-center у single-line EDIT нет — центрируется высотой поля в строке кнопок); зазор 4 dlu между Print... и Close; метка «of M» сужена до 54 dlu, `>>` отодвинут — нахлёст убран; добавлены `|<`/`>|` (`IDC_PRINT_FIRST/LAST` 2188/2189) с enable/disable на краях (проверено: страница 1 → `|<`/`<<` выкл., страница 7 → `>>`/`>|` выкл.). **Тёмная тема**: `win_chrome_theme_window` в WM_INITDIALOG/WM_SETTINGCHANGE (как goto/settings), подложка превью — `win_chrome_colors()->background` в тёмной теме, лист белый. После `ShowWindow` — `SetForegroundWindow` + фокус в поле страницы (окно открывалось без фокуса, клавиатура не доходила). **Отклонение от §4.6** («окно остаётся светлым»): по указанию автора окно темизируется.

**Отладка**: добавлены лог на вход IDOK и на возврат `PrintDlgExW` (hr/action/hdc/flags) — оставлены как диагностика. Повторные клики «Print...» при открытом системном диалоге корректно игнорируются `in_dialog`.

**Инцидент**: один тестовый экземпляр после закрытия системного диалога остался с disabled главным окном и без окон — WM_CLOSE некому доставить, закрыт `taskkill //F //PID` (мой экземпляр временного файла; вынужденное отступление от «без /F» — грациозного пути не осталось). Остальные экземпляры закрывались штатно, `flo exit: 0`.

**Гейт**: `build.bat Debug` чист под `/W4 /WX`; `test_print_gdi_win32` 44/44; fast 60/60; `gate.bat` 61/61 + perf 3/3. Win11-часть приёмки §8 (окно, навигация, ч/б, Print..., дизайн) закрыта вручную автором; остаются Win7 VM ×2 (ReleaseStatic, XPS), реальные принтеры и `gate.bat release` — по указанию.

## 2026-12-07 — Pull mac-этапа C1–D4: Windows-сборка и гейты

**Что пришло.** `git pull` aad4b93..27e58d9 (macOS): C1 — разрез `brd_edit_state.c` на 7 TU, C2b — `BrdEditKind` и конструкторы `brd_ei_*`, C3 — TTY-жесты на core и удаление win selection codec, D1 — policy-тест `core_layers`, D2 — UBSan и выравнивание `FloHeader`, D3 — soak-тест, D4 — документация; 70 файлов, +11958/−7550. Windows-сборка в этих коммитах не запускалась, Win32-правки были проверены только чтением.

**Блокер, найденный сборкой.** MSVC Debug упал на `_Static_assert` в `brd_doc.h:75` и `brd_history.h:88` (C4430/C2374): заголовки включаются из C++ TU печати (`win_print.cpp`, `win_d2d_print.cpp`), где C11-ключевого слова нет. Добавлен `src/core/brd_assert.h` с `BRD_STATIC_ASSERT` (C → `_Static_assert`, C++ → `static_assert`), оба assert'а переведены на макрос; остальные `_Static_assert` — в C-only файлах, не трогались.

**Сверка семантики C3/C2b.** Core `es_sel_snap_of` побайтово совпадает с удалённым win-кодеком (byte0 flags, byte1 affinity, 11 LE int32 с offset 4) — undo-payload не менялся. `brd_doc_set_paste_eol` принимает NONE/LF/CR/CRLF, win-вызовы с `(void)` безопасны. Rename'ы C1 (`es_*`) коллизий с win-глобалами (`wrap_on`, `scroll_to_rows`, ...) не дали — линковка `bred4.exe` чистая.

**Гейты.** Debug `gate.bat` 63/63 + perf 3/3; `gate.bat release` — Release `/WX`-чист (только vendored C4028), 63/63 + perf 3/3; `build.bat DebugAsan` + `test.bat full Asan` 63/63 (slow stress 19,6 с, известный флейк `sample_minified_h_scroll_frames` не проявился); soak seed 1–4 × 300 итераций и seed 7 × 300 под ASan — зелёные. Windows-счётчики: 66 записей ctest = 63 блокирующих (61 fast + 2 slow) + 3 perf; метки core 36 / win32 22 / policy 5.

**Осталось.** B3 (`_Atomic` под MSVC) в pull не входил; C4 отложен на mac; `bred4.exe` не запускался.

## 2026-12-07 — B3: атомики и потоки печати

**План и аудит.** `docs/notes/plan_b3_atomics_2026-12-07.md`, `audit_plan_b3_atomics_2026-12-07.md`. Проба MSVC 14.51: `<stdatomic.h>` в `/std:c17` падает `C1189 "C atomic support is not enabled"`; с `/experimental:c11atomics` все нужные операции (`_Atomic uint32_t/uint64_t/bool`, `fetch_add`, relaxed) компилируются под `/W4 /WX`. `<threads.h>` (`mtx_t`, `call_once`, `ONCE_FLAG_INIT`) работает без спецфлагов.

**Реализация.** CMake: `/experimental:c11atomics` в MSVC-блоке только для C (genex; в C++ TU не попадает — в build.ninja 480 C-целей с флагом, C++ без него). `g_doc_id` → `_Atomic uint32_t`, `next_doc_id()` = fetch_add+1. Debug-тумблеры/счётчики `brd_lex_vm.c` → `_Atomic`, relaxed. Кэш грамматик `brd_lex_vm_blob.c`: `once_flag`+`mtx_t` из `<threads.h>`; под lock — grammar/free_cache/reset_cache/debug-provider; отказ `mtx_init` деградирует в прежний однопоточный путь. `brd_print.h` — контракт: create читает исходный документ (поток-владелец), use-функции по одной нитке, грамматический кэш потокобезопасен.

**Находка аудита.** `brd_print_page_spans` реально лексит на print-пуле (GDI `job_thread`, WinRT `MakeDocument`), поэтому гонка счётчиков достижима в Debug; lookup грамматик пока идёт только на UI/main (создание раскладки маршалится), значит mutex — hardening под заявленный контракт. `g_walk`-счётчики (`brd_wrap.c`/`brd_grid.c`) оставлены как остаток B3b.

**Тесты.** `test_brd_doc`: `threads.DocIdsUniqueAcrossThreads` (4 потока × 500 документов, уникальность и ненулевые id, пул на поток) и `threads.LexAttachConcurrent` (4 потока × 20 документов, JSON/CPP/BAT/MD, close→join→`brd_lex_vm_debug_reset_cache`); 8 прогонов Debug и 3 Asan без флейков; при `__STDC_NO_THREADS__` — skip.

**Гейты.** Debug `gate.bat` 63/63 + perf 3/3; `build.bat DebugAsan` + `test.bat full Asan` 63/63. Release/ReleaseStatic не запускались (по указанию автора). `bred4.exe` не запускался.

## 2026-12-07 — B3b и TSan-гейт отложены в backlog

**Решение автора.** B3b (атомарность debug-счётчиков `g_walk` в `brd_wrap.c`/`brd_grid.c`) и TSan-гейт (mac clang) после B3 не делаем сейчас. Оба записаны в `docs/PLAN.md` §Backlog, подраздел «Инженерный долг» (07.12), с оценками и триггерами: B3b — первый TSan-прогон или наблюдаемый шум, S; TSan — отдельный `BRED4_TSAN` по образцу UBSan, `build.sh TSan`, прогон `ctest -LE perf` + `threads.*`, S–M; Windows-печать (GDI job thread, WinRT pool) остаётся вне TSan-гейта — у MSVC TSan нет, покрытие там дают атомики B3, контракт `brd_print.h` и код-ревью. Ссылки обновлены в `plan_b3_atomics_2026-12-07.md` §7 и `memo/facts-common.md`.

## 2026-12-07 — Release-гейт, ReleaseStatic и GUI-смоук B3

**Гейты.** `gate.bat release`: Debug 63/63 + perf 3/3, Release 63/63 + perf 3/3, `/WX`-чист (только vendored C4028); `/experimental:c11atomics` в Release предупреждений не даёт. `build.bat ReleaseStatic`: сборка и линковка чистые, smoke `test_core`; `dumpbin /imports` — без VCRUNTIME/UCRT DLL (статический CRT), `WINSPOOL.DRV` на месте.

**GUI-смоук (ReleaseStatic, `BRED4_PRINT_BACKEND=gdi`, Computer Use, с разрешения автора).** Открыт `sample.cpp` (49 строк): подсветка C++ корректна, статус-бар UTF-8/LF; ввод ставит `*` и активирует Undo, Ctrl+Z снимает. Ctrl+F открывает find-попап (AX-дерево полное), но CUA не переносит фокус в layered-поле — ввод ушёл в редактор; откатан Ctrl+Z до чистого состояния (артефакт харнесса, не дефект; ограничение уже в фактах). Ctrl+P → окно «Print»: `of 2`, навигация 1→2 (`>>`/`>|` гаснут, `<<`/`|<` включаются), ч/б-чекбокс принят, окно закрыто. Скриншот owned-попапа снова `invalid_target` — проверка по AX-дереву. Закрытие по PID (`taskkill //PID 8820`, без `/F`), в логе `flo exit: 0 live blocks, 0 bytes` и `=== bred4 exit ===`.

**Состояние файла.** Все правки отменены, title без `*`; образец лежит во временном каталоге и в репозиторий не попадает.

## 2026-12-07 — LS-DYNA и LS-PrePost: план B-тира

**Что изучено.** Приватные образцы `E:\cpp\work\lex_probe1\lsprepost` (`.k`, `.dyn`, `.cfile`, `.msg`, free-format/I10/long-format варианты) и два VS Code-расширения: `osullivryan/vscode-lsdyna` (GPL-3.0; `*`-заголовки, `&param`, `*PARAMETER_EXPRESSION`, под-ключи после `_`) и `Hydrowelder/lsdyna-ls-prepost-cfile-support` (Apache-2.0; `c`-комментарии и `valid_commands.tsv` на ~1064 команды). Грамматики/сниппеты/TSV не вендорим; `ansys/pydyna` (MIT) остаётся источником на будущее.

**Решения.** Только B-тир. Два языка: `lsdyna` (`.k/.dyn/.dyna`) и `lsprepost` (`.cfile`), оба в новой группе `cad` / `CAD & CAE`. `.key`/`.inc` не берём; диагностику `.cfile` не делаем. Комментарии: `$` только в начале строки, `c`/`C` + пробел — только вне deck. Строки — без escape-модели (`\` литерал), без переноса состояния. `Message` + число — вывод, `message` остаётся командой. Синтетические образцы — в `assets/lex/cad/`, оригиналы приватные.

**Документы.** План — `docs/notes/plan_lsdyna_lsprepost_2026-12-07.md`; аудит — `docs/notes/audit_plan_lsdyna_lsprepost_2026-12-07.md`. Аудит закрыл P1: границы `$`, строки без escape, срезы (`EmitCtx.base == 0`), интеграция группы `cad` (`assets/lex/cad/`, `test_asset_paths.h`, `assets/README`, `ARCHITECTURE:201`, `facts-windows:55`). P2: `Message` vs `message`, `c` vs `closewin`, deck-эвристика, CMake/registry/generated tables, счётчики 40→42 и «семь групп»→«восемь», `unsupported_languages`/`all_languages_smoke`. P3: опции `I10=Y`/`LONG=Y`/`%`, под-ключи, `*PARAMETER_EXPRESSION`, `&param` в строке, `Warning`/`Error`, ёмкости 42/64, 11/16 фильтров, 52/58 TTY.

**Статус.** Код не менялся; это план и аудит. Оценка реализации — ~1 рабочий день; гейты — `build.bat Debug`, `test.bat fast/full`, `gate.bat`, `gen_lang_table/gen_lex_tables --check`, `gen_lex_vm --all --check`. Release и запуск `bred4.exe` — только по разрешению.

## 2026-12-07 — LS-DYNA и LS-PrePost: B-тир

**Реестр.** Добавлены `lsdyna` (`.k/.dyn/.dyna`) и `lsprepost` (`.cfile`), группа `cad` / «CAD & CAE» после `Data & Config`; `BrdLang` append-only, счётчики B 42 / A 30 / групп 8. Sniff: `*keyword`, `$# ls-prepost command file`. Синтетические образцы — `assets/lex/cad/sample.k` (free-format) и `sample.cfile`, путь `lex/cad/` добавлен в `test_asset_paths.h`.

**Сканер.** `BRD_LEX_MODE_DECK` + `BRD_LEX_F_CMD`; `LS_DECK = 0x1000`. `$`-комментарий только в начале строки; `c`/`C` + пробел — только вне deck; `*`-строка → KEYWORD, `*END` закрывает deck; первый токен `.cfile` вне deck → FUNCTION, кроме `Message N` (вывод; `message` остаётся командой); `&name` → VARIABLE; числа со знаком/экспонентой и legacy `2.00000-3`; строки без escape-модели, `\` литерал, без переносимого состояния. Срезы: `first = EmitCtx.base == 0`, `LS_DECK` меняется только на целом начале строки.

**Проверки.** `test_brd_lex` **53/53** (новые `lsdyna_deck`, `lsprepost_commands`, `deck_comment_scope`, `deck_slice_start`), `gate.bat` — Debug **63/63** + perf **3/3**; `gen_lang_table.py --check`, `gen_lex_tables.py --check`, `gen_lex_vm.py --all --check` чистые.

**Попутно.** `gen_lex_tables.py --check` вскрыл недетерминированность B-таблицы SystemVerilog: `SV_KEYWORDS` обновлялся из множества `SV_TYPES`; обход заменён на `sorted(SV_TYPES)`, таблица перегенерирована, `--check` стабилен.

**Не сделано.** Диагностика `.cfile` (решили не делать), ручная GUI-приёмка (нужно разрешение на запуск `bred4.exe`), Release-сборка. Коммит реализации — `2d122f2`.

## 2026-12-07 — LS-DYNA/LS-PrePost: цифры внутри идентификаторов

**Находка.** Проверка реального `lspost.cfile` через `bench_lex --dump` показала, что `10` внутри имени `keywordbyi10fmt` красится как `NUMBER`: после команды `save` сканер шёл по строке посимвольно и не потреблял идентификатор целиком.

**Фикс.** `scan_deck` теперь потребляет буквенный/подчёркивающий токен целиком и не ищет числа внутри него; числа остаются отдельными токенами (`save keywordbyi10fmt 0` → `0` в конце — NUMBER). Добавлен тест `deck_ident_numbers`; `test_brd_lex` **54/54**, `gate.bat` — Debug **63/63** + perf **3/3**. Строка статуса плана обновлена. Коммит — `2409e65`.
## 2026-12-07 — LaTeX: план A-тира

**Что изучено.** Грамматика `jlelong/vscode-latex-basics` (MIT, commit `6bab82bd…`): `LaTeX.tmLanguage.json` (197 414 Б) и `TeX.tmLanguage.json` (16 906 Б); `text.tex.latex` включает `text.tex`, вложенные minted/lstlisting подтягивают уже вендоренные Python/Shell/JS/TS/CSS/HTML/XML/YAML. Upstream `package.json`: `.tex/.ltx/.ctx` → LaTeX, `.sty/.cls/.bbx/.cbx` → TeX, `.dtx` → DocTeX, `.bib` → BibTeX.

**Пробы.** A-генератор собрал LaTeX из temp-копии: comp **537 989** / raw **2 375 440**, states 999, rules 22 879, progs 4 338, ins 120 816, 4.1 с; skip: `#arithmetic_dollar` 40 (давний shell-пропуск), `#tags` 2, `begin-no-end` 5. Oracle-скрипт на этой машине снял пробный дамп (VS Code resources в версионной подпапке `661626d0e7`, `BRED4_VSCODE_APP`). Побочный эффект: markdown-грамматика (`markdown.tmLanguage.json:1913`) включает `text.tex.latex`; после вендоринга md-блоб вырастет примерно на 538 КБ comp / 2,37 МБ raw, md-golden не должен измениться (в фикстуре нет ```tex).

**Решения (автор).** Один язык `latex` (display `LaTeX`) на `.tex/.ltx/.ctx/.sty/.cls/.bbx/.cbx`, группа `web` после `md`; только A-тир, B-таблица — минимальный фолбэк (`%`-комментарий, `LANG_PLAIN`). BibTeX/DocTeX и `cpp-grammar-bailout` (523 КБ, C++ в minted) вне v1. Диагностики LaTeX нет. Пары скобок — курированный набор из upstream (`\left`/`\right`, `\langle`, `\lvert`), auto-close с `not_in=comment`; `% !tex`/`\documentclass` — sniff.

**План.** `docs/notes/plan_latex_2026-12-07.md`: реестр/enum/генерация; вендоринг (manifest + third_party); A-блоб + `blob_for` + CMake; B-таблица; синтетический корпус `tests/assets/lex_a/src/corpus/latex.tex` с oracle/golden (стартовые пороги 99/98); тесты реестра, структурный, golden, B-fallback, скобки; перегенерация md-блоба; доки (42→43, A 30→31, B 42→43) и memo. Оценка ≈1,5–2 рабочих дня.

**Статус.** Код не менялся; это план. Следующий шаг — аудит плана, реализация после явного go. Гейты: `build.bat Debug`, `test.bat fast/full`, `gate.bat`, `gen_* --check`; Release и запуск `bred4.exe` — по разрешению.
## 2026-12-07 — LaTeX: аудит плана A-тира

**Проверено.** Реестр/enum (42→43, append-only), `langdefs`/`GROUPS`, B-таблица (`LANG_PLAIN`), A-генератор и `blob_for`, CMake, `make_lex_a_golden`, `test_brd_lex_a*`, `test_brd_lex`, `test_brd_bracket`, фильтры, TTY/Win32-ёмкости, README/ARCHITECTURE/PLAN/REQUIREMENTS/memo, лицензия и pinned manifest. Грамматика `jlelong/vscode-latex-basics` commit `6bab82bd…` (MIT) компилируется: 537 989 comp / 2 375 440 raw; oracle снимается на этой машине.

**P1.** `meta.function.environment.*` через общий `scope_class` маппится в FUNCTION (7); у `list`/`tikz`/`frame`/`general` нет `contentName`, поэтому тело `itemize` и т.п. красилось бы жёлтым `#DCDCAA`. Фикс — ранний возврат 0 для `meta.function.environment` в двух копиях `scope_class` (`gen_lex_vm.py`, `make_lex_a_golden.py`); других грамматик scope нет. Нужен прямой A-тест «plain в itemize == 0», `gen_lex_vm --all --check` и `make_lex_a_golden --check`.

**P2.** Модель §5 плана уточнена по oracle: `\begin`/`\end` — `support.function.be` (7), не KEYWORD; `\cite`/`\ref` — `keyword.control` (3); `\frac` — CONST (5); `\left(` — PUNCT (9). Оценка md-блоба исправлена: фактическая Δ при встраивании LaTeX — **69 703 comp / 392 848 raw** (md 1 658 373/7 430 816 → 1 728 076/7 823 664), `fence=4/248` не меняется; прежняя оценка 538 КБ/2,37 МБ относилась к standalone-блоку LaTeX. В доки добавлены `memo/facts-common:30` (31 язык, ~4,5 МиБ), `ARCHITECTURE:1002`, `PLAN:440`, `REQUIREMENTS:64`, `lex_a/README` (oracle 35→36). В гейты добавлены `make_lex_a_golden.py --check` и `bench_lex --profile` (perf, не гейт). Манифест — только с pinned commit; sha256: LaTeX `7221ab8d…`, TeX `4d42253b…`, config `84349263…`, LICENSE `62b9b932…`.

**Правки плана.** `docs/notes/plan_latex_2026-12-07.md` §2 (`%!tex`), §3.1 (исключение окружений), §5 (классы), §6 (md Δ), §7 (прямой тест, perf), §8 (счётчики/доки), §9 (гейты), §10 (ограничения), §13 (статус). Аудит — `docs/notes/audit_plan_latex_2026-12-07.md`.

**Статус.** Код не менялся; это аудит. Реализация — после явного go. Гейты: `build.bat Debug`, `test.bat fast/full`, `gate.bat`, `gen_lang_table/gen_lex_tables/gen_lex_vm/make_lex_a_golden --check`; Release и запуск `bred4.exe` — по разрешению.
## 2026-12-07 — Pull с mac: статус fallible-pool, win-гейт и утечка тестов

**Pull.** `0de9a48..68aed31` (fast-forward): только документация — §10 «Статус выполнения» в `docs/notes/plan_fallible_pool_2026-12-07.md` и уточнённая строка «Осталось» в `memo/log-macos.md`; кода в коммите нет.

**Сверка статуса с кодом.** `brd_gap_reserve`, `doc_lines_reserve`/`doc_lines_shrink`, `BrdHistPlan`/`brd_history_prepare_plan` с `begin_group`, `brd_doc_begin_group*` на месте; `brd_gap_insert_bytes` — capacity-only (`brd_oom_report("api", …)` + `abort()` при недоборе), `lines_resize` остался только в комментариях тестов; `brd_doc_new`/`brd_doc_from_file` используют `flo_try_alloc` с очисткой. Заявленные в §10 mac-гарантии по коду подтверждаются.

**Win-гейт.** `build.bat Debug` под `/WX` чисто (только vendored C4028 в `tests/ubench.h`); `gate.bat` — Debug **63/63** + perf **3/3**; `test_brd_doc` 141, `test_brd_gap` 22, `test_brd_history` 49, `test_brd_search` 47. Release и DebugAsan не запускались (нет указания).

**Найденная утечка (test-only).** Первый полный прогон `test_brd_doc` давал дамп на 765 блоков CRT: хелпер `fresh_doc` в `tests/test_brd_doc.c` создавал `BrdFile` и не закрывал его после `brd_doc_close`; 10 OOM-тестов (`Oom*`/`PoolOom*`) давали по 3 блока на файл (структура 48 Б, `line_index` 3072 Б, текст). Исправлено: `fresh_doc` возвращает `FreshDoc {doc,file}`, новый `fresh_doc_close` закрывает doc, затем файл; все ранние выходы трёх sweep-хелперов переведены на него. После правки `test_brd_doc` 141/141 без дампа, повторный `gate.bat` — Debug 63/63 + perf 3/3.
## 2026-12-07 — LaTeX: A-тир (реализация)

**Вендоринг.** `tools/grammars/latex/`: `LaTeX.tmLanguage.json` (197 414 Б), `TeX.tmLanguage.json` (16 906 Б), `language-configuration.json` (3 360 Б), `LICENSE.txt`; источник — `jlelong/vscode-latex-basics` commit `6bab82bd…`, MIT. Манифест (`external`) и `docs/third_party.md` обновлены, sha256 записаны.

**Реестр/B.** `tools/langdefs.py`: `latex` на `.tex/.ltx/.ctx/.sty/.cls/.bbx/.cbx`, группа `web` после `md`, `head` `\documentclass`/`\usepackage`/`\begin{document}`/`\Provides*`/`\NeedsTeXFormat`/`% !tex`/`%!tex`; скобки — курированный набор upstream (`\left`/`\right`, `\langle`, `\lvert`); auto-close с `not_in=comment`. `BRD_LANG_LATEX` добавлен в `brd_lang.h`; `brd_lang_table` перегенерирован. B-таблица — `LANG_PLAIN` с `%`-комментарием (`lexdefs.py`, `gen_lex_tables.py`), реестр/заголовок перегенерированы. B-таблиц 42 → 43, языков 43, группа web 5.

**A-тир.** `gen_lex_vm.py`: `LANGS` + `scope_class` ранний 0 для `meta.function.environment` (иначе тело `itemize`/`tikz` красилось FUNCTION); та же правка в `make_lex_a_golden.py`. Блоб `brd_lex_vm_blob_latex.c`: **537 967 comp / 2 375 440 raw**, 999 states, 22 879 rules, attach ~10.6 мс, lex-память 4.3 МБ. md-блоб перегенерирован с LaTeX: **1 726 939 / 7 816 832** (Δ 68 566 / 386 016), `fence=4/248` не изменился, существующие `.gold` не изменились. CMake/`blob_for`/`brd_lex_vm_blob.c` обновлены.

**Тесты.** Реестр (`lang_from_path`, display `LaTeX`, sniff `% !TEX`/`%!TEX`, smoke), `latex_b_tier` на мега-строке, структурный `lex_a_tables.latex`, `lex_a_flat.latex_environment_body_plain`, скобки `\left(`/`\right)`, golden `latex` (корпус `tests/assets/lex_a/src/corpus/latex.tex`, oracle снят VS Code, `.gold` 61 строка). Golden: **agree 99.71%, class 98.1%** (порог 99/98), `test_brd_lex_a` **69/69**.

**Образцы/доки.** `assets/lex/web/sample.tex`; `assets/README`, `tests/assets/lex_a/README` (oracle 35→36), README/README_RU (42→43), ARCHITECTURE (§12.1/§12.5/§12.7), PLAN M7.6, REQUIREMENTS, memo facts-common (31 язык, ~4.5 МиБ).

**Гейт.** `gate.bat` — Debug **63/63** + perf **3/3**; `gen_lang_table`, `gen_lex_tables`, `gen_lex_vm --all`, `make_lex_a_golden` — `--check` чистые. Perf `bench_lex --profile` 1 МБ `.tex` — 273.55 мс (worst row 1.61 мс); `--attach latex 1` — scan 406.5 мс. Release, ручная GUI-приёмка и `bred4.exe` не запускались.
## 2026-12-07 — Gate после mac-интеграции: LaTeX, trim+retry, тосты

**Pull.** `8aa630d..4fecec2` (fast-forward): LaTeX A-тир (`697c782`), trim+retry prepare (`f989fc2`), сдвиг TTY-меню (`cebf065`), план/аудит/реализация тостов при отказе правок (`f35cfad`, `4fecec2`); mac-лог ужат в `archive/memo-log-macos-2026-12-07b.md`.

**Win-гейт.** `build.bat Debug` под `/WX` чисто (только vendored C4028 в `tests/ubench.h`); `gate.bat` — Debug **64/64** + perf **3/3** (новая запись `test_brd_oom`). Счётчики: `test_brd_doc` 144 (на mac 143 — платформенное расхождение), `test_edit_win32` 347 (+11 `EditOomToast.*`), `test_brd_oom` 4, `test_brd_gap` 22, `test_brd_history` 49, `test_brd_search` 47.

**Утечки.** Дампов CRT нет: отдельно прогнаны `test_brd_doc`, `test_brd_oom`, `test_edit_win32`; `test_tty_app` на Windows не собирается. Release и DebugAsan не запускались (нет указания).
## 2026-12-07 — Release и DebugAsan после mac-интеграции

**Release.** `gate.bat release` (по указанию автора): Debug-гейт 64/64 + perf 3/3; Release-сборка под `/WX` чисто (только vendored C4028 в `tests/ubench.h`); Release-набор **64/64** + perf **3/3**.

**DebugAsan.** `build.bat DebugAsan` — 474 цели; `test.bat full Asan` — **64/64**, ошибок `AddressSanitizer` нет, известный флейк `sample_minified_h_scroll_frames` не проявился. ReleaseStatic/DebugStatic и запуск `bred4.exe` не выполнялись.
## 2026-12-07 — GUI-приёмка: LaTeX A-тир и негатив по тостам

**Сценарий.** Debug `build/bred4.exe assets/lex/web/sample.tex` (по разрешению автора), Computer Use. Открылся файл, заголовок `sample.tex - Bred4 0.2.1`; подсветка LaTeX видна: зелёные комментарии, синие `\documentclass`/`\usepackage`/`\begin`/`\section`, математика, `\frac`.

**Проверено.** Auto-детект: Alt+Enter → вкладка `Current type: .tex @ LaTeX`. Ручной путь View → Syntax → Web & Markup → LaTeX (навигация F10/стрелками) — статусбар `Syntax: LaTeX`. Скобки: каретка у `\left(` (Ln 12, Col 43) подсвечивает пару `\left(...\right)`, при отходе на два символа подсветка снимается. Правка: ввод `X` → `*` в заголовке, Undo/Save активны, тоста нет; Ctrl+Z вернул baseline (`*` исчез, Undo/Save disabled, Redo активен), тоста нет.

**Выход.** `taskkill //PID` (WM_CLOSE): `flo exit: 0 live blocks, 0 bytes`, `=== bred4 exit ===`; новых ERR/OOM в `build/bred4_dbg.log` нет. `sample.tex` не изменён (undo без save). Тост при реальном отказе правки в GUI не проверить (нужен OOM/лимит документа) — покрыт `EditOomToast.*` и core-тестами; split/print/find не гонялись — вне изменений этапа.
## 2026-12-07 — Диагностика ручных файлов: план (BAT/CMD первым)

**Критерий.** Приоритет — файлы, которые открывают и правят вручную без внешних инструментов: BAT/CMD, Registry, INI/серверные конфиги, CMake/Docker/Makefile, затем notes/markup. Только структурные проверки в core; без линтеров, сети и AI.

**D1 — BAT/CMD.** Проверки: незакрытый `(`/лишний `)`, `else` без `)`, `for` без `do`, `for %i` вместо `%%i`, `if` без команды, `goto`/`call :label` на несуществующую метку. Парсер: `REM`/`::`, `@`, кавычки, `^`-продолжение, `%...%`/`!...!` как непрозрачные токены; блочные скобки только после `if`/`else`/`do`/в позиции команды — `echo (a)` не ломает стек. Метки разрешаются в `eof` повторным проходом (`BRD_DIAG_SPAN_EOF`), без хранения набора в чекпоинте; блочное состояние маленькое и сериализуется. `goto :eof` и динамические `%target%` не проверяются. Warnings не эмитим: `BRD_DIAG_SEV_WARN` сейчас не отрисовывается иначе.

**Очереди.** D2 Registry; D3 nginx/Apache + INI/SSH; D4 CMake/Dockerfile/Makefile; D5 YAML (табы/flow), Markdown (fence), LaTeX (`\begin/\end`, математика). Оценка D1 — 1,5–2 дня; весь список — ~11–14 дней.

**Архитектура.** Попутно вынести `BrdLang → BrdDiagLang` в core (`brd_diag_lang_for`), сейчас мэппинг дублирован в win/mac/tty; общий block-stack helper — после D1.

**План.** `docs/notes/plan_diag_manual_2026-12-07.md`: D1 подробно (коды, парсер, тесты `bat_*`, acceptance `invalid_tokens.bat`), D2–D5 очередями, гейты. Код не менялся; следующий шаг — аудит, затем реализация D1 после явного go.
## 2026-12-07 — Диагностика BAT/CMD и Registry (D1/D2)

**Аудит.** `docs/notes/audit_plan_diag_manual_2026-12-07.md`: F1 (закрывающая `)` перед `&`/`&&`/`||`/`|` в строке с opener — иначе ложный unclosed на `if ... (echo a) & echo b`), F2/F3 (`dword:` 1–8 hex, `hex(N)` 0..f в т.ч. `hex(b)`, `[-HKEY...]`), F4 (переполнение BAT-стека), F5 (`brd_diag_lang_for` в core), F6 (EOF-проход меток с `emit`/cap), F7 (заголовок `.reg` — ошибка после ведущих комментариев). F1–F7 внесены в план.

**D1 — BAT/CMD.** `src/core/diag/brd_diag_bat.c`: строчный парсер (`REM`/`::`, `@`, кавычки, `%`/`!` как непрозрачные слова, `^`), локальный стек скобок с block/arg, глобальный стек блоков в состоянии (чекпоинт). Проверки: unclosed/stray block, `else` без `)`, `for` без `do`, `for %i`, `if` без команды (`exist/defined/errorlevel` формы), `goto`/`call :label` по меткам через EOF-проход (`BRD_DIAG_SPAN_EOF`, cap 512 меток). Строка с `^` в конце пропускается — логическое склеивание не делаем (ограничение v1).

**D2 — Registry.** `src/core/diag/brd_diag_reg.c`: заголовок `Windows Registry Editor Version 5.00`/`REGEDIT4` (после пустых/`;`), секции `[...]`, `name=value`/`@=`, строки с `\"`/`\\`, `dword:` 1–8 hex, `hex:`/`hex(N):` пары байт, `-`, `\`-продолжение; unclosed string/section, continuation EOF. Корень секции не валидируется (осознанно).

**Интеграция.** `BrdDiagLang` +8 кодов BAT/REG, `impl_for`, сообщения, `brd_diag_lang_for` в core; win/tty/mac используют core-мэппинг (убрано тройное дублирование). CMake: два новых файла. `BrdDiag` не менялся.

**Тесты/гейт.** `test_brd_diag` **93/93** (bat_valid/blocks/else_for/if/labels/incremental/budget, reg_valid/header/values/continuation/budget), `test_session_win32` `.bat/.reg` — 37/37; acceptance `valid.bat`/`invalid_tokens.bat`, `valid.reg`/`invalid_tokens.reg` + README. `gate.bat` — **64/64** + perf **3/3**; `core_layers`/`hermetic` зелёные. Подсветка и golden не менялись.

**Ограничения.** BAT: `^`-продолжение строк не склеивается (такая строка не диагностируется), закрывающая `)` после команды в многострочном блоке (`echo a)`) не ловится; динамические `goto %x%` пропускаются. REG: семантика путей/типов и root не проверяются, `hex(N)` принимает 0..f. Warnings не эмитим — `BRD_DIAG_SEV_WARN` нигде не отрисовывается. Release и ручная GUI-приёмка не запускались.
## 2026-12-07 — Диагностика конфигов (D3)

**Реализовано.** `brd_diag_ini.c` (INI, Samba, systemd, editorconfig/gitconfig): секции `[...]`, `key=value`, кавычки, `\`-продолжение, EOF-продолжение. `brd_diag_nginx.c`: потоковый токен-парсер — баланс `{}`, кавычки, `#`-комментарии, директива без `;` перед `}` или в EOF. `brd_diag_apache.c`: стек `<VirtualHost>`/`<Directory>`/`<IfModule>` по началу строки, mismatch/stray/unclosed. `brd_diag_ssh.c`: `Host`/`Match` без шаблона и незакрытая двойная кавычка. Плюс `BRD_DIAG_INI/NGINX/APACHE/SSH`, 13 кодов/сообщений, `impl_for` и core-мэппинг (`INI/SAMBA/SYSTEMD`, `NGINX`, `APACHE`, `SSH`), CMake. Платформенные правки не нужны — мэппинг уже в core.

**Тесты.** `test_brd_diag`: **97/97** (ini/nginx/apache/ssh valid+errors, `diag.lang_mapping`); acceptance `invalid_tokens.ini` и `invalid_tokens.service` с ожидаемыми ошибками в `acceptance_assets`. `gate.bat`: 64/64 + perf 3/3; первый прогон дал известный флейк `sample_minified_thumb_jump_cpu_cost` (206 мс), повторный gate чистый, D3 на рендер не влияет.

**Ограничения.** INI: только `=`, без проверки имён ключей/дубликатов; продолжение `\` трактуется как systemd-стиль. nginx: `#` внутри `$var`/`${...}` не поддержан; строки могут переноситься через строки, ошибка — только в EOF. Apache: теги только с начала строки, многострочные теги не разбираются. SSH: без таблицы ключей. Warnings не эмитим.
## 2026-12-07 — D3: acceptance для nginx/Apache/SSH

Добавлены `assets/acceptance/diag_configs/nginx/nginx.conf`, `apache/httpd.conf`, `ssh/sshd_config` с каноническими именами — язык выбирается автоматически по basename. Файлы содержат по 2–3 ошибки (nginx: `;`/лишняя `}`/кавычка; Apache: stray/unclosed tag; SSH: пустые `Host`/`Match`, кавычка), проверяются в `test_brd_diag::acceptance_assets`. `test_brd_diag` теперь **98/98** (плюс `diag.lang_mapping`); `diag_configs/README.md` и `assets/acceptance/README.md` описывают ожидаемые ошибки.
## 2026-12-07 — Диагностика build-файлов (D4)

**Реализовано.** `brd_diag_cmake.c`: скобки команд, кавычки, bracket-args `[=[...]=]`, комментарии `#[[...]]`, блоки `if/foreach/while/function/macro/block` (case-insensitive) с unexpected/mismatched end. `brd_diag_docker.c`: известные инструкции, `FROM`-порядок/наличие, JSON-форма `RUN/CMD/ENTRYPOINT/VOLUME/SHELL` через `brd_json_dom`, `\`-продолжение, heredoc (`<<EOF`, `<<-EOF`, кавычки) с пропуском тела. `brd_diag_make.c`: `ifeq/ifneq/ifdef/ifndef` ↔ `endif`, `define`/`endef`, `else`, `$(...)`/`${...}`; recipe-строки (tab) не разбираются. Плюс `BRD_DIAG_CMAKE/DOCKER/MAKE`, 20 кодов/сообщений, `impl_for`, core-мэппинг, CMake.

**Тесты/гейт.** `test_brd_diag` **102/102** (cmake valid/blocks/syntax/bracket, docker valid/JSON/heredoc/continuation/from, make valid/conditional/variable), acceptance `invalid_tokens.cmake`, `diag_build/Dockerfile`, `invalid_tokens.mk`. `gate.bat` — **64/64** + perf **3/3**.

**Ограничения.** CMake: bracket open/close через границу чанка не распознаётся; block-команды только в позиции команды. Docker: один активный heredoc, `# escape=` не учитывается; JSON проверяется только для instruction-форм, начинающихся с `[`. Make: продолжение строк пропускается, recipe-тело не проверяется, `define`-тело не сканируется на переменные. Warnings не эмитим.
## 2026-12-07 — Диагностика YAML/Markdown/LaTeX (D5)

**Реализовано.** `brd_diag_yaml.c`: табы в ведущем отступе, flow `[]/{}` с учётом вложенности, кавычки на value-позиции/в flow, block scalars `|`/`>` пропускаются до дедента. `brd_diag_md.c`: незакрытый code fence (```` ``` ````/`~~~`, до 3 ведущих пробелов, закрытие не короче открытия). `brd_diag_latex.c`: стек окружений `\begin/\end`, баланс `{}`, математика `$...$`/`$$...$$`/`\(...\)`/`\[...\]`, пропуск `%`-комментариев, `\verb`/`\verb*` и verbatim-like окружений (`verbatim`, `Verbatim`, `lstlisting`, `minted`, `alltt`, `comment`, `filecontents`). Плюс `BRD_DIAG_YAML/MD/LATEX`, 12 кодов/сообщений, `impl_for`, core-мэппинг, CMake.

**Тесты/гейт.** `test_brd_diag` **105/105** (yaml valid/tab/flow/mismatch/quote, md fence, latex valid/env/syntax/verbatim), acceptance `invalid_tokens.yaml`, `invalid_tokens.md`, `invalid_tokens.tex`. `gate.bat` — Debug **64/64** + perf **4/4**.

**Ограничения.** YAML: block scalar определяется эвристически, duplicate keys/indent-depth не проверяются; flow/quote распознаются в value-позиции. Markdown: fence только на верхнем уровне (blockquote/list fences не ловятся). LaTeX: env-имена обрезаются до 31 байта, `\lstinline` не пропускается, `\left/\right` не парсятся. Warnings не эмитим.
## 2026-12-08 — Приёмка Windows: cap + chunked store истории

**База.** `88b9665` (`fa145c6` cap, `064453e` чанки), дерево чистое. `build.bat Debug` — OK; `test.bat fast` — **62/62**; `gate.bat` — Debug **64/64** + perf **4/4**, `/WX`-чисто. Кейс `EditOomToast.HistoryCapShowsTheHistoryText` отдельным прогоном — PASS (cap=0, точный текст тоста).

**Память первого чанка (§2.2).** Одноразовая проба в `%TEMP%`: `calloc(1, 819200)` и `HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 819200)` дают **+804 КиБ** private и **+804 КиБ** working set, то есть чанк обнуляется и коммитится сразу. Вывод: `HIST_CHUNK_OPS` 4096 = ~800 КиБ на окно с историей; по правилу брифа — 1024–2048 (204,8/409,6 КиБ). Код не менялся (Windows только принимает, §3 пауза); правка константы — на mac.

**Перф (§2.3).** `DocPerf.HistoryCapEditCost` в Debug: shallow **0.0015 мс**, at cap **0.0022 мс** — стоимость не зависит от глубины истории; perf-набор 4/4 (`until-pass:3`).

**Целостность и GUI (§2.4).** `test_brd_history`/`test_brd_doc` зелёные, прямых `h->ops`/`h->capacity` в тестах нет. GUI-смоук Debug на `sample.tex`: ввод `abc` → undo → redo → undo (история на чанках), заголовок вернулся в clean; закрытие по PID — `flo exit: 0 live blocks, 0 bytes`, `=== bred4 exit ===`; новых ERR/OOM нет, файл не изменён.

**Итог.** Блокеров нет. Рекомендация: `HIST_CHUNK_OPS` 1024–2048. Release и тег не трогались; пауза до указаний.
## 2026-12-08 — Гейты после pull: abort-диалоги и граница чанков истории

**Pull.** `bcd84cf..2ad25e5`: `HIST_CHUNK_OPS` 4096→1024, cap chunk store, новые `test_flo_pool_silent`/`test_flo_abort` + `check_flo_abort`, wrap/deriv budget (проба и handoff), планы/аудиты release-OOM, диагностики Batch/Registry/config/nginx/Apache/SSH/CMake/Dockerfile/Makefile/YAML/MD/LaTeX.

**Найдено 1: WER-диалоги на abort-тестах.** Новые ctest `test_flo_abort_double_free`/`foreign_handle` намеренно зовут `abort()`; CRT с `_CALL_REPORTFAULT` показывал два модальных окна «app crash — abort» (пришлось закрывать вручную). Фикс в `tests/test_flo_abort.c`: под `_WIN32` — `_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT)`; кейсы проходят за 0.04/0.02 с, сообщение «FloPool invariant:» в stderr сохраняется, checker доволен.

**Найдено 2: abort на границе чанка.** `test_monkey_split_win32` (seed `0x5EED51E5`) падал `abort()` в `hist_push_commit` при `pos=1024`: prepared-план из двух пушей — первый пуш новой записью заполнял чанк, и `hist_release_tail` в конце пуша освобождал только что зарезервированный второй чанк; второй пуш видел `pos >= capacity` (`push_plan.unreserved`). С `HIST_CHUNK_OPS=4096` баг был латентен — тест не доходил до границы. Фикс: в подготовленных путях `hist_release_tail` не зовётся (guard `!prep` в обеих ветках), один раз — в конце `brd_history_push_plan`. Регресс — `PreparedPlanKeepsReservedBoundaryChunk` (`test_brd_history` 55).

**Гейты.** `build.bat Debug` под `/WX` чисто; `test.bat fast` — **65/65**; `gate.bat` — Debug **67/67** + perf **4/4**. Счётчики: `test_brd_doc` 148, `test_brd_history` 55, `test_monkey_split_win32` PASS (без утечек). Release и DebugAsan не запускались (нет указания).
## 2026-12-08 — Release и DebugAsan после фиксов истории

**Release.** `gate.bat release` (по указанию автора): Debug-гейт **67/67** + perf **4/4**; Release-сборка под `/WX` чисто (только vendored C4028 в `tests/ubench.h`); Release-тесты **67/67** + perf **4/4**.

**DebugAsan.** `build.bat DebugAsan` — сборка чистая; `test.bat full Asan` — **67/67**, ошибок `AddressSanitizer` нет, известный флейк `sample_minified_h_scroll_frames` не проявился. ReleaseStatic/DebugStatic и запуск `bred4.exe` не выполнялись.
## 2026-12-08 — ReleaseStatic собран

**Сборка.** `build.bat ReleaseStatic` (по указанию автора): 507 целей, smoke прошёл; `build/ReleaseStatic/bred4.exe` — 6,25 МиБ. Тесты и импорт-аудит не запускались, `bred4.exe` не открывался.
