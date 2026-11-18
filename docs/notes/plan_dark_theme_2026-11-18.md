# План: этап 1 — тёмная тема UI (18.11.2026)

Контекст: `docs/notes/handoff_system_dialogs_2026-11-18.md`,
`docs/notes/dark_probe_2026-11-18.md`. Ветка `main`, HEAD `f4a4d63`.

## Что уже есть

- Редактор умеет Light/Dark: `render/win_theme.{h,c}` (`BrdTheme`),
  `WinUiState.theme`, чекбокс `dark_theme` в `[settings]`. Меняется на
  лету через `settings_apply`.
- Проба `darkmodelib` 0.77.0 на Win11 23H2 подтвердила тёмный title bar,
  menu bar, popup-меню, тулбар, статус-бар, Settings с live-переключением,
  find-подобный popup, toast и TaskDialog. Код и лимиты —
  `docs/notes/dark_probe_2026-11-18.md`.
- Встроенные `GetOpenFileName`/`GetSaveFileName` остаются default;
  системные `IFileDialog` — опция `system_file_dialogs`.

## Границы этапа

**В этап:** настройка Auto/Light/Dark и миграция; тёмный chrome главного
окна; наши диалоги, find, toast и TaskDialog; live-переключение; Auto
следует системной теме; единая палитра chrome из `BrdTheme`.

**Вне этапа:** тёмные встроенные Open/Save (проба показала половинчатый
результат — shell не красится, оставляем светлыми); системные
`IFileDialog` (следуют теме Windows); иконки тулбара (решение после
визуальной оценки); полноценный high contrast; Win7 (там dmlib no-op —
тёмный только редактор).

## Решения

### Настройка

- `WinThemeMode { AUTO = 0, LIGHT = 1, DARK = 2 }`, поле `theme` вместо
  `bool dark_theme`.
- `[settings] theme=auto|light|dark`. Новый ключ главнее legacy; если
  `theme` нет, `dark_theme=0/1` мигрирует в **явные** Light/Dark (не в
  Auto). Если нет ни того, ни другого — Auto (default новых установок,
  решение автора).
- Сериализатор пишет только `theme`; `dark_theme` больше не пишется.
  Обратная совместимость со старыми сборками не поддерживается
  (форматы несовместимы, сброс допустим).
- Merge/equal/effective_equal/flush: `theme` участвует как прежний
  `dark_theme` (`PREF_THEME`), поведение field-level merge не меняется.
- Settings → Application: вместо чекбокса строка
  `Theme:` + три radio в один ряд (Auto/Light/Dark). Вертикальный ритм
  страницы (204 единицы) сохраняется; `Use system file dialogs` и
  `Font size` остаются на местах.

### Слои

- `win_chrome.{h,c}` — чистый C, без darkmodelib. Владеет resolved-палитрой
  `COLORREF` (выводится из `BrdTheme`), кистями для WM_CTLCOLOR, флагом
  `win_chrome_is_dark()` и хуком `WinChromeThemeWindowFn(HWND, bool)`.
  Линкуется и в app, и в win32-тесты.
- `win_dark.{h,cpp}` — C++-шов с C-ABI над darkmodelib, линкуется **только**
  в `bred4`. Экспорт: `win_dark_init`, `win_dark_system_is_dark`,
  `win_dark_capable`, `win_dark_apply_chrome`, `win_dark_theme_window`,
  `win_dark_task_dialog`. C-код dmlib напрямую не зовёт.
- `third_party/darkmodelib/` — вендоренная копия 0.77.0 (upstream
  `e8ec95b`), файлы не меняются; отдельная статическая библиотека
  `bred4_darkmodelib` (C++20, `/W0`, без `/WX`). MPL-2.0 — запись в
  `docs/third_party.md`.
- Хук нужен, чтобы `win_find.c`/`win_dlg_settings.c`/`win_dlg_goto.c`
  (они компилируются в тестах) не тянули dmlib: в тестах хук NULL и
  поведение остаётся светлым системным.

### Резолв темы

```
effective_dark = mode == AUTO ? system_dark :
                 mode == DARK
chrome_dark    = effective_dark && win_dark_capable()   /* Win10+ */
```

- `system_dark` — `AppsUseLightTheme` (dmlib `isDarkModeReg`); ключа нет /
  Win7 → light.
- `win_dark_capable()` — Win10+; на Win7 Dark даёт тёмный редактор и
  светлый chrome, как зафиксировано в handoff. Иначе кастомные
  find/toast стали бы тёмными, а их стандартные контролы — светлыми.
