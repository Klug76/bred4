# bred4 — архитектура

База: удачные элементы прототипа (`E:\cpp\work\bred4_deprecated_prototype`, журнал решений
`docs/legacy/DESIGN_prototype.md`) + алгоритм рендера из `d2d_two_lines1` (проверен логом).
Ключевое отличие от прототипа: **истиной раскладки является собственная моноширинная сетка,
а не метрики DirectWrite** — именно на этом споткнулся прототип (см. DESIGN_prototype.md,
раздел «Emoji / широкие кластеры»).

## 1. Принципы

1. Слои с жёсткими границами; перенос кода из прототипа — только через понимание, не копипастом вслепую.
2. `src/core` — чистый C17, компилируется без `windows.h` (правило прототипа, проверено практикой). Весь Win32 — в `src/platform/win32`.
3. C++ — только тонкие обёртки над COM/DX-заголовками (`win_d2d_wrap.cpp`, `win_dlg_system.cpp`, `win_dark.cpp`). Ядро и остальной оконный код их не включают.
4. Рендерер за vtable-швом (`EditRendererVtbl`): оконный код не знает о D2D/DWrite. Реализованы D2D (HwndRenderTarget) и D3D11/DXGI flip (`ID2D1DeviceContext4`) бэкенды; шов оставляет место GDI-фолбэку (Remote Desktop/слабые машины) без правок ядра.
5. Базовые API — уровня Windows 7 (`_WIN32_WINNT=0x0601`): Direct2D 1.0 / DirectWrite 1.0 / HwndRenderTarget. Всё новее (Factory2+, DeviceContext4+, flip-модель) — только через runtime-проверки (QueryInterface/LoadLibrary), никогда через compile-time-условия поведения; Win10-заголовки подключает только TU рендер-обёртки, собранный с `NTDDI_WIN10_RS2`.
6. Культура прототипа: каждое неочевидное решение комментируется вместе с отвергнутой альтернативой; профиль перед оптимизацией (`/PROFILE`), а не догадки.
7. Память с переносимыми блоками — только через пул двойных указателей (flo_pool), см. §3; никаких «укажателей» в клиентских структурах на содержимое пула.

## 2. Раскладка каталогов (целевая)

```
bred4/
  CMakeLists.txt          # единственный источник сборки; .vcxproj нет
  res/app.manifest        # PerMonitorV2 + common-controls v6 (на Win7 деградирует в system DPI)
  res/tools24.bmp         # тулбар 24px, 22 иконки (наследие bred3, копия без изменений)
  res/ico1.ico            # значок приложения (наследие bred3, копия без изменений)
  docs/                   # план, требования, эта архитектура, research, legacy
  src/
    core/                 # C17, без windows.h: flo_pool, brd_file, brd_doc
                          # (+ brd_doc_series/brd_doc_undo, brd_doc_internal.h,
                          # brd_series.h), brd_gap, brd_history, brd_mru
                          # (список последних файлов), brd_find_prefs
                          # (история поиска/замены), brd_view_persist (общий
                          # persisted-view), brd_deriv (per-line caches:
                          # карта/landmarks/чекпойнт), brd_ini (строчный формат
                          # stores), brd_search (Two-Way memmem, Unicode fold,
                          # перечисление совпадений), brd_fold_table (генерируемая
                          # CaseFolding C+S), text grid/layout,
                          # brd_lang (глобы/filenames → язык), brd_lex (Pike-VM:
                          # состояния, спаны, captures), brd_lex_tables_*
                          # (генерируемые таблицы), brd_bracket (T7)
    platform/win32/       # win_main (контроллер) + win_main_save/menu/mru/recovery
                          #   + win_main_layout + win_toolbar + win_main_internal.h;
                          # win_ui (оконные display-флаги), win_doc_load (общий
                          # загрузчик preview/main), win_recovery_spawn
                          # (CreateProcess + env handoff), win_session
                          # (владелец документа), win_edit_ctl/input/edit/view
                          # + win_edit_clipboard + win_edit_internal.h
                          # (панель), win_find (виджет поиска/замены),
                          # win_dlg_settings (Settings: список разделов +
                          # страницы), win_file_io, win_state_file (app-state:
                          # пути, lock, atomic write), win_prefs (settings.ini),
                          # win_find_store (find.ini), win_mru (mru.ini),
                          # win_enc_ui (имена/индексы кодировок), win_vmem
                          # (VirtualAlloc),
                          # render/ (vtable + win_edit_renderer_types.h +
                          # d2d-реализация + glyph-policy),
                          # d2d_com/ (C++: win_d2d_wrap.cpp — цели,
                          # win_d2d_print.cpp; печать — win_print.cpp;
                          # тёмный хром и системные диалоги —
                          # win_dark.cpp, win_dlg_system.cpp),
                          # меню/тулбар/статусбар/диалоги (меню и контекстное
                          # меню собираются кодом, тулбар — win_toolbar.c,
                          # статусбар — win_statusbar.c)
    platform/mac/         # Swift GUI-линия (M9) на общем ядре правки:
                          # app/ (AppController, MacSession, MacLog,
                          # settings), edit/ (оболочка EditState над
                          # BrdEditState, EditView, FindController),
                          # render/, io/, bridging/ (umbrella к core),
                          # smoke/
    platform/tty/         # консольная линия unix/linux (T1–T6 сделано):
                          # termios+ANSI, painter поверх grid-модели;
                          # roadmap — docs/notes/plan_tty_2026-11-20.md
  tools/                  # gen_lex_tables.py + grammars/<lang>/ (TextMate-исходники,
                          # LICENSE) + gen_width_table.py / gen_fold_table.py
  tests/                  # utest.h (sheredom) + ubench.h; posix_vmem.c для запуска ядра нативно
  assets/                 # lex/<group-id>/ (образцы языков по группам меню),
                          # perf/sample_minified.js (2.3 МБ, одна строка),
                          # render/, encodings/, bench/, acceptance/
```

Слои данных: `BrdFile` (сырые байты) → `BrdDoc` (редактируемые строки) →
`BrdEditState` (переносимое состояние панели: каретка, выделение, скролл,
wrap, undo) → рендерер (vtable). Тот же паттерн, что в прототипе.

### Общее ядро правки и платформенные оболочки

`BrdEditState` (`src/core/brd_edit_state.{c,h}`) — единственный владелец
состояния панели: каретка, stream/BLOCK-выделение, скролл, soft wrap
(раскладка `BrdWrap`, фоновый скан), undo-группы и seal, goal-колонка,
find-хит, reload-анкоры и clipboard-движок через
`BrdEditEnv.clip_get/set`. Платформа (win32/tty/mac) передаёт геометрию и
время и держит только свою половину: клавиатуру/мышь как события, рендер,
пиксельный hit-test, упаковку системного буфера, меню/диалоги, файловый и
сессионный слой.

- **Viewport.** Две конвенции: раскладка wrap (`brd_edit_set_wrap`/
  `brd_edit_wrap_sync`/`brd_edit_scan_step`) получает ширину-«пол»
  (`cells`); reveal/clamp/finish — `cells + 1` (win `visible_cells`).
- **Правка.** Команды (`brd_edit_text`/`enter`/`tab`/`cmd`/`move`/`paste`/
  `find`) сами ведут группу истории, армируют undo-seal и публикуют ноту
  через env `on_doc_note`; правки в обход машины (IME-composition, replace
  на doc-API) синтезируют ноту платформой и зовут `brd_edit_apply_foreign`
  у соседних панелей — fan-out только нотами.
- **Wrap-нота.** `brd_edit_wrap_note` применяет запись правки к раскладке;
  undo-группа несёт net-запись (`steps`/`wrap`), а не пошаговую.
- **Persist/dirty.** `brd_edit_capture_persist`/`restore_persist`
  (`HAS_SOURCE` — сырой байтовый анкор), `brd_edit_dirty` +
  `brd_doc_mark_saved`/`brd_doc_mark_loaded`: dirty — id состояния истории
  после save/load, undo/redo назад к нему снова clean; untitled и recovery
  остаются sticky до первого save. reload-анкоры и `brd_edit_goto_line`.
- **Find.** `brd_edit_find`/`find_live`/`find_state`/`find_hit`/
  `select_match`/`reveal_match`; подсветка и replace-all —
  `brd_find_collect_capped`/`brd_find_collect`.
- **Сессии.** `win_session`/`MacSession` владеют документом (пул → файл →
  doc) и saved-маркером; панели владеют `BrdEditState` над общим документом
  (split — `brd_edit_copy_view_from`).

## 2.1 Политика доступа к файловой системе

Цель — не будить спящие HDD и не трогать чужие документы. Разрешённые классы
доступа:

1. **Текущий документ** — чтение/запись/stat/канонизация в момент, когда он открыт
   или сохраняется (файл в этот момент «горячий»).
2. **Файл явного действия пользователя** (Open, MRU, DnD, CLI, Save As) — только этот
   путь и только в рамках действия.
3. **Служебные файлы приложения** — `%LOCALAPPDATA%\Bred4\settings.ini`,
   `find.ini`, `mru.ini`, `Recovery\*`, лог рядом с exe. Это не пользовательские
   документы; I/O по ним минимизируется (MRU читается лениво, cleanup — только в
   primary-процессе), но не запрещается. У каждого файла один владелец и свой
   именованный mutex: `settings.ini` — `win_prefs` (`Local\Bred4Prefs`), `find.ini`
   — `win_find_store` (`Local\Bred4Find`), `mru.ini` — `win_mru` (`Local\Bred4Mru`).
   Общий низкий уровень (пути, чтение с лимитом, atomic replace, чистка tmp) —
   `win_state_file`; процессный handoff recovery (`CreateProcessW` + env) — отдельный
   `win_recovery_spawn`; оба в allow-list `fs_policy`. Файлы
   независимы: межфайловых инвариантов нет, поэтому набор не обязан быть атомарным,
   атомарен каждый файл по отдельности.

   **Recovery (Windows, 23.12).** Контейнер `REC_VERSION 4` вокруг core
   snapshot v2 (`win_recovery.{c,h}`) пишется атомарно в
   `Recovery\rec-<pid>-<tick>-<n>.brd` (override `BRED4_RECOVERY_DIR`);
   политика — `win_main_recovery.c` + чистый `win_recovery_sched.{c,h}`:
   session end (`WM_QUERYENDSESSION`, forced, без лимита), periodic для
   dirty (debounce 3 с, жёсткий максимум 15 с), потеря активации
   (`WM_ACTIVATEAPP`, тот же лимит). Снимок пишется, если
   `32 + 8·lines + text_bytes` (верхняя оценка) ≤ 16 МиБ; больше —
   `recovery off: large file` в статус-строке, ошибка записи —
   `recovery failed`. Save/new/open/close и undo-to-clean удаляют
   контейнер. Один owning-контейнер на процесс защищён named mutex
   `Global\Bred4Recovery-<fnv64 пути>` (маркер существования, не
   Wait-lock): `claim_next`/cleanup пропускают живой файл, поэтому второй
   экземпляр не захватывает чужой буфер. Restore silent + тост со временем
   снимка; буфер dirty до первого save, в заголовке `(recovered)`.
   Save-time конфликт с диском — существующий `win_session_save_conflict`
   по baseline из контейнера.
4. **Shell-диалоги Open/Save** — обход каталога выполняет comdlg32 (встроенный
   шаблон) или shell через `IFileDialog` (опция `system_file_dialogs`); превью
   выделенного файла считается осознанным кликом пользователя.

   Встроенные `GetOpenFileName`/`GetSaveFileName` с шаблонами stc32 остаются
   default. Опция `system_file_dialogs` (default off) включает нативные
   `IFileOpenDialog`/`IFileSaveDialog` в `win_dlg_system.{h,cpp}` (C++/COM,
   линковка `ole32 uuid`). Системный Open имеет Encoding/Auto-detect и
   возвращает `BRD_ENC_AUTO` или выбранную кодировку; системный Save
   инициализирует и возвращает encoding/EOL/BOM. Наш live preview в системный
   Open не встраивается: shell preview-pane не хостит чужой контрол и не
   управляется приложением; встроенный Open остаётся с превью. Ошибка COM даёт
   fallback на встроенный диалог; путь длиннее `MAX_PATH` отклоняется с тостом.
   Системные диалоги следуют теме Windows, а не `dark_theme` (на Win11 при
   тёмной системе — тёмные), системный preview-pane не управляется приложением.
5. **Причины файловых ошибок.** `win_file_read_bytes` и write-API отдают
   Win32-код; `win_file_error_kind` маппит его в общий `BrdFileErrorKind`
   (`src/core/brd_file_error.h`, без OS-типов и текстов). Win-текст и тост —
   `Cannot open/save file (<reason>): <brief path>`; код и тег идут в лог.
   TTY/mac позже дают свои мапперы (`errno`, `NSError`) в тот же enum.
   Чтение открывает с `FILE_SHARE_READ|WRITE|DELETE` (снимок живого файла);
   запись остаётся строгой, поэтому Save на живой файл падает с причиной,
   не трогая оригинал. POSIX/mac мандаторного шаринга не имеют — там
   поведение другое.
   Save-контролы Encoding/EOL/BOM входят в customize-area: `Advise` до
   `IFileDialogCustomize::Add*`, live-включение BOM по выбранной кодировке через
   `IFileDialogControlEvents` (события приходят на реальный ввод; программные
   `Set*` их не эмулируют), итоговые значения читаются на `OnFileOk`.
   **macOS (30.11).** `DocLoader` читает байты и снимает baseline
   (`FileState.swift`, `fstat` того же `FileHandle`) — path-stat после
   `Data(contentsOf:)` запрещён: baseline разъезжается с байтами. Явная
   кодировка (Reload/Reload As/Recent) идёт через `brd_file_from_mem_force`,
   auto — через детект + `brd_file_from_mem_enc`. Запись — `FileWriter.swift`
   (temp+rename в каталоге цели, `fchmod` по mode цели без setuid/setgid,
   fsync файла и каталога, `realpath` для симлинка, xattr best-effort;
   ACL/владелец/hardlink не переносятся). `MacSession.disk` —
   baseline, `saveChecked(overwrite:)` бросает `MacSaveConflict`, если
   цель совпадает с путём и stat разошёлся или не читается; `AppController`
   показывает Cancel/Reload/Save Over. Reload — новая сессия на тот же путь с
   per-pane `brd_edit_capture_reload`/`restore_reload` (floor-viewport, без
   `finishCaret`), активная панель сохраняется. Активация окна/приложения —
   `MacDiskPolicy` (режим `[settings] reload_on_activate`: 0 notify, 1 ask,
   2 auto — default; auto: чистый → reload, dirty → ask; ask → ask для
   чистого/dirty; notify → только `lastDiskNotice`/статус/лог без alert для
   changed/missing/inaccessible; для auto/ask missing → alert, inaccessible →
   тихо), `lastDiskNotice` гасит повтор и даёт `diskPending` (Save доступен на
   чистом устаревшем буфере), статус-бар показывает расхождение (в т.ч.
   `file deleted`/`disk unreadable`), `MacLog.event` пишет строки в unified
   log/stderr. Смена reload-режима сбрасывает `lastDiskNotice`, чтобы новый
   режим переоценил расхождение. **Per-type Indentation (23.12):**
   `[indent] tab.<ext>=1..16`, `indent.<ext>=spaces|tabs` (`auto` при чтении =
   нет override), `vspace.<ext>=1|0` (on/off читается); дефолт языка —
   `brd_indent_defaults` по эффективному языку сессии (`session.language` или
   `autoLanguage`), выбор значения, равного дефолту, снимает ключ. Doc
   `tab_size`/`indent_mode` общие для панелей; при смене tab size панели
   проходят `repairAfterTabChange` + `syncWrap`/scrub cache (как
   `win_edit_set_tab_size`). Settings-окно содержит все display-переключатели
   (Line Numbers/Word Wrap/Show Invisibles/Crosshair/Highlight Brackets),
   reload-попап и Indentation-строку; View-тоглы синхронизируют окно.
   MRU хранит кодировку (`MruStore.encoding(for:)`), `openRecent` открывает
   через `_force`. FS-владельцы mac и статический тест —
   `check_fs_policy_mac.cmake` (`DocLoader`/`FileState`/`FileWriter`/
   `MacSession`/state stores).

   **Windows save: temp names and stale cleanup (25.12).**
   `win_file_write_atomic` пишет sibling-temp `<path>.<pid>.<tick>.<attempt>.tmp`;
   у `MAX_PATH` — детерминированное `<dir>\.b4<leaf>.tmp` (длина `path + 7`,
   влезает до пути 252), при коллизии — прямое сохранение с WARN. Перед
   записью `win_file_cleanup_temps` удаляет только имена строгой формы этого
   документа старше суток на fixed/ramdisk, один раз на документ за процесс.
   Прямой `TRUNCATE_EXISTING` остаётся для hardlink/reparse, ACL-запрета на
   sibling и когда не влезают оба имени (логируется). `WinFileStat` несёт
   volume/file-index, снятые с хендла, и сравнивает их на fixed/ramdisk:
   подмена файла с теми же size/mtime видна, внутристрочная правка того же
   размера с восстановленным mtime — принятое ограничение (ChangeTime на
   такой записи не меняется, замерено).

   **Windows elevated save (21.12).** `win_elevate.[ch]` — единственный
   владелец pipe-протокола: `ACCESS_DENIED` от обычного
   `win_file_write_atomic` при локальном fixed/ramdisk target, не-elevated
   процессе, не read-only/каталоге/remote/device/ADS и успешном preflight
   `GENERIC_READ` открывает диалог первого показа (`Save with administrator
   rights` / `Save As...` / `Cancel`; seen-флаг in-memory по identity,
   сбрасывается на new/open/recovery); затем CSPRNG named pipe
   (`SYSTEM/Administrators/user` DACL, `FIRST_PIPE_INSTANCE`),
   `ShellExecuteExW(runas, SEE_MASK_NOCLOSEPROCESS)` с абсолютным exe и
   `lpDirectory=C:\Windows\System32`, accept-loop сверяет
   `GetNamedPipeClientProcessId == GetProcessId(hProcess)` до отправки
   request/payload (mismatch → `DisconnectNamedPipe` и повтор), framed
   request/result v2 с nonce и SHA-256 (`BCryptCreateHash`), `--elevated-save`
   обрабатывается в `wWinMain` до `win_log_init`/session/prefs; child
   проверяет `TokenElevation`, читает payload в память, сверяет baseline и
   показывает TaskDialog с полным final path/размером/replacing-creating
   (default Cancel, `TDF_CALLBACK_TIMER`, parent-liveness/pipe-closure),
   пишет через `win_file_write_verified` (`ReplaceFileW` с открытым handle и
   directory pin, либо direct offset0+`SetEndOfFile` для hardlink/reparse,
   либо `CREATE_NEW`), затем result; родитель требует exit code + проверяет
   target (Tier 1 потоковое сравнение, Tier 2 hash+identity+size+mtime при
   `FILE_READ_ATTRIBUTES`, нечитаемый existing — preflight Save As, при
   отсутствии результата/несовпадении — fail-closed). UI-поток отключает
   главное окно и прокачивает сообщения на время worker-потока; после
   успеха commit meta/recovery/MRU, ревизия документа сверяется по
   `brd_doc_state_id`. Read-only — диалог Save As; ASan/фс-политика:
   `win_elevate.c` в `fs_owner_paths`, `ShellExecuteExW` разрешён только
   ему; тест `test_elevate_win32`.

   **Recovery и end session (30.11).** `RecoveryStore.swift` — новый
   state-владелец `Application Support/Bred4/Recovery` (override
   `BRED4_RECOVERY_DIR`): контейнер вокруг `brd_doc_snapshot` (UTF-8 path,
   encoding/BOM/EOL, disk baseline, `BrdViewPersist`), atomic
   temp+fsync+rename. Снимок v2 несёт CRC32 в резервных байтах заголовка
   (флаг 0 — старый v2 без checksum); v1 (24-байтный заголовок) и
   legacy-v2 читаются общим путём с построчной проверкой UTF-8/escape,
   EOL-инвариантом и запретом `paste == NONE`. Битый снимок отвергается
   до сборки документа; `AppController` карантинит контейнер и сообщает
   об этом пользователю. Снимок живёт, пока документ dirty (debounce 3 с;
   resign-active/power-off — немедленно); save/reload/Don’t Save его удаляют,
   session end — оставляет. Restore на старте и в Open/Recent: совпадение
   baseline с запрошенным путём → Restore/Discard, расхождение/нет файла →
   Restore Buffer / Open from Disk / Cancel; путь из заголовка не stat’ится
   (для no-arg restore — только строка, конфликт всплывает при первом Save).
   `MacQuitPolicy.swift` читает `kAEQuitReason` в `applicationShouldTerminate`:
   logout/shutdown/restart пишут снимок и возвращают `NSTerminateNow` без
   диалога; обычный Quit — прежний Save/Cancel/Don’t Save. `RecoveryStore`
   в allow-list `check_fs_policy_mac.cmake`.

   Список типов файлов один на оба бэкенда — `win_dlg_filters.{h,c}`: пункты
   `All supported files`, `Text files`, восемь групп из `brd_lang_groups` и
   `All files`; шаблоны собираются из расширений реестра через `brd_lang_exts`,
   поэтому новый язык попадает в диалоги без второго списка. Legacy берёт полный
   `spec`, native — `compact_spec` (до 12 основных расширений на пункт): shell
   печатает маску рядом с именем, полный список раздувал бы выпадашку; редкие
   расширения в native доступны через `All files`. Стартовый фильтр:
   Open — `All supported files`, Save — `Text files`. Расширение по умолчанию
   следует выбранному фильтру (legacy — `lpstrDefExt` + `CDM_SETDEFEXT` по
   `CDN_TYPECHANGE`; system — `SetDefaultExtension` + `OnTypeChange`); для
   `Text files`/`All supported files` это `txt`, для `All files` расширение
   не добавляется. В legacy индекс типа читается из combo `cmb1`
   (`CB_GETCURSEL`): в момент `CDN_TYPECHANGE` `lpOFN->nFilterIndex` ещё
   указывает на предыдущий фильтр. После смены типа поле имени
   синхронизируется (`win_dlg_filter_sync_name`): расширение, совпавшее с
   default ext предыдущего фильтра, заменяется на новое (для `All files`
   снимается), чужое расширение и пустое имя не трогаются. В legacy это
   делается по таймеру после `CDN_TYPECHANGE`, в system — прямо в
   `OnTypeChange` (`GetFileName`/`SetFileName` + `SetDefaultExtension`). Имя без
   расширения правит сам диалог, поэтому `OFN_OVERWRITEPROMPT`/
   `FOS_OVERWRITEPROMPT` видит конечное имя; пост-обработки пути нет.
   Диагностика — INFO-строки `save-as type change/sync/OK` (legacy) и
   `system save type` (native) в `%LOCALAPPDATA%\Bred4\bred4_dbg.log`
   (override `BRED4_LOG_FILE`; тесты `bred4_test_dbg.log` рядом с exe).
   Имена без расширения
   (`Makefile`, `Dockerfile`) шаблоном не выражаются и видны только в
   `All files`.

