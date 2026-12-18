## 2026-12-18 — статья: техническая вычитка

**Терминология:** word wrap → перенос по словам, h-scroll/скролл → горизонтальная прокрутка, dark mode → тёмная тема, spooler → спулер, flyout → системная панель печати, quiet-window → пауза 120 мс, row cache → кэш строк, golden-эталоны/образ → эталонные результаты/образ, differencing → дифференциальные диски, dirty/read-only/harness/per-project/broker/vendored/job/device pixels/temp/rename/query → русские аналоги; код-комментарии в статье — на английском. **Структура:** разбит длинный абзац про Bred3/UTF-8; разведены VM грамматик и Hyper-V VM; исправлено согласование системных диалогов и точность Encoding/EOL/BOM (Open vs Save); «уже собран» вместо «только что»; убран «фича». **Осталось:** кат после сравнения Bred3/bred4, обложка, схема архитектуры.
## 2026-12-18 — статья: WinAPI-боль и C++-обёртки

**Переписан абзац о смерти Bred3:** вместо «стоимости контекста» — 80–150 строк на пустое окно, `WNDCLASSEX`/`RegisterClassEx`/`CreateWindowEx`/цикл сообщений, ручные `ReleaseDC`/`DeleteObject` и GDI-хендлы, буферы в два шага, `BUTTON`/`EDIT` через `CreateWindowEx` и `SendMessage`; вступление раздела — «одна техническая, вторая личная». **C++:** `unique_ptr` с кастомным делитером заменён на умные указатели/шаблоны/исключения.
## 2026-12-18 — статья: интро, термины подсветки, мелочи

**Интро:** Bred3 — текстовый редактор, первый большой пет-проект для изучения C++; Colorer без версии. **Подсветка:** глава «Синтаксическая подсветка», объяснены TextMate (формат грамматик VS Code и других редакторов) и Oniguruma (regex-библиотека), подчёркнуто, что в bred4 это встроенная подсистема, а не сторонняя библиотека; подпись скриншота синхронизирована. **Мелочи:** «Плюс хрупкость» → «Вдобавок — хрупкость»; Sandbox — «досадное ограничение Windows».
## 2026-12-18 — статья: метка ката

**В `article.md` добавлен нейтральный HTML-комментарий в точке ката** — после абзаца «В 2026-м...», перед «Почему Bred3 умер»; при публикации заменить кнопкой «Кат» Habr. Исходник остаётся без Habr-разметки; в ленте остаются заголовок, Bred3 1.1.8, сравнение и абзац про возвращение.
## 2026-12-18 — Win7 VM ×2: приёмка печати GDI закрыта (стенд, лог, fallback символов)

**Golden и стенд.** `golden-win7-sp1-x64` после maintenance-ретеста: автовход холодного старта/ребута, 1024×768, DPI 96, тема Basic (DWM off), `Microsoft XPS Document Writer` default (порт `XPSPort:`, max copies 1), XPS Viewer `xpsrchvw.exe` открывает .xps, WMF 5.1, сеть изолирована. Хост: `prep_host.ps1` (elevated) перевёл WinRM в Automatic, `TrustedHosts=192.168.88.2`, Win7Lab `.1`. Стенд `tools/accept_win7`: `run-acceptance.ps1` (preflight, lock `accept_vm/vm-lock.ps1`, differencing-клон Gen1 + legacy `Lab NIC`, `-Wait` до `console ciadmin Active` ~140 с, push/assets, `driver.cfg`), `vm-clone.ps1`, `win7-common.ps1` (WinRM, chunked base64 xfer с sha256, `Invoke-Win7Interactive` — `schtasks /IT` + скрытый VBS + маркер/лог в `results\_tasks\<run>`), `guest/{ui,printer,cli_matrix,driver,viewer}.ps1`, `gen_fixtures.py`, `xps_inspect.py` (OPC-разбор XPS + DEVMODE из Job_PT `PageDevmodeSnapshot`), `verify_run.py` (125 проверок), README. Особенности: WinRM = session 0 (UI только session 1, реальный SendInput/CopyFromScreen, без WAD/UIA), `PrintDlgExW` детей по ID (1056 All, 1152 range, 1153 copies, 1 Print/2 Cancel), окно печати IDD_PRINT (2181 preview, 2183 page, 2184 «of N», 2186/2187 флажки, 2194/2195 margins, IDOK 1 меняет «Print...»↔«Cancel»), `XPSPort:` без `--out` даёт «Save the file as» (Edit 1001, «&Save» id 1). Грабли: драйвер XPS Writer на копии >1 показывает message box «This printer cannot support this many copies… maximum of 1» и сбрасывает copies в 1.

