## 2026-11-30 — win-приёмка среза T5.4 после pull: clipboard, find-кэш, Asan

**Pull.** `fda90ee→5dcce49` (23 коммита mac-линии). В core: новый `brd_clip.{c,h}` — общий clipboard-payload (internal→external UTF-8, vscode-editor-data JSON, проба column-маркера с капом 64 КБ), на него переведён `win_edit_clipboard.c` (удалён ручной `ClipJson`); `brd_edit_set_caret_cell` стал `bool` с контрактом «unknown ≠ EOL» (отказ вместо EOL-parking, фолбэки у move/hit/block); `BrdFindCountCache` в `brd_search` + `brd_edit_find_collect`, `brd_edit_find_total` и forward-miss теперь отдают точный total без повторного скана. В тестах: новый `test_brd_clip` (EOL/escape/JSON/кап), переписан `MegaSetCaretCellRefuses`, три новых find-кэш-теста, replay-корпус расширен до 8 кейсов/43 шагов (INSERT/CUT, intra-line split) + `brd_doc_undo_seal` на шаг; `sprintf`→`snprintf` под `-Werror` свежего SDK. CMake: `BRED4_ASAN` для clang/gcc, `test_brd_clip` зарегистрирован в fast/core.

**Гейт Windows.** `gate.bat`: Debug-сборка чистая (`/WX`; единственные предупреждения — C4028 из vendored `ubench.h`, таргет вне `/WX`), блокирующих **55/55**, perf **3/3**. `build.bat DebugAsan` + `test.bat full Asan`: **55/55**. `test_edit_replay` 0.35/0.47 с — корпус байт-точен, `test_edit_state` с новыми тестами зелёный, `test_edit_win32` (клик/стрелки на stale мега-строках через общий core) зелёный. `bred4.exe` не запускался — ручная приёмка за пользователем. Win-проход, который требовал mac-лог T5.4, закрыт.

## 2026-11-30 — типы файлов в Open/Save и имя без расширения

**Фильтры.** Списки из четырёх мест (legacy Open/Save и оба варианта IFileDialog) сведены в `win_dlg_filters.{h,c}`: `All supported files`, `Text files`, семь групп из `brd_lang_groups` и `All files`; шаблоны собираются из расширений реестра через новый core-аксессор `brd_lang_exts` (`brd_lang.{h,c}`). В `test_brd_lex` добавлен `lex.lang_exts` (JSON содержит `json`, у WinSCP/NONE — NULL, расширения без ведущей точки). Стартовые фильтры по решению автора: Open — `All supported files`, Save — `Text files`.

**Расширение без типа.** Legacy-баг `lpstrDefExt = L".txt"` (контракт OPENFILENAME — без точки, добавляются первые три символа) исправлен: для Save `lpstrDefExt` берётся из выбранного фильтра, на `CDN_TYPECHANGE` шлётся `CDM_SETDEFEXT`. Системный бэкенд получил тот же список, `SetFileTypeIndex(default+1)`, `SetDefaultExtension` стартового фильтра и `OnTypeChange` в `FileDialogSink` (обновляет расширение при смене типа, включая `All files → txt`). Правило: Text/All supported/All files → `txt`, группа — первое расширение (Programming → `c`, Scripting → `py`, Web & Markup → `html`, Data & Config → `json`, Build & Ops → `cmake`, Shaders → `hlsl`, Diffs & VCS → `diff`); имя с точкой не меняется. Расширение добавляет сам диалог, поэтому overwrite-prompt и запись видят конечное имя. Проверка mac/tty: mac (`NSOpenPanel`/`NSSavePanel` без фильтров и `allowedContentTypes`) и tty (минибуфер пути) сохраняют имя как введено; по условию не менялись.

**Тесты/гейт.** Новый `tests/test_dlg_filters_win32.c` (4 кейса): каждое расширение реестра есть в `All supported` (граница токена, `*.c` не матчит `*.cs`), legacy-строка парсится ровно в `count` пар с двойным NUL и без пустых токенов, у всех `def_ext` нет точки, стартовые индексы и стабильность указателя. Гейт 30.11: Debug 56/56 + perf 3/3. GUI-приёмка (фактический результат старого `.txt` в legacy и смена расширения по фильтру в обоих бэкендах) не проводилась — `bred4.exe` не запускался, за пользователем.

## 2026-11-30 — фильтры Open/Save: индекс смены типа и All files

**Симптом и причина.** В legacy Save после смены фильтра на Data & Config поле имени получало `.html`. В `CDN_TYPECHANGE` `lpOFN->nFilterIndex` ещё указывает на предыдущий фильтр (Web & Markup → первое расширение `html`), поэтому `CDM_SETDEFEXT` ставил чужое расширение. Теперь индекс читается из combo `cmb1` (`CB_GETCURSEL`), fallback на `nFilterIndex` оставлен.

**All files.** По уточнению автора `All files` не добавляет расширение: `def_ext = L""`; legacy передаёт пустую строку в `CDM_SETDEFEXT`, system — `SetDefaultExtension(L"")` + `OnTypeChange`. Тест `DlgFilters.DefExts` обновлён: пустой `def_ext` допустим только у последнего пункта. Гейт после фикса: Debug 56/56 + perf 3/3. GUI-проверка смены фильтра и `All files` — за пользователем.

## 2026-11-30 — Save As: синхронизация расширения при смене типа

