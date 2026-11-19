# Handoff: тёмная тема UI (этап 1)

Дата: 2026-11-19. Ветка `main`, HEAD `4107e67`, рабочее дерево чистое
(этот файл и memo-запись добавляются отдельным docs-коммитом).

## Состояние

Этап 1 закрыт по приёмке автора: настройка **Auto/Light/Dark**, тёмный
chrome всего UI, live-переключение и следование системе. Редактор
(BrdTheme) и chrome согласованы; встроенные Open/Save остаются светлыми,
системные `IFileDialog` следуют теме Windows.

- **Настройка:** `WinThemeMode {AUTO, LIGHT, DARK}` (`theme` вместо
  `dark_theme`), `[settings] theme=auto|light|dark`; legacy
  `dark_theme=0|1` мигрирует в явные Light/Dark (никогда в Auto), новый
  ключ главнее независимо от порядка строк (пост-резолв в парсере);
  default — Auto. Резолв — header-only inline `win_prefs_theme_effective`
  в `win_prefs.h` (см. ловушки). Settings → Application: radio-группа
  Auto/Light/Dark (ids 2162–2164, `WS_GROUP` на первом radio и на
  «Use system file dialogs»); диалог получил `CAPTION "Settings"`.
- **Библиотека:** darkmodelib 0.77.0 в `third_party/darkmodelib` (upstream
  `e8ec95b`, MPL-2.0), статическая цель `bred4_darkmodelib` (C++20, `/W0`,
  вне `/WX`): `_DARKMODELIB_NO_INI_CONFIG`, `_DARKMODELIB_CUSTOM_MEM=0x002`,
  `_DARKMODELIB_USE_SCROLLBAR_FIX=2`. Линкуется только в `bred4`.
  **Один локальный патч** — `src/DmlibHook.cpp` (`TaskDlgTheme`): цвета
  текста инструкции/контента принудительно из fallback-констант (системный
  класс `DarkMode_Explorer::TaskDialog` отдавал тёмно-синий цвет светлой
  темы — нечитаем на тёмном); помечен `// bred4`, описан в `UPSTREAM.txt`
  и `docs/third_party.md`.
- **Слои:** `win_chrome.{h,c}` — чистый C: палитра `COLORREF` из
  `BrdTheme` (+ константы edge/hot/disabled/highlight), кисти, флаг,
  хук `WinChromeThemeWindowFn(HWND)`; общий объект `bred4_chrome_objs`.
  `win_dark.{h,cpp}` — C-ABI над dmlib (`extern "C"` guards): init,
  capability, system dark, apply chrome (main/toolbar/status/panes),
  theme window, task dialog.
- **Светлая тема — `DarkModeType::classic` (config 3), не `light` (0):**
  `isEnabled()` false → все dmlib-subclass'ы pass-through, поведение
  идентично до-этапному. Тёмная — config 1 + `setThemeColors` из
  `win_chrome`.
- **Порядок старта:** `win_log_init` → `win_dark_init` (логирует версию/
  системную тему) → prefs → `win_ui_init(..., system_dark)` →
  `win_chrome_set` → создание окон → `build_menus` → `win_dark_apply_chrome`
  + `win_find_apply_theme` + `win_toast_apply_theme` → `ShowWindow`.
- **Live:** `apply_theme_dark` в `win_main.c` — один путь для Apply/OK в
  Settings и `WM_SETTINGCHANGE` (Auto-follow): editor palette →
  `win_chrome_set` → пересоздание тулбара (`win_toolbar_set_dpi`, снимок
  перекрашивается при сборке) → `win_dark_apply_chrome` → find/toast.
  Открытые Settings/Goto перекрашиваются на собственный
  `WM_SETTINGCHANGE`; `WM_DPICHANGED` повторяет apply (тулбар пересоздан —
  шов перетемирует новый HWND).
- **Поверхности:** title bar (`setDarkTitleBarEx`), menu bar
  (`setWindowMenuBarSubclass`), popup-меню (системные, Win10 1809+),
  тулбар (child-theme + `setDarkLineAbovePanelToolbar` + tooltips),
  статус-бар, Settings, Goto, find (self + tooltip; expand-кнопка рисуется
  из `win_chrome`), toast, TaskDialog (`win_dark_task_dialog` →
  `darkTaskDialogIndirect` только при dark-хроме).
- **Диалоги:** `win_dark_theme_window` в dark = `setDarkWndNotifySafeEx` +
  `setWindowEraseBgSubclass` на сам диалог + `EnumChildWindows`: каждой
  вложенной `#32770`-странице — erase-bg и ctlcolor подклассы.
- **Скроллбары:** scrollbar-контролы — IAT-хук dmlib
  (`_DARKMODELIB_USE_SCROLLBAR_FIX=2`); **non-client** скроллбары панелей
  (`WS_VSCROLL|WS_HSCROLL`, `win_edit_ctl.c:24`) — `SetWindowTheme(wnd,
  L"DarkMode_Explorer")` для главного окна и обеих панелей в
  `win_dark_apply_chrome` (в light — сброс `L""`).
- **Тулбар:** `recolor_strip_for_dark` в `win_toolbar.c` — при сборке
  strip'а face-пиксели (lum ≥ 200) остаются под ключ прозрачности, прочие
  получают HSL-инверсию lightness (`ColorRGBToHLS`/`ColorHLSToRGB` —
  hue/saturation сохраняются). **Решение автора 19.11: перекраска
  принята** («новый лучше»); отдельный тёмный набор иконок — позже по
  желанию автора; тогда перекраску убрать.

## Инварианты и ловушки

- **`extern "C"` в заголовках швов обязателен** (`win_dark.h`,
  `win_chrome.h`): C-код ищет undecorated имена, C++ экспортирует
  mangled — иначе LNK2019 (та же ловушка, что у `win_dlg_system`).
