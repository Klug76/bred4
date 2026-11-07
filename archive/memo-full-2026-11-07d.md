## 2026-11-07 — Open Recent: лимиты 65/128, Copy Full Path

**Лимиты.** `WIN_PATH_BRIEF_CHARS` удалён; `MRU_MENU_PATH_CHARS 65` и `TITLE_PATH_CHARS 128` — в `win_main_internal.h` рядом с `APP_VERSION`, `win_path_brief` остался параметрическим. Меню — 65, заголовок — 128 (по указанию автора).

**Copy Full Path.** File → `Copy Full &Path` (`IDM_FILE_COPY_PATH`, между Save As и Exit, отделён сепараторами; grayed для NoName в `file_menu_update_state`). Копирует абсолютный лексический путь (`win_path_lexical`, фолбэк `meta.path`) через новый `win_edit_clipboard_set_text(HWND, const WCHAR *)` в `win_edit_clipboard.c` — модуль уже владеет буфером; фейк-клип тестов учитывается. Успех — INFO-лог, ошибка — тост `Could not copy the path.`

**Приёмка.** `test_edit_win32` +`Edit.ClipboardSetTextUsesFakeClip` (фейк-клип получает UTF-8 пути); `test.bat fast` 46/46, `gate.bat` 47/47 + perf 3/3. Ручная GUI-приёмка меню/заголовка — по разрешению автора, exe не запускался.
## 2026-11-07 — A7.4: тема (BrdTheme Light/Dark)

**Модель.** `render/win_theme.{h,c}`: `BrdThemeColor` и `BrdTheme` (bg/text/caret/dim/gutter/sel/bracket/xhair/caret_block + `syntax[32]`, заняты 14 классов), две встроенные темы — Light (прежняя палитра) и Dark (VS Code Dark+-подобная). `win_theme_init(theme, kind)` инициализирует и обнуляет неиспользуемые слоты.

**Рендер.** Статические `COL_*`/`COL_SYNTAX` удалены; `EditRenderer.theme` — единственный источник цвета, конверсия `rgb(BrdThemeColor)`. Обе точки создания кистей (device resources и PNG-дамп) читают тему. Новый метод vtable `set_theme`: пересоздаёт только кисти, `RowCache` не трогает; при отказе создания ресурсы освобождаются и пересоздадутся в следующем кадре. `win_edit_set_theme` дедуплицирует по `EditState.theme`, чтобы `win_ui_apply_all` на каждом тоггле не пересобирал кисти.

**UI/настройки.** `WinSettings.dark_theme` в `[settings]` (маска `PREF_THEME`), `WinUiState.theme` (Light/Dark), `win_ui_apply_all` раздаёт тему обеим панелям. Tools → Settings → Application: чекбокс Dark theme; смена применяется сразу (`win_ui_apply_all`), без сброса кэшей.

**Приёмка.** `test_prefs_win32` + `ThemeRoundTrip` (8/8), `test_render_win32` + `theme_change_keeps_row_cache` (40 строк: 40 misses до смены, 40 hits/0 misses после), fast 46/46, `gate.bat` 47/47 + perf 3/3. Ручная визуальная приёмка тёмной темы — по разрешению автора (exe не запускался). Дальше A7.5 — T7.1.
## 2026-11-07 — Backlog: тёмная тема для UI и три состояния темы

В `docs/PLAN.md` → Backlog добавлено: `dark_theme` сейчас перекрашивает только панели редактора (`BrdTheme`), меню/тулбар/статус-бар/диалоги/заголовок остаются светлыми; нужно согласованное тёмное оформление UI (owner-draw/тёмные контролы, `DWMWA_USE_IMMERSIVE_DARK_MODE` с guard'ом, Win7-fallback). Вместо чекбокса рассмотреть три состояния — Auto (системная тема, `AppsUseLightTheme`), Light, Dark — с persisted-ключом `theme=auto|light|dark` (сброс старых форматов допустим). Приёмка: переключение без перезапуска, редактор и UI согласованы.
