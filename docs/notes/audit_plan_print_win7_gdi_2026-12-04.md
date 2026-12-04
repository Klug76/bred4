# Аудит плана печати Win7 (GDI-бэкенд) — 2026-12-04

Объект: `plan_print_win7_gdi_2026-12-04.md` (ред. 2). Метод: статический
разбор плана против кода (`win_print.{h,cpp}`, `win_d2d_print`, `win_main*.c`,
`win_session.c`, `win_find.c`, `win_dlg_system.cpp`, `win_log.c`, `bred4.rc`,
`app.manifest`, CMake, policy-скрипты), исходников пробы `print_probe3` и
документации Microsoft (PRINTDLGEXW, SetAbortProc/AbortProc, AbortDoc,
StartPage/EndPage/EndDoc, ExtTextOutW, DOCINFOW, Multiple Threads and GDI
Objects). Ничего не собиралось и не запускалось. Три независимых прохода
суб-агентами не состоялись — модель была занята; аудит выполнен основным
агентом первым лицом.

**Вердикт.** План реализуем, архитектура подтверждается кодом: вызовы
`win_print_*` живут ровно в трёх местах `win_main.c` и в гейте меню, фасад их
покрывает; вынос row→clusters в `bred4_glyphs` согласуется с направлением
зависимостей. До реализации исправить P1 (1–3): завершение отменённого
задания через `AbortDoc`, клавиатурная навигация окна через главный цикл
сообщений, явная инициализация COM перед `PrintDlgExW`. Два утверждения
§2.2/§3 неверны: `win_main.c` и `bred4.rc` меняются. Формулировки по
пробе (замер ячейки, клип, санитайз) в четырёх местах разошлись с
проверенным кодом.

## P1 — исправить до реализации

1. **Отменённое или упавшее задание завершается только `AbortDoc`.** План §2.7
   описывает отмену как «флаг + `SetAbortProc`» и не говорит, чем заканчивается
   задание после отмены между страницами. `EndDoc` фиксирует задание: частично
   напечатанные страницы уйдут в принтер как успешная печать. Проба делала
   правильно — `AbortDoc` на каждом пути после `StartDoc`
   (`print_job.c:91` между страницами, `:99` при падении `EndPage`, `:110` в
   `finish`); по документации `AbortDoc` стирает всё, нарисованное после
   последнего `StartDoc`, и предназначен для отмены и ошибок. Правка §2.7:
   после `StartDoc` любой исход, кроме полного успеха, — `AbortDoc` (флаг
   между страницами; `EndPage`/`EndDoc` вернули `≤ 0`; ошибка рисования).
   `EndDoc` — только после успешной последней `EndPage`.
2. **Окну печати нужна клавиатурная навигация — главный цикл меняется.** В
   конце `wWinMain` стоят `TranslateAcceleratorW(g_main, …)` и один
   `IsDialogMessageW` — внутри `win_find_dialog_message`
   (`win_main.c:1908`, `win_find.c:1471`), только для виджета поиска. Без
   такого же хука у окна печати не работают Tab, Alt-мнемоники, Enter и Esc:
   диалоговый менеджер обрабатывает их только через `IsDialogMessage`.
   Утверждение §2.2 «`win_main.c` не меняется» неверно. Правка: пятая точка
   фасада `bool win_print_dialog_message(MSG *)` (WinRT всегда `false`, GDI —
   `IsDialogMessageW` при фокусе в окне) и одна строка в цикле перед
   `win_find_dialog_message`.
3. **COM перед `PrintDlgExW` не гарантирован.** План §2.7: «COM-STA
   приложения уже есть». Это не так: OLE инициализируется лениво —
   `ensure_ole` (`win_dlg_system.cpp:50–64`) вызывается только из системных
   файловых диалогов (`:489`, `:567`). В процессе, где их не открывали,
   квартиры нет. `PrintDlgExW` требует COM — об этом и комментарий пробы
   (`print_job.c:144`), и её `OleInitialize`. Прямой путь WinRT
   инициализируется сам (`CoInitializeEx(APARTMENTTHREADED |
   DISABLE_OLE1DDE)` в начале `win_print_direct`). Правка §2.7: то же в
   `win_print_gdi_show` до первого `PrintDlgExW`; `S_FALSE` — успех,
   `RPC_E_CHANGED_MODE` — отказ с логом, `CoUninitialize` не зовём.

## P2 — исправить в плане