Запрещено: канонизировать, stat'ить или открывать пути, взятые из метаданных
(recovery-заголовки, маркеры чужих окон), и вообще трогать пользовательские документы
вне классов 1–2. Для сравнения путей из метаданных используется сохранённая строка и
`CompareStringOrdinal(..., TRUE)`; `win_path_canonical` допускается только для
запрашиваемого файла (документ или явная цель). `win_path_lexical` — чисто строковая нормализация.
Канонический путь документа кэшируется в `DocMeta.canon` при загрузке/сохранении и
копируется из recovery-заголовка при восстановлении; маркер и session-end recovery
используют кэш. Stat текущего документа на `WM_ACTIVATE` разрешён.
Политику проверяют `fs_policy` (`tests/check_fs_policy.cmake`), `fs_policy_mac`,
`fs_policy_tty` и `core_pure`: вызовы сопоставляются по границе идентификатора
(`_open(` не ловится в `win_find_open(`, `link(` — в `unlink(`), владельцы — по
относительному пути. Платформенные обёртки (`win_file_stat`, `win_file_read_bytes`,
`MacFileStat.capture`, `tty_file_stat_ex`, …) дополнительно ограничены
allowlist'ом вызывающих. В `src/core` любые FS-вызовы (`fopen`/`open`/`stat`/
`remove`/…) запрещены; исключение — generated-данные `lex/types/` (байтовые
таблицы, их стерегут `generated_tables`/`generated_lex_vm`). На mac неквалифицированный POSIX `open(path, O_*)` ловится
отдельным регэкспом; `remove(` без `Darwin.` — документированная дыра (совпал бы
со Swift-методами). `gate.bat` прогоняет tty/mac-скрипты и по реальным деревьям
на Windows — там эти слои не собираются.

## 3. Память: flo_pool (двойные указатели)

Перенесён из прототипа как есть (`src/core/flo_pool.c/h` + `win_vmem.c` + тесты + бенч).

Механизм: клиент хранит `void**`-хендл; хендл указывает на слот в неподвижной static-области;
заголовок блока хранит `back_ptr` на слот; при перемещении блока (дефрагментация, растущий
realloc) пул сначала переписывает `*(back_ptr) = new_addr`, затем перемещает байты. Указатели
клиента валидны всегда, компакция без участия клиента.

- Адресное пространство: `[guard][static-слоты][guard][flo-область цепочки блоков][guard]`; редактор и CLI резервируют 512 МБ (print-снапшот считает пул от размера line-array; smoke/bench — свои размеры) с ленивым commit/decommit по страницам.
- `flo_alloc`/`flo_realloc` — параметр `reserved` это **ПОЛНЫЙ размер блока** (запас для роста
  на месте = `reserved - size`; `reserved <= size` молча не даёт запаса). **Последний блок
  цепочки всегда имеет `block_size` = весь свободный хвост** и растёт бесплатно до следующей
  аллокации. Следствие для редактора: per-line gap-аллокации ложатся ЗА массив строк, поэтому
  массив строк растёт только с headroom (см. §4).
- `flo_free` — строго по указателю **на данные** (`*handle`); хэндл принимает
  `flo_free_handle(pool, slot)` (ядро использует его на строках, gap-буферах и
  payload'ах undo).
- Потолок живых аллокаций = слоты static-области: `FLO_MAX_STATIC_CAP` поднят 128 → 16384
  страниц = 8,4 млн живых блоков на 4K-странице (64 МБ VA); на 16K-страницах потолок
  не достигается — 11,2 млн (commit постранично; стресс-тест в test_flo_pool).
  Прототип имел 65 536 — массовые правки больших файлов могли исчерпать.
- `flo_squeeze()` (полная компакция + decommit) на естественных границах (open/new).
- В пуле живут: массив `BrdLine[]` (`FLO_KIND_LINES`), тексты гэпов (`FLO_KIND_GAP`),
  payload'ы undo (`FLO_KIND_UNDO`); класс — `uint16_t kind` в паддинге заголовка
  (размер 48 Б не меняется), переживает realloc и дефрагментацию. Census по классам —
  `flo_live_state_kind`, разбивка в `flo_report`; exit-строка при ненулевом census
  добавляет `(lines X, gap Y, undo Z, other W)`. НЕ живут: `text_buf`,
  `line_index[]`, ctrl-структуры (`BrdGap`, `BrdDoc`, `BrdHistory.ops[]`), все производные
  кэши (`BrdDeriv`, view-данные) — plain malloc, не двигаются.
- Правила клиента: доступ только через `*handle`; после любого вызова пула перечитывать
  `*handle`; не отдавать `*handle` в ОС-API; источник для вставки не должен указывать в пул
  (realloc при росте может его переместить — brd_doc копирует наружу перед вставкой).
- Отладка: `FLO_DEBUG_MODE 0–3` (magic-проверки, отравление 0xfe, полный структурный самотест
  вокруг каждой дефрагментации в режиме 2; в тестах включён режим 2).

Правило разделения: пул — переносимая истина (всё, что живёт долго и растёт); malloc — всё
остальное. Синхронному API ОС память пула отдавать можно (вызов не переживает перемещений);
всё, что живёт через callback/фоновую задачу, — только malloc.

Отказ пула (`A′`, 07.12): `flo_try_alloc`/`flo_try_realloc` возвращают NULL/false и
оставляют пул валидным; `flo_alloc`/`flo_realloc` — fatal-обёртки для инвариантных мест.
Публичные правки работают по схеме **prepare → commit**: prepare (активация строк,
`brd_gap_reserve`, `doc_lines_reserve`, создание гэпов, `brd_history_prepare_plan`)
может отказать и не меняет содержимое; commit не аллоцирует (debug-guard
`flo_debug_noalloc`), затем `brd_history_push_plan` линкует подготовленный payload.
Ошибка правки возвращает false; содержимое и история не меняются. Abort остаётся только
нарушением инварианта (аллокация в commit-фазе, порча цепочки пула).

Детерминизм отказа (08.12): исчерпание — отчёт `brd_oom` + NULL/false на падающей
операции в любой конфигурации, fatal-обёртки абортят здесь же; misuse (NULL/чужой
указатель в `flo_free`/`flo_realloc`, двойное освобождение, чужой слот,
переполнение размера) — abort с `FloPool invariant` в любой конфигурации
(проверки O(1): guard указателя до `ptr-1`, magic в 0 при free, guard размера,
`pool_basic_check` в `flo_squeeze`). Структурный self-test, отрава и fail-injection остаются
`FLO_DEBUG_MODE > 0`. Тестовое ядро всегда mode 2, поэтому тихий пул проверяют
отдельные цели `test_flo_pool_silent` (реальное исчерпание, слоты,
переполнение) и `test_flo_abort_*` через `check_flo_abort.cmake`.

История undo (`BrdHistory`) — единственная truth-структура вне пула. Записи
`BrdUndoOp` (200 Б) лежат в чанках по `HIST_CHUNK_OPS` (1024 × 200 Б) за
таблицей указателей, payload'ы — в пуле документа (cross-reclaim: trim
истории освобождает место под правку). Бюджет — `BRD_HIST_BYTES_MAX`
(32 Миб на документ, дефолт в `brd_history_init`); один чанк остаётся
запасом роста, потому что обрезка записей сама число чанков не меняет. На
пределе `doc_hist_budget` режет старейшие группы — в том числе за saved
baseline: dirty остаётся sticky, поскольку id состояний не повторяются;
отказ (kind `HISTORY`) — только когда резать нечего из-за открытой группы.
Trim — сдвиг `head` и освобождение целых чанков, записи не копируются;
пустые хвостовые чанки освобождаются при дропе redo-tail (free-only,
легально в commit-фазе).

Отказ виден пользователю: `brd_oom_report` пишет вид сбоя в маленький потоковый
журнал (8 + carry 32 на поток; mark и запросы — только на своём потоке,
`brd_oom_mark`/`brd_oom_unrecovered_since`), а trim+retry помечает свои отчёты
восстановленными (`brd_oom_recover_since`). Платформа показывает notice только для
невосстановленного отказа (память или лимит размера) — в том числе когда многошаговая
правка вернула true после частичного применения.

Измерения (assets/bench/bench_enter, memo 2026-10-10 (7)): Enter@0 = 3.9/11.9/23.6 мс на 1M/2.5M/5M
строк (массив 32B); in-place realloc ≈ 0; перенос массива ≈ memcpy (59 мс на 5M); хендлы
дают 3–5× на сдвиге, но упираются в слоты — осознанный выбор непрерывного массива для v1.

## 4. Модель документа

- `BrdFile`: файл целиком **декодируется** в `text_buf` (внутренние байты UTF-8 + escape'ы
  для недекодируемого, BOM срезан), лимит 256 МБ; O(n) скан уже по внутренним байтам
  строит `line_index[] = {off, len, eol}`. Индекс поэтому всегда байтовый: UTF-16-файл
  сначала раскодируется (непарные юниты → escape'ы), и только потом режется по `\n`/`\r`.
  Пер-строчный EOL
  (NONE/LF/CR/CRLF) → смешанные переводы строк сохраняются по построению. Файл, кончающийся
  EOL, не получает лишней пустой строки. BOM (UTF-8/UTF-16 LE/BE) детектится и пропускается;
  эвристики без BOM (слайс-веса: UTF-8 максимальный вес, чистый ASCII — по ext-подсказке
  (bat/cmd → 866, текстовые форматы → UTF-8), скоринг 1251/866/koi8-r, UTF-16 по нулям — решение 2026-10-23) — M5
  (закрыт 2026-10-27). Таблица ext→ожидаемая кодировка/BOM-политика — генерируемая
  `src/core/brd_file_types.{c,h}` (`tools/file_types.py`; Windows-адаптер — `win_file_type.c`):
  из неё берут подсказку детект, строка `Detected` и save-тосты. Binary-детект: NUL в
  первых 8 КБ для байтовых кодировок; для UTF-16 — после декодирования по текстовому
  качеству (NUL/control/escape-пороги), потому что сырые NUL — нормальный признак UTF-16.
- Внутреннее представление (решение D2, закрыто): **UTF-8 + байтовые escape'ы U+DC00–U+DCFF**
  — escape-кодпоинт U+DC00+b обозначает исходный байт b файловой кодировки (полный диапазон,
  чтобы непарный суррогат-юнит U+DCxx в UTF-16-файле не коллидировал). Настоящих суррогатов
  внутри НЕТ никогда: всё сломанное (кривые байты UTF-8, включая суррогатные
  последовательности `ED A0..BF`, непарные юниты UTF-16, нечётный хвостовой байт UTF-16)
  декодируется побайтово в escape'ы → round-trip структурно байт-точный (прецеденты:
  vim/neovim `<xx>`, PEP-383 surrogateescape, Emacs raw-bytes). Кодек — `brd_sesc`
  (decode/encode/walk/audit), шов под
  кодировки заложен: `BrdEncoding` в API, ветки UTF-16 уже реализованы, 1251/866 — M5
  (закрыт). `BrdFile` несёт load-time диагностику `escape_count`/`odd_tail`;
  `BrdDoc.escape_count` — живой счётчик (дельты в точках мутации), статус-бар показывает
  `×N`/`bin`. Навигация к следующему/предыдущему escape — верхнеуровневое меню `Search`
  без hotkeys (F3 зарезервирована под Find); новых load-time тостов нет.
  Память: пул 512 МБ; комфортная зона ≈25–30 МБ текста при строках ~30 байт
  (≈1 млн активных строк) или ~100–110 МБ при строках ~1 КБ; активная строка стоит
  `2·len+~170` байт пула. Норматив и замеры — `memo/facts-common.md`, «Пул памяти (норматив)».
- `BrdLine` (32 байта, больше не растёт): чистая строка = `{text_off, text_len}` — вид в
  text_buf, ноль копий; первая правка **активирует** строку: `brd_sesc_decode` raw-спана в
  пер-строчный байтовый гэп (`BrdGap`: буфер в пуле, ctrl из `BrdGapSlab` на документ —
  страницы ~4 КиБ, LIFO freelist, один malloc на ~170 активаций), дальше гэп —
  истина. Ленивые поля:
  `cells` (всего ячеек, шрифтонезависимо, для wrap/скролла/сохранения ширины) и `deriv`.
- **`BrdDeriv`** — единственное место пер-строчных производных кэшей (malloc, лениво;
  `brd_deriv.h/.c`, владелец — doc layer, grid только заполняет): кластерная карта M2
  (`{byte_off, cells}`, оконная для длинных строк), landmarks и
  чекпойнт `(ck_byte, ck_cell)`: row-local граница кластера с абсолютной клеткой, не
  привязанная к `version` карты. Deriv оседает за каждую прокрашенную строку; над
  водяной маркой (16k строк) или байтовым бюджетом `BRD_DERIV_BYTES_MAX`
  (64 МиБ/документ, счётчик `BrdDoc.deriv_bytes` + `brd_doc_deriv_bytes`)
  `brd_doc_deriv_evict` освобождает карты строк вне видимых полос
  (длинные строки не эвиктируются — перестройка лендиндов дороже памяти). Состояние
  лексера на строку живёт в `BrdLine.pad`
  (u16, интернированный id контекст-стека), спаны подсветки эфемерны; в `BrdDeriv` —
  только чекпойнты длинных строк (backlog; при капе 32 КБ не нужны). Чекпойнт транслирует `brd_deriv_note_edit`
  (insert/delete/undo/redo), сидят `brd_deriv_seed`/`brd_cluster_walk`; структурные
  операции чекпойнт сбрасывают. Тот же `brd_cluster_walk` обслуживает `brd_doc_snap_col`,
  `brd_grid_cell_of_col` и wrap-конвертер `brd_wrap_byte_cell`; правило середины кластера
  cell→byte — один `brd_cmap_byte_at`. Ничего подобного не хранится в BrdLine.
- Массив строк: ОДИН непрерывный `BrdLine[]` в одном блоке пула (один хендл), доступ только
  через inline-аксессор `brd_doc_line(doc,i)`. Рост — с headroom
  (`reserved = size + max(64, rows/8)·sizeof(BrdLine)`): gap-аллокации ложатся за массив,
  запас амортизирует переносы (≈0 за тысячи Enter). Enter/merge = O(rows) memmove структур —
  осознанный лимит v1 (3.9 мс на 1M строк в начале файла; измерено, memo). Чанкованный
  массив — бэклог; стратегия хранения спрятана за аксессором.
- Чтение строки — `brd_doc_line_bytes() → {ptr, len}`: чистая — прямой указатель в text_buf;
  активная — прямой указатель на блок гэпа, если гэп «припаркован» в конце (частый случай
  печати), иначе flatten в doc-owned scratch. Контракт: вид умирает от любого вызова
  doc/пула; однопоточно. Колонки каретки — **байтовые смещения** внутреннего представления;
  платформа берёт их из кластерной карты рендера (M2), которая знает границы
  последовательностей/escape'ов.
- Инвалидация: `doc->content_version++` на каждую правку/undo/redo — единый грубый ключ
  view-кэшей (ключ строки рендера: `(row, content_version, font_version)`) и триггер каскада
  подсветки; пер-строчно `CELLS_STALE`/`DERIV_STALE`, `max_cells` — рост синхронно, усадка
  фоновым QPC-сканом (M3); на загрузке `max_cells` сидируется дешёвой верхней
  оценкой (байты + tab-slack) и уточняется тем же фоновым проходом, без
  синхронного UTF-8 обхода всех строк.

## 5. Сетка (layout) — два уровня расчёта

