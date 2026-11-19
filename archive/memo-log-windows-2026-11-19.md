# Журнал: Windows (bred4)

Только записи этой машины; новые — в конец файла. Полные архивные
журналы — `archive/memo-full-*.md`, ротации этого лога —
`archive/memo-log-windows-<дата>.md`.

## 2026-11-18 — Системные файловые диалоги (опция)

**Задача.** Ортогонально теме добавить `system_file_dialogs` (default false): Open/Save через нативные `IFileOpenDialog`/`IFileSaveDialog`, встроенные legacy-диалоги оставить default. Save-контролы Encoding/EOL/BOM отложены по решению автора до исследования `IFileDialogControlEvents`.

**Реализация.** `WinSettings.system_file_dialogs`, ключ `system_file_dialogs=0|1`, `PREF_FILE_DIALOGS` 0x100, все точки merge/equal/effective_equal/flush; Settings → Application: чекбокс «Use system file dialogs» + пояснение (Windows theme, preview pane, built-in keeps preview/encoding), страница поднята до 232. Новый C++/COM модуль `win_dlg_system.{h,cpp}` (C ABI): STA `CoInitializeEx`, `IFileOpenDialog`/`IFileSaveDialog`, те же фильтры/initial dir, `FOS_*`, `GetResult`/`SIGDN_FILESYSPATH`; `OK/CANCEL/FAIL/TOO_LONG`. Публичные `win_dlg_open_file`/`win_dlg_save_as` получили `bool system_dialog`; системный Open отдаёт `BRD_ENC_AUTO`, системный Save сохраняет текущие encoding/EOL/BOM (`g_cur_*`); на `FAIL` — fallback на built-in, на `TOO_LONG` — тост и отказ; `ole32 uuid` в линковке.

**Проверка.** Debug-сборка; `test.bat fast` 51/51; `gate.bat` 52/52 + perf 3/3; `fs_policy`/`test_hermetic` зелёные; `dumpbin /imports` по `bred4.exe` — без Win10-only статических импортов. Ручная UI-приёмка (включить опцию, Open/Save, cancel/overwrite, тёмный системный диалог на Win11) — за автором; запуск приложения только с разрешения. Win7-VM-прогон — позже по решению автора.

**Ограничения.** Системные диалоги следуют теме Windows, а не Bred4; на Win10/Win7 могут быть светлыми; preview pane не убирается; Save в MVP не меняет encoding/EOL/BOM; `IFileDialogControlEvents` в пробе не QI-ился, live-события не обещаем. Встроенные диалоги остаются по умолчанию и не тронуты.

## 2026-11-18 — Системный Save: Encoding/EOL/BOM и live control events

**Проба.** Автопрогон с программными `SetSelectedControlItem`/`SetCheckButtonState` не даёт ни QI, ни событий: диалог не считает программное изменение пользовательским. Ручной клик в probe system Save дал `QI IFileDialogControlEvents`, `OnItemSelected` (Encoding → UTF-16 LE) и `OnCheckButtonToggled` (BOM). Порядок `Advise` до `IFileDialogCustomize::Add*` важен; значения надёжно читаются на `OnFileOk`. Старый вывод M5 про «контролы без событий» был артефактом отсутствия реального ввода.

**Реализация.** `win_dlg_system.cpp`: `FileDialogSink` реализует `IFileDialogEvents` + `IFileDialogControlEvents`, `Advise` до добавления контролов; Encoding combo из `brd_enc_list`/`win_enc_name_w`, EOL As-is/LF/CRLF/CR, BOM checkbox; `OnItemSelected` live включает/выключает BOM и ставит дефолт (текущая кодировка → текущий BOM; другая → UTF-16 on, UTF-8 off); `OnFileOk`/`commit` читает значения в `*encoding/*eol/*bom`. C ABI `win_dlg_sys_save` расширен; `win_dlg_save.c` передаёт текущие значения и логирует выбранные. Settings note обновлён: built-in Open keeps preview; both Save dialogs offer Encoding/EOL/BOM.

**Проверка.** Debug-сборка; `test.bat fast` 51/51; `gate.bat` 52/52 + perf 3/3; `dumpbin /imports` по `bred4.exe` — без Win10-only статических импортов. Ручная проверка боевого системного Save с контролами — за автором (приложение не запускалось).

**Ограничения.** Системные диалоги следуют теме Windows, не Bred4; preview pane не убирается; на Win10/Win7 могут быть светлыми; Win7-VM-прогон — позже по решению автора.