**Приёмка A/B — PASS 125/125.** Run A (`auto` → Win7 сам выбрал GDI) и Run B (`BRED4_PRINT_BACKEND=gdi`), свежие клоны; бинарь ReleaseStatic 6 639 104 Б (SHA256 `7B6A712D…`). CLI 14 кейсов (A4 3 стр. 793.76×1122.56, Letter 4 стр. 816×1056, landscape 5 стр. swapped, range 2-3 → футеры `2 / 3`,`3 / 3`, no page numbers, margins 0 → `insets 0x0, text area 4961x7016`, syntax color 107 не-серых заливок / mono 0, emoji non-BMP=0 и U+25A1=12, diacritics `é/à/î/õ/ü` и `⚠`=2 без VS16, mono-default → color=1 в тикете при цвете в XPS, copies2 → ticket copies=2 при одном документе). GUI 43 проверки: окно печати и навигация, флажки реальными кликами + `settings.ini`, `PrintDlgExW` cancel/range/copies-limit, Save-диалог, 1000 стр., отмена. XPS Viewer: 9 файлов открыты, скриншоты стр. 1 (emoji → квадратики, diacritics → `⚠` треугольниками, color/syntax, landscape, range, long). 1000 стр.: 3.13/3.08 с (13 сэмплов/250 мс), 1000 стр., 1 775 048/1 774 797 Б, WS 49.4–59.0/50.0–57.6 МБ, Private 24.2–33.3/26.4–32.0, handles 312–324/313–337, GDI 159–168/157–173, USER 83–99/83–107, spool 1832 Б→0. Отмена: `printed=531` (A) / `537` (B) `result=canceled`, окно живо, файла нет. `flo exit: 0` у 14 CLI-процессов и обоих GUI-приложений, без CRASH.

**Код и тесты.** GDI-лог: `print: gdi: font %ls` в setup; `print: gdi: job pages A-B printed=K result=done|canceled|failed boxes=N font=%ls` (direct и window, счётчик страниц `job_paint`/`direct_paint_thunk`), `win_print_gdi_job_result_name`; счётчик `emoji_boxes` через `win_gdi_sanitize_ex` + `win_gdi_canvas_emoji_boxes`. **Fallback символов:** Consolas Win7 (и Win11) не содержит U+26A0 — без правки был `.notdef`; canvas после санитайза проверяет `GetGlyphIndicesW` по рану и кластеры с отсутствующим глифом рисует `Segoe UI Symbol` (затем `Segoe UI Emoji`) с сохранением сетки через lpDx (non-BMP по-прежнему `□`). Тесты: `CountsOnlyReplacedNonBmpClusters`, `counts_emoji_boxes_drawn`, `missing_symbol_uses_the_fallback_face` (skip, если нет fallback-шрифта); `test_print_gdi_win32` 60/60; Windows gate **76/76 + perf 6/6**.

