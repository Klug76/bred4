# Проба: тёмная тема legacy Open/Save со stc32 (2026-12-24)

Проверка заметки `docs/notes/getopenfilename-dark-theme.md` на реальных билдах.
Отдельный probe-проект `temp/dark_probe2` (в `.gitignore`), каркас от
`temp/dark_probe1`: darkmodelib 0.77.0 с боевыми дефайнами
(`_DARKMODELIB_NO_INI_CONFIG`, `_DARKMODELIB_CUSTOM_MEM=0x002`,
`_DARKMODELIB_USE_SCROLLBAR_FIX=2`), шаблоны `IDD_OPEN_PREVIEW`/`IDD_SAVE_META`
со `stc32`, комбо/чекбоксы/static/`Bred4EditCtrl`-заглушка, фикстура из 12
файлов + подкаталог `sub`.

## Стенд

- VM Hyper-V `bred4win32-20261219-153927-01`: Windows 11 24H2, build
  26100.4349, 1024×768, 96 DPI, чистый профиль `ciadmin`.
- Прогон в интерактивной сессии через scheduled task (`LogonType Interactive`),
  как в `tools/accept_vm`; хост-прогоны не использовались как доказательство.
- Системная тема проверена в двух состояниях: светлая (исходная) и тёмная
  (registry `AppsUseLightTheme=0`/`SystemUsesLightTheme=0` + перезагрузка VM).
- Автоматика: worker-поток ждёт `#32770`, снимает `PrintWindow`
  (`PW_RENDERFULLCONTENT`) и экран, логирует дерево окон, ресайзит диалог
  (+60×40), переключает чекбокс, открывает dropdown, переходит в `sub`
  (проверка `CDN_FOLDERCHANGE`), закрывает `IDCANCEL`.
- Артефакты: `temp/dark_probe2/vm_out/` (PNG + `probe_<tag>.log`), контакт-лист
  `docs/images/dark_legacy_dialog_probe_2026-12-24.png`.
- Повторить: `temp/dark_probe2/build.bat Debug`, затем
  `powershell -File temp/dark_probe2/tools/vm_probe.ps1 -Specs "tag|args;;..."`.

## Варианты

| Вариант | Что делает |
|---|---|
| V0 baseline | как сейчас в bred4: dmlib dark, в хуке только `EnableThemeDialogTexture(ETDT_ENABLE)` |
| V1 shell-only | V0 + `AllowDarkModeForWindow` + `SetWindowTheme(DarkMode_Explorer/CFD)` по детям, без PreferredAppMode и без цветов |
| V2 full | код из заметки: `SetPreferredAppMode(ForceDark)` на время диалога + restore, DWM title 20, `ParentSub`, `ThemeChild`, `StyleTemplateControls`, `WM_CTLCOLOR*` |
| V3 dmlib | `dmlib::setDarkTitleBarEx` + `setDarkWndNotifySafeEx` на parent и template + `ThemeChild` для shell |
| V4 no-explorer | `GetOpenFileName` без `OFN_EXPLORER`/hook/шаблона (проверка «старого» диалога) |

## Результаты (app Dark)

| Вариант | Title | Places bar | Список файлов | Заголовки | Filename edit | Кнопки Open/Cancel | Наш стрип/preview |
|---|---|---|---|---|---|---|---|
| V0 baseline | светлый | светлый | белый | светлые | белый | светлые | светлый (preview тёмный) |
| V1 shell-only | светлый | светлый | белый | светлые | белый | светлые | комбо/скроллбары тёмные без текста — хуже |
| V2 full | тёмный | светлый | белый | светлые | белый | светлые | тёмный, читаемый |
| V3 dmlib | тёмный | тёмный | белый | тёмные (на тёмной системе) | белый | тёмные | тёмный, читаемый |
| V4 no-explorer | тёмный | тёмный | тёмный | тёмные | тёмный | тёмные | нет шаблона/превью/Encoding |

- **V0**: диалог полностью светлый, включая title bar, даже при app Dark и
  тёмной системе; dmlib process-wide `ForceDark` сам по себе legacy-диалог не
  красит.
- **V1**: `SetWindowTheme` без цветов ломает combo/scrollbar (тёмный фон,
  тёмный/нечитаемый текст), shell остаётся светлым.
- **V2**: тёмными становятся title bar, наш стрип, preview и правая колонка;
  places bar, список, заголовки, filename edit и кнопки Open/Cancel остаются
  светлыми. `SetPreferredAppMode(2)` вернул `prev=2` — dmlib уже выставил
  `ForceDark`, отдельный вызов ничего не добавил.
- **V3**: лучше V2 (dmlib темизирует places bar, кнопки, file type combo,
  заголовки), но `SysListView32` и filename edit всё ещё белые. На светлой
  системе заголовки светлее, на тёмной — темнее; список белый в обоих случаях.
- **`LVM_SETBKCOLOR`/`LVM_SETTEXTCOLOR`/`LVM_SETTEXTBKCOLOR`** по
  `SysListView32` (флаг `--listdark`): колонки Date modified/Type темнеют, но
  колонка Name остаётся белой — патч-лоскут, не годится.
- **`SetWindowTheme(dlg, DarkMode_Explorer)` + `AllowDarkModeForWindow(dlg)`**
  на верхнем диалоге (`--topdlg=theme|both`) визуально ничего не меняют.
- **`ETDT_ENABLE`** (как сейчас в bred4) даёт больше тёмного, чем `--etdt=off`
  (при off правая колонка/часть фона остаётся светлой).
- **V4**: без `OFN_EXPLORER`/шаблона на Win11 24H2 открывается современный
  DirectUI-диалог (breadcrumb, поиск, nav pane), полностью тёмный на тёмной
  системе и полностью светлый на светлой — следует теме Windows, а не app.
  Теряет шаблон, превью и Encoding/EOL/BOM; как замена не подходит.
- **Save-диалог** (`IDD_SAVE_META`) даёт ту же картину, что Open.
- **App Light**: V0/V2/V3 не меняют диалог (светлый, без тёмных остатков) на
  обеих системных темах; после закрытия V2 `SetPreferredAppMode` восстановлен.

## Вывод

Полностью тёмный legacy-диалог со `stc32` без хрупких хаков не получается:
V2/V3 дают тёмную рамку/стрип при белом списке, белом filename edit и (в V2)
белых кнопках/places bar. Это выглядит хуже текущего полностью светлого
диалога. Рекомендация: встроенные Open/Save оставить светлыми, тёмные файловые
диалоги — через опциональные системные `IFileDialog` (уже есть). Заметку
`getopenfilename-dark-theme.md` считать проверенной: её вердикт «частично»
подтверждён, но частичное затемнение не стоит внедрять.

Остаётся: Win10 22H2 не проверялась (образа нет; поиск образа — после пробы);
визуальная оценка автора по контакт-листу.