## 2026-11-18 — Системный Save: компактная раскладка контролов

**Симптом.** `IFileDialogCustomize`: visual group + `MakeProminent` давали вертикальный стек Encoding/EOL/BOM и большой пустой footer внизу системного Save.

**Решение.** В `win_dlg_system.cpp` убраны `StartVisualGroup`/`EndVisualGroup`/`MakeProminent`; добавлены `AddText`-подписи Encoding/EOL, combo и BOM идут в одну строку. В пробе высота системного Save уменьшилась ~704→620 px, пустая область почти ушла; live-события (`OnItemSelected`/`OnCheckButtonToggled`) и чтение на `OnFileOk` сохранены.

**Проверка.** `gate.bat` 52/52 + perf 3/3; ручная проверка раскладки в боевом системном Save — за автором (приложение не запускалось).

## 2026-11-18 — Проба: тулбар и системный Open

**Тулбар.** Первый probe-тулбар собирался без `TB_SETBITMAPSIZE`/`TB_SETBUTTONSIZE`/padding — иконки плющило и резало. После зеркалирования боевых настроек (`icon=24`, `btn=32`, `pad=4`, `indent=6`) 4 иконки читаемы, светлых квадратов нет. Это probe-only; в `win_toolbar.c` размеры уже стоят.

**Open.** Системный Open не имеет наших контролов: encoding только авто, ручной выбор — File → Reload As; Save получил Encoding/EOL/BOM. Подсказка в Settings обновлена: «Open auto-detects; Save offers Encoding/EOL/BOM».

**Проверка.** `gate.bat` 52/52 + perf 3/3; приложение не запускалось.

## 2026-11-18 — Системный Open: Encoding/Auto-detect

**Можем.** В системный Open добавлены Encoding (весь `brd_enc_list`) и Auto-detect: тот же `IFileDialogCustomize`/`IFileDialogControlEvents`, `Advise` до `Add*`; при Auto combo задизейблен, снятие Auto включает его live-событием; выбранная кодировка (или `BRD_ENC_AUTO`) возвращается в `open_flow`. Контролы — одной строкой с `AddText`-подписью Encoding, без visual group/`MakeProminent`.

**Не можем.** Встроить наш live preview в системный Open нельзя: shell preview-pane не хостит чужой контрол и не управляется приложением; старый docking hack на Win11 23H2 не работает. Shell preview не знает про выбранную кодировку. Поэтому встроенный Open остаётся с нашим превью и «Detected:»; системный даёт нативный диалог + Encoding/Auto-detect (а Save — Encoding/EOL/BOM).

**Проверка.** `gate.bat` 52/52 + perf 3/3; `dumpbin /imports` без Win10-only статических импортов. Ручная проверка в боевом приложении (Open: Auto снят → combo, выбор кодировки, открытие) — за автором; приложение не запускалось.

## 2026-11-18 — Handoff: системные диалоги

**Итог.** `system_file_dialogs` (default off, `[settings]`, `PREF_FILE_DIALOGS`) доведён: нативные Open/Save (`win_dlg_system.cpp`, C++/COM, `ole32 uuid`); Open — Encoding/Auto-detect (combo задизейблен при Auto, live-включение по реальному клику), Save — Encoding/EOL/BOM с live-BOM; выбранные значения возвращаются в open/save flow; `FAIL` — fallback, `TOO_LONG` — тост; встроенные диалоги остаются default. Раскладка Save/Open — одна строка без visual group/`MakeProminent`, пустой footer убран. Подсказка в Settings удалена по решению автора; страница 204. Автор проверил системные диалоги вручную; замечаний нет.

**Handoff.** `docs/notes/handoff_system_dialogs_2026-11-18.md`: состояние, инварианты (`Advise` до `Add*`; control-events только на реальном вводе, программные `Set*` не события; одна строка с `AddText`; системные диалоги по теме Windows; наш preview в системный Open не встраивается), проверка, остаток (этап 1 darkmodelib+Auto/Light/Dark, иконки тулбара, Win7 VM, high contrast), HEAD `f4a4d63`.

**Проверка.** `gate.bat` 52/52 + perf 3/3; `test.bat fast` 51/51; `dumpbin /imports` по `bred4.exe` без Win10-only статических импортов.
## 2026-11-18 — План: этап 1, тёмная тема UI