Р1 (лёгкий пред-расчёт, без DirectWrite):
- `cell_w`/`cell_h` измеряются один раз при смене шрифта/зума: 12×'M' → `widthIncludingTrailingWhitespace/12`, снап `cell_w` к 1/3 пикселя (сохранение фаз ClearType; вариант — целый пиксель, режим сборки).
- Классификация codepoint'ов своей таблицей `brd_width_cells`: 1 клетка — точное покрытие основного шрифта (Consolas: cmap + advance == 1 клетка; таблица генерируется `tools/gen_width_table.py`), плюс исключения для baseless combining marks и halfwidth-форм; всё остальное — 2 клетки. EAW W/F всегда 2. Baseless invisibles (ZWNJ/ZWJ/BOM/VS) — 2 клетки, потому что рисуются как широкий U+FFFD. Переоценка намеренная: сетка остаётся верной без измерения шрифта. Табуляция — до следующего кратного `BrdDoc.tab_size`; половинная катакана с дакутэном — 2 клетки.
- Кластеризация минимально необходимая: суррогатные пары, ZWJ-последовательности, RI-пары (флаги), combining marks. Быстрая проверка «простой строки»: все кластеры по 1 клетке, kind NORMAL, база < 0x1100, нет таба ⇒ `x = col * cell_w` точно, ноль вызовов DirectWrite.

Р2 (точный, только для видимых рядов, с кэшем):
- Кластерный кэш на ряд: `cache_spans[] = {text_pos, len, left, width}`, ключ инвалидации `(row, content_version)` — грубая инвалидация любою правкою (осознанный трейд прототипа).
- Источник ширины — кластерная карта (core), не шрифт: `span.left = first_cell*cell_w`, `span.width = cells*cell_w`. DirectWrite используется только для шейпинга/отрисовки (глифы и natural advances внутри слота); `GetClusterMetrics` для ширины не вызывается, `HitTestTextRange` и посимвольный `HitTestTextPosition` не используются.
- **Ширина из карты** — главное исправление провала прототипа: число клеток кластера решает core (`brd_width_cells` + кластеризация), а не измеренная ширина шрифта; в кэше `span.width = cells*cell_w`, `span.left = first_cell*cell_w`. Каретка/клики/селекция/перекрёстные вычисления читают только spans — единая арифметика у рендера и курсора по построению. Накопления измеренных ширин нет; в complex-строках позиции абсолютные.
- RI-пары сливаются вручную (хит-тест DWrite не знает UAX#29-парность); каретка в конце строки — по trailing edge последнего кластера.
- Горизонтальный скролл — **в ячейках** (`h_scroll`, см. §8): ширины из core-таблицы дают
  точное `x = k·cell_w`, поэтому зум/DPI значение скролла не трогают. Sticky-колонка
  Up/Down (`goal_cell`) хранится как доля ширины ячейки — переживает зум и кластеры.

## 6. Рендер (D2D HwndRenderTarget; опционально D3D11 flip)

- Порядок отрисовки кадра (проходы прототипа + crosshair, Т15): Clear → заливка межстрочная →
  заливка колонок (кластеро-осознанная) → прямоугольники селекции (кластеро-осознанные,
  без клампа — клипует D2D) → crosshair-заливки строки и колонки каретки (опция — поверх
  селекции, чтобы полосы оставались читаемыми) → глифы по видимым рядам → гуттер → каретка →
  4-DIP индикатор прогресса tier-A скана (правый край клиента, только при скане + короткая
  выдержка полной высоты после завершения).
  При выключенных номерах полоса и цифры не рисуются, но слева остаётся 1px inset.
- Слайсинг: на строку — видимый диапазон колонок + запас (≈4 кластера); порог «длинной строки» ~8000 символов; края слайса выравниваются по границам кластеров (проект из DESIGN_prototype.md:328-350, не реализованный там).
- Отрисовка слайса: `IDWriteTextLayout` короткого слайса + `Draw` в кастомный `IDWriteTextRenderer`, который переписывает `glyphAdvances` на сетку: `newAdvances[first] = cols*cell_w − Σ(advance хвостовых глифов кластера)` (хвостовые оставляются естественными — сохраняется шейпинг комбинирующих). `glyphOffsets` НЕ обнуляются: DWrite кладёт в них размещение zero-advance-меток над базой — зануление сдвигает диакритику на клетку вправо. origin раны = `originX_текст-области + gridX_окна` со снапом 1/3 px; все x считаются относительно **начала окна** (h_scroll в no-wrap, начало визуального ряда в wrap) и в double — абсолютная клетка глубоко в мега-строке это миллионы px, где шаг float равен пикселю, и глифы одного ряда разъезжались на пиксель при смене точек переноса. Проверено логом d2d_two_lines1: CJK 18→20, emoji 24.71→20.
- Внимание: `clusterMap[i]` ран-относительный — обязательно прибавлять `glyphRunDescription->textPosition` (ошибка, найденная в эксперименте).
- Подсветка/цвета: style-байт кластера (`BrdGlyphCluster.style`), кисти из палитры темы; суб-спаны captures раскладываются по кластерам при сборке слайса (границу внутри кластера определяет стартовый байт). `SetDrawingEffect` не используется (в d2d_two_lines1 он резал всё на 1-глифовые руны — 16k рун в логе; не повторять).
- DPI: рендер-таргет в identity 96 DPI, все величины заранее масштабируются вручную в физические пиксели (1 DIP = 1 px) — иначе D2D масштабирует после раскладки и размывает ClearType. Зум — пересборкой формата, не SetTransform.
- Win7-совместимость: автоматический fallback шрифтов в `IDWriteTextLayout` появился только в Win8.1; на Win7 — свой выбор шрифта по диапазонам codepoint (Consolas → CJK-шрифт → Segoe UI Symbol и т.п.) на уровне сегментации слайса. Мы и так сегментируем — ложится в архитектуру. Цветные emoji — только на D3D-бэкенде (Win10 1703+: `IDWriteFactory4`/`ID2D1DeviceContext4`); на HwndRT и Win7 — монохром через fallback (картинка прежняя, но с тем же вписыванием в слот: `FONT_EMOJI`-кластер на нецветной цели идёт через `draw_mono_fitted` — натуральные advances, клип по боксу и fit-масштаб).
- ClearType: Natural, системные gamma/contrast/level; `IsPixelSnappingDisabled = FALSE` в кастомном рендерере критично.
- Потеря устройства: `EndDraw == D2DERR_RECREATE_TARGET` (или DXGI `DEVICE_REMOVED/RESET` у D3D) → пересоздание device-ресурсов таргета (лениво, на следующем кадре). Разделение ресурсов: фабрики/fallback/рендер-параметры — общие на процесс; таргет/кисти/формат — на панель.
- Ошибки COM проверяются макросами `HR_CHECK`/`HR_CHECK_ASSERT` (`win_d2d_wrap.h`) — ERROR-лог с сайтом и `hr`; `try/catch` на границе C++ TU оборачивает и построение cluster-metrics, и `Draw`; `brd_d2d_target_resize` возвращает HRESULT, `render_png` — bool (неудачный кадр не оставляет частичный файл).
- Handles моста типизированы forward-declared COM-интерфейсами; `BrdRenderTarget` — непрозрачный объект-цель (Hwnd/WIC/D3D) с указателем `base` (`ID2D1RenderTarget`) для отрисовки; resize/present/release диспетчеризуются по виду внутри `win_d2d_wrap.cpp`. WIC-обёртка живёт внутри PNG-канваса (`owns_base=false`).
- Диагностика renderer (`record_*`, `render_png`, `debug_slice_*`, статистика кэша) существует только под `BRED4_RENDER_DIAGNOSTICS` (define у `test_render_win32`); production vtable содержит лишь отрисовку и геометрию.
- Кэш рядов — open-addressing hash по полному ключу (`doc_id/row/slice/versions`) с intrusive LRU (`O(1)` hit/evict); ёмкость `max(256, viewport_rows*2+8)` с потолком 4096, память — куча (не пул). В `compute_fills` буфер fill'ов живёт в renderer и растёт под viewport (`2*viewport_rows+12+brk_len0+brk_len1`: block-выделение даёт два fill'а на строку); дроп или отказ аллокации пишется ERROR раз на renderer.
- Оверлей поиска рисуется из тех же fill'ов: `compute_fills` раскладывает видимые матчи в `BRD_FILL_FIND_MATCH`/`BRD_FILL_FIND_CURRENT` (многострочный матч — фрагмент на строку, wrap клипует по `start_byte`/`end_byte`, нулевые по ширине пропускаются), лимит 2048 фрагментов на кадр, дроп — `find_fragments_dropped` и один WARN; буфер fill'ов расширен на `2*2048+2`. Текущий матч идёт первым и перекрывает остальные, заливки поиска — ниже `BRD_FILL_SEL` (выделение читаемо поверх), контуры — после скобок через `DrawRectangle` 1 DIP с inset из темы. Светлая тема: заливка `#D6F5F0`, текущий `#9FE3D0`, контур `#0F5A4C`; тёмная — `#4A421F`, `#6B4A00`, `#FFB84D`; контур у прочих совпадений есть только в HC (`COLOR_WINDOWTEXT`, inset 2 DIP), текущий в HC — selection-blend плюс `COLOR_HIGHLIGHTTEXT`. PNG-канвас оверлей не рисует (кисти — под конкретную цель).
- D3D-бэкенд (M8, реализован 19.11): тот же vtable; `brd_render_set_backend` (default D2D, приложение — Auto из `[settings] renderer`) выбирает цель. Создание — только runtime QI: `ID2D1Factory1`, `IDWriteFactory4`, затем `D3D11CreateDevice` (BGRA, WARP-фолбэк), `IDXGIDevice → adapter → IDXGIFactory2` (без импорта `CreateDXGIFactory2`), flip-свопчейн (`FLIP_DISCARD`→`FLIP_SEQUENTIAL`), `ID2D1DeviceContext4`, bitmap из DXGI-surface; `Present` в `end_draw`, `DXGI_STATUS_OCCLUDED` — успех. Вся отрисовка идёт через `base`, 96 DPI identity; дочерние окна панелей поддерживаются.
- Цветные глифы (D3D + DC4): слоты `FONT_BASE/CJK/SYMBOL/EMOJI`; на цветной цели эмодзи-слот берёт Segoe UI Emoji, а кластеры с VS16/enclosing keycap уводятся в него; на монохромной цели порядок обратный (Symbol первым), картинка HwndRT не меняется. Цветной кластер рисуется отдельным под-раном: `IDWriteFactory4::TranslateColorGlyphRun` → bitmap-слои `DrawColorBitmapGlyphRun`, COLR — `DrawGlyphRun` цветом слоя, SVG — контур; формат слоя — **битовые флаги** (`TRUETYPE|COLR` = 0x5), диспетч только по битам. Вокруг — клип по слоту кластера; прогон идёт естественными advances: уже слота — центрируется (`(slot − run)/2`), шире (advance Segoe UI Emoji 1.37 em против 1.1 em двух клеток) — равномерно **вписывается масштабом** `slot/run` через трансформацию рендер-таргета (`SetTransform(fit * prev)` после `PushAxisAlignedClip`, восстановление до `Pop`; bitmap-слои — `SNAP_OPTION_DISABLE`), так что глиф виден целиком и не режется по высоте строки. Сетка и ядро не меняются; бокс прогона — `Σ new_advances`, но никогда шире слота (ZWJ-цепочка может отдать первой DW-группе весь слот и аллоцировать компоненты повторно). `BrdGlyphCluster.color` — признак цветного кластера; на цели без цветных слоёв (HwndRT, Win7, PNG-канвас) тот же бокс и fit-масштаб применяет `draw_mono_fitted` к обычному `DrawGlyphRun` — эмодзи больше не наезжает на соседнюю клетку.

## 7. Undo/Redo