**Ограничения/наблюдения.** XPS Writer: max copies=1 — copies/collate остаётся на реальный принтер (тестер); `dmColor=mono` в дефолте приложение не превращает в ч/б (MXDC тоже), конверсия — драйвер принтера. `PD_RETURNDEFAULT hr=0x80070057` WRN в логе — штатный фолбэк по имени. TZ гость UTC+3 / хост UTC+4 (UTC синхронен); тема Basic. Отчёт `docs/notes/acceptance_win7_print_2026-12-18.md`; артефакты `C:\HyperV\Win7\projects\bred4print\results\{A,B}-20261218`; golden Off/readonly не изменён, клоны и dev-клон удалены.
## 2026-12-18 — статья: схема архитектуры

**Сделана `fig-03-architecture.png`** (760×560; исходник `images/src/fig-03-architecture.html`): ядро C17, C-интерфейсы, Win32/macOS/TTY, тесты 76 ctest. **Кадры перенумерованы по порядку появления:** архитектура — fig-03, minified — fig-04, C-файл — fig-05. Схема вставлена в раздел «Архитектура…» после абзаца про границы.
## 2026-12-18 — статья: скриншот Open с предпросмотром

**Снят legacy Open** (819×456 → 760×423) в VM: `sample.c` выбран в списке, справа `Bred4EditCtrl` с подсветкой, внизу Encoding/Auto-detect. Кадры перенумерованы: Open — fig-05, C-файл — fig-06. Вставлен в главу Open/Save после описания шаблона.
## 2026-12-18 — статья: обложка (два варианта)

**Сделаны две обложки 1600×900:** `cover-grid.png` (тёмная сетка клеток, ASCII/CJK/emoji, слот на две клетки) и `cover-2015-2026.png` (светлый Bred3 2015 с «плывущими» колонками, тёмный bred4 2026 с выровненными). Исходники — `images/src/cover-grid.html`, `cover-2015-2026.html`. Рекомендация — `cover-2015-2026`. **Аудит design-скилла не запустился** (нет Playwright); кадры отрендерены Edge и проверены глазами.
## 2026-12-18 — статья: Win7-прогон, WinAPI, финальная обложка

**Текст:** «писал на Win32, без MFC» → «делал на чистом WinAPI, без ATL или MFC»; «насос сообщений» → «цикл обработки сообщений». **Win7:** прогон в Win7 VM завершён успешно; в статье «приёмка прошла» заменена на «прогон завершён успешно» (рендер, Hyper-V), пункт в открытых проблемах убран. **Обложка:** выбран `cover-2015-2026.png`, финальный `cover.png` (1600×900); `cover-grid.png` — альтернатива.
## 2026-12-18 — статья: убран форвард-референс про стенд

**Удалён абзац** «Win7-образ для приёмки... ниже про стенд» перед `WM_QUERYENDSESSION`: статус Win7 уже есть в главе про Hyper-V, а отсылка «ниже про стенд» вела не туда.
## 2026-12-18 — статья: убраны имена проб

**В главе про рендер `d2d_two_lines`, `d2d_two_lines1`, `d2d_two_lines2` заменены на «первый/второй/третий эксперимент»; техническое содержание не менялось.
## 2026-12-18 — статья: причина «качество»

**Абзац переписан:** «по сути её писал новичок, и архитектурных изъянов там хватало»; «возвращаться к нему не хочется. Всё хотелось переделать, но на это не было времени»; убрано «рационального объяснения нет».
## 2026-12-18 — статья: интро-завязка

**Первый абзац интро сокращён до завязки** («сначала не хватало времени, потом — желания»); перечень шаблонного кода и «первая большая программа по учебникам» убраны из интро — причины остаются только в разделе «Почему Bred3 умер».
## 2026-12-18 — статья: границы, третья проба, глава Win7

**Архитектура:** `InvalidateRect`/`HWND` в модели — локально быстрее, но теряется переносимость и тестируемость. **Рендер:** у третьей пробы убран хвост «уже в 2026-м» → «оживили после небольшого перерыва». **Структура:** мотивация и совместимость Win7 вынесены в главу «Win7: зачем и как» после «Моноширинного рендера»; bitmap-растяжение → растровое.
## 2026-12-18 — статья: единый стиль версий Windows