- High contrast в этом этапе специально не обрабатывается: dmlib сам не
  включает тёмный chrome при HC, редактор следует явной настройке (как
  сейчас). Полный HC — backlog.
- `win_theme_effective(mode, system_dark)` — чистая функция в
  `win_prefs.c`, тестируется без окна.

### Поверхности

| Поверхность | Как темизируется |
|---|---|
| Title bar главного окна | `setDarkTitleBarEx` (DWM) |
| Menu bar | `setWindowMenuBarSubclass` |
| Popup-меню | системная тёмная тема Win11; на Win10 проверить, не блокер |
| Тулбар | dmlib child-theme + `setDarkLineAbovePanelToolbar` + tooltips |
| Статус-бар | `setStatusBarCtrlSubclass` (через child-theme) |
| Редактор | `BrdTheme` (уже есть) |
| Settings, Go to Line | `setDarkWndNotifySafeEx` + `setChildCtrlsTheme` на диалоге |
| Find popup | dmlib для стандартных контролов; своя заливка/рамка/карандаш — из `win_chrome` |
| Toast | своя заливка и текст из `win_chrome` |
| TaskDialog (prompt/About) | `darkTaskDialogIndirect` + `DarkTaskDlgCallback` |
| Встроенные Open/Save | **не трогаем**, остаются светлыми |
| Системные IFileDialog | следуют теме Windows, без изменений |

Цвета: `background` = `BrdTheme.bg`, `text` = `BrdTheme.text`,
`ctrlBackground` = `BrdTheme.gutter`, `darkerText` = `BrdTheme.dim`,
`errorBackground` — из `BrdTheme.error`; edge/hot/disabled/highlight —
константы `win_chrome.c`, подбираются на приёмке. Светлая тема —
`setDefaultColors(true)`, системные цвета, как сейчас.

### Порядок

- `win_log_init` → `win_dark_init` → prefs → `win_ui_init(..., system_dark)`
  → создание окон/меню → `win_chrome_set` + `win_dark_apply_chrome(...)`
  → `ShowWindow`. Так первый кадр уже в нужной теме, без мигания.
- Live Apply в Settings: `settings_apply` пересчитывает effective-тему,
  обновляет палитру редактора, chrome, find и toast; сам модальный диалог
  после callback вызывает хук и перекрашивается без пересоздания.
- OK: тема применяется в `settings_flow` после закрытия диалога — тот же
  путь `settings_apply`.
- Auto: `WM_SETTINGCHANGE` пересчитывает `system_dark`; если effective
  изменился — тот же путь применения. Открытые Settings/Goto получают
  `WM_SETTINGCHANGE` сами и перекрашиваются хуком. Сравнение темы до
  применения защищает от шторма сообщений.

## Шаги

### 1A. Каркас (невидимый, поведение не меняется)

1. Скопировать `temp/dark_probe1/third_party/darkmodelib` в
   `third_party/darkmodelib` (include, src, licenses, UPSTREAM.txt).
2. CMake: цель `bred4_darkmodelib` (C++20, `/W0`, `_DARKMODELIB_NO_INI_CONFIG`,
   `_DARKMODELIB_CUSTOM_MEM=0x002`, `STRICT_TYPED_ITEMIDS`, `SUPPORT_UTF8`,
   `VC_EXTRALEAN`), SYSTEM-include, линковка dwmapi/uxtheme/comctl32/gdi32/
   shlwapi/user32; подключить к `bred4`.
3. `win_chrome.{h,c}`: палитра из `BrdTheme`, кисти, флаг, хук.
4. `win_dark.{h,cpp}`: init + capability + system dark + логи
   версии/режима; пока без применения.
5. Prefs: `WinThemeMode`, ключ `theme`, миграция, merge/equal/flush,
   `win_theme_effective`; тесты в `test_prefs_win32`; правка
   `test_edit_win32` под новый `win_ui_init`.
6. Build + fast-тесты. Тема ещё нигде не применяется.

### 1B. Тёмный UI (видимый результат)

1. Startup/apply: `win_dark_init`, resolve, `win_chrome_set`,
   `win_dark_apply_chrome`, порядок до `ShowWindow`.
2. `settings_apply`: live-переключение темы; `win_find_apply_theme`,
   `win_toast_apply_theme`.
3. Settings page: radio Auto/Light/Dark, collect/init, хук после Apply.
4. Goto: хук на `WM_INITDIALOG` и `WM_SETTINGCHANGE`.
5. Find: цвета из `win_chrome` (CTLCOLOR, фон, рамка, карандаш), хук для
   стандартных контролов и tooltip.
