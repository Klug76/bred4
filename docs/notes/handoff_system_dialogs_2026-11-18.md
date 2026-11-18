# Handoff: системные диалоги Open/Save

Дата: 2026-11-18. Ветка `main`, HEAD `f4a4d63`, рабочее дерево чистое
(этот файл добавляется отдельным docs-коммитом).

## Состояние

Системные файловые диалоги — **ортогональная теме опция**, default **off**.
Встроенные `GetOpenFileName`/`GetSaveFileName` с шаблонами stc32 остаются
default и не изменены; при включённой опции используются нативные
`IFileOpenDialog`/`IFileSaveDialog`.

- **Настройка:** `WinSettings.system_file_dialogs` (bool), ключ
  `system_file_dialogs=0|1`, `PREF_FILE_DIALOGS` 0x100; все точки
  merge/equal/effective_equal/flush. Settings → Application: чекбокс
  «Use system file dialogs» (страница 204). Пояснение под чекбоксом
  **убрано по решению автора**; поведение описано в PLAN/ARCHITECTURE и
  `docs/notes/dark_probe_2026-11-18.md`.
- **Open:** `IFileOpenDialog`; в customize-area одна строка
  `Encoding [combo] [x] Auto-detect` (`AddText`-подпись, без visual
  group/`MakeProminent`). При Auto combo задизейблен; снятие Auto
  включает его live-событием `OnCheckButtonToggled`; `OnFileOk`/`commit`
  возвращает `BRD_ENC_AUTO` или выбранную кодировку в `open_flow`.
  Наш live preview в системный диалог **не встраивается**: shell
  preview-pane не хостит чужой контрол и не управляется приложением;
  старый docking на Win11 23H2 не работает. Встроенный Open остаётся
  с нашим превью и «Detected:», системный даёт нативный диалог +
  Encoding/Auto-detect.
- **Save:** `IFileSaveDialog`; одна строка
  `Encoding [combo] EOL [combo] Insert BOM`. Encoding из
  `brd_enc_list`/`win_enc_name_w`; EOL As-is/LF/CRLF/CR; BOM.
  Live-BOM: при не-UTF выключен/задизейблен, при смене кодировки
  дефолт — текущая кодировка → текущий BOM, другая UTF-16 → on,
  UTF-8 → off. Итоговые значения читаются на `OnFileOk`/`commit`
  и пишутся в `win_dlg_save_as`.
- **Надёжность:** `FAIL` (COM/создание) → fallback на встроенный диалог;
  `CANCEL` — без fallback; путь ≥ `MAX_PATH` → `WIN_DLG_SYS_TOO_LONG`,
  лог + тост, отказ. COM инициализируется STA один раз.
- **Авторская проверка:** системные Open/Save и контролы проверены
  вручную, замечаний нет; после проверки удалено только пояснение
  в Settings (layout-only изменение), гейт повторён.

## Инварианты и ловушки

- **Порядок с `IFileDialogCustomize` обязателен:** сначала
  `IFileDialog::Advise(sink, &cookie)`, затем `QueryInterface`
  `IFileDialogCustomize` и `Add*`. В обратном порядке события
  контролов не приходят.
- **`IFileDialogControlEvents` работает только на реальный ввод.**
  Ручной клик даёт `QI IFileDialogControlEvents` + `OnItemSelected` /
  `OnCheckButtonToggled`. Программные `SetSelectedControlItem` /
  `SetCheckButtonState` возвращают `S_OK` и меняют значения (видны на
  `OnFileOk`), но QI/события не генерируют. Не писать автотест,
  ожидающий control-events от программного `Set*`.
- **Раскладка customize-area:** одна строка с `AddText`-подписями;
  `StartVisualGroup` + `MakeProminent` дают вертикальный стек и большой
  пустой footer (проверено в пробе). Не возвращать без причины.