4. **Окно печати — диалоговый шаблон, значит `bred4.rc` меняется.** Все
   встроенные диалоги — шаблоны `DIALOGEX` с `DS_SETFONT` и `FONT 8,
   "MS Shell Dlg"` (`bred4.rc:40–42`, `:70–73`); ни один `win_dlg*.c` не
   масштабирует сам. Свой класс контрола в шаблон уже встраивается
   (`CONTROL "",IDC_PREVIEW,"Bred4EditCtrl"`, `bred4.rc:51`). Правка
   §2.3/§3: окно — modeless-диалог по шаблону `IDD_PRINT` (область превью —
   дочерний класс, два флажка, `IDOK` = Print…, `IDCANCEL` = Close), новые
   ID; `bred4.rc` и заголовок ресурсов переходят из «не меняются» в
   «правка». Enter и Esc тогда достаются от `IsDialogMessage` (п. 2).
5. **`PD_PRINTTOFILE` не учтён.** При отмеченном «Print to file»
   `DEVNAMES.wOutputOffset` возвращает `FILE:`, и `StartDoc` обязан получить
   `lpszOutput = L"FILE:"` — иначе задание уйдёт в порт принтера. Правка: в
   v1 флажок скрыть (`PD_HIDEPRINTTOFILE`) — на Win7 файловый вывод дают XPS
   Document Writer и PDF-принтеры, а flyout Win10+ такой опции не имеет.
   Альтернатива — обработать флаг по документации. `--out` в CLI — другой
   путь (§2.8).
6. **Владелец `PrintDlgExW` — главное окно; после диалога проверять
   abort-флаг.** Хук замены документа вызывается синхронно перед
   `brd_doc_close` (`session_release`, `win_session.c:286–298`). Если диалог
   принадлежит окну печати, главное окно остаётся доступным: документ,
   заменённый во время диалога, поставит флаг, а задание всё равно стартует
   по «Print» и напечатает старый снапшот. Правка §2.3/§2.7: `hwndOwner` —
   главный `owner` (обычная модальность для приложения); после возврата из
   диалога сначала проверять abort-флаг и только потом стартовать задание.
7. **`Job.*`-тесты нельзя гнать через `StartDoc` на memory DC.** План §5
   предлагает цикл задания на memory DC через `win_print_gdi_debug_run_job`.
   `StartDoc/StartPage/EndPage/EndDoc/AbortDoc` — функции печати для printer
   DC; работа на memory DC документацией не обещана. Правка §2.7/§5: цикл
   задания параметризуется операциями (`start_doc`, `start_page`,
   `end_page`, `end_doc`, `abort_doc`), production подставляет GDI, тест —
   счётчики; так проверяются и выбор `AbortDoc` (п. 1), и «страницы 3+ не
   рисовались». `SetAbortProc` в шве не участвует — он остаётся в приёмке.
8. **Формула замера ячейки — из пробы, а не «`GetTextMetricsW`».** Проба:
   `cell_w` — округлённая средняя ширина 64 символов «M»
   (`GetTextExtentPoint32W`, `canvas_gdi.c:87–89`),
   `line_h = tmHeight + tmExternalLeading`, `ascent = tmAscent` (`:98–100`).
   План §2.5 пишет «`GetTextMetricsW` на этом же DC»: `tmAveCharWidth` и
   `tmHeight` без external leading дали бы другую сетку и другие `columns`.
   Правка §2.5: формула пробы дословно.
9. **`ETO_CLIPPED` в проверенном коде не было.** Проба вызывает
   `ExtTextOutW(hdc, x, y, 0, NULL, …)` — без клипа (`canvas_gdi.c:218`).
   План §2.5 добавляет `ETO_CLIPPED` по строке — непроверенный на Win7 XPS
   Writer путь (регион на каждый вызов). При `TA_TOP` и `line_h ≥ tmHeight`
   глифы за полосу строки не выходят. Правка: клип убрать; вернуть, только
   если приёмка покажет налезание.
10. **Санитайз уронит BMP-диакритики.** Проба отбрасывает zero-width символы
    только внутри ранов с суррогатами (`canvas_gdi.c:171–193`); в остальных
    ранах они рисуются с шагом 0 поверх базового кластера — так печатается
    `e + U+0301`. Правило плана §2.9 «ZWJ/VS16/combining не рисуются»
    относится ко всем ранам: разложенные акценты исчезнут, чего нет ни на
    экране, ни в D2D. Правка §2.9: non-BMP → `□`; кластеры с `cells == 0`
    рисуются с шагом 0 (ZWJ и VS невидимы сами по себе, combining встаёт на
    базу).
11. **Нет guard'а пустого документа.** WinRT после раскладки проверяет
    `brd_print_page_count(...) == 0` → тост «Nothing to print»
    (`win_print_show`); меню при этом разрешено и для документа из одних
    EOL. В плане этого нет. Правка §2.3: тот же guard в `win_print_gdi_show`
    до создания окна.