**Наблюдение.** После смены фильтра поле имени сохраняло расширение предыдущего типа (Data & Config + `2.html`, Build & Ops + `2.json`, Shaders + `2.cmake`): расширение подставляется при уходе фокуса на combo (или самим диалогом) и при смене типа не переписывается; `CDN_TYPECHANGE` приходит с `nFilterIndex` предыдущего фильтра.

**Фикс.** `win_dlg_filter_sync_name` (чистая функция в `win_dlg_filters.c`): если расширение имени совпадает с default ext предыдущего фильтра, оно заменяется новым (`All files` — снимается); чужое расширение и пустое имя не трогаются. Legacy-хук после `CDN_TYPECHANGE` ставит 1-мс таймер, по нему читает актуальный combo `cmb1`, синхронизирует имя и `CDM_SETDEFEXT`. Логи: `save-as type change: combo/ofn/name`, `save-as type sync`, `save-as type <label>: name -> name`, `save-as OK: name` (INFO, `bred4_dbg.log`). Тест `DlgFilters.SyncName` (11 случаев). Гейт: Debug 56/56 + perf 3/3. GUI-приёмка — за пользователем.

## 2026-11-30 — native Open/Save: компактные маски

**Причина.** `IFileDialog` сам печатает `Name (patterns)`, поэтому объединённый `All supported` из ~150 расширений превращал выпадашку в стену текста; legacy показывает только подписи и не страдает.

**Фикс.** В `WinDlgFilter` добавлен `compact_spec`; native (`win_dlg_system.cpp`) передаёт его в `COMDLG_FILTERSPEC`, legacy продолжает использовать полный `spec`. Компактные наборы: All supported — 12 основных расширений, группы — 2–8 (`Programming` 8, `Scripting` 6, `Web & Markup` 6, `Data & Config` 7, `Build & Ops` 5, `Shaders` 5, `Diffs & VCS` 2). Редкие расширения в native доступны через `All files`; `def_ext` и синхронизация имени не менялись. Тест `DlgFilters.NativeSpecs`; всего 6 кейсов. Гейт: Debug 56/56 + perf 3/3. GUI-приёмка native Open/Save — за пользователем.

## 2026-11-30 — native Save: синхронизация расширения

**Симптом.** При смене типа в `IFileDialog` поле имени сохраняло расширение предыдущего типа (Programming + `2.html`, Diffs & VCS + `2.c`, All supported + `2.diff`): shell подставляет расширение до смены типа и не переписывает его.

**Фикс.** `FileDialogSink::OnTypeChange` читает текущее имя (`GetFileName`), прогоняет тот же `win_dlg_filter_sync_name` от default ext предыдущего фильтра (`m_last_filter`) к новому и при изменении делает `SetFileName`; затем `SetDefaultExtension`. Логи `system save type` — INFO в `bred4_dbg.log`. Legacy не менялся; правило покрыто тестом `SyncName`. Гейт: Debug 56/56 + perf 3/3. GUI-приёмка native Save — за пользователем.
## 2026-11-30 — Win32 smart dirty: disk pending и load-baseline

**Pull.** `git pull` после mac-линии — Already up to date (`origin/main` = `bbbc6c3`), новых mac-коммитов нет; end session/recovery с mac — только Swift/docs/memo, core/win32 не трогали. Незакрытым оставался win-долг среза smart dirty, он закрыт ниже по `docs/notes/plan_smart_dirty_2026-11-30.md` §5.2/§6.

**Сессия.** В `WinDocMeta` bool `notified_changed` заменён на снимок `WinFileStat notified` + `has_notified`; новые `win_session_disk_pending`, `win_session_save_enabled` (dirty || pending — единый гейт меню, тулбара и `IDM_FILE_SAVE`), `win_session_note_disk_notice`, `win_session_save_conflict {OK, CHANGED, REMOVED}`. `win_session_install_file` теперь зовёт `brd_doc_mark_loaded` (pathful-load ставит baseline без seal): open → edit → undo снова clean, как на mac/tty. `win_session_activate_action` сравнивает fresh stat с записанным снимком: то же состояние подавляется, новое изменение после Keep снова спрашивает, возврат к baseline гасит notice (self-heal); save/install снимают pending. `activate_disk_check` пишет снимок до UI и обновляет `doc_ui_refresh` при смене pending.

**UI.** `doc_save` различает removed-ветвь через `win_file_stat_ex` (файл удалён → `The file was deleted on disk.` / `Save over to recreate it?`, Cancel/Save Over; неудачный stat остаётся старым changed-диалогом). Статус-бар — 6 частей, последняя (`-1`, до правой границы) показывает `changed on disk` / `file deleted` по снимку notice; диагностика осталась частью 4. Точка в заголовке и quit-промпт по-прежнему dirty-only.

**Тесты/гейт.** `test_session_win32`: load→edit→undo=clean в `InstallFileFillsMeta`; одиночный undo после save = clean, redo = dirty; `ActivateActionMatrix` переписан на снимок (подавление, повторный вопрос, self-heal); новые `DiskPendingLifecycle` и `SaveConflictClassifies` (OK/CHANGED/REMOVED). `test_edit_win32.Statusbar`: шесть частей и тексты pending. `gate.bat`: Debug 56/56 + perf 3/3, предупреждений `/WX` нет. `bred4.exe` не запускался; GUI-приёмка (Save на чистом устаревшем буфере, индикатор, removed-диалог, повторное изменение после Keep) — за пользователем.