**Win7/Win10+/Win11 заменены на Windows 7 / Windows 10 / Windows 11**; «Windows 10 и новее» для WinRT, «более новые версии Windows» для сравнения; заголовок главы — «Windows 7: зачем и как». Аббревиатур Win7/Win10/Win11 в статье больше нет.
## 2026-12-18 — статья: end session и системный preview

**End session:** модалка Bred3 описана не только как риск потери данных, но и как блокировка выключения (ждёт кнопку, ноутбук не засыпает, обновления стоят); добавлено, что правила Windows про быстрый `WM_QUERYENDSESSION` появились не просто так. **Open/Save:** добавлен абзац про пару вечеров попыток заменить системный preview (`SetParent`/`SetWindowPos`, `IFileDialogCustomize`, `IPreviewHandler`); не вышло: система не отдаёт прямоугольник, а замена требует зарегистрированного preview handler для типов файлов.
## 2026-12-18 — статья: формулировки и локализация

**Open/Save:** «выглядит как вспышка» → «смотрится диссонансом»; убран ключ `system_file_dialogs` из пояснения. **Hyper-V:** «Отдельный эффект» → «Главное». **Итоги:** добавлен пункт про локализацию (интерфейс только на английском); «тесты сообщества» → «помощь тех, кто готов прогнать это на своих шрифтах и системах».
## 2026-12-18 — COM: C++-мост vs MIDL

**Повод:** знакомый программист раскритиковал C++-обёртку COM («диссонанс») и предложил выдёргивать IDL зарегистрированного COM-объекта, генерируя C-заголовки MIDL. **Разбор:** совет верен для classic COM с IDL (для shell/WIC в SDK уже лежат C-совместимые заголовки, `wincodec.h` компилируется как C); для D2D/DWrite IDL в SDK нет, `dwrite.h` как C не компилируется (C2059), `d2d1.h` в C-режиме даёт только forward declarations без vtbl, а D2D/DWrite — не CoCreateInstance-объекты (плоские `D2D1CreateFactory`/`DWriteCreateFactory`, без TLB). WinRT-печать C++-only. **Вывод:** C++ — не обёртка, а изолированный шов, C-поверхность моста MIDL-образная. Архитектуру не меняли; пояснение — `docs/notes/com_cpp_vs_midl.md`.
## 2026-12-18 — статья: почему C++ закреплён

**Добавлен абзац:** WinRT-печать (`Windows.Graphics.Printing`) — WinRT-классы без C-заголовков; из C — сырой ABI, `HSTRING`, vtable; практический путь C++/WinRT. D2D/DWrite: в SDK 10.0.26100 нет `d2d1.idl`/`dwrite.idl`, TLB и CLSID нет; C-обёртку пришлось бы писать руками. GDI-путь печати мог бы быть на C; границу тестов вынес в отдельный абзац.
## 2026-12-18 — проба SetTransform на реальном экранном рендерере

**Повод:** аудит статьи (`articles/notepad-replacement/article.md`, строка 123) оспорил утверждение, что `SetTransform` «масштабирует уже отрендеренные пиксели»; проверка нужна была до правки формулировки.

**Проба:** `temp/probe_hwnd_transform` (`probe.cpp`, `run.bat`, `convert.ps1`, `README.md`). Два таргета: `ID2D1HwndRenderTarget` (`TYPE_HARDWARE`, DPI 96, ClearType) и `ID2D1DeviceContext` на D3D11 flip-модели с exact readback back buffer. Три варианта в одной точке устройства: 24 px identity, 48 px identity, 24 px + `SetTransform(Scale(2))` с отрисовкой в DIP/2; повтор в grayscale. Снятие: экранный `BitBlt` (основной), `PrintWindow(PW_RENDERFULLCONTENT)`, DC окна, staging-текстура.

