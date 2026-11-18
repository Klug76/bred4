# Журнал: Windows (bred4)

Только записи этой машины; новые — в конец файла. Полные архивные
журналы — `archive/memo-full-*.md`, ротации этого лога —
`archive/memo-log-windows-<дата>.md`.

## 2026-11-18 — Системные файловые диалоги (опция)

**Задача.** Ортогонально теме добавить `system_file_dialogs` (default false): Open/Save через нативные `IFileOpenDialog`/`IFileSaveDialog`, встроенные legacy-диалоги оставить default. Save-контролы Encoding/EOL/BOM отложены по решению автора до исследования `IFileDialogControlEvents`.

**Реализация.** `WinSettings.system_file_dialogs`, ключ `system_file_dialogs=0|1`, `PREF_FILE_DIALOGS` 0x100, все точки merge/equal/effective_equal/flush; Settings → Application: чекбокс «Use system file dialogs» + пояснение (Windows theme, preview pane, built-in keeps preview/encoding), страница поднята до 232. Новый C++/COM модуль `win_dlg_system.{h,cpp}` (C ABI): STA `CoInitializeEx`, `IFileOpenDialog`/`IFileSaveDialog`, те же фильтры/initial dir, `FOS_*`, `GetResult`/`SIGDN_FILESYSPATH`; `OK/CANCEL/FAIL/TOO_LONG`. Публичные `win_dlg_open_file`/`win_dlg_save_as` получили `bool system_dialog`; системный Open отдаёт `BRD_ENC_AUTO`, системный Save сохраняет текущие encoding/EOL/BOM (`g_cur_*`); на `FAIL` — fallback на built-in, на `TOO_LONG` — тост и отказ; `ole32 uuid` в линковке.

**Проверка.** Debug-сборка; `test.bat fast` 51/51; `gate.bat` 52/52 + perf 3/3; `fs_policy`/`test_hermetic` зелёные; `dumpbin /imports` по `bred4.exe` — без Win10-only статических импортов. Ручная UI-приёмка (включить опцию, Open/Save, cancel/overwrite, тёмный системный диалог на Win11) — за автором; запуск приложения только с разрешения. Win7-VM-прогон — позже по решению автора.

**Ограничения.** Системные диалоги следуют теме Windows, а не Bred4; на Win10/Win7 могут быть светлыми; preview pane не убирается; Save в MVP не меняет encoding/EOL/BOM; `IFileDialogControlEvents` в пробе не QI-ился, live-события не обещаем. Встроенные диалоги остаются по умолчанию и не тронуты.
