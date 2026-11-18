# Проба darkmodelib: тёмный хром и файловые диалоги

Дата: 2026-11-18. Отдельный probe-проект `temp/dark_probe1` (в `.gitignore`),
`darkmodelib` 0.77.0, upstream commit `e8ec95b`, файлы библиотеки не менялись.

## Стенд

- Windows 11 23H2, build 22631; системная тема тёмная
  (`AppsUseLightTheme=0`, `SystemUsesLightTheme=0`), high contrast off.
- VS 2026, CMake/Ninja, C++20; `_WIN32_WINNT=0x0601`,
  `_DARKMODELIB_NO_INI_CONFIG`, `_DARKMODELIB_CUSTOM_MEM=0x002`.
- Реальный `res/tools24.bmp` для тулбара, собственный dialog-шаблон,
  системные `IFileOpenDialog`/`IFileSaveDialog` и legacy
  `GetOpenFileName` + stc32-шаблон.
- Автопрогон: `dark_probe1.exe --auto`; лог `probe.log` рядом с exe,
  BMP-снимки конвертированы в PNG для просмотра.

## Матрица

| Проверка | Результат | Luma | Вывод |
|---|---|---|---|
| Главное окно, dark | title bar, menu bar, toolbar, statusbar, рабочая область тёмные | 32.9 | работает |
| Главное окно, light | как текущий светлый UI; палитра редактора светлая | 239.8 | светлая тема не сломана |
| Главное окно, auto (система dark) | тёмное, как dark | 32.9 | auto следует системе |
| Popup-меню, dark | File/контекстное меню тёмное | 54.3 | ForceDark покрывает popup-меню на Win11; отдельный hook не нужен |
| Popup-меню, light | светлое | 239.2 | согласовано с темой приложения |
| Settings-подобный диалог, dark | listbox, combo, edit, checkbox, radio, groupbox, кнопки тёмные; заголовок через DWM | 41.3 | контролы покрыты |
| Settings, light | светлый, как текущий | 227.3 | переключение туда-обратно |
| Live-переключение в открытом модальном диалоге | dark→light и light→dark без закрытия | — | сценарий Apply в Settings жизнеспособен |
| Find-подобный popup | edit/combo/checkbox/buttons тёмные; owner-draw кнопка и кастомная заливка — по цветам темы | 46.0 | ручная отрисовка find-бара совместима |
| Toast-подобная панель | кастомная заливка/текст тёмные | 44.9 | реализуется вручную |
| TaskDialog | тёмный, кнопки/иконка читаемы | 36.4 | `darkTaskDialogIndirect` работает |
| Системный Open (система dark) | полностью тёмный; preview-pane shell справа; Encoding/Auto-detect добавлены в боевом модуле | 38.0 | нативный диалог + выбор кодировки; нашего preview нет |
| Системный Open при **светлой теме приложения** и тёмной системе | тоже тёмный | 37.8 | диалог следует теме Windows, не приложению |
| Системный Save + Encoding/EOL/BOM в customize-area | контролы видны и тёмные; одна строка (Encoding/EOL + BOM) без visual group/`MakeProminent`; `OnFileOk` читает значения; ручной клик даёт QI + `OnItemSelected`/`OnCheckButtonToggled` | 43.8 | live-контролы работают; `Advise` до `Add*`; пустой footer убран |
| Legacy `GetOpenFileName` + stc32 + dmlib | title bar и наш нижний стрип тёмные, shell (список, навигация, стандартные combo) светлый | 108.7 | полностью без хаков не красится |
| Импорт-аудит probe-exe | `NO_WIN10_ONLY_STATIC_IMPORTS` | — | ранний Win7-сигнал чистый |

Luma — средняя яркость снимка, грубый классификатор; решающее — скриншоты.

## Ручная проверка IFileDialogControlEvents

Автопрогон с программными `SetSelectedControlItem`/`SetCheckButtonState`
не даёт ни QI, ни событий: диалог не считает программное изменение
пользовательским. Ручной клик по тем же контролам в пробном системном
Save дал:

```
sink: QI IFileDialogControlEvents
sink: OnItemSelected id=1001 item=2          // Encoding -> UTF-16 LE
sink: QI IFileDialogControlEvents
sink: OnCheckButtonToggled id=1003 checked=1 // BOM
```

Порядок `Advise` → `IFileDialogCustomize::Add*` (как в примере) соблюдён.
Вывод: control-events работают на реальном вводе; программные Set* их
не эмулируют. Для боевого системного Save можно делать Encoding/EOL/BOM
с live-включением BOM по выбранной кодировке и чтением значений на
`OnFileOk`.

## Что важно для реализации

- **darkmodelib годится для этапа 1.** Сборка C++20, инициализация,
  runtime-переключение и покрытие контролов/диалогов подтверждены.