**План.** Составлен `docs/notes/plan_dark_theme_2026-11-18.md` по handoff системных диалогов и пробе darkmodelib: настройка `theme=auto|light|dark` с миграцией legacy `dark_theme` в явные Light/Dark, вендоринг darkmodelib 0.77.0 статической библиотекой, C-слой палитры `win_chrome` и C++-шов `win_dark` с C-ABI. Тёмными становятся title bar, menu bar, тулбар, статус-бар, Settings, Goto, find, toast и TaskDialog; встроенные Open/Save остаются светлыми, системные IFileDialog следуют теме Windows. Иконки тулбара и Win7 — отдельные шаги.

**Решения.** Auto — default новых установок; chrome темнеет только при `win_dark_capable()` (Win10+), поэтому на Win7 Dark даёт тёмный редактор и светлый chrome. Live Apply и Auto-follow идут через `settings_apply`/`WM_SETTINGCHANGE` без пересоздания окон. Тесты не линкуют dmlib: все связи через C-хук `win_chrome`, в тестах он NULL.

**Доки.** Исправлены устаревшие утверждения о `IFileDialogControlEvents` в `docs/PLAN.md` и `memo/facts-windows.md`: реальный ввод даёт QI и live-события, программные `Set*` — нет.

**Проверка.** Код не менялся; сборка и тесты не запускались. Изменения — только docs/memo.
## 2026-11-18 — Аудит плана тёмной темы

**Аудит.** План `docs/notes/plan_dark_theme_2026-11-18.md` сверен с исходниками darkmodelib 0.77.0 (копия в `temp/dark_probe1/third_party`) и боевым кодом. Найдено и исправлено четыре фактические ошибки и четыре пробела; план правлен in place.

**Ошибки.** (1) HC: dmlib `isEnabled()` и ctlcolor-пути high contrast НЕ проверяют — HC гейтит только hook-и GetSysColor/меню (`g_darkModeActive`), явный Dark при HC даст тёмный chrome собственными кистями; старая формулировка «dmlib сам не включает тёмный chrome при HC» неверна. (2) Светлая тема: `isEnabled()` возвращает true для `DarkModeType::light` — dmlib перехватывает WM_CTLCOLOR и в light; для гарантированного pass-through светлая переведена на `classic` (config 3). (3) «win_dlg_goto.c компилируется в тестах» — он только в app. (4) Popup-меню темятся dmlib и на Win10 1809+ (`AllowDarkModeForApp`/`FlushMenuThemes`), риск сужен до Win7.

**Пробелы.** Добавлены: побочные эффекты `initDarkModeEx` (`setSysColor` COLOR_WINDOW/WINDOWTEXT/3DFACE + `updateCommonDlgsBrushes` — в dark GetSysColor подменён, legacy-диалоги частично красятся без наших вызовов); линковка `win_chrome.c` (+`win_theme.c`) в test_find/test_edit/test_prefs; пост-резолв парсера `theme`/legacy при одном проходе; WS_GROUP у radio-группы в Settings-шаблоне. Уточнены: hook-сигнатура `void(*)(HWND)`, `win_chrome_set` строго до apply, перерисовка frame (menu bar) после смены конфига, capability через `InitDarkMode` (major==10, Win7 отсечён), `win_prefs_effective_equal` кормит доступность Apply (`win_dlg_settings.c:324`).

**Проверка.** Код не менялся; изменения — только `docs/notes/plan_dark_theme_2026-11-18.md`.
## 2026-11-19 — Этап 1: тёмная тема UI (darkmodelib)

**Каркас.** darkmodelib 0.77.0 вендорен в `third_party/darkmodelib` (MPL-2.0, файлы upstream не менялись), статическая цель `bred4_darkmodelib` (C++20, `/W0`, `_DARKMODELIB_NO_INI_CONFIG`, `_DARKMODELIB_CUSTOM_MEM=0x002`), линкуется только в `bred4`. Слои по плану: `win_chrome.{h,c}` — палитра из `BrdTheme`, кисти, флаг dark, хук `WinChromeThemeWindowFn(HWND)`; `win_dark.{h,cpp}` — C-ABI над dmlib. Тестовые таргеты получают `$<TARGET_OBJECTS:bred4_chrome_objs>` (test_edit/matrix/monkey/monkey_split/monkey_block/find/prefs; prefs ещё и `render/win_theme.c`) и остаются светлыми — dmlib в тесты не попадает.