12. **Ожидание потока и освобождение HDC — определить политику.** `StartPage`,
    `EndPage`, `EndDoc`, `AbortDoc` — блокирующие, время зависит от драйвера
    и сети (примечания Microsoft); ожидание в `WM_DESTROY` поэтому не обязано
    уложиться в страницу. Правка §2.7: во время задания Close действует как
    Cancel; закрытие главного окна при задании — cancel + join, худший случай
    оговорён; HDC освобождается после каждого задания — повторная печать
    всегда через новый диалог (повторное использование HDC после отмены
    документацией не описано).
13. **`tab_size` — из документа.** WinRT берёт `doc->tab_size` (`win_print_show`,
    `win_print_direct`); в §2.6 источник не назван.
14. **`brd_print_row.c` попадает и в mac.** `bred4_glyphs` линкуется в
    `bred4_mac` (`CMakeLists.txt:395`) и в mac-тесты (`:465`). Новый TU
    обязан оставаться портативным, слайс S0 требует прогона на mac-машине;
    план §2.4/§4 об этом не говорит.

## P3 — уточнить

15. `nMinPage`/`nMaxPage` в `PRINTDLGEXW` — `DWORD`: зажим `min(M, 65535)`
    не нужен, `nMaxPage = M`.
16. `PD_RESULT_APPLY` обрабатывать как Cancel (возврат в окно).
17. `StartPage` атрибуты DC не сбрасывает (дословно: «Neither EndPage nor
    StartPage resets the device context attributes… doing so will produce the
    same results and reduce code differences between versions of Windows»).
    Переустановку в `begin_page` оставить, обоснование в §2.5/§10 поправить.
18. `AbortProc`: при `SP_OUTOFDISK` вернуть `FALSE`; перекачка сообщений
    нужна только в этом случае. В пробе `SetAbortProc` не использовался —
    отмена внутри `EndPage` не проверена (в приёмке плана это есть).
19. Геометрия: у пробы четвёртое правило — `phys >= area + off`
    (`page_geom.c:18–19`); в плане его нет.
20. `ExtTextOutW`: длина строки ≤ 8192; для DBCS «одна запись `lpDx` на
    глиф», поведение для суррогатных пар не описано. Санитайз гарантирует,
    что пары в вызов не попадают; ограничение длины зафиксировать.
21. `PD_PAGENUMS` на входе в пробе не ставился (`print_job.c:136`) — выбор
    диапазона проверен только с радиокнопкой «All» по умолчанию.
22. `style_changed` звать на каждый клик флажка, а не только при закрытии:
    конец сессии Windows (`WM_ENDSESSION`, `win_main.c:1326–1335`) не приносит
    окну `WM_DESTROY`.
23. `win_modal_enter/leave` для GDI не обязательны: счётчик читается только в
    `win_main_mru.c:195` (подавление захвата вида в MRU).
24. Удаление шова `brd_print_build_row` — шесть вызовов в
    `tests/test_print_win32.c` (`:242`, `:280–283`, `:311`, `:679–680`), а не
    один кейс; проверки границ (past-end, NULL) переносятся в core-тест.
25. `test_brd_print` собирается через `bred4_add_test` и линкует только
    `bred4_core_test` (`CMakeLists.txt:699–707`) — для core-теста row→clusters
    нужна связь с `bred4_glyphs_test`.
26. Тесты (§5): без абсолютных пиксельных констант (метрики шрифта зависят от
    версии Windows); DIB маленький; строгая проверка утечек — счётчики GDI
    самого canvas через debug-шов, `GetGuiResources` — только мягкая.
27. DPI: в манифесте только `dpiAwareness PerMonitorV2`
    (`res/app.manifest:29–33`), Win7 эту схему не понимает — процесс там
    DPI-unaware, окно масштабирует система; ручное масштабирование не нужно,
    формулировку §2.3 поправить. На Win10+ с override окно остаётся светлым
    и системного размера — приемлемо для dev-режима. Комментарий «Degrades
    to system DPI on Windows 7» в манифесте неточен — отдельная мелочь.
28. Хук прогресса раскладки в WinRT — static в анонимном namespace
    (`layout_progress`), из C-кода недоступен: в GDI-фронтенде своя копия
    порогов (300 мс / 200 тыс. строк).
29. Приёмка (§6) дополнить: Ctrl+P → закрыть главное окно → `flo exit: 0`;
    Cancel в диалоге; печать со снятым «Black and white» на моно-принтере.

## UX

