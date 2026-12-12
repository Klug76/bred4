# Аудит плана этапа 4 (win32) — 2026-12-12

Аудит `docs/notes/plan_stage4_win32_2026-12-12.md` против кода (read-only, с пробами
`IsWindowEnabled`/`AppendMenuW`). Вердикт: **approve-with-changes** — все шесть дефектов реальны на
указанных местах, но два механизма в плане описаны неверно, часть regression-тестов не различает
состояние до/после, а в меню и VM-сценариях не хватает владения/условий. Ниже — обязательные
поправки.

## Find / Replace All

- **Диалог — app-modal.** `svc_dialog` (`win_find.c:35-43`) первым параметром принимает иконку, а
  реальный сервис ставит `cfg.hwndParent = g_main` (`win_main.c:202-230`) — TaskDialog модален к
  главному окну. Щель — сам виджет: `WS_POPUP`, owner `g_main` (`win_find.c:1205-1207`), остаётся
  enabled, когда owner disabled (проверено). Обоснование в плане исправить; фикс (`F.confirming` +
  `EnableWindow(F.self, FALSE)`) верен.
- **Шов теста неверен.** `win_find_debug_enabled` (`:1543-1555`) смотрит только
  `IsWindowEnabled(button)` — при disabled `F.self` кнопка остаётся enabled (проверено). Ассерт
  «кнопка disabled внутри колбэка» после фикса будет красным. Нужен либо `win_find_debug_widget_enabled()`
  (проверка `F.self`), либо явное отключение/восстановление `F.btn_all`; тест — по `F.self`.
- **Порядок фокуса.** `EnableWindow(F.self, TRUE)` — до `find_set_focus` (`:167-175`), иначе
  `SetFocus` на disabled-окно не сработает.
- **Replace One.** Добавить тот же `F.confirming`-guard в `do_replace_one` (`:560`) либо
  документировать, почему disable виджета достаточен: production-маршрута нет, но debug-шов есть.
- **VM S2.** Проверять enabled у popup `Bred4FindWnd`, не у кнопки; диалог искать по классу `#32770`
  + owner/содержимому, заголовок — `"Bred4"` (`win_main.c:213`), не `"Replace All"`.

## Меню

- `AppendMenuW` не забирает владение при отказе: `menu_add_popup` обязан `DestroyMenu(sub)` при
  неудачном append (и `false`), иначе утечка.
- Глобалы присваиваются **до** вставки в родителя (`win_main_menu.c:240,243,289,316,326`). Если
  append не удался и сабменю уничтожено — глобал висит. Присваивать только после успешного append;
  обнулять на всех ветках skip/destroy. `syntax_menu_update_state` (`:85`) вызывается из
  `win_main.c:166,471,935` и разыменовывает `g_syntax_menu`.
- `SetMenuItemInfoW` для convert- и reload-меню вызывается по `GetMenuItemCount()-1`
  (`:132-145`, `:261-267`) даже при отказе создания сабменю — перенацеливает предыдущий пункт.
  Вызывать только при успешном append.
- При отказе `SetMenu` (`:347-349`) — `DestroyMenu(bar)` + обнулить все шесть глобалов, включая
  `g_syntax_menu`/`g_recent_menu`. Решить явно: отказ File-popup — abort всей полосы (как сейчас).
- Отдельный тест-таргет не нужен: потребует стабов `g_session`/`g_main`/`g_mru`/`win_print_available`/
  `win_edit_*`/`win_session_*` и инъекций в `CreateMenu`/`CreatePopupMenu`/`AppendMenuW`/`SetMenu`;
  покрытие — code review + VM-smoke успешного пути (OOM не воспроизводится).

## D2D-геометрия

- Ширина блока (`:1709`) — `(float)(blk_c1 - blk_c0)`; вычитание `int32_t`, точное. Float теряет
  только стартовую координату `xa` (`:1708`) и ось каретки `ax` (`:1611`); «ширина станет 0» —
  неверно. При `blk_c0=2²⁴+3`, `blk_c1=+2`, `h_scroll=2²⁴−2` pre-fix `x = pl+6·cw`, `w = 2·cw`.
- `origin_x` (`:239-245`) умножает `h_scroll` в float для wrap; wrap-`h_scroll` ограничен шириной
  переноса (`brd_edit_move.c:200-213`) — либо указать границу, либо перевести и его в double.
- Кламп к клиенту не меняет семантику gutter у блока (проверено: `record_frame_fills` зовёт тот же
  `compute_fills`, что и draw).

## D2D — fill_draw_cl

- Тест «fail_after=0» может быть вакуумно зелёным pre-fix: при `draw_cl == NULL`
  `GridGlyphRenderer::DrawGlyphRun` отвергает NULL-кластеры (`win_d2d_wrap.cpp:459-467`) и
  возвращает 0. «Падение на NULL» — неверно; OOB — только на устаревшем не-NULL буфере.