- **Тема системных диалогов — тема Windows, не `dark_theme`.** На Win11
  при тёмной системе они тёмные даже в светлой теме приложения; на
  Win10/Win7 могут быть светлыми. Shell preview-pane не отключается
  программно. Наш preview — только во встроенном Open.
- **C++/COM шов:** `win_dlg_system.cpp` — C++ TU с C-ABI; `brd_enc_list`
  включён в `extern "C"`, `win_enc_*` объявлены `extern "C"` вручную.
  Два sink'а: `FileDialogSink` (Save) и `OpenDialogSink` (Open), оба
  реализуют `IFileDialogEvents` + `IFileDialogControlEvents`.
- **Сборка/линковка:** `win_dlg_system.cpp` в таргете `bred4`,
  `ole32 uuid`; `fs_policy`/`test_hermetic` зелёные.
- **Тулбар:** боевой `win_toolbar.c` ставит
  `TB_SETBITMAPSIZE`/`TB_SETBUTTONSIZE`/`TB_SETPADDING`/`TB_SETINDENT`;
  «мелкие/обрезанные иконки» были багом probe-тулбара, не приложения.
  Probe исправлен; тёмные иконки оценивать на боевом тулбаре после
  этапа 1.

## Проверка

- `MSYS_NO_PATHCONV=1 cmd /c gate.bat` — Debug 52/52 + perf 3/3;
  `test.bat fast` — 51/51; `fs_policy`/`test_hermetic` — зелёные.
- `dumpbin /imports` по `build/bred4.exe` — без Win10-only статических
  импортов (`NO_WIN10_ONLY_STATIC_IMPORTS`).
- Ручная приёмка автора: системные диалоги работают; в Open —
  Encoding/Auto-detect, в Save — Encoding/EOL/BOM; компактная строка;
  встроенный режим по умолчанию. Приложение для проверки запускал автор.

## Остаток

1. **Этап 1 — тёмная тема UI.** Вендоринг darkmodelib 0.77.0
   (`e8ec95b`), C-шов, тёмный chrome (title bar/menu/toolbar/statusbar/
   find/toast/settings/goto/task dialogs), режимы **Auto/Light/Dark**.
   Автор утвердил default **Auto** для новых установок; старый
   `dark_theme` мигрирует в явные Light/Dark. Сейчас в коде ещё старый
   чекбокс `dark_theme` — этап не начат. Проба и лимиты:
   `docs/notes/dark_probe_2026-11-18.md`; план — `docs/PLAN.md`
   (пункт тёмной темы).
2. **Иконки тулбара в тёмной теме** — решение автора после визуальной
   оценки боевого тулбара (сгенерированный тёмный вариант / отдельный
   набор / оставить светлые плитки).
3. **Win7:** VM есть, прогон позже. Гейт: `DebugStatic` + `dumpbin
   /imports` по `bred4.exe` + запуск/открытие/сохранение на VM.
   darkmodelib на Win7 no-op (тёмным остаётся только редактор);
   системные диалоги — нативный Vista-диалог, светлый.
4. High contrast, TaskDialog на Win10, Release/ASan — по отдельному
   указанию. Release/ASan в обычный гейт не входят.

## Git

`main`, HEAD `f4a4d63` (`Remove system dialogs settings hint`), дерево
чистое. Handoff-файл и запись в `memo/log-windows.md` — отдельный
docs-коммит после снимка.

## Ссылки

- `docs/notes/dark_probe_2026-11-18.md` — проба darkmodelib,
  system dialogs, control events, раскладка, Win7-импорт-аудит.
- `docs/PLAN.md` — M5 (системные диалоги) и backlog тёмной темы.
- `docs/ARCHITECTURE.md` — §2.1 (файловые диалоги), тема.
- `memo/facts-windows.md` — факты по системе диалогов и тёмной теме.
- `temp/dark_probe1/` — probe (в `.gitignore`, не коммитится);
  скриншоты/лог в `temp/dark_probe1/build/`.