- **Резолвер темы — header-only inline.** `win_ui.c` живёт в
  `bred4_edit_objs`, которые линкуют ~15 тестов без `win_prefs.c`;
  вынос функции в `.c` ломает их линковку.
- **`setDarkWndNotifySafeEx` не красит фон диалога.** WM_ERASEBKGND
  диалога/страницы идёт кистью класса `#32770` — нужен erase-bg
  подкласс. Страницы (`CreateDialogParamW`, child `#32770`) отвечают на
  `WM_CTLCOLOR*` сами и не всплывают до `hdlg` — подклассы ставить на
  каждую страницу (`EnumChildWindows`).
- **Non-client скроллбары недостижимы comctl32-хуком** — только
  `SetWindowTheme` на окно; хук покрывает лишь scrollbar-контролы.
- **`_DARKMODELIB_USE_SCROLLBAR_FIX=1` не линкуется** (upstream:
  враппер `enableDarkScrollBarForWindowAndChildren` ссылается на функцию,
  компилируемую только при `>1`). Рабочее значение — `2`.
- **В dark `GetSysColor(COLOR_WINDOW/WINDOWTEXT/3DFACE)` подменён dmlib
  process-wide** (`initDarkModeEx` → `setSysColor`); кастомной отрисовке
  опираться только на `win_chrome`; `updateCommonDlgsBrushes()` дёргается
  там же (legacy Open/Save могут частично краситься без наших вызовов —
  приемлемо, shell не красится).
- **`isEnabled()` = Win10+ && dmType != classic**; в dark-режиме dmlib
  перехватывает `WM_CTLCOLOR*` до нашего кода, в classic — pass-through.
  Светлые цвета find/toast держать системными, чтобы пути совпадали.
- **`TB_AUTOSIZE` без `CCS_NOPARENTALIGN`** прибивает тулбар к верху
  родителя — в пробе два стрипа сначала встали в одну точку.
- **Тулбар пересоздаётся** на DPI/теме: `win_dark_apply_chrome` обязан
  идти после `win_toolbar_set_dpi`, иначе новый HWND без подклассов.
  `theme_toolbar` в шве вызывается на каждом apply (идемпотентно).
- **Тесты не линкуют dmlib**: связи только через `win_chrome`-хук, в
  тестах он NULL и цвета светлые системные. `win_chrome.c` подключён
  через `bred4_chrome_objs` в test_edit/matrix/monkey*/find/prefs.
- **Настройка страниц Settings:** хук вызывать после `place_pages`/
  `show_page` — иначе контролы страниц не попадут в `EnumChildWindows`.
- **Patched dmlib file:** не терять при обновлении upstream — при переносе
  новой версии патч повторить или убрать (и тогда решить судьбу тёмных
  таск-диалогов).
- **High contrast:** dmlib ctlcolor пути HC не проверяют — явный Dark при
  HC даст тёмный chrome собственными кистями; поведение не тестировалось,
  полный HC — backlog.
- **Win7:** dmlib no-op (major != 10); Auto = light, Dark = тёмный
  редактор + светлый chrome. Финальный гейт — `DebugStatic` +
  `dumpbin /imports` + VM.

## Проверка

- `MSYS_NO_PATHCONV=1 cmd /c gate.bat` — Debug 52/52 + perf 3/3;
  `test.bat fast` — 51/51.
- `dumpbin /imports` по `build/bred4.exe` — только Vista+ API
  (dwmapi/shlwapi/advapi32), Win10-only статических импортов нет.
- `test_hermetic`/`fs_policy` — зелёные; dmlib в тестовые таргеты не
  попадает.
- Ручная приёмка автора (19.11): live Auto/Light/Dark по Apply — ок;
  Settings/страницы тёмные, заголовок «Settings» есть; About и prompt'ы
  тёмные, текст читаем (после патча); скроллбары панелей тёмные;
  find/replace — ок. Тулбар: сравнение в пробе
  (`temp/dark_probe1`, `--toolbars` / `--toolbars-auto`) — перекрашенный
  вариант признан лучше исходного.

## Остаток

1. **Отдельный тёмный набор иконок** — по желанию автора, позже. Пока
   живёт HSL-перекраска; при появлении набора убрать
   `recolor_strip_for_dark` и проверить сравнение в пробе.
2. **High contrast** — полный HC (системные цвета для кастомной
   отрисовки) не делался; HC+Dark не тестировался.
3. **Win7** — VM-прогон: `DebugStatic`, `dumpbin /imports`, запуск/
   открытие/сохранение; ожидается тёмный редактор и светлый chrome.
4. **Win10** — popup-меню и общий вид не проверялись (стенд Win11);
   не блокер.
5. Release/ASan — по отдельному указанию (в обычный гейт не входят).

## Git

`main`, HEAD `4107e67` (`Log interactive toolbar compare mode`), дерево
чистое. Handoff-файл и запись в `memo/log-windows.md` — отдельный
docs-коммит после снимка.

## Ссылки

- `docs/notes/plan_dark_theme_2026-11-18.md` — план этапа, решения и
  ловушки, аудит.
- `docs/notes/dark_probe_2026-11-18.md` — проба darkmodelib.
- `docs/PLAN.md` — пункт тёмной темы (статус и остаток).
- `docs/ARCHITECTURE.md` — тема и слой chrome.
- `docs/third_party.md` — darkmodelib, MPL-2.0, локальный патч.
- `memo/facts-windows.md` — дежурные факты по теме.
- `temp/dark_probe1/` — проба (в `.gitignore`): `--toolbars`,
  `--toolbars-auto`, снимки в `build/`.