- Шов: `debug_fail_fill_draw(r, fail_from)` — отказ всех вызовов с индексом ≥ `fail_from`, `-1` —
  выключено. Тест на многосегментной строке (`bug_www_one_baseline`: `"WWW 🎉 WWW✅"`): отказ второго
  сегмента → записан только первый; либо счётчик входа в `brd_dw_draw_grid_text_recorded` и ассерт,
  что входа не было. Состояние `draw_cl` задавать явно (не наследовать от предыдущих тестов).

## Печать

- Хелпер в `win_print_gdi_job.c` — правильный дом (`bred4_print_gdi_objs` линкуется и app, и
  тестом; `CloseHandle`/`DeleteDC` проходят print-GDI policy).
- Тест хелпера — контрактный, не regression утечки; к нему обязателен VM-стресс S3. Отдельный
  тест-таргет `win_print_gdi_window.c` нецелесообразен (chrome/toast/print-front-end + ресурс
  диалога + стабы кадра) — зафиксировать это в плане.
- Владение безопасно: `session_free` на UI-потоке — только после успешного `worker_finish` (поля
  NULL) или при CAS, увидевшем `orphaned == 2`; воркер ставит 2 после job loop, free arg и снятия
  cancel-hook. Освобождение **не** переносить до `orphaned`-exchange — гонка double-close с ещё
  ждущим UI.

## Prefs

- Фикстура не сбрасывает `g_loaded/g_current`; без `win_prefs_load()` в начале теста `win_prefs_set`
  не перечитывает файл — тест зависит от порядка. Начать с `win_prefs_load()`, скопировать
  `*win_prefs_get()`, менять только print-поля.
- Трюк с каталогом на tmp-пути рабочий (`win_file_io.c:146-150`, `win_state_file.c:125-130`);
  удаление каталога — в тесте и с guard'ом в teardown на ранний abort.
- Проверку mtime у «flush без изменений» убрать — не различает pre/post и флейкует; достаточно
  sentinel-содержимого или только основного теста.

## VM-приёмка

- L0 как в плане не запускается: `08_ui_test.ps1` требует `-VmName -Project -User -Password`
  (пробы — проект `probe`). Использовать `05_run_probe.ps1` либо `04_make_clone.ps1 -Project probe`
  → `08_ui_test.ps1 ...` → `06_cleanup_clones.ps1 -Project probe`; клон `bred4win32` — отдельно.
- `New-WadSession` даёт только capability `app` (`wad-lib.ps1:54-63`); аргументы файла — через
  `appArguments` либо guest `Start-Process` + attach по классу/заголовку. Хелпера ввода клавиш нет —
  добавить (WAD value/key или `keybd_event` из интерактивной сессии) с act→verify→retry.
- S3: принтера в `golden.meta.json` нет; preflight `Get-Printer`/`GetDefaultPrinterW`; нет принтера —
  S3 skip (или отдельное изменение golden). «PDF xref валиден» без парсера в golden не проверить —
  убрать или определить проверку.
- Порог утечки: прогрев + 5 циклов, суммарный delta ≤ 4 HANDLE и ≤ 4 GDI (а не 8 на цикл, что
  пропустило бы +2/цикл).
- Проверка содержимого: редактор кастомный, UIA-текста нет — сохранять в temp-файл и читать байты
  через PS Direct; тост — скриншот/лог; меню — `GetMenuItemInfoW` без открытия.
- Выход — штатный WM_CLOSE + ожидание `flo exit: 0 live blocks, 0 bytes`; не `Stop-Process`.
- `$env:USERPROFILE` в elevated-сессии может указывать на другой профиль — путь к скиллу передавать
  явным параметром.
- **Разрешение:** правило `AGENTS.md` требует явного ответа пользователя на запуск `bred4.exe` даже
  в автономном режиме; ссылка на скилл — выбор метода, не разрешение. Спросить `AskUserQuestion`
  до S1 и записать ответ в `memo/log-windows.md`.

## Принято / проверено и верно

- Все шесть дефектов существуют: prefs flush без `PREF_PRINT`; Replace All без confirming-guard и с
  escape через owned-popup; float-конверсии `blk_c0`/`caret_cell`; необработанный `fill_draw_cl` на
  record-пути; orphan `session_free` без `job_thread`/`job_hdc`; `AppendMenuW(MF_POPUP, NULL)` реально
  добавляет пункт (проверено).
- Каталог-на-tmp-пути — валидный способ сломать `win_state_commit`; `record_frame_fills` идёт тем же
  `compute_fills`, что и draw; double+кламп — полный фикс не-wrap BLOCK/оси; остальные дальние пути
  уже double.
- Last-holder печати безопасен, окна double-free нет; helper в правильной библиотеке.
- `DebugStatic` — верный выбор для чистой VM; `build.bat DebugStatic` поддержан.
- Per-commit `Debug` + `fast`, конец — `gate.bat` + DebugAsan full, Release не собирается; scope —
  только шесть win32 P2, core-P2 и этап 5 не затекли.