Перенос из прототипа (`brd_history.c/h`, 28 тестов):
- Линейный стек без лимита (удвоение), redo-хвост отбрасывается новой правкой.
- 9 операций: INSERT, DELETE_FWD, DELETE_BACK, ENTER(split), MERGE, DELETE_RANGE, INSERT_RANGE, PREFIX_RANGE, REPLACE_SERIES. ENTER/MERGE **не хранят текст** (text_len==0) — undo/redo повторяет обратный структурный примитив, безопасно в силу LIFO; MERGE хранит `merge_head_eol` — единственное невосстановимое значение. `apply_op(doc, op, dir)` — единая точка применения для undo/redo.
- Коалесцирование: INSERT вперёд (`col == last_col_end`), DELETE_FWD в той же точке, DELETE_BACK **назад** (`col + len == prev->col`, текст приписывается memmove'ом, `prev->col` сдвигается, хранится первый `caret_before`). Печать (группа из DELETE+INSERT) и многострочное удаление — явными вложенными группами (`group_start` у первой операции).
- Range-аннотированные группы: первая операция группы несёт исходный диапазон — undo/redo порождает **одно** комбинированное уведомление вместо N (профилированная O(n²)-ловушка прототипа: Ctrl+A→Del = 92% CPU на пересчёте курсора).
- Восстановление каретки: per-op `caret_before/after`; после range-группы — на пивоте диапазона.
- Selection snapshots: `brd_history_begin_group_pre/range` и `set_group_post` несут
  фиксированный opaque-payload `BrdOpSelSnap` (52 байта); core только копирует/обнуляет его,
  платформа кодирует `WinSelSnap` (stream/block-геометрия, каретка, affinity) в
  `win_edit_view.c` и проверяет `win_sel_snap_has_sel`.
- Тексты операций — в flo_pool (компактятся `flo_squeeze`).

## 8. Скролл

- `max_line_width` растёт синхронно (дёшево, на хуке перемещения каретки), уменьшается только фоновым сканом с QPC-бюджетом (2 мс на тик таймера 15 мс, кап 4000 строк/скан, семпл QPC каждые 64 строки); частичные сканы не публикуются. Запасы «за концом» (3 ряда / 4 символа) добавляются только если скролл уже нужен.
- Скроллбары: `SIF_DISABLENOSCROLL`, позиции бегунка через `GetScrollInfo(SIF_TRACKPOS)` (HIWORD(wParam) 16-битен — ловушка прототипа). Колесо: Ctrl = зум, Shift = горизонталь, обычное = вертикаль с `SPI_GETWHEELSCROLLLINES`/`WHEEL_PAGESCROLL`; раздельные аккумуляторы дробных делений по осям.
- Word wrap (M6, реализовано): per-view `BrdWrap` (`src/core/brd_wrap.c`) — точки разрыва
  зависят от ширины панели в ячейках, документ остаётся шрифтонезависимым. Строки-ряды
  лежат в блоках по 256 строк, над блоками два Fenwick-дерева (суммы рядов и числа строк):
  visual↔logical-поиск O(log n), вставка/удаление строк O(log n) без пересборки. Строка
  либо EXACT (разрывы посчитаны), либо EST (оценка 1 ряд): видимые строки измеряются
  синхронно, фоновый `brd_wrap_scan_step` с QPC-бюджетом доводит суммы (ползунок сходится
  к честному; выключается одной точкой — статика bred3). Раскладка ограничена байтовым
  бюджетом `BRD_WRAP_BYTES_MAX` (64 МиБ на панель; считаются списки точек и scratch,
  `brd_wrap_bytes`): на пределе скан не ставит разрывы, строка остаётся EST, скан
  защёлкивается до освобождения байт (invalidate/reset/смена ширины); видимые строки
  меряются мимо бюджета — viewport ограничен, это осознанная мягкость. Разрывы — жадный word wrap по
  кластерам: после пробельных ранов, перед не влезающим табом, длинные токены режутся по
  границе кластера; таб-стопы абсолютны к логической строке, визуальный ряд — окно
  существующей клеточной оси. Точки `{cell, byte}` кэшируются: слайсинг не пере-ходит
  строку, правка ресинкается от первого ряда, чьё окно ширины ещё достаёт до клетки правки
  (ряд выбирает разрыв среди влезающих, поэтому правка двигает разрыв и у рядов выше), до
  совпадения сдвинутого хвоста (сдвиг клеток
  кратен tab size либо хвост без табов). Split/merge строк не сбрасывают раскладку в EST:
  `line_split`/`line_merge` перемеряют от первого ряда, до которого достаёт правка, и
  ресинкаются в сдвинутые старые брейки — иначе мега-строка считалась бы одним рядом, и
  reveal каретки после Enter парковал вид на сотни рядов мимо (пока фоновый скан не
  измерит строку заново). `BrdDeriv`-landmarks сдвигаются правкой
  (`brd_deriv_note_edit`) и не стираются при пересборке от нуля; окно карты у визуального
  ряда строится от его начала (`brd_grid_ensure_map_seeded`) — кадр не пересобирает одну
  карту на каждый ряд. `v_scroll` — визуальные ряды. Ширина ряда не ниже
  `WRAP_MIN_WIDTH_CELLS = 16` (иначе мега-строка распадалась бы на ряд на клетку —
  миллионы точек переноса и долгий замер, как в bred3): пока панель уже 16 клеток,
  `h_scroll` снова работает как обычно — H-бар, Shift-колесо, WM_HSCROLL, Alt+←/→,
  горизонтальный автоскролл (диапазон = 16 − видимые клетки), каретка reveal-ится по
  экранной колонке, а ряд рисуется от сдвинутого origin (окно ряда остаётся полным, кэш
  рядов не пересобирается). Расширение панели за пол клампит `h_scroll` в 0 и гасит бар.
  В MRU/recovery `h_scroll` wrap-панели не переносится (формат логический).
  Смена ширины (`WM_SIZE`, зум, DPI) переводит раскладку в EST, поэтому `v_scroll` — номер
  визуального ряда — при той же величине указывал бы на другой контент. Верхний видимый ряд
  захватывается как `(line, cell)` до смены ширины и перепривязывается после
  (`row_of_cell` + `line_first_row`), а пока фоновый скан доводит ряды выше якоря,
  `v_scroll` пересчитывается от якоря на каждом тике — иначе вид прыгал бы вторым разом.
  Видимое окно измеряется синхронно (его всё равно измерил бы кадр): иначе ряды между
  якорем и кареткой дорастают при уточнении оценок и каретка сползает из вида. Смена
  метрик (ресайз, зум, DPI, шрифт, tab size, gutter), тоггл wrap, возврат фокуса и
  max-cells publish не раскрывают каретку, ушедшую скроллом из вида (раскрывается только
  каретка, бывшая на экране); остальные reveal-пути не меняются.
  Владелец раскладки — `BrdEditState` (core): `brd_edit_set_wrap`/`brd_edit_wrap_sync`/
  `brd_edit_scan_step`/`brd_edit_wrap_note`; платформа передаёт только геометрию
  (`BrdEditViewport`: ширина раскладки — видимые клетки минус одна, reveal/скролл — floor+1)
  и держит скроллбар, таймер и краску.
- Caret в wrap: `goal_cell` — экранная колонка (смещение от начала визуального ряда);
  тоггл и смена ширины (ресайз/зум/DPI) ре-привязывают цель к каретке (байтовая позиция
  каретки неизменна); после смены ширины перепривязка ленивая — на первом вертикальном
  ходе, чтобы не мерить строку каретки на каждом шаге drag'а. `caret_affinity`
  различает каретку ровно на точке переноса: END — конец верхнего ряда, START — начало
  нижнего. Точка переноса — одна позиция стрелок с двумя сторонами: шаг на перенос
  останавливается на своей стороне (пришёл слева → END, справа → START), следующий шаг того
  же направления переходит на другую сторону без сдвига байта. Поэтому →/← взаимно обратны,
  и конец ряда от End/клика — та же позиция, куда приходят стрелки (иначе ← с начала
  продолжения перескакивала кластер и `End→→←` терял позицию). End/Up-кламп → END;
  Down/клик → сторона по точке клика. Тоггл window-wide
  (Alt+Z, меню View), раскладка per-pane; runtime-владелец флага — `WinUiState` кадра
  (`win_ui.c`), панели получают applied mirror. BLOCK-селекция при wrap сбрасывается и
  недоступна (Т12), STREAM-выделение тоггл переживает (координаты логические). MRU/recovery-формат остаётся логическим: `win_edit_get_view` конвертирует
  v_scroll visual→logical при записи, `restore_view` в wrap-панели игнорирует v_scroll (вид
  выводится от каретки). Состояние wrap не персистится (M7).
- Persisted view anchor (Reload As/MRU, 03.11): каретка восстанавливается по
  абсолютным source-offsets в файле — `(src_off, line_off, at_eol, affinity)`.
  `brd_doc_source_offsets` (общий проход с `emit_line`; serialize и offsets делят одну
  арифметику encoding/EOL/BOM) ↔ `brd_file_source_point`/
  `brd_file_source_line_start` + `brd_sesc_source_to_text`; это переживает смену
  кодировки, cell/byte-col — фолбэк. Anchor применяется безусловно: при изменении
  файла offset дрейфует и клампится, контекстных привязок нет. Sticky per pane живёт,
  пока каретка не двигалась; save с тем же target его сохраняет (байты те же), смена
  encoding/EOL/BOM — сбрасывает. Recovery v2 хранит `caret_affinity`.
- Скролл (уточнение M1): `h_scroll` хранится **в ячейках**, не в пикселях — ширины из
  core-таблицы дают точное `x = k·cell_w`, поэтому зум/смена DPI вообще не трогают значение скролла
  (rescale-логика прототипа не нужна); пиксели считает рендер. `v_scroll` — логические
  строки (в wrap-режиме — визуальные через Fenwick). `max_line_width` прототипа заменён на
  шрифтонезависимый `doc->max_cells` (в ячейках), панели умножают на свой cell_w.

## 9. Окна, split, DPI

- Процесс: одно top-level окно = один файл; второй файл — отдельный экземпляр процесса
  (мультиоконность от одного процесса исключена — решение автора 2026-10-23); класс
  `Bred4MainWnd`; edit-панель — дочерний HWND-класс `Bred4EditCtrl` (состояние в `GWLP_USERDATA`, аллокация в `WM_NCCREATE`, освобождение в `WM_NCDESTROY`).
- Split: панели разделяют один `BrdDoc`, у каждой свой `EditorView` (разделитель перетаскивается мышью; во время drag — линия-превью, панели догоняют после паузы ~150 мс и окончательно перекладываются на отпускании; frame-логика — `win_main_split.c`, чистая арифметика — `win_split.c`). Доля хранится в permille (`split_permille`, 50..950, default 500), переживает resize/DPI. Синхронизация: `WM_APP_DOC_CHANGED` **только через SendMessage** (lParam — указатель на стек; PostMessage = use-after-free). lParam — `BrdEditNote`: `steps` — цепочка `BrdEditInfo` по фактическим шагам (undo/redo группы, транзакция «удалить выделение + вставить»), сосед проводит через неё каретку/выделение и климпит один раз в конце; `wrap` — цепочка для пересчёта wrap-раскладки (для undo/redo — суммарный net-`BrdEditInfo`, т.к. промежуточных строк в конечном документе уже нет).
- Оконные display-опции (`wrap`, `invisibles`, `line_numbers`, `split_permille`) живут в frame-owned `WinUiState` (`win_ui.c`): меню и тулбар читают его, панели получают applied mirror через `win_ui_apply_all`; `WinSettings` хранит persisted `show_line_numbers`, `split_permille` и `find_avoid_occlusion` (переезд виджета поиска с совпадения, default off). `overwrite`/`crosshair` остаются per-pane. Debug-дефолты invisibles задаёт инициализация кадра, не `WM_NCCREATE`. Persist/reload-вид, `goto_line` и dirty-правило — в core (`brd_edit_capture/restore_persist`, `brd_edit_capture/restore_reload`, `brd_edit_goto_line`, `brd_edit_dirty` + `brd_doc_mark_saved`/`brd_doc_mark_loaded`); `win_session` хранит meta и спрашивает правило. Расхождение с диском — отдельная ось `diskPending`: снимок stat, о котором уже сообщили, держит Save доступным на чистом буфере и даёт индикатор статус-бара, не делая документ dirty; заметка гасится на save/reload, а возврат файла к baseline снимает её на активации.
- Статусбар — единый владелец `win_statusbar.c/h`: создание, 6 частей (Ln/Col, char at caret, encoding/BOM, EOL, diagnostics, disk pending), DPI-fallback и все тексты. `Col` — визуальная клетка при cell-first каретке (vspace/intra), иначе символьная колонка. `win_main_layout` только спрашивает высоту; прямых `SB_SETTEXTW`/`SB_SETPARTS` вне модуля нет.
- DPI: PerMonitorV2-манифест; `WM_DPICHANGED` приходит только top-level — пересылается панелям приватным сообщением. На Win7 — системный DPI, зум ручной. Все DIP-величины предмасштабируются (см. §6).
- Тулбар: comctl32 `TOOLBARCLASSNAME`; иконки `res/tools24.bmp` (24px, bred3), кнопка 32×32 при 96 dpi. При смене DPI тулбар пересобирается, иконки масштабируются `StretchBlt` (nearest-neighbour, чтобы фон-цвет-ключ `COLOR_BTNFACE` оставался точным). Кнопки без текста (`iString = -1`), тултипы приходят через `TBN_GETINFOTIP`. Кнопка Open — `TBSTYLE_DROPDOWN`: иконка открывает диалог, стрелка — MRU-меню. Состояние кнопок событийное (`BRED4WM_CARET`/`DOC_CHANGED`/`PANE_FOCUSED`/`SET_WRAP`), Paste обновляется по `WM_CLIPBOARDUPDATE`; повторные обновления гасит кэш битовой маски.

## 10. Каретка и селекция

- Координаты каретки двойные: байтовое смещение внутри строки — истина правки (позиции
  на границах кластеров), визуальная клетка — истина экрана. Единственный конвертор
  байт↔клетка — кластерная карта (§5). При включённом virtual space и выключенном wrap
  `caret_cell` — точная клетка каретки, включая середину мульти-клеточного кластера
  (таб, CJK/emoji) и позиции за EOL; `caret_col` — ближайшая граница кластера по правилу
  `brd_cmap_byte_at` (левая грань до середины клетки, правая от неё; за EOL — `line_len`),
  `caret_voff` хранит смещение за концом строки для sibling-панелей. Стрелки/клик/вертикаль
  двигают каретку по клеткам; рендер рисует её в `caret_cell`. Без virtual space или под
  wrap клетка клампится к `line_len`, шаг — по кластерам.
  Правки изнутри кластера действуют по ближайшей границе — глиф не разрезается;
  исключение — таб: ввод/paste/Tab/Enter/overwrite режут его на пробелы в клетке каретки
  (Delphi-семантика Т13). Delete удаляет кластер под кареткой целиком, Backspace —
  кластер слева от ближайшей границы; overwrite заменяет ровно один кластер.
  Ввод/paste/Tab в виртуальной позиции материализуют паддинг пробелами одной
  undo-записью; Enter паддинг не создаёт. Enter копирует ведущий пробельно-
  табовый прогон строки в новую (байт-в-байт, не более 4096 байт), если каретка
  не внутри прогона; cell-first сравнение исключает двойной отступ внутри таба.
  E5 закрыт (2026-11-16). Paste после успешной вставки нормализует ведущий
  пробельно-табовый прогон вставленных строк: целевой стиль фиксируется до
  вставки (Auto — по строке-приёмнику, без непустых образцов не конвертирует;
  исходные табы считаются по `doc->tab_size`), первая строка конвертируется
  только при вставке в col 0, внутристрочное выравнивание и whitespace-only
  строки не трогаются. Вставка и конвертация — две undo-записи (нет отличий —
  второй записи нет); конвертация идёт через общий `brd_doc_convert_indent` —
  тот же примитив, что и у команды Convert Indentation; её series-нотификация
  проходит через `wrap_note_edit`, иначе кэш переносов остался бы с байтовыми
  смещениями, посчитанными до конверсии, а следующий sync увидел бы чужой
  `content_version` и сбросил раскладку целиком. Auto выбирает
  стиль по образцам `[row-1, row+1]` (мега-строки не образцы), равенство
  пробелов и табов разрешается в пользу табов. Отказ на любом шаге paste
  (удаление выделения, split краевого таба, вставка, конвертация) —
  multi-step-конвенция: применённые шаги остаются, лог/тост, rollback не
  делается, но doc-note обязан нести фактическую дельту этих шагов
  (delete + применённые вставки), иначе sibling panes и wrap расходятся.
- Форма каретки: insert — узкий 2px-бар; overwrite — блок шириной кластера на его границе;
  внутри multi-cell кластера (таб/CJK/emoji) — одна клетка каретки; за концом логической
  строки или визуального ряда — ровно одна клетка (в wrap при END-affinity это правый пад
  верхнего ряда, при START — первый кластер нижнего). Блок полупрозрачный
  (alpha 0.45), поэтому EOL-стрелки под ним остаются видны; BLOCK-каретка — тоже клетка и может
  выходить за конец короткой строки.
- Селекция: `selection_mode` (STREAM/BLOCK) в EditorView с самого начала. STREAM —
  якорь+каретка в байтовых координатах; BLOCK (Т12) — прямоугольник `{r0,c0,r1,c1}`
  в клеточных координатах, каретка в блочном режиме — активный угол (визуально может
  выходить за EOL коротких строк). Нулевая ширина при `r0 < r1` — выровненная ось
  кареток (Т14, см. ниже). Правка прямоугольника ширины > 0 сбрасывает его; ось
  переживает обычные правки и схлопывается только структурной (склейка/разрыв/
  full-дубль).
- Блочные операции v1 (Т12, закрыто 2026-11-17): прямоугольник остаётся только в
  клетках; байтовые спаны каждой строки выводятся на месте через кластерную карту.
  Граница внутри таба режется: выбранные клетки заменяются/удаляются, префикс и суффикс
  таба остаются пробелами (как ввод внутри таба); wide-глиф, попавший в прямоугольник
  частично, исключается целиком. Копирование сохраняет таб, целиком лежащий в
  прямоугольнике, как `\t`; разрезанный границей таб разворачивается в пробелы.
  При vspace off короткие строки копируются без добивки (реальный текст), при
  vspace on — добиваются пробелами до ширины прямоугольника; строки соединяются
  EOL вставки. BLOCK-copy дополнительно пишет `MSDEVColumnSelect` и
  `vscode-editor-data` (`isBlock:true`, `multicursorText`) поверх
  `CF_UNICODETEXT`. Вырезание,
  удаление, печать и Tab поверх прямоугольника идут одной серией правок на строку
  (`brd_doc_replace_spans`, одна undo-группа); undo возвращает и сам блок. Печать/Tab
  сбрасывают блок и ставят каретку в левую верхнюю клетку прямоугольника. Tab в зоне
  отступов (`blk_c0 == 0` и `[0, blk_c1)` — ведущие пробелы/табы каждой строки:
  сдвиг строк, блок едет вместе с текстом); на прямоугольнике с текстом Tab
  заменяет его шагом отступа, Shift+Tab удаляет шаг пробелов слева от блока. Cut = copy + удаление.
  Paste поверх BLOCK: при N == M или N == 1 строки клипа заменяют прямоугольник
  построчно; при N > 1 и N ≠ M весь фрагмент дублируется в каждую из M строк
  (VS Code-семантика, рост (N−1)·M, одна undo-группа); пустой клип очищает
  прямоугольник, у клипа без маркера отбрасывается хвостовой EOL. Маркерный клип
  в каретку или на stream-выделение вставляется колонкой: паддинг слева до клетки,
  правая добивка до самой длинной строки, EOF дополняется; под wrap — по логическим
  строкам. Маркер приоритетнее типа выделения. Ctrl+Shift+V (Paste as Plain Text)
  игнорирует маркер и форсирует full-дублирование на BLOCK. Overwrite-paste
  затирает столько кластеров, сколько пришло из буфера (EOL не съедается);
  активное выделение приоритетнее. В соседней панели чужая
  правка по-прежнему снимает BLOCK. Блок недоступен при активном word wrap панели
  (вывод прототипа, DESIGN_prototype.md:1745-1781). На мега-строках спаны строятся
  bounded/windowed-путями, без полного `line_cells`-прохода; сама серия правок
  перестраивает строку (O(строки)), как и replace-all. Мышь: Alt+drag и Shift+click
  при активном блоке двигают клеточные углы; обычный drag остаётся байтовым.
  Движок BLOCK и clipboard-операций — в core (`brd_edit_copy`/`cut`/`paste_bytes`
  через `BrdEditEnv.clip_get/clip_set`); платформа упаковывает `CF_UNICODETEXT`/
  `MSDEVColumnSelect`/`vscode-editor-data` и читает OS-клип, отдельного
  `win_edit_block.c` больше нет. Машина мыши — тоже в core (`brd_edit_click`/
  `drag_to`/`drag_end`, hit `BrdEditHit`); платформа делает пиксельный hit-test,
  capture и автоскролл, отдельных `dragging/drag_block/word_drag` больше нет.
  Поиск и применение попадания (выделение + reveal) — в core
  (`brd_edit_find`/`_next`/`_live`/`_state`/`_total`, `brd_edit_select_match`/
  `brd_edit_reveal_match`); шаблон может быть многострочным (спан
  `BrdFindMatch.end_row/end_col`), быстрая навигация не считает total
  (`BRD_FIND_TOTAL_UNKNOWN`, досчёт — `brd_edit_find_total`); платформа
  декодирует escape-конвенцию полей, санитизирует паттерн, логирует, держит
  виджет/счётчик/prefill, замена — doc-API (многострочная — через
  `brd_doc_replace_block`).
- Оверлей поиска (win32, 2026-12-25): пока виджет открыт, `win_find` держит
  снимок запроса (паттерн, флаги, диапазон Find in Selection, панель,
  `doc_id`) и после каждого поиска отдаёт панели список совпадений
  (`win_edit_find_collect_capped`, cap 20000, total — `brd_edit_find_total_range`)
  плюс текущий матч (`win_edit_find_current`, свежий только по своему
  `doc_id`+`content_version`). Правка чистит оверлей сразу и планирует
  пересборку через 200 мс (в headless таймер идёт синхронно), но документы
  крупнее 8 MiB (`brd_doc_text_bytes`) авто-пересчёт не получают — только
  ручной поиск. Смена панели, закрытие виджета, расхождение текста в поле и
  правка под Find in Selection сбрасывают снимок/оверлей (устаревший
  диапазон не переякоривается); F3 при закрытом виджете оверлея не даёт,
  `set_doc` очищает его на новой загрузке.
- Мульти-каретка (Т14, 2026-11-18): `BLOCK` с `blk_c0 == blk_c1` и
  `blk_r0 < blk_r1` — выровненная ось, по каретке на строку в общей клетке;
  короткие строки виртуальны, X-координата не рассыпается (поведение большой
  Visual Studio, не VS Code). `Alt+Shift+↑/↓` создаёт ось, `Alt+Shift+←/→`
  расширяет её в прямоугольник. Ввод, Backspace/Delete, Tab/Shift+Tab, Enter,
  End/Home и paste работают на всех строках: вставка/удаление внутри строки —
  одна series-правка (`brd_doc_replace_spans`), таб режется, wide-глиф не
  разрезается, клетка оси сдвигается на ширину payload; Backspace в col 0 и
  Delete на EOL/за EOL склеивают строки построчно снизу вверх в одной
  undo-группе. End/Home схлопывают любое BLOCK-выделение в ось по активной
  строке (End — реальный EOL, Home — первый непробельный символ, повторно
  col 0). Enter расщепляет все строки в общей клетке. Paste: N == M или N == 1
  — сегмент в каждую строку; иначе full-дубль; ось сохраняется при одинаковой
  ширине сегментов, иначе схлопывается. Любая структурная правка оставляет
  текст, но схлопывает набор кареток в одну; copy с нулевой оси недоступен.
  Отрисовка: тонкий caret-bar на каждую строку BLOCK, активная строка тоже
  получает бар (блочной кареткой BLOCK не рисуется); у прямоугольника бар идёт
  по активному краю, selection-fill — только при ширине больше нуля.
  Снимки undo не менялись: pre — zero-width BLOCK, post — ось или одна каретка.
- Convert Indentation (Edit → Convert Indentation → To Spaces / To Tabs):
  нормализует ведущий пробельно-табовый прогон строк. Область — строки
  stream-выделения (строка с концом выделения в col 0 не входит), строки BLOCK
  или весь документ без выделения. На BLOCK прямоугольник сохраняется:
  конверсия инвариантна по клеткам (визуальная ширина ведущего прогона та же),
  поэтому клеточные углы не пересчитываются. Цель — `doc->tab_size`; to tabs —
  полные табы + остаток пробелами; whitespace-only строки конвертируются
  наравне с текстовыми, пустые пропускаются, trailing whitespace не трогается
  (для него есть отдельная команда ниже).
  Одна series-запись (`BRD_OP_REPLACE_SPANS`, одна undo-группа); нет отличий —
  нет записи и нет нотификации. Каретка и stream-выделение мапятся через series
  EI, виртуальная каретка сохраняет клетку и `caret_voff`; wrap-кэш
  инвалидируется `wrap_note_edit` (клеточная раскладка та же, но байтовые
  смещения рядов меняются).
- Trim Trailing Whitespace (Edit): удаляет хвостовые пробелы и табы строк.
  Область — как у Convert Indentation: строки stream-выделения (строка с концом
  в col 0 не входит), строки BLOCK или весь документ без выделения.
  Whitespace-only строка становится пустой, пустые и уже чистые пропускаются;
  NBSP и прочие Unicode-пробелы не трогаются (это текст). Одна series-запись
  `BRD_OP_REPLACE_SPANS` (нет отличий — нет записи); каретка и выделение мапятся
  через series EI, виртуальная каретка сохраняет клетку/`caret_voff`, BLOCK-
  прямоугольник сохраняется (его клетки могут оказаться за новым EOL),
  wrap-кэш инвалидируется `wrap_note_edit`.
- Переход на строку (Search → Go to Line..., `Ctrl+G`): номер 1-based,
  клампится в `[1, line_count]`; stream-выделение и BLOCK/ось схлопываются,
  виртуальная каретка и goal сбрасываются, каретка — в байтовый col 0,
  reveal и статус-бар идут через общий `finish_caret`. Под wrap цель —
  логическая строка документа (нумерация gutter). Правки и undo нет;
  применяется только к активной панели. Диалог `win_dlg_goto.c`
  (`IDD_GOTO_LINE`), применение — `win_edit_goto_line`.
- Crosshair (Т15): заливки строки и колонки каретки сразу после Clear (см. §6), ниже
  всех прочих заливок и селекции; опция вкл/выкл, с M3 — инструмент визуальной отладки.
- Заделы под backlog: классическая прямоугольная модель N≠M (Т14 Classic);
  независимые каретки, меню Multiple Carets и copy с нулевой оси (Т14);
  автоотступ на Enter (E5) и vertical selection (E6).

## 11. Тесты

- Ядро (core) — utest.h, нативный запуск на любой C17-платформе (VMemOps:
  Win32 — `VirtualAlloc`, POSIX — `mmap/mprotect/madvise`); бенчи отдельным
  бинарником (ubench.h).
- Портативная сборка (2026-11-18): CMake включает платформенный слой, GUI и
  Win32-тесты только при `WIN32`; на macOS/Linux собираются `bred4_core`,
  core-тесты, policy-проверки и `test_render_glyphs` (чистый C). Флаги
  MSVC (`/W4 /utf-8 /WX`) и runtime применяются только к MSVC, на clang/gcc —
  `-Wall -Wextra -Werror` (`bred4_warnings_as_errors`; исключения — bench/probe
  и вендоренный Darkmodelib). `FLO_PAGE_SIZE` равен странице ОС (16 КиБ на
  Apple Silicon, иначе 4 КиБ): guard-страницы и decommit-единицы пула не должны
  делить страницу с живыми данными. CI-конфиги: `.github/workflows/macos-core.yml`
  и `linux-core.yml` — только `workflow_dispatch` (push/PR-триггеры выключены),
  release-workflow — по тегам/вручную: `version` → `windows`/`linux`
  (ubuntu-22.04, glibc 2.35+) → единый `publish` с exe и tar.gz.
  На macOS с генератором Ninja собирается и Swift-слой (`BRED4_MAC_SWIFT`:
  бандл `bred4_mac` + набор `test_*_mac`); TTY-линия (`src/platform/tty`)
  собирается там же (roadmap — `docs/notes/plan_tty_2026-11-20.md`).
- Гейты mac-линии (T5.3, 26.11): Debug `ctest -LE perf` и strict
  perf; Release-дерево `build/Release` (сборка + `ctest -LE perf` +
  strict perf); ASan — `./build.sh DebugAsan` + `ctest --test-dir
  build/DebugAsan -LE perf` (30.11: `BRED4_ASAN` под clang/gcc, C+tty
  набор без Swift-таргетов, `ASAN_OPTIONS=detect_leaks=0` через CMake
  ENVIRONMENT); TSan — `./build.sh TSan` + `ctest --test-dir
  build/TSan -LE perf` (`BRED4_TSAN`, 09.12); утечки Swift↔C —
  `leaks --atExit -- ./build/test_*_mac`.
- ctest (2026-12-13, после этапа 5): mac Debug — 78 записей, 76 блокирующих
  (`-LE perf`): 73 `fast` + 3 `slow` (`test_brd_doc_stress`,
  `test_brd_soak`, `generated_lex_vm`); метки `core` 64, `policy` 11
  (`core_pure`, `core_layers`, `fs_policy`, `print_gdi_policy`,
  `fs_policy_mac`, `fs_policy_tty`, `test_hermetic`, `policy_selftest`,
  `generated_tables`, `generated_lex_vm`, `grammars_manifest`), `tty` 11,
  `win32` 1. Asan/UBSan/TSan деревья — 65 блокирующих (66 с perf;
  Swift-таргетов там нет). Win32-линия
  добавляет 24 записи (21 blocking + 3 perf), policy `print_winrt_imports`
  и `test_render_glyphs` (метка `win32` на всех платформах — итого 22);
  её число проверяется `gate.bat` на Windows — 74 блокирующих + 4 perf;
  Linux/WSL — 64 блокирующих (65 записей с perf). Perf-записи
  (`test_render_win32_perf*`, `test_edit_win32_perf`,
  `test_perf_mac_strict`, `test_brd_doc_perf`) в блокирующий гейт не входят.
- Политика релиза: `release_notes` (`tests/check_release_notes.cmake`,
  `fast;policy`) проверяет непустую секцию
  `<!-- bred4:update-notes -->`…`<!-- /bred4:update-notes -->` внутри
  `body: |` шага `Publish release` в `.github/workflows/release.yml`;
  `policy_selftest` покрывает good/bad/CRLF/вне-body кейсы.
- Метки: `fast` (73), `slow` (`test_brd_doc_stress`: мега-строки и paste
  storm, ~13.5 с Debug / ~23 с ASan; `test_brd_soak`: детерминированный
  edit/reload, <1 с; `generated_lex_vm`: ~45 с), `core`, `win32`, `policy`,
  `perf`.
  Быстрый цикл — `test.bat fast` (~20 с Debug); `test.bat core|win32` — быстрые
  кейсы модуля, `test.bat slow|full` и конфигурация вторым аргументом
  (`Release`, `Asan`). `build.bat` собирает всё,
  но запускает только тривиальный `test_core`; `gate.bat` прогоняет блокирующий
  набор (`ctest -LE perf`) в Debug, затем non-blocking perf-прогон. Оба
  блокирующих прогона идут с `--no-tests=error`; Debug и Release
  пишут JUnit и падают на любом skipped (`tests/check_ctest_skips.cmake`);
  `test.bat full` делает то же для всех конфигураций. Skippable-тесты
  (`test_print_win32`, `test_print_gdi_win32`, `test_file_io_win32`) на машине
  без D2D/D3D11 или без ADS/hard links валят блокирующий гейт по дизайну;
  `test.bat fast` остаётся мягким циклом. Release в
  обычный гейт не входит: только по явному указанию пользователя (`gate.bat
  release`).
- Герметичность: `test_hermetic` запрещает в `tests/**` прямые `SetFocus`/
  `GetFocus`/`GetKeyState`/`GetMessageTime`/`GetDoubleClickTime`/
  `SystemParametersInfo`/`SetKeyboardState`/`GetSystemMetrics`/`MessageBox`/
  `TaskDialog`, Win32-clipboard (`OpenClipboard`/`EmptyClipboard`/…),
  `QueryPerformanceCounter/Frequency` и `Sleep(` (единственный разрешённый
  шов часов — `test_now_ms()` в `tests/test_timing.h`; vendored `utest.h`/
  `ubench.h` и `bench_*`/`probe_*` исключены). Фокус и модификаторы задаются
  швами `win_edit_debug_focus/modifiers`, виджет поиска —
  `win_find_set_headless`; в headless-режиме клики
  не меняют фокус, колесо берёт фиксированные 3 строки, двойной клик — фиксированное
  время, автоскролл идёт по виртуальным часам (`win_edit_debug_advance_ms`),
  без `Sleep`.
- Monkey: op-поток идёт через командные швы (`win_edit_debug_char/click/wheel/
  resize/timer`, `win_edit_debug_hotkey`), а не через WM_CHAR/WM_KEYDOWN/MoveWindow;
  модификаторы явные (без `GetKeyState`), HWND панели остаётся скрытым. Parity-кейс
  `edit.DebugSeamsMatchMessageInput` сверяет швы с сообщениями.
- Тесты не показывают окон и не активируются: родительские окна скрыты, popup поиска
  в headless-режиме (`win_find_set_headless`) не выводится, `win_find_debug_visible` —
  сторож.
- Рендер: numeric-кейсы (сетка, слоты, реальный шейпинг, edit-control, monkey) в ctest;
  PNG-дампы — env-gated/manual (`BRED4_PNG`, `BRED4_PNG_ASSET`, `BRED4_PNG_PT`,
  `BRED4_PNG_ROW`), в ctest не входят; в wrap-режиме дамп отказывает, размеры
  клампятся в 16384 px по стороне. В дебаг-сборке рендер пишет лог-ассерты
  (`DrawGlyphRun rejected`, `utf16 clusters != map`, `cluster sum != width`).
- Стрессы: `sample_minified.js` (2.3 МБ одна строка) — слайсинг/скролл; emoji/CJK/RI-ассеты — кластеризация/сетка.
- Визуальные: ASCII-таблицы и ASCII-art — выравнивание колонок = критерий моноширинности.
- Круговой тест сохранения: open→save без правок = побайтовое совпадение; open→edit→save: нетронутые строки побайтово, изменённые — в исходной кодировке/EOL.
- Подсветка: `test_brd_lex` (golden-токены по языкам, инкремент ≡ полный релекс,
  конвергенция watermark), `test_brd_bracket`; oracle-golden `vscode-textmate` —
  маленькие дампы в `tests/assets` (Node остаётся только в пробнике `lex_probe1`);
  `bench_lex` (MB/s, кадр, approx). Числа-ориентиры — r1/r4/r5/r3.
- Fuzz/soak decode→edit→save→reload — отсутствует (backlog P3.6c).

## 12. Подсветка: T7 и T10

### 12.1 Слои и модули

- core/lex: `brd_lang` (расширения, имена, first-line/head префиксы, пары
  скобок и autoClosingPairs → генерируемый реестр; keyword-пары несут флаг
  `BRD_BRACKET_PAIR_WORD`, чтобы `module` не совпадал внутри `endmodule`),
  `brd_lex` (два
  яруса: A — Pike-VM с контекст-стеком и captures, B — упрощённый табличный
  сканер), `types/brd_lex_tables_<lang>.c` (B-таблицы) и
  `types/brd_lex_vm_blob_<lang>.c` (A-таблицы: raw-deflate блоб; лениво
  разжимается в `brd_lex_vm_blob.c` при первом attach языка и кэшируется на
  процесс); `brd_bracket` (T7/T7.1) остаётся в `core/`.
- Языки: B-таблицы — 43; A-таблицы — 31 (JSON, INI, BAT, HTML, JS, TS,
  C#, PS, CSS, XML, MD, PHP, YAML/Unity, ShaderLab, HLSL, Haxe, AS3, C/C++,
  Python, Registry, CMake, Shell, Swift, Diff, Git Commit, Git Rebase,
  Docker, Makefile, SystemVerilog, Tcl, LaTeX); CSV/SCSV/TSV — flat-сканер
  столбцов в B (без VM), WinSCP — B-тир с автоопределением по первым строкам,
  см. §12.2.
  nginx, Apache, Samba, systemd, ssh и Surfer Script — B-тир: CONF-сканер
  директив (nginx/Apache/ssh/Surfer) и INI-сканер с секциями/спецификаторами
  (Samba/systemd), см. §12.2. LS-DYNA и LS-PrePost — B-тир: deck-сканер
  (`*`-секции, `&param`, `$`/`c`-комментарии, `LS_DECK`), см. §12.2.
  LaTeX — A-тир: грамматика `text.tex.latex` включает `text.tex` (plain TeX),
  вложенные minted/lstlisting подхватывают Python/Shell/JS/TS/CSS/HTML/XML/
  YAML; `source.cpp.embedded.latex` и R/Julia/Haskell/Lua/Ruby/Rust/Scala/
  Java/gnuplot/asymptote/dot/asy остаются plain. Содержимое окружений
  (`meta.function.environment.*`) не окрашивается (исключение в
  `scope_class`). B — фолбэк для длинных строк/отказа A.
  Для YAML бинарные `.asset/.meta` (Unity) автоподсветку не получают: auto-attach
  пропускается по `BrdFile.is_binary`.
- platform: тонкая обвязка `win_edit_lex` (запрос спанов; собственного кэша нет —
  `RowCache` уже ключуется), style-байт в `BrdGlyphCluster`, палитра темы,
  `BRD_FILL_BRACKET`, настройки `win_prefs`, UI выбора языка.
- tools: `gen_lex_tables.py` (B), `gen_lex_vm.py` (A: парсер TextMate →
  байткод), `gen_lang_table.py` (реестр/скобки), `make_lex_a_golden.py`
  (golden из oracle) + `tools/grammars/<lang>/` (исходные TextMate JSON/plist
  и LICENSE); сгенерированные таблицы checked in, как `brd_width_table`/`brd_fold_table`.

### 12.2 Документ и инкремент

- Состояние на строку — u16 в `BrdLine.pad`: интернированный id контекст-стека
  (элемент: правило + базовый класс `contentName`/`name` + захваты begin для heredoc).
  `0xFFFF` = unknown; 0 — начальное состояние.
- `lex_valid_to` (watermark): состояния строк `< valid_to` достоверны. Правка опускает
  watermark до минимальной затронутой строки через единую точку
  `brd_doc_touch_content(doc,min_row)` (бамп `content_version` + сброс сканов).
  Split/merge двигают `BrdLine[]` — состояния сдвигаются вместе со строками и ниже
  правки остаются верными (поток байт не меняется).
- Релекс: от watermark вниз до совпадения нового начального состояния со старым pad;
  обычный ввод останавливается на первой строке. Смена языка — `watermark=1`,
  `lex_gen++`.
- Два API: точный `brd_lex_line` (может досканировать строку) и paint-путь
  `brd_lex_line_view` — VM не запускает и watermark не двигает. Точный ответ
  берётся из row-хранилища только для строк, опубликованных фоновым сканом;
  иначе paint идёт через B (approx).
- Row-хранилище: direct-mapped 1024 слота / 1 МиБ арены. Публикация строки даёт
  `brd_lex_row_span_gen` (0 = B); `RowCache` ключуется этим поколением, а не
  `lex_gen`. `STALE`-записи (могут предшествовать правке) не отдаются никому до
  перепубликации или доказанной сходимости; `OLD`-записи (строка ниже in-line
  правки, текст не менялся) отдаются только paint-путям, пока `line_count` не
  изменился. Видимые строки пиннятся: до 4 диапазонов с owner-ключом
  (`brd_lex_pin_rows_for`/`brd_lex_pin_clear`; legacy `brd_lex_pin_rows` —
  owner 0), пиннутая строка вытесняется только публикацией другой пиннутой;
  вытесненные перепубликует фоновый тик (`brd_lex_republish_rows`). Постоянная память —
  2 Б/строку (`pad`) + арена row-хранилища.
- Ярусы: **A** — достоверный TextMate/Pike-VM (состояния + скан, watermark, фон);
  **B** — отдельный упрощённый построчный сканер по per-language таблицам
  (`brd_lex.c`): комментарии, строки, числа, ключевые слова, немного спецтокенов;
  без lookaround/backrefs/`while`/captures. B не пишет `BrdLine.pad`: состояние
  (block comment / MD fence / MD table / CDATA) — отдельный байт на строку,
  дозаполняется вперёд не более чем на 2048 строк, дальше нейтральный fallback.
  `lex_valid_to` остаётся 0, пока A не появится. B→A меняет только цвета (принято).
- **CSV/SCSV/TSV** — flat-сканер столбцов в B: строка режется по `,`/`;`/`\t`
  вне двойных кавычек (`""` — escaped quote; TSV без кавычек), спан поля
  включает завершающий разделитель, класс циклится по 10 (PUNCT, KEYWORD,
  FUNCTION, COMMENT, STRING, VARIABLE, NUMBER, TYPE, MARKUP, CONST), число
  столбцов не ограничено. `SliceSeed.csv_col` переносит номер столбца через
  срез. A-грамматики у этих языков нет; `lex_valid_to` не используется.
  Многострочные quoted-поля не поддерживаются: строка — единица, состояние
  кавычки между строками не переносится (осознанное ограничение).
- **Конфиги серверов** — nginx, Apache и ssh идут через `BRD_LEX_MODE_CONF`:
  директива в начале инструкции (начало строки, после `{`, `;`, `}` и, для
  Apache, `>`), `#`-комментарии, строки, `$var`/`${var}`/`%h`, числа;
  `F_ANGLE` включает контейнеры `<VirtualHost ...>` (имя — TAG) и перенос
  `\` (`LS_CONF_CONT`). Samba и systemd — INI-сканер: `[global]`/`[Service]`
  → TAG, ключ → KEYWORD, `%m`/`%i`/`%h` → VARIABLE, числа,
  `yes/no/on/off/auto` → CONST. A-грамматик нет; `lex_valid_to` не
  используется.
- **LS-DYNA / LS-PrePost** — `BRD_LEX_MODE_DECK`: `$`-комментарий в начале
  строки, `*`-секция → KEYWORD, `&param` → VARIABLE, числа со знаком и
  экспонентой. `.cfile` (`F_CMD`) красит первый токен строки как FUNCTION,
  `c`/`C`-комментарии — только вне deck; `LS_DECK` переключается `*`/`*END`,
  заголовки и данные внутри deck остаются plain. A-грамматик нет;
  `lex_valid_to` не используется.
- Капы: строка 32 КБ — A её не сканирует, `pad[row] = pad[row+1]` (стек не
  меняется), рендер идёт через B-срез; документ 16 МБ — подсветка off с причиной
  (`lex_off`), `pad` обнуляется, снятие — повторный attach.
- Фон: doc-level `lex_scan_*` по шаблону `max_scan_*`, pane-таймеры идемпотентны;
  gap-first к низу вьюпорта при approx-строках; sync-кусок при открытии ~40 мс;
  репейнт панели — не чаще раза за тик и только при пересечении видимых approx-строк.
- Чекпойнты внутри длинной строки (`BrdDeriv`) — backlog (при капе не нужны).

### 12.3 Движок

- Семантика TextMate — поиск ближайшего совпадения. Реализация: ordered-choice в
  позиции + fallback «съесть 1 символ как other»; для границ токенов эквивалентно
  earliest-match (r3: JSON 100%).
- Pike-VM: приоритетные потоки (leftmost-first), байтовые классы, patch-list Thompson;
  fast paths: литерал (`memcmp`), один класс, жадный run класса; stopmask run-skip;
  BOL-якорь позиционно; per-state fmask; `min_len` (нижняя граница consumed-байт,
  блоб v2) отсекает правила на коротком хвосте; path-sensitive `first_mask`
  проходит zero-width asserts/lookbehind, положительный lookahead учитывает
  first-set под-программы только при её non-nullable, отрицательный lookahead и
  backref дают ALL; nullable-правило гейтится своей маской, бит `0x80` нужен
  только virtual-EOL проходу nullable-end; `while` не входит в `stopmask`
  (исполняется только в начале строки). Fence-family markdown (`simple_kind=8`,
  блоб v3): одна запись вместо 62 fence-begin'ов, литеральный trie по алиасам +
  specials (фрагменты/джокеры) через оригинальную begin-программу
  (`docs/notes/lex_vm_prefilter_2026-11-12.md`,
  `docs/notes/md_fence_fastpath_2026-11-13.md`).
- Regex-подмножество: литералы/классы/группы/квантификаторы/`^$`/`\b`; lookahead
  (под-программа без потребления); lookbehind с max-width, неограниченное тело —
  line-bounded (`\s*`, backref); `\G` = начало текущего скана, не позиция
  попытки; `(?x)` снимается генератором; POSIX/`\p` разворачиваются; `\A/\z` —
  границы документа, а не строки (`BRD_LEX_VM_DOC_START/END` в `scan_row`); в
  capture-подскане `\A` срабатывает только на первой строке документа при
  capture с нулевого смещения, `\z` — конец подстроки.
- Bounded lookbehind (≤16 Б) матчится обратным ходом: для тел из CHAR/SPLIT/JMP/
  ASSERT/SAVE/MATCH VM лениво строит CSR обратных рёбер на программу
  (`BrdLexVm.rev`) и идёт от `pos` назад до accept'а вместо перебора всех
  стартов. Вложенные look, backref, XML и `simple_kind == 5` — старый перебор;
  дифференциальный тест сверяет оба пути (`brd_lex_vm_debug_set_rev`).
- Possessive `(?:X+)?+`/`(?:X*)?+` над однобайтовым атомом канонизируется
  генератором в `X*+` **до** `ws_run_safe` (правило сохраняет `RULE_WS_RUN`),
  затем `poss_guard` даёт greedy-цикл с lookahead-гардом. Полного ATOMIC_END
  нет: многобайтовых possessive-групп в вендоренных грамматиках не осталось.
- Контексты: `begin/end/while`, `contentName`/`name` → базовый класс; captures →
  суб-спаны; `captures.*.patterns` перетокенизируются отдельным состоянием на
  подстроке capture; begin-захваты доступны end-программе (PHP heredoc), в том
  числе захваты внутри positive lookahead (md-frontMatter: end `\1` из
  begin `\A(?=(-{3,}))`).
- Диагностика (`core/diag/brd_diag.{h,c}`, `brd_diag_json.c`,
  `brd_diag_markup.c`) — независимый от лексера проход по строкам: свой
  watermark, чекпоинт состояния каждые 64 строки **в начале строки**
  (`scan_off == 0`; иначе resume переигрывает boundary-строку), convergence по
  совпадению состояния после правки; спаны `(row,start,end,code,severity,flags)`,
  `severity` — error/warn (`brd_diag_add_warn`/`brd_diag_add_ex_sev`,
  `brd_diag_counts(errors, warnings)`), cap 100 (`100+ err`/`N warn`),
  paint-path `brd_diag_line_view` не сканирует.
  Язык-агностичный registry `BrdDiagImpl`
  (`init/scan/row_end/eof/state_save/state_restore`) + `brd_diag_supports`;
  state приватен для impl'ов. EOF-зависимые спаны (unclosed/unterminated)
  несут `BRD_DIAG_SPAN_EOF`: правка вынимает их из опубликованного массива;
  `converge()` возвращает при совпадении состояния, иначе `impl->eof`
  публикует заново. JSON-валидатор: strict/JSONC/JSONL, режим по пути в
  `win_session.attach_language`; ошибки — неверный токен/запятая/скобка,
  unclosed на открывающей, invalid escape/number/comment, глубина > 512.
  HTML/XML — общий byte-level автомат `brd_diag_markup.c`
  (теги/атрибуты/комментарии/CDATA/PI/DOCTYPE/entity, чекпоинты ≤1024 Б,
  многострочные теги); HTML — стек с void/optional/raw и custom elements,
  XML — well-formedness (QName, entities, roots). CSS — баланс фигурных
  скобок/комментарии/строки; CSV — число полей и незакрытая кавычка;
  SystemVerilog — баланс блоков (`module/endmodule`, `begin/end`,
  `case/endcase`, `fork/join*`, `generate/endgenerate`,
  `checker/endchecker`), скобок с
  восстановлением стека: чужая закрывающая ищет свой открыватель выше
  ближайшего блока, промежуточные открытые помечаются `unclosed`, затем
  закрывается блок; запятая перед закрывающей, пропущенная запятая в
  списке параметров `#(...)` и в ANSI-порт-листе (`input/output/inout/ref`,
  атрибуты `(* ... *)`; спан на последнем токене предыдущего элемента),
  подозрительный одиночный `/` без левого операнда (`SV_POSSIBLE_COMMENT`,
  WARN; `//`, `/*`, `/=` исключены), пропущенная `;` после
  объявления/присваивания
  и неоднозначный `',' or ';'` в `localparam`-списке, директива без `` ` ``,
  комментарии и строки (preprocessor-строки и escaped identifiers
  пропускаются); WARN-уровень: `CSV_COLUMN_MISMATCH`,
  `MARKUP_UNEXPECTED_TAG` (HTML content model), `MD_UNCLOSED_FENCE` (EOF),
  `INI_INVALID_LINE`, `SV_MISSING_BACKTICK`, `SV_POSSIBLE_COMMENT`; Tcl — braced words, command substitutions и quoted words;
  Batch/CMD — блоки `if/else/for`, `for %i`/`do`, `if` без команды и
  `goto`/`call :label` по меткам (файловый EOF-проход); Registry —
  заголовок, секции, `name=value`, типы `dword:`/`hex:`/`hex(N):`;
  INI/Samba/systemd — секции, `key=value`, кавычки и `\`-продолжение;
  nginx — баланс `{}`, кавычки и директивы без `;`; Apache — баланс
  `<VirtualHost>`/`<Directory>`/`<IfModule>`; SSH config — `Host`/`Match`
  без шаблона и незакрытые кавычки; CMake — скобки команд, кавычки,
  bracket-args и блоки (`if/foreach/while/function/macro/block`); Dockerfile —
  инструкции, `FROM`-порядок, JSON-форма, `\`-продолжение и heredoc;
  Makefile — условия, `define/endef` и `$(...)`/`${...}`; YAML — табы в
  отступе, flow-скобки и кавычки (block scalars пропускаются); Markdown —
  незакрытый code fence; LaTeX — стек окружений, скобки и математические
  разделители (`$`, `$$`, `\(`, `\[`; verbatim/`\verb` пропускаются).
  Per-type `[diagnostics]`
  (`Highlight errors`, `Show error tooltips`) решает
  `win_main.diag_policy_apply`; выключение — detach пасса. Чанк скана 16 КиБ,
  prime 16 мс.
  Backrefs внутри паттерна поддерживаются детерминированно; subroutines
  раскрываются генератором.
- Trie/AC для крупных литеральных альтернатив обязателен (r5: 4.7 µs/попытка без него).
- Escape-байты `U+DCxx` — word-класс (UTF-8 lead/continuation), токены не рвутся.
- Вложенные грамматики: `include`/`contentName` разрешаются генератором; кадр стека
  несёт grammar id; HTML↔JS/CSS, PHP↔HTML, Markdown fences.
- `meta.embedded.line/expression` — явная PLAIN-граница: вложенный код внутри
  строки (JS/TS `${...}`) не наследует внешний строковый фон (`base_kind =
  0xFF` сбрасывает `frame_base_kind`), поэтому пробелы и скобки выражения —
  код, а не STRING; `meta.embedded.block.*` (Markdown fences, asm) сохраняют
  внешний фон.

### 12.4 Рендер

- `BrdGlyphCluster.style` (0 plain, 1 dim, 2..N классы); палитра кистей в обеих точках
  создания (кадр/PNG); суб-run по style.
- Спаны подсветки → кластеры: merge по байтам; границу внутри кластера определяет
  стартовый байт. `all_simple` не ломается (цвет не влияет на геометрию).
- `RowCache` ключ += `brd_lex_row_span_gen` (поколение публикации строки;
  0 = B) и `brd_lex_state_id` (0 = подсветка off, иначе lang+1): Off/смена
  языка не переиспользуют чужие стили. `lex_gen` — только ключ точечных
  кэшей (скобки) и сигнал смены языка. Тема меняет только палитру (кэш не
  инвалидируется).
- Тема: `render/win_theme.{h,c}` (`BrdTheme`: фоновые/служебные цвета и
  `syntax[32]`, занято 15 классов (kind 1..15, 15 — invalid/error); Light/Dark/System). Палитра хранится в
  `EditRenderer.theme`, кисти пересоздаются в `set_theme`; PNG-дамп использует
  ту же тему. Режим — `[settings]` `theme=auto|light|dark` (`WinThemeMode`;
  legacy `dark_theme=0|1` читается как явные Light/Dark), резолв —
  `win_ui_theme_kind` (`win_ui.c`): Auto следует системе, High contrast
  перекрывает всё и даёт палитру `WIN_THEME_SYSTEM` из `GetSysColor`
  (syntax сведён к тексту, выделение — системный highlight, подмешанный к
  фону: рендер не умеет менять цвет текста под выделением). `WinUiState.theme`
  — resolved editor-палитра window-wide.
- Тёмный chrome: darkmodelib 0.77.0 вендорен в `third_party/darkmodelib`
  (MPL-2.0, файлы не меняются; статическая цель `bred4_darkmodelib`, C++20,
  `/W0`, вне `/WX`). Слои: `win_chrome.{h,c}` — чистый C, палитра
  `COLORREF` из `BrdTheme` + кисти для кастомной отрисовки (find, toast) и
  хук `WinChromeThemeWindowFn(HWND)`; `win_dark.{h,cpp}` — C-ABI над dmlib,
  линкуется только в `bred4` (тесты хук не ставят и остаются светлыми).
  Светлая тема — `DarkModeType::classic` (config 3): `isEnabled()` false,
  dmlib-subclass'ы pass-through; тёмная — config 1 + `setThemeColors` из
  `win_chrome`. Порядок: `win_dark_init` до окон, `win_chrome_set` до
  apply, apply после `build_menus` и до `ShowWindow`; live —
  `apply_theme_kind` в `win_main.c` (Apply/OK в Settings и
  `WM_SETTINGCHANGE` в Auto и при смене High contrast). Встроенные Open/Save
  не темизируются; системные `IFileDialog` следуют теме Windows. В
  dmlib-конфиге dark `GetSysColor(COLOR_WINDOW/WINDOWTEXT/3DFACE)` подменён
  process-wide — кастомной отрисовке опираться только на `win_chrome`.
  High contrast: chrome всегда classic, редактор — `WIN_THEME_SYSTEM`, тема
  из настроек игнорируется до выключения HC.
- Спаны запрашиваются в `ensure_row_cache_at` **до** выдачи байтов строки (state-fill
  внутри `brd_lex_line` может переиспользовать `doc->scratch`); строка ≤32 КБ — целиком,
  длиннее — видимый срез `[off,off+len)`. Стиль кластера — по стартовому байту.
- Диагностика: `BrdTheme.error`/`warn`, `brush_error`/`brush_warn`;
  `draw_row` после глифов рисует масштабируемый от `dpi/96` зигзаг
  (толщина и амплитуда `1.5u`, полуволна `3u`, round cap/join) по
  `brd_diag_line_view`, warning-сегменты жёлтые и вычитают error-интервалы
  (на клетке красный приоритетнее), тестовый шов —
  `record_diag_runs` (включая `amp`/`step`/`width`/`severity`); в gutter
  строки с диагностикой — полупрозрачный rounded-rect бейдж
  `theme.error`/`theme.warn` (alpha 0.22, error приоритетнее) под номером
  (`brush_error_badge`/`brush_warn_badge`, `gutter_width`/
  `record_gutter_marks`); нативный tooltip над спаном или gutter
  (`win_edit_debug_hover_text`, при перекрытии error приоритетнее);
  часть 4 статус-бара добавляет `N err`/`M warn` (`N+ err`/`M+ warn`);
  Search → Next/Previous Error (F8/Shift+F8) идёт по спанам и выделяет
  диапазон. В tty номер строки с диагностикой красится в
  `theme.error`/`theme.warn` (error приоритетнее), warning-подчёркивания
  жёлтые и перекрываются красными; PNG-путь Win32 держит отдельные
  warn-кисти.

### 12.5 Язык, типы, настройки

- Реестр: `tools/langdefs.py` (расширения, точные имена, каталоги-подсказки
  `paths`, литеральные first-line префиксы, пары скобок и autoClosingPairs) →
  `src/core/lex/brd_lang_table.{h,c}` генератором `tools/gen_lang_table.py`.
  Порядок в `brd_lang_from_path`: точные имена → `paths` → расширения; подсказка
  каталога побеждает только нейтральный результат расширения (нет языка или INI),
  поэтому `/etc/nginx/html/index.html` остаётся HTML, а
  `/etc/apache2/sites-available/x.conf` — Apache. `brd_lang_sniff`/`brd_lang_detect` — только
  когда путь не дал язык. Для `.csv` `brd_lang_detect` по первой строке считает
  `,`/`;`/`\t` вне кавычек и выбирает CSV/SCSV/TSV (ничья → CSV). Пары скобок и
  autoClosingPairs перенесены из VS Code `language-configuration.json` (A7.5);
  полные глобы/`firstLineMatch`-регексы не используются.
- Приоритет: per-file (recovery/MRU `lang=`) > per-type exact
  `type.<ext>@<syntax>` > legacy wildcard `type.<ext>` > авто (путь, затем
  sniff; для `.csv` — ещё диалект по первой строке) > мастер
  `syntax_highlight`. `syntax` — распознанный язык (`brd_lang_name`, `none` для
  обычного текста); `WinSession.auto_lang` хранит результат автоопределения до
  type-политики. Смена языка при Save As/Reload As пересчитывается (Save As с
  новым расширением заново запускает автоопределение); `lang` переживает
  перезапуск (MRU v2, recovery v4; старые версии отвергаются).
- UI: View → Syntax (Auto/Off/43 языка; меню Win32 — 64 слота,
  занято 43), кнопка-иконка Syntax ▼
  (`TBSTYLE_DROPDOWN`, иконка 12 из `tools24.bmp`, тултип с текущим языком);
  Tools → Settings: мастер `syntax_highlight` и страница Current type
  (Auto/On/Off + выбор языка + Diagnostics); подпись типа — `.txt @ CMake`
  (эффективный язык: ручной, иначе автоопределённый). MRU/recovery поле `lang`.
  Диалог применяет настройки через callback: Apply — применить и сохранить не
  закрывая, OK — финальная дельта и закрытие, Cancel — отбросить изменения
  после последнего Apply (применённое остаётся).
- Настройки: `syntax_highlight`, `highlight_brackets`; per-type карта в
  `[highlight]`: `type.<ext>@<syntax>=auto|off|on:<lang>`; ключ без `@` —
  legacy wildcard для всех syntax этого расширения (до 64 записей в памяти,
  формат INI от cap не зависит). Диагностика — та же карта, секции
  `[diagnostics]`/`tooltip`: `type.<ext>@<syntax>=on|off` (Highlight errors),
  `tooltip.<ext>@<syntax>=on|off` (Show error tooltips); default = on,
  extensionless → `.txt`. Capability языка — registry в core, mapping
  `BrdLang → BrdDiagLang` — core `brd_diag_lang_for` (JSON-режим по пути
  остаётся платформенным).

### 12.6 T7 — парные скобки

- `brd_bracket_match`: скобка под кареткой (байт в `col`, затем `col-1`), вложенность
  по однотипным скобкам, лимит 256 КБ / 4096 строк. Если лимит превышен, пары нет
  (красная пометка не ставится — неотличимо от отсутствия данных); если скан
  дошёл до EOF/начала документа и пары нет, скобка под кареткой получает
  `BRD_BRACKET_UNMATCHED`. Если каретка не на скобке, ищется ближайший
  открыватель `()[]{}` выше каретки (только простые пары из реестра языка,
  word-пары не участвуют) и его закрывающая; отсутствие закрывающей в пределах
  лимита даёт `UNMATCHED` для открывателя. Пары берутся из реестра языка
  (`brd_lang_brackets`, VS Code `language-configuration`), многосимвольные
  литералы (`<!--`/`-->`, `${`/`}`, `<`/`>`) поддерживаются; при пересечении
  побеждает длинный. Если close-литерал подходит нескольким парам (`}` у
  `${` и `{`), кандидаты перебираются от длинного к короткому до первого
  успешного матча. Учёт строк/комментариев (T7.1): опциональный провайдер
  `BrdBracketLex`; авторитетная строка — A-спаны, иначе B-спаны (тот же лекс, что
  красит экран), без лекса — побайтовый поиск. Скобка под кареткой внутри
  строки/комментария пары не даёт; литералы внутри них не меняют глубину.
  Исключение — пара-делимитер комментария (`<!--`/`-->`, флаг
  `comment_delim` в реестре): она разрешена и в комментарии, чтобы
  подсвечиваться целиком; одиночные `{`/`(` внутри комментария по-прежнему
  пары не дают.
- Кэш в `EditState` по `(doc_id,content_version,lex_gen,row,col)`; результат — поля
  `BrdView.brk_*` (+ длины литералов); расчёт в `set_caret`/`set_doc`/`DOC_APPLY`
  и `win_edit_lex_refresh` (смена языка/подсветки), не в кадре.
- Рендер: заливки `BRD_FILL_BRACKET` на все байты литералов (wrap-aware: байт →
  `brd_wrap_row_of_cell`), кисть `COL_BRACKET`, заливка выше селекции и
  crosshair (пара читаема при активной селекции и crosshair); `UNMATCHED`
  заливается одним `BRD_FILL_BRACKET_ERR` через `theme.error`; в тёмной теме
  `bracket` — насыщенный синий, а не почти-фоновый серый. Настройка
  `highlight_brackets` (default on) в
  `[settings]`, чекбокс на странице Application.

### 12.7 Тесты и эталон

- Core: golden-токены, инкремент ≡ полный релекс, конвергенция watermark,
  captures/heredoc, вложенные контексты, escape/CRLF/BOM, approx-детерминизм.
- Oracle: `vscode-textmate` 9.3.2 (пробник `lex_probe1/r3_oracle`); маленькие
  golden-дампы в `tests/assets`; Node в ctest не входит.
- Ярус B: `test_brd_lex` (расширения, kinds, block comment/fence, нейтральный
  fallback при прыжке >2048 строк, cache/`lex_gen`, `pad == 0`); `test_render_win32`
  проверяет style-коды в `BrdGlyphPos`. Прототип B (`lex_probe1/b_runtime`):
  Release 240–1161 МБ/с, Debug 82–479, кадр ≤24 мкс, approx 0.024–0.090 мс;
  согласие с oracle 80–99%.
- Golden (31 A-языков, 33 фикстуры; 69/69 кейсов): cpp 99.44/98.4, c_sample
  76.22/96.2 (свойство грамматик C vs C++, не движка), MD 100/93.9 (bash-fence
  теперь красится `source.shell`, oracle — markup), PHP 100/99.6, Python
  99.12/99.7, Shell 99.35/98.1, Swift 98.40/97.7, Git Commit 99.01/100,
  Git Rebase 98.64/100 (наш движок применяет shell-include внутри
  match-captures, vscode-textmate — нет), Docker/Make/Diff 100/100,
  Registry/CMake 100/100, LaTeX 99.71/98.1, остальные 100/100.
  Пороги и отчёт — `lex_a_golden.md`.
- CSV/SCSV/TSV — B-тесты: цикл классов на 12+ столбцах, кавычки/`""`,
  десятичная запятая, срезы с переносом `csv_col` (`tests/test_brd_lex.c`,
  `test_brd_lex_a_doc.c`).
- Perf `bench_lex --profile` (Debug, после V9+V2-fin): `sample.cpp` 412–423 мс,
  `brd_doc.c` 545–570 мс. Release `/O2` — 130.9 и 167.2 мс (×4.96/×4.37 к
  baseline V1; сняты до V8, не пересчитывались). MD 10 МиБ — фоновый worst
  case: Debug ~4.8–5.5 с (после V8 10.78, до V8 29.87), Release до V8 6.65 с,
  открытие 416 мс; подробности — `docs/notes/md_fence_fastpath_2026-11-13.md`,
  `lex_vm_prefilter_2026-11-12.md`, `lex_perf.md` §12–14.

### 12.8 Упаковка и лицензии

- `tools/grammars/<lang>/` — исходные грамматики + LICENSE; `gen_lex_tables.py`;
  сгенерированные `src/core/lex/types/brd_lex_tables_<lang>.c`.
- `docs/third_party.md` — MIT VS Code + upstream-авторы; CSV `rainbow_csv`; тема — H4.
- Рост числа языков → per-language объектники/CMake-опции при необходимости.

## 13. Печать (frontend B; M8.5, реализовано 02–09.12)

Слои (v3, решение 2026-12-01 — frontend B):

```
core:            brd_print + BrdPrintStyle + BrdPrintPageRange (C17, без windows.h)
                   ↓ plain C (Win32) / Bred4Core bridge (mac)
page painter:    command list поверх общего D2D row/glyph engine (один источник
                 глифов с экраном; второго layout/глиф-кода нет)
print frontend:  WinRT print UI (B) | NSPrintOperation (mac, отдельный этап)
                 | tty: свой PDF-writer + lp (T17, сделано 09.12)
```

**Файловая раскладка (решение 01.12):** `win_d2d_wrap.cpp` не расширяется —
у экранной цели другой lifecycle (swapchain/resize/present/device-loss), её
мост документирует контракт «pure-C bridge to Direct2D + DirectWrite, no
SDK types», а print-машине нужны интерфейсы другого SDK-острова; кроме того
`bred4_render_objs` линкуется в render-тесты, прогоняемые на Win7-VM —
WinRT-импорты (`api-ms-win-core-winrt-*`) в рендер-целях недопустимы.
Print — вторые SDK-острова по M8-паттерну («один C++ TU с
`_WIN32_WINNT=0x0A00`»), каждый со своим pure-C мостом:

```
src/core/brd_print.{h,c}         ← срез 1: пагинация (C)
src/core/brd_print_spans.{h,c}   ← lex-спаны печатных страниц (pure C,
     brd_print_layout_doc + brd_lex_line_view; scoping-поле line в
     BrdPrintSpanStyle); перенесены из win (M1 mac-плана 03.12),
     общий источник для win-painter и mac-painter; headless в
     test_brd_print (покрыт Asan-деревом)
src/core/brd_glyphs.{h,c}        ← glyph-policy builder (F6, 03.12):
     Байты строки → UTF-16 + BrdDisplayCluster (invisibles/escape/tab,
     GB11 comp); общий для win-рендера, win-печати и mac (экран/печать)
src/platform/win32/d2d_com/
  win_d2d_print.{h,cpp}          ← срез 2 (A5), стиль win_d2d_wrap.h:
     print device на задачу, command list painter (склейка с
     core/brd_glyphs — C→C), CreatePrintControl/AddPage/Close,
     PNG-smoke; БЕЗ WinRT — painter тестируем до появления frontend
src/platform/win32/
  win_cli.{h,c}                  ← разбор командной строки (pure C, без
     HWND/лога): WinCliOptions + issues наружу; print-команда строгая
  win_print.{h,cpp}              ← срез 3, стиль win_dlg_system.cpp:
     WinRT frontend (IPrintManagerInterop, source/collection, PrintTask,
     PrintJobContext/threading), пользуется C-ABI win_d2d_print.h
```

WinRT-импорты срез 3: нулевые статические (`GetProcAddress` пятачка
combase-функций в `win_print_available()`), проверка гейта —
`dumpbin /imports` (Win7 грузится, пункт серый). CLI — headless batch:
`--print <файл>` требует `--printer <имя>`; разбор (`win_cli`) идёт
сразу после prefs, direct-ветка `wWinMain` вызывает `doc_load_enc` →
`win_print_direct` → exit 0/1 до создания классов, окна и message loop.
Recovery и MRU не используются; `--out` передаёт jobOutputStream
(MS Print to PDF пишет PDF), `--pages` резолвится
`brd_print_resolve_range` (пустое пересечение — ошибка). `--print-exit`
удалён: CLI-печать всегда завершает процесс. Flyout-печать — только из
меню GUI (`win_print_show`, без `session_done`). Старый план
`plan_m8_5_print_cli_2026-12-02.md` — исторический.

CMake: отдельные object libs (`bred4_print_objs`, `bred4_print_fe_objs`);
в exe — обе + `bred4_render_objs`; в render-тесты рендер остаётся без
печати, painter-smoke тест — print_objs + render_objs без WinRT.

- **Core** (`src/core/brd_print.{h,c}`): `BrdPrintGeom` (columns/rows_per_page/
  tab_size), `BrdPrintStyle` (syntax_colors/page_numbers, default off),
  `BrdPrintPageRange`; `BrdPrintLayout` — снапшот раскладки с собственным
  `BrdWrap`, ключ `(content_version, geom)`; клон (прямой внутренний,
  без snapshot-blob'а) живёт в приватном `FloPool`, созданном по
  `VMemOps` вызывающего
  (`brd_print_layout_create(..., vmem)`), поэтому снапшот переживает
  документ и его пул, а уничтожается с любого потока; пагинация
  `page_count` = ceil(rows/rows_per_page) минус полностью пустые
  хвостовые страницы (документ, кончающийся пустыми строками, не печатает
  пустые листы; частичная страница с контентом остаётся), footer-полоса
  `line_h + 8 DIP` резервируется
  всегда (вкл/выкл номеров пагинацию не меняет); пустой документ — не
  печатается. PageMetrics — платформенный тип (DEVMODE/`PrintPageDescription`
  /`NSPrintInfo.imageablePageBounds`), core получает только клетки.
- **Win32-frontend** — печатный TU с per-TU Win10-дефайнами
  (`_WIN32_WINNT=0x0A00`/`NTDDI_WIN10_RS2`) по образцу `win_d2d_wrap.cpp`;
  WinRT-импорты через `api-ms-win-core-winrt-*`, задержка не тянет combase
  на старте; рантайм-гейт: нет фабрики → пункты печати неактивны.
  Цепочка: `IPrintManagerInterop::GetForWindow` → `ShowPrintUIForWindowAsync`
  (`IAsyncOperation<bool>`) → source (`IPrintDocumentSource` +
  `IPrintDocumentPageSource` + `IPrintPreviewPageCollection`) → preview
  через `IPrintPreviewDxgiPackageTarget::DrawPage` (лениво, система зовёт
  `MakePage`), печать — `ID2D1PrintControl` (`CreatePrintControl`/`AddPage`/
  `Close`) в системный job target. Опции до показа UI: A4 — `put_MediaSize(
  IsoA4)`; тумблеры `CreateToggleOption` (syntax colors, page numbers); диапазоны —
  `PageRangeOptions` (`Allow*`), чтение `CustomPageRanges` (INT32).
- **Threading-контракт** — `docs/notes/design_print_threading_2026-12-01.md`:
  data-колбэки системы (Paginate/MakePage/MakeDocument) приходят на
  thread-pool и читают только `PrintJobContext` (shared_ptr, локальная
  копия на входе колбэка: снапшот + print-renderer + иммутабельный стиль);
  `BrdDoc`/lex с пула не трогаются; control-plane (task/опции/OptionChanged/
  отменa-детект/teardown) — на UI-потоке; правка до старта
  `MakeDocument` → `Cancel()` + тост, после старта job печатается
  замороженный снапшот сеанса (правка только в логе, без Cancel);
  teardown по дверям
  (`Completed`/закрытие окна/таймаут/замена документа) уничтожает
  message-окно и кэш layout'ов, для `Submitted` — без Cancel (job
  дорабатывает `Close`); замена документа идёт через хук `WinSession`
  (`win_print_session_abort`, UI), поэтому `src_doc` не читается после
  закрытия документа; печать в рабочем потоке — `Close`
  блокирующий (~10 с на 100 стр.), D2D-сериализация локом на страницу
  (SINGLE_THREADED factory + print-мьютекс); общий глифовый движок
  (`brd_dw_draw_grid_text`) держит пер-поточное состояние (target и
  scratch) в `thread_local`, поэтому экран и печать не пересекаются;
  Cancel идёт через package target под отдельным cancel-мьютексом и не
  ждёт блокирующий `Close`.
- **UI**: `File → Print`; пункт `File → Print Preview` отсутствует (preview —
  часть системного flyout; удалён решением 01.12). Пустой документ — пункты
  серые. Job settings (бумага/копии/принтер) не персистятся; `BrdPrintStyle`
  и пользовательские поля (`print_margin_x_mm/print_margin_y_mm`, default
  20/15, 0..50) — в `settings.ini [print]`; A4-default: сохранённый выбор >
  системный UI > A4.
- **Поля печати (15.12)**: кламп — чистая `brd_print_margins_fit`: не более
  `(area_w - cell_w)/2` по X и `(area_h - 2*line_h - footer_gap)/2` по Y,
  чтобы строка тела и подвальная полоса не перекрывались. GDI хранит inset'ы
  в `WinGdiPageSetup` (device px, `win_gdi_page_setup`), WinRT врезает их в
  `PageDims` в `ensure_layout` до `quant_key`; отсчёт — от края печатной
  области, на бумаге эффективное поле = аппаратное + заданное (`0` —
  вплотную к аппаратному краю). Пейнтер GDI сдвигает тело и футер на inset;
  футер шире текстовой области (и D2D-вариант — шире `img_r - img_l`) не
  рисуется, WARN один раз на painter/machine. UI — поля L/R/T/B в
  `IDD_PRINT` Win7 (пересборка layout из снапшота по kill focus/Enter) и
  страница Print в Settings; CLI — `--margin-x-mm/--margin-y-mm`
  (print-only, 0..50).
- **Поля печати на mac (15.12)**: те же ключи `[print]
  print_margin_x_mm/print_margin_y_mm` (0..50, default 20/15) и общий
  `brd_print_margins_fit`; `PrintPageGeometry` хранит `insetX/insetY` и
  текстовую область (`textW/textH`), пагинация идёт по текстовой
  области, а `imgW/imgH` остаются полным imageable (frame/страйпы).
  `PrintPainter` сдвигает тело на инсеты, футер прижат к правому краю
  текстовой области; слишком широкий футер не рисуется (WARN один раз
  на job). `NSPrintInfo` margins остаются нулевыми: AppKit не двигает
  view, поля применяются внутри imageable. UI — поля L/R/T/B в print
  accessory (ввод обновляет job и settings сразу, пересборка превью по
  Enter/kill focus, Return не запускает печать) и в Settings; при
  Page Setup scale ≠ 100% поля масштабируются системой вместе с
  контентом. План/аудит — `plan_print_margins_mac_2026-12-15.md`,
  `audit_plan_print_margins_mac_2026-12-15.md`.
- **WinRT preview target:** таргет не agile; `Paginate`/`MakePage` приходят
  с параллельных pool-потоков (`NA_ON_MTA`), `InvalidatePreview` — с UI
  (`MAINSTA`). `DrawPage` сериализуется блокирующим recursive-lock и
  доставляется всегда; `SetJobPageCount` — `try_lock`; `InvalidatePreview`
  — `try_lock` с отложенным повтором с session-таймера (UI не ждёт).
  Конкурентный или пропущенный `DrawPage` роняет/клинит host (проба 09.12).
- Не в v1: печать выделения, номера строк, Page Setup как контрол/диалог,
  свой PDF-writer/headless PDF, GDI/EMF как основной путь Win10+
  (GDI — только бэкенд Win7).
- tty (СДЕЛАНО 09.12, T17; план — `plan_tty_print_2026-12-09.md`):
  свой PDF 1.4-writer (`tty_print_pdf.c`: Type0/Identity-H,
  CIDFontType2, FontFile2 без модификаций, ToUnicode bfchar-чанки,
  поток без сжатия) поверх core-кластеров (`brd_print_row_clusters`);
  шрифт — вендоренный DejaVu Sans Mono 2.37 блобом в бинарнике
  (`tty_print_font_blob.c`, `tools/gen_font_blob.py`; ридер —
  cmap fmt 4/12 + hmtx + head, `assets/fonts/` — провенанс и лицензия);
  непокрытые глифы (CJK/emoji) — `□` U+25A1 на клетку, escape — `×`;
  геометрия — A4/Letter/Legal × portrait/landscape, поля x/y мм
  (default 20/15), `print_font_pt` 6..24 pt (default 10 → 80 колонок на
  A4), footer `N / M` (win-паритет 6 pt); page setup без диалога —
  опции и ключи `[print] print_paper/print_orientation/
  print_margin_x_mm/print_margin_y_mm`, Paper/Orientation — строки
  страницы Print в Settings; при отправке `lp -o media=<Paper>` (без
  orientation-requested — PDF уже повёрнут); отправка — exec-сейм
  `lp`/`lpstat` (fork+execv, без shell; temp-PDF в TMPDIR, `-t` — имя
  файла), Print to PDF — atomic-запись; UI — минибуферы
  Printer [default] → Pages [All] (`A|A-B|A-`) и путь PDF, пункты File
  menu-only (Ctrl+P занят Find Previous), страница Print в Settings
  (`[print]` — bool-ключи те же, что win/mac, merge-паттерн
  settings.ini). CLI (win `--print` паритет, 09.12): `tty_cli.c` —
  строгий парсер в `tty_main` до alt-screen, `br4 --print FILE
  [--printer] [--out] [--pages] [--syntax-colors|--no-syntax-colors]
  [--page-numbers/--no-page-numbers] [--encoding] [--paper]
  [--orientation] [--font-pt] [--margin-x-mm/--margin-y-mm]`; `--printer`
  опционален (CUPS default), `--out` без принтера — только PDF, auto-
  кодировка — детектор с ext-hint, явная — `brd_file_from_mem_force`;
  exit 0/1, терминал/MRU/settings/recovery не трогаются. Ядро не
  менялось; синхронный job на главном цикле (снапшот старта —
  core-контракт), Asan-чисто.
- tty-состояние (09.12; расширено 15.12): `${XDG_CONFIG_HOME:-$HOME/.config}/bred4/` —
  `settings.ini` (`[tty]`/`[print]`/`[syntax]`/`[indent]`, чужие секции
  сохраняются), `find.ini`, `mru.ini`, `paths.ini`; read-merge-write
  коммиты этих файлов берут общий `<dir>/state.lock` (`flock`,
  non-reentrant), чтобы два экземпляра не теряли записи друг друга.
  View-переключатели wrap/invisibles/gutter (`tty_settings_toggle_*`)
  применяются к обеим панелям и ставят `settings_dirty`; Settings-диалог
  коммитит `settings.ini` при закрытии, штатный выход —
  `tty_session_commit_exit()` (MRU/paths/find + settings при dirty), флаг
  снимается только после успешной atomic-записи.
- tty-диагностика идёт только в `stderr` (файла лога нет): ошибки CLI/OOM,
  recovery и `flo exit:`. В Debug/DebugStatic (`FLO_DEBUG_MODE > 0`) чистый
  выход печатает `flo exit: 0 live blocks, 0 bytes`; в Release чистый выход
  молчит, строка утечки (`blocks > 0`, `- LEAK` с разбивкой kinds) — всегда.
- tty-редактор (СДЕЛАНО 15.12, E1–E7; план и аудит —
  `docs/notes/plan_tty_parity_2026-12-15.md`,
  `audit_plan_tty_e1_2026-12-15.md`): encoding-семантика mac-like —
  MRU хранит фактическую BOM-resolved кодировку, plain Open
  авто-детектит (BOM побеждает), Open Recent с валидной stored форсит
  `brd_file_from_mem_force`; Reload идёт под кодировкой сессии, File →
  Reload As (`Auto-detect` + `brd_enc_list`), Save As — оверлей
  Encoding/BOM (только UTF-8/UTF-16)/EOL (As-is/LF/CRLF/CR), при ошибке
  path/encoding/BOM/EOL восстанавливаются; Settings — страницы
  Global/Current type/Print (Tab/Shift+Tab), мастера Syntax/Diagnostics,
  per-type Syntax/Diagnostics/Tab size/Indent/Virtual space и поля
  печати. Политика (`tty_session_apply_policy`): per-file MRU >
  per-type `[syntax]` > master/auto; diagnostics — per-type > master,
  язык diagnostics — per-file > per-type > auto; смена tab size
  перезапускает `brd_edit_wrap_sync` через `tty_app_relayout`, vspace
  применяется к обеим панелям. INI — mac-совместимые `[syntax]`
  (`syntax`/`diagnostics` 0|1, `syntax.<ext>`, `diag.<ext>`) и
  `[indent]` (`tab.<ext>`, `indent.<ext>=spaces|tabs`,
  `vspace.<ext>=1|0`); commit — read-merge-write: свои строки
  заменяются, чужие (`diag_tips`, win `type.*`/`@syntax`) сохраняются,
  `[print]`-булевы пишутся как 0|1 (on/off читается). Find/Replace —
  панельная конвенция `\n`/`\\` (`brd_sesc_unescape_ui`), multi-line
  find ставит каретку по `end_row/end_col`, Find in Selection (Alt+S,
  STREAM, `BrdFindRange` + content_version), Replace All — confirm при
  ≥16, multi-line matches — search only.
- tty recovery (СДЕЛАНО 16.12, T19; план и аудит —
  `docs/notes/plan_recovery_tty_2026-12-16.md`,
  `audit_plan_recovery_tty_2026-12-16.md`): новый app-модуль
  `tty_recovery.{c,h}`; контейнер `TCR4` v1 — фиксированный 132-байтный
  заголовок + UTF-8 path + общий core snapshot `BDR4` v2, CRC32
  заголовка, timestamp/pid/session_start, path, encoding/BOM/
  `eol_policy`, `lang`/`lang_manual`, `BrdViewPersist`, disk baseline.
  Каталог `${XDG_STATE_HOME:-$HOME/.local/state}/bred4/recovery` (0700,
  файлы 0600; `BRED4_RECOVERY_DIR` — override), имя
  `rec-<pid>-<start>.tcr`, claim — `flock` на `<container>.lock` на всю
  жизнь процесса (scanner: `LOCK_NB`, залоченные пропускаются;
  source-claim на время restore/delete). Порядок старта — ensure dir →
  cleanup → claim: cleanup не может снять lock живого процесса. Запись
  атомарная (`mkstemp` + `fchmod 0600` + две записи header/payload +
  `rename` поверх имени, без резолва симлинков; reader — `O_NOFOLLOW` +
  `S_ISREG`), синхронная в главном цикле. Планировщик: note_edit →
  debounce 3 с, hard deadline 15 с, periodic ≤16 MiB (один раз
  `recovery paused: document >16 MiB`), suspend ≤64 MiB, сигналы/EOF
  без лимита; ошибка записи оставляет dirty, повторяет по дебаунсу,
  выход не блокирует. Штатные save/discard/reload/New/quit и undo к
  clean удаляют контейнер (`.done` при неудаче); `tty_app_install`
  всегда дропает старый контейнер и сбрасывает `recovered`, restore
  ставит его после install. Restore восстанавливает text/EOL,
  encoding/BOM/policy, язык (контейнер > MRU), view, baseline; буфер
  dirty до первого Save (`tty_session_dirty` = `saved_once ||
  recovered`); источник удаляется только после успешной записи
  собственного контейнера. UI — `TTY_MODE_REC_PROMPT` (3 кнопки:
  Restore/Discard/Cancel или Restore Buffer/Open from Disk/Cancel, Esc =
  Cancel/Not now, Enter = Restore) и `TTY_MODE_REC_LIST` (валидные
  незалоченные контейнеры, новейший сверху, Enter restore, `d` с
  `TTY_CONFIRM_RECOVERY_DELETE`, Esc Not now, мышь/колесо);
  `File → Recovery...` после Open Recent, menu-only, `rec_avail`
  обновляется probe при открытии меню; при dirty — обычный
  `Save/Discard/Cancel`. Cleanup: `.done` подметается, `.tmp` >24 ч,
  `.bad` >30 дней, неизвестная версия → `.unsupported`, битое →
  `.bad`, валидные не удаляются; `BRED4_RECOVERY_DIR` и герметичные
  тесты — `test_tty_recovery`, `test_tty_app`. Win/mac recovery и core
  snapshot не менялись.
- tty elevated save (СДЕЛАНО 23.12; план и аудит —
  `docs/notes/plan_tty_elevate_2026-12-22.md`,
  `docs/notes/audit_plan_tty_elevate_2026-12-22.md`): Linux-first
  `tty_elevate.[ch]` + `tty_sha256.[ch]`; при `EACCES`/`EPERM` от
  `tty_file_write_atomic` guard (`tty_file_elev_preflight`: canonical
  `realpath`, trusted-walk `openat(O_PATH|O_DIRECTORY|O_NOFOLLOW)` до
  root-owned/non-g+w предков, regular/single-link/no `07000`/no
  capability/ima/evm xattr/not-readonly/not-immutable/writable FS)
  переводит `tty_session_save` в `TTY_CONFIRM_ELEVATE` (`Save with
  administrator rights? [y/N]`, Enter/Esc=No); `y` сохраняет recovery,
  снимает TUI (`tty_app_suspend`), родитель поднимает приватный UDS
  (`0700`, socket `0600`, `$XDG_RUNTIME_DIR` или `/tmp`, `sun_path<=107`),
  `fork/execve` фиксированного `/usr/bin/sudo|/bin/sudo` (`st_uid==0`,
  `S_ISUID`, no g/o write) с очищенным envp (`TERM`, `LANG/LC_ALL`,
  `PATH`) и `-- <exe> --elevated-save <socket>`; same-pgrp job control
  (родитель игнорирует `SIGINT/SIGQUIT`, `TSTP` default, `tcflush` перед
  raw-mode и child-промптом), `SO_PEERCRED uid==0` + nonce + pidfd,
  non-blocking poll сокета/`pidfd`/`waitpid`, partial send/recv, `CHANGED`/
  `UNKNOWN`/`CANCELLED`/`SUDO_FAILED`-классификация. Дочерний
  `--elevated-save` (до `tty_app_init`/prefs/recovery) проверяет размер/
  SHA payload до `/dev/tty`, открывает canonical target через dirfd
  (`O_NOFOLLOW|O_NONBLOCK`), сверяет baseline (`dev/ino/size/mtime/ctime/
  mode/uid/gid/nlink`), показывает экранированный путь/размер и `Continue?
  [y/N]` (явный `y/Y`; Ctrl+C/EOF/HUP сокета/сигналы — отмена, сигналы
  блокируются на commit); запись `temp+renameat` (temp `O_EXCL 0600`,
  `fsync`→SHA verify→`fchown`→`fchmod(mode&0777)`→точный набор xattr из
  `base_fd` с удалением лишних и verify→`fsync`→revalidate→`renameat`→
  `fsync(dir)`), лимит payload 600 MiB, exit codes 0/10..15. Родитель
  проверяет response (nonce/SHA/status/exit/final ident), делает read-back
  (`MATCH`; `EACCES` open + stat match → `Saved (elevated; verified by
  child)`; stat EACCES → тот же статус с оговоркой; mismatch → conflict;
  `rename`+fsync dir fail → `COMMITTED_NOT_DURABLE`), обновляет
  `s->disk` из final stat, commit/recovery/MRU/`save_resume`, Save As
  откатывает path/options при отмене/ошибке до commit; `COMMITTED_NOT_DURABLE`/
  `UNKNOWN` оставляют dirty. Протокол request расширен `requested_len` +
  байтами requested path (показ `Requested path` в child-промпте); FS-вызовы —
  только через `tty_file_io` (fs-policy allowlist обновлён); тесты
  `test_tty_elevate` и сценарии `test_tty_app`; реальный WSL-pty smoke с
  sudo 1.9.15p5 `use_pty` пройден (happy path + child cancel), остальной
  ручной чек-лист — в плане.
- tty статус-строка (СДЕЛАНО 23.12; план и аудит —
  `docs/notes/plan_tty_status_badge_2026-12-23.md`,
  `docs/notes/audit_plan_tty_status_badge_2026-12-23.md`): одно поле
  важности `msg_error` и единый владелец текста в `tty_app`
  (`tty_app_msg`/`tty_app_msg_err` — sticky до следующего события,
  `tty_app_msg_hold` — явный hold для Esc-подсказки,
  `tty_app_notice`/`tty_app_notice_err` — 7 с, `tty_app_notice_v` — для
  сессионных форматтеров, `tty_app_msg_clear` — сброс текста/флага/hold);
  все прямые `snprintf(a->msg…)` переведены на хелперы. Error-сообщение
  рисуется бейджем ` ERROR ` (7 клеток: fg `#000000`, bg `theme.error`
  `0xF44747`; bg ставится post-pass по клеткам, `cell_put` не менялся) и
  текстом с колонки 7 в обычном `REVERSE`; при `cols<24` — `! `
  (2 клетки), при `cols<8` — без бейджа; в confirm-режиме бейджа нет.
  `session_set_error` уменьшает cap пути на ширину бейджа. Классификация:
  error — провал файловой/буферной операции (`session_set_error`,
  decode/pool/serialize, `CHANGED`/`UNKNOWN`/`CONFLICT`, preflight-отказы,
  sudo failed); нейтральные — успехи/отмены/OOM/лимиты/find/print/
  selection/persist. Тесты: `test_tty_app` (клетки бейджа, узкая ширина,
  confirm, сброс флага нейтральным сообщением, реальный open-failure) и
  `test_tty_paint` (SGR truecolor/256: `0;38;2;0;0;0;48;2;244;71;71`,
  `0;38;5;16;48;5;203`).
- tty фиксы раунда 2 (СДЕЛАНО 30.12; план и аудит —
  `docs/notes/plan_tty_round2_fixes_2026-12-29.md`,
  `docs/notes/audit_plan_tty_round2_fixes_2026-12-30.md`): save
  предупреждает о потерянных символах (`BrdSaveStats` в обычном и
  elevated Save, `msg` 512), dirty-confirm `y` идёт общим save-flow с
  проверкой диска и возобновлением цели, Replace/Replace All уведомляют
  recovery и соседнюю панель через `tty_app_note_replaced`; atomic save
  строго сверяет end-state temp/original (uid/gid/mode/ACL/xattr names и
  values, read-back + recheck перед rename, fail closed) и отдаёт
  `TtyFileRefuseReason` (owner/group/mode/ACL/xattr → elevated prompt,
  hardlink/special/security → отказ без sudo, Save As доступен); перед
  sudo `tty_file_self_exe_trusted`/`tty_file_exec_path_trusted` требуют
  root-owned не-writable canonical цепочку бинарника и предков (ACL
  через `system.posix_acl_access`), RPATH/RUNPATH запрещены
  `tty_rpath`; paste/декодер: 300 мс total-timeout на незакрытые
  OSC/DCS/APC/PM/SOS и `ESC ]`-эвристику, raw `0x9C`, `PASTE_STALLED`
  после 2 с с литеральным вводом, изолированным Esc-жестом (≥1 с до,
  ≥0.5 с после), cap 16 МиБ с полным откатом/OOM-швами и финализацией
  перед сигналом/EOF/suspend; clipboard: store — контракт, Cut удаляет
  независимо от публикации; внутри `$TMUX` сначала `tmux load-buffer -w
  -` (быстрый отказ → legacy `load-buffer -`), helpers ищутся по
  фиксированным абсолютным каталогам (`tty_file_find_helper`) и
  запускаются `execve` с минимальным envp (PATH, HOME/DISPLAY/X11,
  LANG/LC_*, CUPS_SERVER, TMUX/TMUX_TMPDIR/TMUX_PANE); OSC 52 decode
  различает OK/EMPTY/REFUSED/INVALID (BEL 8 байт), ответ принимается
  только ожидаемой целью с `sel=c`, отказ ведёт на exec-фолбэк; лимит
  payload/read 16 МиБ; честные статусы Cut/Copy (tmux/helper/OSC52/
  internal), `cut_lost` с quit-подтверждением и overwrite notice; рендер
  сбрасывает SGR (`0m`) перед полным `2J` и при enter/leave alt-screen;
  крошечная геометрия (`text_rows=0`, панели 0 строк, `cells=max(1,
  cols-gutter)`, CUP в границах, chrome не кликается/не скроллится);
  focus через `tty_app_focus_pane`, модальные диалоги принимают inline
  CSI-u/modifyOtherKeys (`tty_ev_text_cp/byte`), completion листит cwd и
  раскрывает `~`, live-find учитывает `find_range` и repaint при
  очистке; print-to-file на `NOT_DURABLE` — успех с `Print: saved <path>
  (durability unknown)` и exit 0; гейты: Windows `gate.bat` Debug 86/86 +
  perf 6/6, WSL Debug 70/70, ASan tty 13/13, live tmux smoke (Cut в
  tmux-буфер, stalled/Esc/late marker, окна высотой 1..4).
- Политика правок при открытой печати (решение 08.12): WinRT-путь — по
  Т16 (правка до старта `MakeDocument` → тихая отмена + тост, после
  старта — заморозка); GDI-окно и mac-панель — «снапшот по открытию»:
  правки во время открытого окна/листа не отменяют печать и не
  переснимают контент; геометрические опции (принтер/бумага/поля)
  пересобирают layout из того же клона по подтверждению (PrintDlgEx,
  kill focus/Enter полей) — печатается контент, замороженный при
  открытии, с текущей геометрией.
- Win7 GDI-бэкенд (СДЕЛАНО 04.12, `handoff_print_win7_gdi_plan_2026-12-04.md`):
  диспетчер `win_print.c` за прежними `win_print_*` (выбор раз на процесс,
  `BRED4_PRINT_BACKEND` форсирует); `win_print.cpp` — `win_print_winrt_*`;
  `win_print_gdi*.c` — цикл задания с ops-швом (`AbortDoc`-политика),
  прямой CLI-путь (задание пишет sibling temp через
  `win_file_temp_reserve`, `EndDoc` коммитится `ReplaceFileW`/
  `MoveFileExW`, ошибка — discard; пользовательский путь `StartDocW` не
  получает) и окно печати (немодальное
  `IDD_PRINT`: превью страницы, навигация, флажки, поля L/R/T/B,
  `PrintDlgExW` владельцем
  главного окна, задание в рабочем потоке, `SetAbortProc`, join на UI-потоке);
  `win_gdi_canvas`/`win_gdi_page` — `ExtTextOutW`+`lpDx` клеточная сетка,
  чистое GDI (policy-гейт `print_gdi_policy`).
- mac (СДЕЛАНО 03.12): Swift/AppKit slice — `NSPrintOperation`/
  `NSPrintPanel`/`NSPageLayout`, `PrintJob` (base-клон + LRU(2)),
  `PrintView` (imageable-страйпы), `PrintController` (operation-first,
  async sheet), accessory syntax colors/Page numbers, `CoreTextGrid` поверх
  RowSource/GridMetrics (все юниты — одно- и много-глифовые — хранят natural
  позиции `CTRunGetPositions` и ink/advance bounds; `slotFit` центрирует по
  advance/ink, при переливе сдвигает/масштабирует и клипает по слоту с
  допуском 0.5 px на снап `cellW`),
  `brd_print`/`brd_print_spans` через Bred4Core;
  пользовательские поля — `PrintPageGeometry` insets, поля в
  `PrintAccessoryController` и Settings (15.12); план —
  `docs/notes/plan_print_mac_2026-12-03.md`. Остаток — реальный
  принтер (Q10) и lifecycle-края панели (⌘Q/Close).

## Открытые вопросы дизайна

- **D1. Бережное сохранение изменённых строк с недекодируемыми байтами.** РЕШЕНО (M1)
  структурно: escape'ы U+DC00–U+DCFF кодека `brd_sesc` восстанавливают исходные байты при
  ре-энкоде (круговые тесты побайтово — test_brd_sesc/test_brd_doc). Политики закрыты
  (2026-10-23): непредставимые ВВЕДЁННЫЕ символы при сохранении в однобайтовую кодировку —
  замена на `?` с немодальным тостом (количество + имя целевой кодировки); escape'ы старой
  кодировки при смене кодировки в Save As — замена на `?` с немодальным тостом
  (количество + имя целевой кодировки), без блокирующего диалога (уточнено 2026-10-26).
  `BrdSaveStats.unrepr_row0` остаётся диагностическим полем (первая строка с заменой);
  UI его не использует. Правка после нечётного
  UTF-16-хвоста может сдвинуть выравнивание при следующей загрузке: `BrdSaveStats`
  выставляет `odd_tail_shifted`, платформа предупреждает при сохранении. При смене
  кодировки нетронутые строки перекодируются целиком (raw→decode→encode), точность на
  уровне символов.
- **D2. Внутреннее представление правки.** РЕШЕНО (M1): UTF-8 + escape'ы U+DC00–U+DCFF
  вместо UTF-32 меморандума и UTF-16 прототипа. Мотивация: память (UTF-8 в пуле против
  ≥1 ГБ у UTF-32 на тот же 256-МБ исходник), нативный поиск по байтам, byte-exact round-trip
  без сайд-таблиц, прецеденты vim/PEP-383/Emacs/Rust. UTF-16-слайсы для DirectWrite — только
  видимое окно, конверсия в рендере (M2; simdutf — вопрос D3, вендорить исходники).
- **D3. simdutf: исходники или dll** (вопрос меморандума). По умолчанию — вендорить исходники; dll не нужен.
- **D4. Перетаскиваемый разделитель split.** РЕШЕНО (2026-11-05): draggable. Доля хранится в permille (`split_permille`, 50..950, default 500), минимум 40 DIP на панель; frame-логика — `win_main_split.c`, чистая арифметика — `win_split.c`. Живой ресайз панелей на каждый mousemove заменён линией-превью; панели догоняют после паузы ~150 мс (debounce, отложенный D2D resize) и окончательно перекладываются на отпускании — D2D `HwndRenderTarget` мигал при `Resize`.
- **D5. Хранилище состояния приложения.** РЕШЕНО (2026-11-05): три независимых файла
  в `%LOCALAPPDATA%\Bred4` (UTF-8; `settings.ini` и `find.ini` — `version=1`,
  `mru.ini` — `version=2`).
  `settings.ini` — `[settings]` (`reload_on_activate=0|1|2`; `show_line_numbers=0|1`;
  `split_permille=50..950`; `find_avoid_occlusion=0|1`; `system_file_dialogs=0|1`;
  отсутствие ключей — defaults `2`, `1`, `500`, `0` и `0`), `[highlight]`
  (`type.<ext>@<syntax>=auto|off|on:<lang>`, legacy `type.<ext>` — wildcard)
  и `[diagnostics]` (`type.<ext>@<syntax>=on|off`,
  `tooltip.<ext>@<syntax>=on|off`; default on),
  владелец
  `win_prefs`, слияние по полям относительно последнего загруженного снимка.
  Runtime-копия оконных display-флагов и доли split — frame-owned `WinUiState`
  (`win_ui.c`); `WinSettings.show_line_numbers`/`split_permille` — только persisted
  слой, меню/тулбар читают `g_ui`. `find.ini` — `[find]` (`flags=`,
  `pattern=`) и `[replace]` (`text=`), владелец `win_find_store`, слияние —
  local-first union историй, флаги локальные, запись пропускается без изменений.
  `flags`: биты 0-1 — case/whole word, бит 2 — wrap, бит 3 — поиск при наборе
  (search-as-you-type), default on для свежего файла.
  `mru.ini` — `[recent]`, владелец `win_mru`, запись
  `used_ft\tencoding\tview_flags\tcaret_row\tcaret_col\tcaret_cell\tsrc_off\tsrc_line_off\tsrc_at_eol\tcaret_affinity\th_scroll\tv_scroll\t<lang>\t<путь>`
  (hex — used_ft/src_off/src_line_off; percent-escaping пути; `encoding` — `-1`
  (auto) или `BrdEncoding`; `view_flags` — `BRD_VIEW_HAS_*`), слияние union по
  `used_ft`, cap 16. Позиция в файле — единый `BrdViewPersist` (source anchor →
  cell → byte col); его же используют recovery v3 и reload-anchor. `clear` —
  намеренная глобальная очистка, `forget` — read-modify-write с сохранением чужих
  записей. Запись каждого файла атомарная: `<file>.<pid>.tmp` +
  `MoveFileExW` с retry, чтение/слияние под своим mutex
  (`Local\Bred4Prefs`/`Find`/`Mru`); общий низкий уровень — `win_state_file`.
  Каталог для тестов переопределяется `BRED4_SETTINGS_DIR`. Совместимость не
  поддерживается: старый `settings.ini` v5 и recovery v2 отвергаются, список и
  история начинаются с пустых значений. Реестр отклонён: состояние машинно-локально
  (не должно роумиться вместе с `HKCU\Software`), тесты изолируются env-переменной,
  нет portable-режима и простой инспекции. JSON отклонён: all-or-nothing при порче
  (построчный формат теряет максимум одну запись) и лишняя зависимость при нуле
  сторонних runtime-библиотек. Путь — абсолютный, в написании вызывающего на
  момент open/save (win — `GetFullPathNameW`, без открытия файла; tty — `realpath`
  на open/save; mac — путь из панели). Идентичность задаёт ядро: байтовое
  равенство или простая Unicode-свёртка регистра, если платформа включила
  `BrdMru.fold_case` (NTFS, APFS/HFS+); совпавшая запись усыновляет новое
  написание. Симлинки, жёсткие ссылки, 8.3 и NFC/NFD-варианты остаются отдельными
  записями осознанно. Сетевые и отключаемые носители не
  добавляются (класс тома проверяется при открытии, UNC — лексически), при показе
  меню ФС по путям списка не трогается вообще.
- **D6 (M2).** РЕШЕНО: escape — отдельный кластер ровно в 1 клетку; core отдаёт `kind`,
  а glyph-policy (`src/core/brd_glyphs.c`) выбирает тусклый `×` U+00D7 и `dim`.
  Ширина валидных кластеров — `brd_width_cells`: 1 клетка для кодпоинтов,
  которые основной шрифт (Consolas) реально покрывает с одноместным advance (таблица
  генерируется `tools/gen_width_table.py`), плюс исключения для combining/halfwidth;
  всё остальное, включая Malayalam/Indic/Arabic, отсутствующие в шрифте символы и
  substituted invisibles, — 2 клетки. Переоценка намеренная, шрифтовая эвристика
  «1.5 клетки» и измерение ширины удалены; рендерер читает `BrdCluster.cells`.
  Per-font таблицы для Cascadia/Courier и проверка покрытия Consolas на Win7 —
  backlog (см. `docs/notes/handoff_p3_width_policy.md`).
- **D7 (новый, M7) — ЗАКРЫТ 2026-10-31, реализован Q1 2026-11-24.** Поиск/замена
  «в выделении» (Т11): решение — после Т12/мультикурсора диапазон потоковый (STREAM)
  с явным запретом при BLOCK. Реализация: необязательный `BrdFindRange` в
  `BrdFindQuery` (полуоткрытый `[row0/col0 .. row1/col1)`, матч обязан лежать
  целиком; `active=false` — весь документ), `scan_doc`/`line_next` режут строки и
  верхнюю границу, wrap в `es_find_run` замыкается внутри диапазона, live-якорь —
  начало диапазона; win-виджет — тогл «In selection» (снимок STREAM-выделения при
  включении, disabled без выделения и при BLOCK, сброс на смене панели/документа и
  после любой замены). tty/mac подхватывают ядро позже.
- **D8 (T10) — ЗАКРЫТ 2026-11-06.** Формат определений — TextMate/VS Code грамматики
  (r1: без lookaround проходят 4/16, с lookahead+lookbehind — 15/16; r3: покрытие JSON
  100%). Движок — собственный Pike-VM; внешний рантайм не вендорится.
- **D9 (T10) — ЗАКРЫТ 2026-11-06.** Backrefs/subroutines внутри паттерна не
  поддерживаются; captures (суб-спаны) + begin→end heredoc (PHP); Markdown/C# —
  локальная деградация; trie/AC для крупных литеральных альтернатив обязателен.