**Настройка.** `dark_theme` (bool) заменён на `theme` (`WinThemeMode` auto/light/dark, ключ `theme=auto|light|dark`; legacy читается как явные Light/Dark, `theme` главнее независимо от порядка строк — пост-резолв в парсере). Резолвер — header-only inline в `win_prefs.h`: win_ui.c живёт в object-библиотеках монго-тестов, которые win_prefs.c не линкуют. Settings → Application — radio-группа Auto/Light/Dark вместо чекбокса (2162–2164, WS_GROUP). Хук `win_chrome_theme_window` в Settings (init/Apply/`WM_SETTINGCHANGE`) и Goto (init/`WM_SETTINGCHANGE`).

**Применение.** Стартап: `win_dark_init` → `win_ui_init(..., system_dark)` → `win_chrome_set` → после `build_menus` `win_dark_apply_chrome` + find/toast theme, до `ShowWindow`. Live — `apply_theme_dark` в `win_main.c` (editor palette + chrome + find + toast), один путь для Apply/OK и `WM_SETTINGCHANGE` (Auto-follow). `WM_DPICHANGED` повторяет apply — тулбар пересоздаётся, шов перетемирует новый HWND. Задача `win_dark_theme_window` различает tooltip (`TOOLTIPS_CLASSW` → `setDarkTooltips`), диалоги в dark через `setDarkWndNotifySafeEx`, в light (classic) — pass-through. TaskDialog — `win_dark_task_dialog` (`darkTaskDialogIndirect` при dark-хроме); About переведён на `TASKDIALOGCONFIG`.

**Ловушки по факту сборки.** Заголовкам швов нужны `extern "C"` guards (LNK2019: C-код искал undecorated, C++ экспортировал mangled) — как и предупреждал handoff по win_dlg_system. `win_prefs_theme_effective` из win_prefs.c разваливал линковку ~15 тестов — перенесён в header inline. Светлая тема — `DarkModeType::classic` (3), не `light` (0): при light `isEnabled()` true и dmlib продолжает перехватывать `WM_CTLCOLOR*`; при classic — гарантированный pass-through. Подклассы dmlib guard-ятся `isEnabled()`, поэтому dark→light без снятия subclass безопасно (совпадает с пробой).

**Проверка.** `build.bat Debug` — чисто; `test.bat fast` 51/51; `gate.bat` — Debug 52/52 + perf 3/3; `dumpbin /imports` по `bred4.exe` — только Vista+ (dwmapi/shlwapi/advapi32), Win10-only статических импортов нет. Ручная приёмка (Auto/Light/Dark, live-переключение, смена темы Windows) — за автором, приложение не запускалось. Остаток: иконки тулбара (решение по скриншоту), HC+Dark, Win7-VM.
## 2026-11-19 — Фикс: фон диалогов в тёмной теме

**Симптом.** Settings в тёмной теме: title bar и контролы тёмные (чекбоксы/кнопки/листбокс — owner-draw dmlib), но фон самого диалога и страниц белый; подписи static — чёрные на белом, подписи чекбоксов — светло-серые (цвет 212 из тёмной палитры) на белом — выцветшие.

**Механика.** `WM_ERASEBKGND` диалога красится кистью класса `#32770` (светлая) — `setDarkWndNotifySafeEx` её не перекрывает (erase-bg-подкласс dmlib — отдельный вызов, в пробе ставился только на главное окно). `WM_CTLCOLOR*` от контролов внутри дочерних страниц (`CreateDialogParamW` → `#32770` child) отвечает менеджер диалога страницы кистью фона страницы и **не всплывает** до `hdlg`, где стоит ctlcolor-подкласс dmlib, — поэтому single-level диалоги в пробе темнели, а наши страницы оставались светлыми.

**Решение.** В `win_dark_theme_window` (dark-ветка): `setWindowEraseBgSubclass(wnd)` на сам диалог + `EnumChildWindows`: каждой вложенной `#32770` — `setWindowEraseBgSubclass` (фон) и `setWindowCtlColorSubclass` (static/ectl-цвета на непосредственном родителе, без расчёта на всплытие). Класс `#32770` ловится `GetClassNameW`; в classic оба подкласса pass-through, светлая тема не меняется.

**Проверка.** `build.bat Debug` чисто; `test.bat fast` 51/51. Ручная перепроверка Settings/Goto в dark и live-переключение — за автором (приложение агентом не запускалось).
## 2026-11-19 — Приёмка тёмной темы: круг 1 правок