6. Toast: цвета из `win_chrome`.
7. TaskDialog: `dlg_buttons` и About через `win_dark_task_dialog`.
8. `WM_SETTINGCHANGE` в главном окне: Auto-follow.
9. Лог применения темы (mode/effective/capable/system/build).
10. Ручная приёмка автором; скриншоты — для решения по иконкам.

### 1C. Иконки тулбара

После визуальной оценки боевого тулбара: (а) явный `TB_SETCOLORKEY` по
фону BMP, (б) пересборка растянутого BMP с заменой фона на цвет chrome,
(в) отдельный тёмный набор. Причина: `LR_LOADMAP3DCOLORS` запекает
светлый button-face в DDB; в тёмном тулбаре это даёт светлые плитки.
Решение — за автором по скриншоту.

### 1D. Гейт, доки, Win7

`gate.bat`, `test.bat fast`, `dumpbin /imports` (нет Win10-only статических
импортов), `test_hermetic`/`fs_policy`. Обновить PLAN, ARCHITECTURE,
third_party, memo. Win7: `DebugStatic` + импорт-аудит + VM-прогон
(тёмный редактор, светлый chrome, системные диалоги светлые).

## Тесты и приёмка

- `test_prefs_win32`: default Auto; миграция `dark_theme=0/1`; `theme`
  главнее legacy; round-trip `theme`; merge между инстансами;
  `win_theme_effective` для Auto/Light/Dark; `win_prefs_effective_equal`
  видит разницу тем.
- `test_edit_win32`: сигнатура `win_ui_init`; поведение пера не меняется.
- `test_find_win32`: существующие кейсы остаются светлыми (хук NULL).
- `test_hermetic`: dmlib не линкуется в тесты, окон не появляется.
- Ручная приёмка: fresh settings → Auto; на Win11 с тёмной системой всё
  тёмное; Light/Dark переключаются live в открытом Settings; смена темы
  Windows при Auto подхватывается; выбор переживает рестарт; Settings,
  Goto, find, toast и prompt-диалоги читаемы; встроенные Open/Save
  светлые, системные — по теме Windows.
- Затем решение по иконкам (1C) и отдельный Win7-прогон (1D).

## Риски и ловушки

- **Тулбар:** цветовой ключ BMP не совпадёт с тёмным фоном — до решения
  1C возможны светлые плитки. Это ожидаемо, не баг темы.
- **Popup-меню на Win10:** на Win11 тёмные через ForceDark; на Win10
  могут остаться светлыми. Проверить при появлении машины; не блокер.
- **Find popup:** `WS_EX_LAYERED` + своя отрисовка + dmlib-subclass.
  В тёмной теме WM_CTLCOLORSTATIC перехватывает dmlib, в светлой — наш
  обработчик; не дублировать владельца цвета. Tooltip темизировать
  отдельно.
- **Settings:** страницы — дочерние диалоги; хук ставить после
  `place_pages`/`show_page`, иначе контролы страниц не попадут в
  `EnumChildWindows`.
- **Порядок dmlib:** `initDarkModeEx` до создания окон; `setThemeColors`
  до `setChildCtrlsTheme`; `setDarkModeConfigEx` при каждом переключении.
- **Тесты:** dmlib не должен попасть в тестовые таргеты (герметичность и
  лишняя C++-линковка). Все связи — через `win_chrome`-хук.
- **Win7:** dmlib no-op; `Dark` — тёмный редактор, светлый chrome.
  Статические импорты проверить `dumpbin` после линковки.
- **Release:** шов компилируется с `/W4 /WX`; dmlib — `/W0`. Release-гейт
  только по указанию автора.

## Файлы

Новые: `third_party/darkmodelib/**`, `src/platform/win32/win_chrome.{h,c}`,
`src/platform/win32/win_dark.{h,cpp}`.

Правки: `CMakeLists.txt`, `src/platform/win32/win_prefs.{h,c}`,
`win_ui.{h,c}`, `win_main.c`, `win_dlg_settings.c`, `win_dlg_goto.c`,
`win_find.{h,c}`, `win_toast.{h,c}`, `res/bred4.rc`, `res/dlg_ids.h`,
`tests/test_prefs_win32.c`, `tests/test_edit_win32.c`.

Доки: `docs/PLAN.md`, `docs/ARCHITECTURE.md`, `docs/third_party.md`,
`memo/facts-windows.md`, `memo/log-windows.md`.