**Результат:** `font2x` vs `xform2x` — 0/160000 пикселей с diff>8, mean 0, max 0 на обоих таргетах, в ClearType и grayscale; цветных пикселей 4944/4944, промежуточных тонов 23.2%/23.2%; `base1x` vs `xform2x` — 12835 (8.0%), mean 16.36, max 255. Три способа снятия совпали попиксельно (у D3D flip-модели window-DC отдаёт предыдущий кадр — способ снятия, не рендер). PNG `font2x` и `xform2x` байт-идентичны, включая сравнение HwndRT с D3D11.

**Вывод:** Direct2D растеризует текст с учётом трансформа; формулировку статьи нужно менять на «сетка клеток, округление до 1/3 px и хит-тест в физических пикселях». Статья по ТЗ не правилась.
## 2026-12-18 — Остаточные P2 Win32-аудита: план, аудит, 11 фиксов

**План и аудит.** `docs/notes/plan_p2_remaining_2026-12-18.md` (ред. 3) закрывает P2 №4, 5, 10–18 аудита 14.12. Фактчек на HEAD `55cc8187` подтвердил все 11, ссылки аудита сдвинуты на 20–300 строк. Первый аудит плана — REJECT: тест A1 не собирался без `res/bred4.rc` и comctl32, швы под `WIN_LOG_TEST` в TU без этого define, частичное применение настроек при отказе записи, предикат без `5*nseg`, неверная таблица feature level, один orphan-слот. Дельта — APPROVE-WITH-CHANGES: сохранить ветки `WM_COMMAND`, откатывать актуальный снапшот, read-only `settings.ini` вместо каталога в тесте, FL-таблица 9.1/9.2/9.3/10.x/11.x, проброс эффективного размера target, prune завершившихся orphan'ов. Замечания внесены в план; отчёт — `docs/notes/audit_plan_p2_remaining_2026-12-18.md`.