**Таск-диалоги (About, prompt'ы) — снова светлые.** `darkTaskDialogIndirect` красит их через IAT-хук `TaskDlgTheme`, а цвет главной инструкции берёт из системного класса `DarkMode_Explorer::TaskDialog` (`GetThemeColor`), на этой Win11 23H2 он — нечитаемый синий на тёмном (fallback константы dmlib — только если класса нет). API переопределения нет, вендоренные файлы не патчим — `win_dark_task_dialog` возвращён на plain `TaskDialogIndirect` с комментарием. Если захочется тёмных — точечный патч вендоренной копии (MPL позволяет), решение за автором.

**Скроллбары.** Включён `_DARKMODELIB_USE_SCROLLBAR_FIX=2` в `bred4_darkmodelib`: IAT-хук comctl32 `OpenNcThemeData` (ord 49) подменяет класс на `Explorer::ScrollBar` — все themed-скроллбары (листбокс Settings, выпадающие списки) тёмные. Нюанс: значение `=1` не линкуется — dmlib-враппер `enableDarkScrollBarForWindowAndChildren` ссылается на функцию, компилируемую только при `>1` (upstream inconsistency); работает `=2`. У главного окна перманентных скроллбаров нет; если автор видел их где-то конкретно — уточнить по скриншоту.

**Заголовок Settings.** Пустой caption — не регресс темы: в шаблоне `IDD_SETTINGS` никогда не было `CAPTION`. Добавлен `CAPTION "Settings"`.

**Тулбар.** Глифы tools24.bmp нарисованы для светлого фона — на тёмном едва видны. Stopgap: при сборке strip'а в dark `recolor_strip_for_dark` перекрашивает пиксели (face с lum>=200 остаются под ключ прозрачности, прочие лерпятся к белому 60% с сохранением оттенков; GetDIBits/SetDIBits 32bpp по DDB). При live-переключении темы `win_toolbar_set_dpi(g_dpi)` пересоздаёт тулбар до `win_dark_apply_chrome` (новый HWND получает подклассы шва). Качественное решение — отдельный тёмный набор иконок, решение за автором.

**Проверка.** `build.bat Debug` чисто; `test.bat fast` 51/51. Live-переключение Auto/Light/Dark по Apply автор проверил — работает. Повторная приёмка (таск-диалоги светлые, скроллбары, тулбар, заголовок Settings) — за автором.
## 2026-11-19 — Приёмка тёмной темы: круг 2

**Таск-диалоги — снова тёмные, с патчем.** Прошлый откат в светлые снят: причина синего текста — системный класс `DarkMode_Explorer::TaskDialog` отдаёт цвет инструкции светлой темы (тёмно-синий), нечитаемый на тёмной панели, а fallback-константы dmlib (`kMainTextClr` = светло-циан, `kOtherTextClr` = белый) читаемы. Сделан **единственный локальный патч вендоренной копии** — `DmlibHook.cpp` (`TaskDlgTheme::hook`): после чтения фона из класса цвета текста инструкции/контента принудительно ставятся на fallback; помечено `// bred4`, зафиксировано в `UPSTREAM.txt` и `docs/third_party.md` (MPL-2.0 допускает, изменённый файл остаётся под MPL). `win_dark_task_dialog` опять зовёт `darkTaskDialogIndirect`.

**Non-client скроллбары.** Панели создаются с `WS_VSCROLL|WS_HSCROLL` (`win_edit_ctl.c:24`); comctl32-хук `OpenNcThemeData` их не покрывает — он красит только scrollbar-контролы (выпадающие списки и т.п.). В `win_dark_apply_chrome` добавлен `theme_nc_scrollbars`: `SetWindowTheme(wnd, dark ? L"DarkMode_Explorer" : L"", nullptr)` для главного окна и обеих панелей (в light — сброс); сигнатура получила `HWND panes[2]`, обновлены все три вызова.

**Тулбар, второй заход.** Лерп к белому на 60% выглядел хуже исходного (размытые светлые пятна). Заменён на HSL-инверсию lightness только у глиф-пикселей: `ColorRGBToHLS` → `l = 255 - l` → `ColorHLSToRGB` (hue/saturation сохраняются, чёрные глифы → белые, оттенки цветной иконки остаются), face-пиксели (lum ≥ 200) не трогаются и остаются под ключ прозрачности.

**Проверка.** `build.bat Debug` чисто; `test.bat fast` 51/51. Повторная приёмка — за автором: тёмные таск-диалоги с читаемым текстом, тёмные NC-скроллбары панелей, тулбар, заголовок Settings.
## 2026-11-19 — Проба: сравнение тулбаров (original vs recolored)

**Что сделано.** В `temp/dark_probe1` (не коммитится) добавлен режим `--toolbars`: окно с двумя тулбарами на тёмном chrome — сверху исходный `tools24.bmp` без модификаций, снизу текущая перекраска bred4 (HSL-инверсия lightness у пикселей с lum<200, face-пиксели остаются под ключ прозрачности). Оба — с боевыми размерами (icon 24, btn 32, pad 4, indent 6) и всеми иконками стрипа. Автопрогон делает снимок `build/auto_toolbars.bmp` (окно) и завершается; PNG-копии и 3×-зум — `auto_toolbars.png`, `auto_toolbars_zoom.png`.

**Наблюдение.** Исходные иконки на тёмном фоне читаются лучше, чем ожидалось: светлые «бумажные» заливки видны, но тёмные контуры (ножницы, стрелки undo/redo, «А», «Z») сливаются с фоном. Перекраска поднимает контраст именно этих контуров, сохраняя оттенки цветных глифов (палитра, синие стрелки светлеют, но остаются синими). Решение по иконкам (оставить перекраску / отдельный тёмный набор) — за автором по снимкам.

**Ловушка.** `TB_AUTOSIZE` без `CCS_NOPARENTALIGN` прибивает тулбар к верху родителя — два стрипа в пробе сначала встали в одну точку; для абсолютного позиционирования флаг обязателен.

**Запуск.** Из `temp/dark_probe1`: `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`, затем `./build/dark_probe1.exe --toolbars`; снимки в `build/`.
## 2026-11-19 — Проба: интерактивный режим сравнения тулбаров

**Правка.** `--toolbars` теперь интерактивный: окно остаётся открытым (главное окно пробы скрывается), закрытие окна сравнения завершает процесс. Автоснимок — отдельный флаг `--toolbars-auto` (снимает `build/auto_toolbars.bmp` и выходит). Причина: короткий автопрогон мигал и не давал рассмотреть, автор его не увидел.

**Проверка.** `--toolbars-auto` — снимок ok, exit 0; `--toolbars` — процесс живёт, в логе «interactive window shown; close it to exit», штатное закрытие по PID даёт `probe exit`.
## 2026-11-19 — Handoff: тёмная тема UI (этап 1 закрыт)

**Итог.** Этап 1 принят автором: настройка Auto/Light/Dark (`theme=auto|light|dark`, миграция legacy `dark_theme`, default Auto, radio в Settings, `CAPTION "Settings"`), тёмный chrome на вендоренном darkmodelib 0.77.0 (один локальный патч `DmlibHook.cpp` — цвета текста TaskDialog из fallback, помечен `bred4`), C-слой `win_chrome` + C++-шов `win_dark` (extern "C", тесты dmlib не линкуют), светлая тема на classic (pass-through). Тёмные: title bar, menu bar, popup-меню, тулбар, статус-бар, Settings, Goto, find, toast, TaskDialog; встроенные Open/Save светлые, системные IFileDialog по теме Windows. Скроллбары: контролы — IAT-хук (`_DARKMODELIB_USE_SCROLLBAR_FIX=2`), non-client у панелей — `SetWindowTheme(L"DarkMode_Explorer")`. Тулбар: HSL-перекраска глифов при сборке strip'а; сравнение в пробе (`--toolbars` / `--toolbars-auto`) — автор признал перекрашенный вариант лучше, отдельный набор иконок — позже.

**Handoff.** `docs/notes/handoff_dark_theme_2026-11-19.md`: состояние, инварианты и ловушки (extern "C", header-only резолвер, erase-bg + вложенные `#32770` страницы, non-client скроллбары, `_DARKMODELIB_USE_SCROLLBAR_FIX=1` не линкуется, GetSysColor-подмена в dark, пересоздание тулбара на DPI/теме, патч dmlib не терять при апдейте), проверка, остаток (тёмный набор иконок, HC, Win7-VM, Win10), HEAD `4107e67`.

**Проверка.** `gate.bat` — Debug 52/52 + perf 3/3; `test.bat fast` 51/51; `dumpbin /imports` по `bred4.exe` — только Vista+ API, Win10-only статических импортов нет.

## 2026-11-19 — High contrast: тема следует системной палитре

**Поведение.** High contrast перекрывает настройку `theme` целиком: chrome остаётся classic (dmlib не активен), редактор получает новую палитру `WIN_THEME_SYSTEM`, собранную из `GetSysColor` (`COLOR_WINDOW/WINDOWTEXT/GRAYTEXT/BTNFACE/HIGHLIGHT`). Сохранённые Auto/Light/Dark продолжают храниться в settings.ini и возвращаются, как только HC выключат; живая реакция — существующий `WM_SETTINGCHANGE` → `theme_follow_system` → `apply_theme_kind`. Работает и на Win7 (dmlib там no-op, а палитра HC от него не зависит).

**Решения по палитре.** Цвета синтаксиса сведены к цвету текста — фиксированная палитра на произвольной HC-схеме даёт нечитаемые комбинации. Выделение и подсветка скобок — системный highlight, подмешанный наполовину к фону окна: рендер не умеет менять цвет текста под выделением, и на светлых HC-схемах (Desert/Night sky) сплошной highlight оставил бы тёмный текст на тёмно-синем. Зигзаг диагностики — цвет текста (красный в HC не гарантирован), crosshair и блок overwrite — цвет текста с alpha 0.35/0.45, прогресс скана — highlight с alpha 0.5, номера строк — `COLOR_GRAYTEXT`.

**Код.** `render/win_theme.{h,c}` — `WIN_THEME_SYSTEM` и сборка палитры (`from_ref`/`blend_toward`); `win_ui_theme_kind(mode, system_dark, high_contrast)` — единственный резолвер (тестируемый, без OS-вызовов; `win_prefs_theme_effective` остался базовым inline-примитивом в `win_prefs.h`); `win_ui_init` принимает `high_contrast`; в `win_main.c` `apply_theme_dark(bool)` заменён на `apply_theme_kind(int)` (ранний выход по равенству вида), `settings_apply` сравнивает виды, а не bool; `win_dark_high_contrast()` в `win_dark.{h,cpp}` (`SPI_GETHIGHCONTRAST`/`HCF_HIGHCONTRASTON`), значение пишется в строку инициализации dmlib.

**Тулбар.** `recolor_strip_for_dark` теперь включается и при светлом chrome, если фон системной темы тёмный (тёмные HC-схемы), и пропускает пиксели цвета `COLOR_BTNFACE` — это ключ прозрачности, который `LR_LOADMAP3DCOLORS` запекает в стрип при загрузке; без защиты на тёмной HC-схеме face-пиксели инвертировались бы в белые квадраты.

**Ловушки.** IAT-хук `GetSysColor` у dmlib стоит только в comctl32, поэтому `GetSysColor` из нашего exe (`win_chrome`, палитра HC) возвращает настоящие системные цвета даже когда dmlib сконфигурирован на dark; HC-палитру можно строить оттуда без обходов. Ключ прозрачности тулбара comctl32 берёт через свой (подменённый) `GetSysColor`, а `LoadImage` мапит 3D-цвета настоящим — на этом расходятся face-пиксели и ключ, отсюда защита по цвету. В light/HC `win_dark_apply_chrome` по-прежнему вызывается (classic, сброс `SetWindowTheme`), поэтому переключение HC↔dark не оставляет explorer-темы на NC-скроллбарах.

**Проверка.** `build.bat Debug` чисто; `gate.bat` — Debug 52/52 + perf 3/3; `test.bat fast` 51/51. Новые тесты: `EditUi.ThemeKindResolvesModeAndEnvironment` (HC перекрывает все режимы, `win_ui_init` отдаёт SYSTEM), `render.system_theme_uses_system_colors` (палитра из `GetSysColor`, синтаксис = текст).

**Дальше.** GUI-приёмка за автором: включить контрастную тему (Night sky и светлую), проверить редактор, выделение, gutter, find/toast, тулбар и Settings; радиогруппа темы в Settings остаётся активной и хранит выбор, но при HC не влияет — подпись/дизейбл при желании автора.

## 2026-11-19 — GUI-приёмка HC через Computer Use

**Стенд.** Запущен `build/bred4.exe` (Debug) из корня; через Settings → Accessibility → Contrast themes выбрана Night sky (тёмная HC-схема), затем возвращена None. До начала `Flags=126` (HC off), после — снова 126; системная тема восстановлена. Второй экземпляр открыт с `src/core/brd_search.c` для подсветки/выделения.

**Проверено.** Тема применилась к живому окну: в логе `theme: editor=2 chrome=0` сразу после Apply. Редактор — чёрный фон/белый текст из системных цветов, gutter с номерами, синтаксис без цветов (все токены одним цветом), выделение и EOL-зона видны, crosshair читается; title bar, меню, статусбар и non-client скроллбары — системные HC-цвета, тулбар читаем и без белых квадратов (защита ключевого цвета работает). Возврат на None вернул тёмную тему: `theme: editor=1 chrome=1` (в обоих экземплярах), подсветка синтаксиса и фиолетовое выделение на месте. Settings открывается по `Alt+Enter`, страница Application с radio Auto/Light/Dark и остальными контролами на месте, Cancel закрывает.

**Ограничения Computer Use.** Owned popup'ы не снимаются: Settings (`#32770`) и find-виджет (`Bred4FindWnd`, layered) дают `invalid_target` при capture, AX-дерево при этом полное — цвета диалога и виджета глазами не проверены. В UWP Settings координатные клики игнорируются, `AXPress` на карточках тем — no-op; работает путь combo → строка темы → Apply. Клик по меню фонового окна не открывает меню, `Alt+T` не раскрывает (меню-мнемоника в CUA ненадёжна) — Settings вызывался акселератором `Alt+Enter`.

**Случайная правка.** Связка `Alt+T` → `Return` вставила перевод строки в открытый файл; отменено `Ctrl+Z`, титул вернулся к чистому, файл на диске не менялся. Оба экземпляра закрыты по PID (`taskkill //PID`, без `/F`), лог чистый: `flo exit: 0 live blocks, 0 bytes` и `=== bred4 exit ===`.

**Итог.** HC в Night sky работает end-to-end; остаток — светлая HC-схема и цвета owned-popup'ов.

## 2026-11-19 — Windows-сторона mac-фикса: неизвестный счётчик клеток ≠ EOL

**Фикс с мака.** Коммит `eebd9b3` «Treat unknown line-cell counts as unresolved, not EOL»: `brd_grid_col_of_cell` больше не зовёт unbounded `brd_grid_line_cells`; сначала bounded-счётчик, затем goal-anchored окно, `UINT32_MAX` = «разрешить не удалось», `line_len` — только при доказанном конце. План — `docs/notes/plan_macos_caret_unknown_cells_2026-11-19.md`.

**Проверка Win32.** После fast-forward сборка чистая, `test.bat full` — 52/52, `gate.bat` — perf 3/3. Контракт на стороне Win32 в основном уже был корректен: `win_edit_view.c:col_of_cell` превращает `UINT32_MAX` в `-1`, вертикальные переходы (`LINE_UP/DOWN`, `PAGE_*`, `SCREEN_*`) при `-1` сохраняют колонку, `win_edit_restore_view_at_cell` проверяет `col != UINT32_MAX`, `set_caret_cell` для известных счётчиков не изменился.

**Найдено и исправлено.** В `win_edit_block.c` два прямых вызова полагались на приведение: `axis_row_insert_span` проверял `int col < 0` (на MSVC `UINT32_MAX` → -1 — работало по знаку), а `axis_split_tab_at` кастовал результат в `uint32_t` и отдавал `0xFFFFFFFF` в `brd_doc_enter`, где отрицательный col клампится к 0 — ось на stale мега-строке расщепила бы строку в начале вместо конца. Оба места теперь явно клампят `UINT32_MAX` к `brd_doc_line_len`; поведение для известных счётчиков прежнее.

**Тест.** `Edit.AxisEnterStaleMegaLineSplitsAtEnd`: 500 000-байтная строка + таб в конце (cells stale) + короткая вторая строка, ось на клетке 1 000 000, Enter — строка 0 остаётся длиной 500 001, новая строка 1 пустая, всего 4 строки. Проверено экспериментом: тест зелёный и при откате защитного приведения — предшествующий `brd_grid_cluster_at_cell` прогревает deriv, и окно доказывает конец, то есть через этот путь `UINT32_MAX` не приходит; тест остаётся поведенческой страховкой, а не регрессией приведения.

**Документация.** `memo/facts-common.md` — контракт `brd_grid_line_cells_bounded`/`brd_grid_col_of_cell` и правило «неизвестно ≠ EOL»; `docs/PLAN.md` — пункт про Win32-сторону и backlog `set_caret_cell` (cell-first fallback не менялся).