Поток B совпадает с привычным для Win7 превью браузеров: страница предпросмотра
с опциями, «Print» открывает системный диалог, его «Print» печатает. Два
замечания: подпись «Printer: <имя>» в окне полезна, но менять принтер можно
только в диалоге — стоит дать это понять (подпись кнопки «Print…» достаточна);
после успешного задания окно закрывается, как превью браузера и flyout Win10+.

## Подтверждено

- **Точки вызова.** `win_print_*` зовутся из `win_main.c:331, 345, 425` и
  `win_main_menu.c:379`; include — `win_main_internal.h:20`; внутренних
  ссылок одна — гейт в начале `win_print_show` (`win_print.cpp:1462`). В
  тестах и CMake ссылок нет. Четырёх переименований достаточно.
- **CLI на Win7** падает на `brd_print_machine_create` (начало
  `win_print_direct`), не по гейту.
- **`win_print.h` включается из C** (`win_main.c`) — `BrdPrintColors` для
  GDI-модулей на C доступен.
- **Зависимости.** `bred4_glyphs → bred4_core` (`CMakeLists.txt:510–516`);
  все win-потребители `bred4_glyphs_test` линкуют и core.
- **`core_pure`** запрещает в `src/core` только `windows.h|winbase.h|intrin.h`
  — новые core-файлы чисты.
- **Policy.** Hermetic запрещает в тестах `GetSystemMetrics(`, `MessageBox(`,
  `TaskDialog` — план их не использует. fs-policy: `PrintDlgExW(` не в
  списке, `GetFileAttributesW(` — только во владельцах; для проверки `--out`
  есть `win_file_stat`/`win_file_stat_ex` (`win_file_io.h:81, 86`).
- **Порядок выхода.** `DestroyWindow(g_main)` в `app_shutdown`
  (`win_main.c:1598–1624`) идёт раньше отчёта `flo exit` и
  `win_log_shutdown` — owned-окно печати разрушается на UI-потоке до них.
- **`win_log`** под критической секцией (`win_log.c:20, 35`).
- **`PD_USEDEVMODECOPIESANDCOLLATE`:** `nCopies == 1`, копии и collate — в
  `dmCopies`/`dmCollate`; при неподдержке драйвером контролы блокируются;
  вместе с `PD_RETURNDC` — рекомендованная комбинация.
- **`PD_RETURNDEFAULT`:** отдаёт только `hDevNames`/`hDevMode`, оба на входе
  `NULL`; про совмещение с `PD_RETURNDC` документация молчит — свой
  `CreateDCW` оправдан.
- **`lpDx`:** расстояние между началами соседних ячеек; схема «0 всем, кроме
  последнего юнита кластера» корректна.
- **`lpszOutput`:** имя выходного файла, `NULL` — устройство DC (DOCINFOW).
  Содержимое для XPS/PDF-драйверов не документировано — остаётся в приёмке.
- **Потоки GDI:** доступ не сериализуется, «один поток удаляет, другой
  использует — результат непредсказуем»; join перед освобождением обязателен.
- **Минимальные версии** всех названных функций — Windows 2000.
- **Ссылки §7:** `README.md:60`, `release.yml:96`, `SKILL.md:88`,
  REQUIREMENTS Т16, `PLAN.md:681, 738`, `ARCHITECTURE.md:1095, 1131`; в
  `docs/keys.md` печати нет.
- **Превью пробы** масштабирует printable area (`preview.c:55–61`), метрики
  измеряет на memory DC с dpi принтера (`:5–20`) — соответствует §2.3/§2.5.

## Не удалось проверить

- Требование COM дословно со страницы функции `PrintDlgExW` — страница
  недоступна; опора на пробу и комментарий `print_job.c:144`.
- Что пишет драйвер в файл через `lpszOutput` (PDF/XPS или spool-файл).
- Повторное использование printer HDC после отменённого задания.
- `SetAbortProc` в рабочем потоке без перекачки сообщений.
- Масштабирование шрифта при `MM_ANISOTROPIC` — поведение известно только из
  пробы.

## Источники

- [PRINTDLGEXW](https://learn.microsoft.com/en-us/windows/win32/api/commdlg/ns-commdlg-printdlgexw)
- [SetAbortProc](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-setabortproc),
  [AbortProc](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nc-wingdi-abortproc)
- [AbortDoc](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-abortdoc),
  [StartPage](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-startpage),
  [EndPage](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-endpage),
  [EndDoc](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-enddoc)
- [ExtTextOutW](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-exttextoutw),
  [DOCINFOW](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-docinfow)
- [Multiple Threads and GDI Objects](https://learn.microsoft.com/en-us/windows/win32/procthread/multiple-threads-and-gdi-objects)