**Этап A (сохранение/границы).** Settings: новый чистый `win_dlg_settings_flow.{h,c}` (enum-действие Apply/OK/Cancel), диалог при отказе записи показывает ошибку и остаётся открытым; `win_prefs_restore` откатывает память до снапшота, снятого перед неудачным `win_prefs_set`, до UI-мутаций; повторный apply после IDOK убран. Save As: хелпер `win_dlg_sys_initial_names` понимает drive-relative `C:foo.txt`, `C:\`, UNC и смешанные слэши, `SetFileName` зовётся всегда. Clipboard: `win_clip_paste_size_ok` проверяет `GlobalSize` до копии, буфер конвертации не больше `BRD_MAX_DOC_BYTES`, цикл обрывается на превышении cap; ядро `brd_edit_paste_blob_fits` считает `4 + 5*nseg + pads + sum` в `uint64_t`, отсекает `> UINT32_MAX` и текст `> cap`, OOM-репорт с source `limit`.

**Этап B (UI lifecycle).** `win_panes_resolve`: pane 0 NULL → promotion pane 1 (WARN + тост), оба NULL → TaskDialog + `app_shutdown` + exit 1. `win_file_stat_worth_checking`: activation-stat пропускает REMOTE, `\\?\UNC\` — remote, `\\?\C:` — локальный. Capture: `win_edit_capture_set/release` держат логического владельца (безусловный шов `win_edit_debug_capture_owner`), release в `edit_mouse_up` независимо от core-флага и в `win_edit_set_wrap` только когда drag реально завершён (on→off capture не трогает). Find: WM_CLOSE/SC_CLOSE → `win_find_close`, WM_NCDESTROY чистит состояние, `win_find_open` лениво пересоздаёт попап через статические parent/inst; история при abnormal destroy теряется — `remember_find` требует живых контролов.

**Этап C (печать/рендер).** D3D: `max_dim` по feature level (9.1 → 2048, 9.2/9.3 → 4096, 10.x → 8192, 11.x → 16384), кламп в create и resize, `brd_d2d_target_size` отдаёт эффективный размер, `d2d_resize` при любом FAILED освобождает target и инвалидирует окно; швы `brd_d2d_test_fail_next_resize` / `brd_d2d_debug_target_alive`. GDI-печать: generation в `PrintSession` и в WM_APP_PRINT_DONE/PROGRESS (stale-сообщения дропаются с WARN), прогресс берёт последнюю страницу из `job_last`; orphan-список на 8 слотов (`DuplicateHandle`) с prune/count/wait_all — shutdown ждёт до 5 с, новое окно печати отказывает при полном списке. WinRT: `build_and_publish` берёт `work_mutex` через `try_to_lock`, при занятости WARN (rate-limit 1 с) и NULL — UI не ждёт блокирующий `Close`.

**Тесты и гейты.** Новые таргеты `test_panes_win32` и `test_render_d3d_win32` (тот же `test_render_win32` с `BRED4_RENDERER=d3d`), кейсы в `test_prefs`/`test_dlg_filters`/`test_edit_state`/`test_edit_win32`/`test_mru`/`test_find`/`test_print_gdi`/`test_render`. `test.bat fast` — 75/75; `gate.bat` — 78 блокирующих + 6 perf, skip-проверка чистая; `DebugAsan` + `test.bat full Asan` — 78/78, skipped 0. ctest: 84 записи = 78 блокирующих + 6 perf (fast 75, slow 3).

**GDI `--out` smoke.** Headless `BRED4_PRINT_BACKEND=gdi bred4.exe --print ... --printer "Microsoft Print to PDF" --out out.pdf`: exit 0, PDF 52 171 Б, лог `job pages 1-1 printed=1 result=done`, `flo exit: 0`; пункт live GDI `--out` в PLAN закрыт.

**Доки и дальше.** PLAN: статус 18.12, P2 закрыты, live GDI `--out` закрыт, счётчики тестов; facts-windows: 84/78 записей, метки, Asan 78/78. Дальше по плану релиза: передача на mac (pull + Debug-тесты), затем по явному указанию — бамп 0.3.0, release notes, ReleaseStatic/WSL, тег.
## 2026-12-18 — Release notes 0.3.0: убрана «print diagnostics»

**Решение автора.** Из пункта про Windows убрать «and print diagnostics»: это внутренние строки `bred4_dbg.log` (`print: gdi: font/job pages/margins`), пользовательской диагностики в UI нет. Итоговая формулировка пункта: «Windows: Windows 7 GDI printing now falls back to a system symbol font for glyphs missing from the editor font; multi-file drag and drop.» Остальные пять пунктов и три строки Known issues — без изменений (текст — в `handoff/handoff-2026-12-18-155822.md`, эта правка его перекрывает). Применять при бампе 0.3.0 в `.github/workflows/release.yml`.
## 2026-12-18 — Релиз 0.3.0: br4 parity, print margins and Win7 GDI printing

**Что вошло.** T18 (tty-паритет: Settings, per-type tab/indent/virtual space, Save As encoding/BOM/EOL, Reload As, кодировка в MRU, find-in-selection, multi-line, replace-all confirm), T19 (tty-recovery), пользовательские поля печати Win/mac/tty/CLI, mac DnD и merge настроек, Win7 GDI с fallback символов и логированием задания, Windows multi-file DnD, 11 остаточных P2 Win32-аудита 14.12, two-stage Home/End под wrap, мёртвая строка в split `br4`, потеря клавиши в IME, граничные случаи сохранения/настроек/диалогов.

**Release notes.** Шесть пунктов `In this build` и три строки `Known issues`; из пункта Windows по решению автора убрано «and print diagnostics» (это внутренний `bred4_dbg.log`, не UI). Бойлерплейт Windows 7 SP1+/glibc 2.35/beta сохранён, версия — плейсхолдер workflow.

**Проверки до тега.** Бамп 0.3.0 в `CMakeLists.txt`, `beta_feedback.yml`, факте memo. `gate.bat release` (Debug + ReleaseStatic) — 78 блокирующих + 6 perf, skip'ов нет; `test.bat full ReleaseStatic` — 78/78; WSL Release tty — 65/65; `VersionInfo` `build/ReleaseStatic/bred4.exe` — 0.3.0, `Bred4 text editor`.

**CI и публикация.** Release run `50315816501` — success (windows, linux, publish), macOS run `50315816444` — success, artifact `bred4-0.3.0-macos` (5 727 253 Б). GitHub Release: https://github.com/Klug76/bred4/releases/tag/v0.3.0, title `Bred4 0.3.0`, prerelease true; ассеты `bred4-0.3.0-windows-x64.exe` (6 700 544 Б) и `bred4-0.3.0-linux-x86_64.tar.gz` (5 346 388 Б). Скачанный exe: FileVersion/ProductVersion 0.3.0, `Bred4 text editor`; tarball содержит `br4` с битом +x, максимальный символ — `GLIBC_2.34` (≤ 2.35).

**Осталось.** Живые приёмки без железа: физический принтер Win (Q10, у тестера), copies/collate на бумаге, mac-принтер, CentOS `lp`; P3 Win32-аудита — backlog. Код после mac-прогона не менялся.
## 2026-12-19 — Tier-A lookbehind: нулевая альтернатива в `lb_seq`

**Баг и причина.** У `always @(*)` правило `#attributes` стартовало на `(*` и красило весь код до ближайшего `*)` как имена атрибутов (после `@(*)` шли keyword-спаны на `q`, `d`, `begin`, `end`, `wire`, `assign`; при настоящем `(* keep *)` ниже — весь интервал между ними). Причина в генераторе, не в грамматике: `lb_seq()` для `Rep` не добавлял нулевую альтернативу при `min == 0`, поэтому `@[ \t\r\n]?` разворачивался только в ширину 2 (`@ `), и negative lookbehind `(?<!@[ \t\r\n]?)` не отсекал `@(`; `@ (*)` при этом работал. Проверка через сам генератор: `lb_seq('@[ \t\r\n]?')` давал `[(2, ...)]`. `add_lbset()` уже умел `has_zero` (`0x8000`), то есть ветка была предусмотрена, но не заполнялась.