- **Popup-меню не блокер.** На Win11 при тёмной теме приложения меню
  (включая MRU/контекстные popup’ы) тёмные; подкрашивается только
  non-client menu bar, popup’ы идут через системную тему.
- **Live Apply в Settings работает.** Диалог перекрашивается и в
  тёмную, и в светлую сторону без пересоздания; страницы/контролы
  обновляются через `setChildCtrlsTheme`.
- **Тулбар.** Первый probe-тулбар был собран без
  `TB_SETBITMAPSIZE`/`TB_SETBUTTONSIZE`/padding — иконки плющило и
  резало; после зеркалирования боевых настроек (`icon=24`, `btn=32`,
  `pad=4`, `indent=6`) 4 иконки читаемы, светлых квадратов нет.
  В боевом `win_toolbar.c` эти настройки уже есть; контраст старых
  глифов на тёмном фоне оценивать на нём.
- **Legacy-диалоги.** Шаблон stc32 тянет shell, который не подчиняется
  darkmodelib: тёмными стали только title bar и наш стрип, список и
  стандартные combo — светлые. В боевом приложении built-in диалоги
  лучше оставить полностью светлыми (не применять к ним dmlib), а
  тёмные файловые диалоги давать опцией системных диалогов.
- **Системные диалоги.** На Win11 23H2 при тёмной Windows они тёмные
  даже при светлой теме Bred4. На Win10, вероятно, останутся светлыми;
  на Win7 — нативные Vista-диалоги, светлые. Системный preview-pane
  присутствует и программно не отключается — это тот же минус M5,
  но в опциональном режиме он приемлем. Системный Open **может** иметь
  наши Encoding/Auto-detect: тот же `IFileDialogCustomize`/
  `IFileDialogControlEvents`, combo задизейблен при Auto, выбранная
  кодировка возвращается в open flow. Нельзя встроить только **наш
  live preview**: shell preview-pane не хостит чужой контрол и не
  управляется приложением, старый docking на Win11 23H2 не работает.
  Встроенный Open остаётся с нашим превью и выбором кодировки; система
  даёт нативный диалог + Encoding/Auto-detect. Save получил
  Encoding/EOL/BOM.
- **Кастомные контролы Save.** Encoding/EOL/BOM в customize-area
  рисуются тёмными и читаются на `OnFileOk`. Автопрогон с программными
  `Set*` не даёт QI/событий, но **реальный клик** даёт QI
  `IFileDialogControlEvents`, `OnItemSelected` и
  `OnCheckButtonToggled`. Порядок `Advise` → `Add*` обязателен.
  Старый вывод M5 («контролы без событий») был артефактом программного
  изменения/отсутствия взаимодействия; live-контролы жизнеспособны.
- **Раскладка Save.** `StartVisualGroup` + `MakeProminent` дают
  вертикальный стек контролов и большой пустой footer. Без группы и
  `MakeProminent`, с `AddText`-подписями Encoding/EOL, combo и BOM
  ложатся в одну строку; высота системного Save в пробе уменьшилась
  с ~704 до ~620 px. В боевом модуле используется этот вариант.
- **Win7.** Пробный exe не содержит статических импортов Win8+/Win10
  API из контрольного списка. По исходникам darkmodelib:
  `InitDarkMode` отсекает всё, кроме `major == 10`; `SetDarkMode` при
  `g_darkModeSupported == false` ничего не делает; `setDarkTitleBarEx`
  на Win7 до DWM-вызовов не доходит. Новые статические импорты
  библиотеки — DWM/uxtheme уровня Vista+, на Win7 есть. Финальный
  гейт всё равно за `DebugStatic` + `dumpbin /imports` по
  `bred4.exe`; на Win7 ожидается запуск с тёмной палитрой редактора и
  светлым хромом. VM-прогон в этой пробе не выполнялся (стенд Win11).

## Открытые решения перед этапом 1

1. **Тема по умолчанию:** предлагается `auto` для новых установок,
   миграция старого `dark_theme` (0→light, 1→dark). На Win7 auto =
   light; Dark даёт тёмный редактор и светлый хром.
2. **Системный Save:** РЕШЕНО — Encoding/EOL/BOM добавлены в
   customize-area, live-включение BOM по кодировке; `Advise` до
   `Add*`; значения читаются на `OnFileOk`. Программные `Set*` события
   не эмулируют, но реальный ввод — да.
3. **Иконки тулбара:** решение после визуальной оценки боевого
   тулбара; в пробе светлых квадратов нет, но контраст глифов старый.
4. **Win7 VM:** если доступна, прогнать `DebugStatic` на старте/
   open/save; иначе зафиксировать остаточный риск после импорт-аудита.

## Повторить

Из корня `temp/dark_probe1`:

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
./build/dark_probe1.exe --auto
```

Лог и снимки: `temp/dark_probe1/build/probe.log`,
`temp/dark_probe1/build/auto_*.bmp/.png`. Артефакты не коммитятся.