**Фикс.** `tools/gen_lex_vm.py`: в ветке `Rep` при `node.min == 0` в `out` сразу кладётся `(0, None, ())`; дальше цикл добавляет ширины 1..max как раньше. Из текущих грамматик это затрагивает только SV-атрибуты: остальные lookbehind с `?`/`*` (C#, LaTeX, AS3, `port-net-parameter`) уходят в generic-путь и `lb_seq` не используют. Перегенерация `python -I tools/gen_lex_vm.py --all` изменила только `brd_lex_vm_blob_systemverilog.c` (40 состояний, 626 правил, 4034 инструкции); остальные блобы побайтно те же.

**Тест.** `tests/test_brd_lex_a_doc.c`: `DocFixture.systemverilog_event_control_is_not_attribute` — `always @(*)` и `always @ (*)` с телами (ожидаются `BRD_LEX_K_VARIABLE` на `q`/`d`/`e`/`f`) плюс настоящий `(* keep *)` (ожидается keyword на `keep`). Прогон `bench_lex --dump` до/после: `q`/`d` были kind 3, стали kind 8; `(* keep *)` по-прежнему атрибут.

**Гейты.** `build.bat Debug` сначала упёрся в LNK1168 (запущенный `bred4.exe` PID 13488 держал файл); после его завершения полная сборка прошла. `test.bat fast` — 75/75, `generated_lex_vm` — passed (70 с), `gate.bat` — 78 блокирующих + 6 perf, skip-проверка чистая.

**Ассеты тестера.** Набор `lex_probe1/verilog/assets` (board_specific_top.sv, waveform_gen.sv и мутации с лишними/пропущенными запятыми, `;`, скобками, апострофом в `ifdef`) лежит вне репозитория и в git не добавлялся. Разбор ошибок и план SV-грамматики — следующим шагом.
