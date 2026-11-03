# Handoff: recovery на завершении сеанса + активация открытого файла

Дата: 2026-10-27. Статус: реализовано и принято по чек-листу
`acceptance_m5.md` (приёмка Ф7 закрыта 27.10; ctest 23/23, Debug `/W4` чисто).
Руководство кода ниже сохранено как описание принятых решений и сценариев
ручной приёмки.

## Решения автора (26–27.10)

- Завершение сеанса Windows — **без модальных вопросов**. Несохранённый буфер тихо
  пишется в recovery-файл, `WM_QUERYENDSESSION` всегда возвращает `TRUE`.
- После следующего запуска recovery восстанавливается автоматически: документ грязный
  (`*`), с исходным путём, кодировкой/EOL/BOM, кареткой/скроллом, базовым `mtime/size`
  и геометрией окна; Ctrl+S пишет в тот же файл.
- Несколько dirty-экземпляров поднимаются **молча, по одному окну на документ** (идеология
  «один файл = одно окно»). NoName-снимок — обычное NoName-окно. Веер работает всегда,
  в том числе при запуске с явным файлом/двойным кликом.
- Обратная связь при старте — **один сводный тост** в первичном окне; поднятые дети
  тостов не показывают.
- Recovery на Open/DnD выбранного файла: если текущий stat файла расходится с базовым
  из снимка — **вопрос Yes/No/Cancel**; если совпадает — молча.
- Геометрия окон (`WINDOWPLACEMENT`) сохраняется и восстанавливается.
- Второй запуск файла, уже открытого в другом экземпляре, **не создаёт окно**, а
  активирует существующее (как bred3). Путь сравнивается канонический по WinAPI.
- Поиск существующего окна — **без SendMessage/`SendMessageTimeout`**: скрытое
  окно-маркер с путём в заголовке + `GetWindowText` (документировано: для чужого
  процесса отдаёт caption и не подвешивает даже зависшего владельца).

## Архитектурное разделение

- **core** — только lossless-снимок внутреннего представления: `brd_snapshot.c/h`.
  Причина: core владеет инвариантами (clean/active lines, escape-триплеты, WTF-8,
  «последняя строка EOL_NONE») и тестируется без Win32; `core_pure` сохраняется.
  `BrdView` уже в core, но выносить codec на пять `int32` не нужно.
- **win** — контейнер recovery (UTF-16 путь, `WinFileStat`, `WINDOWPLACEMENT`, время),
  `%LOCALAPPDATA%`, claim/cleanup, атомарная запись; вся политика (`WM_QUERYENDSESSION`,
  `WM_CLOSE`, `g_recovery_file`, save/new/load, fan-out через `CreateProcessW`+env);
  канонизация путей; окно-маркер/`EnumWindows`/`GetWindowText`/активация; тосты;
  геометрия; `g_meta` (path/encoding/bom/eol_policy/dirty/saved_once/disk — идентичность
  файла и сессия, не модель текста).
- Контейнер в core не выносим: он затащил бы туда пути/stat/окна ради ~100 строк;
  тестируемость уже обеспечена core-снимком, контейнер покрывается Win32-тестом.
  Если появится вторая платформа — конверт можно извлечь тогда.

## Почему не `brd_doc_serialize`

`brd_save.c:130` решает escapes по `raw_escapes = (opts->encoding == src)`. UTF-8-снимок
переводит escape-маркеры в `?` (потеря undecodable байтов), снимок в исходной кодировке
переводит непредставимые введённые символы в `?`, а для UTF-8/UTF-16 после правок
перекодирование может пересобрать/сдвинуть escape-байты (пример: `E2 28 82 AC` → удалить
`'('` → `E2 82 AC` читается как реальный `U+20AC`). Поэтому снимок — байты строк как есть.

## core: `brd_snapshot.c/h`

```c
uint8_t *brd_doc_snapshot(BrdDoc *doc, size_t *out_len);
BrdDoc  *brd_doc_from_snapshot(const uint8_t *buf, size_t len, FloPool *pool);
```

Формат (little-endian, явные writer/reader):

```
u32 magic; u16 version=1; u16 reserved;
u32 line_count; u32 body_len;
u8 source_encoding; u8 source_bom_len; u8 source_is_binary;
u8 paste_eol; u8 is_mixed_eol; u8 pad[3];
per line: u32 len; u8 eol; u8 pad[3];   // offsets — префиксные суммы
body: конкатенация внутренних байтов строк через brd_doc_line_bytes
```

- Снимок: для каждой строки `brd_doc_line_bytes(doc, i)` копируется сразу (view умирает
  на любом pool-вызове), `eol` — из `brd_doc_line(doc, i)->eol`; `source_*` — из
  `doc->file` (для fileless-документа UTF-8/0/false); `paste_eol`/`is_mixed_eol` — из doc.
- Восстановление: валидация magic/version, `line_count >= 1`, сумма `len == body_len`,
  `body_len <= len - index`, `eol <= BRD_EOL_CRLF`, последняя строка `EOL_NONE`,
  `source_encoding <= BRD_ENC_KOI8_R`, `bom_len` ∈ {0,2,3}. Тело копируется в `malloc`
  с двумя нулевыми байтами. Вручную собирается `BrdFile` (`brd_file.h:50-59`):
  `raw_buf`, `raw_size`, `encoding`, `bom_len`, `is_binary`, `raw_lines`; затем
  `brd_doc_from_file` (`brd_doc.c:275`) — без декодирования. После сборки перезаписать
  `doc->paste_eol`/`doc->is_mixed_eol` значениями из снимка. При ошибке `brd_file_close`
  (`brd_file.c:195`) освобождает `raw_buf`/`raw_lines`.
- Clean-строки снова ссылаются на `raw_buf`, поэтому сохранение в исходную кодировку
  остаётся побайтовым; `max_cells` пересчитывается платформой
  (`brd_grid_recompute_max_cells`).
- Тест `tests/test_brd_snapshot.c` (добавить в `bred4_add_test`): (а) `assets/f2e5.txt`
  (CP1251 + escape) с правкой, (б) смешанные EOL, (в) новый NoName-документ,
  (г) битые/усечённые снимки → NULL. Сравнение — сериализация до и после снимка в
  исходную кодировку побайтово (для escape-файла — `BrdSaveOpts{enc, EOL_NONE, BOM=false}`).

## win: `win_recovery.c/h`

`RecoveryInfo` (в `win_recovery.h`): `WCHAR path[MAX_PATH]` (канонический, пусто =
NoName), `BrdEncoding save_encoding`, `bool save_bom`, `BrdEol eol_policy`,
`WinFileStat disk`, `BrdView`-скаляры `{caret_row, caret_col, caret_cell,
caret_affinity, h_scroll, v_scroll}`, `WINDOWPLACEMENT placement` (normal rect +
show cmd).

- Каталог: `%LOCALAPPDATA%\Bred4\Recovery\` (`SHGetFolderPathW(CSIDL_LOCAL_APPDATA,
  CSIDL_FLAG_CREATE)`, затем `CreateDirectoryW` для `Bred4` и `Recovery`; ошибки
  `ERROR_ALREADY_EXISTS` игнорировать). Для тестов — env `BRED4_RECOVERY_DIR`.
- Имя: `rec-<pid>-<GetTickCount64()>.brd`; путь не кодируется в имени (политика MAX_PATH).
- Запись: `.tmp` → `win_file_write_bytes` (уже делает FlushFileBuffers) →
  `MoveFileExW(tmp, final, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
  Если `inout_file[0]` непуст — заменить этот tracked-файл; иначе создать новый и
  вернуть имя. При ошибке старый файл остаётся целым; `.tmp` убирается.
- Заголовок (явный LE + проверки границ): `magic/version`, `header_size`, `snapshot_len`,
  время (`FILETIME` как u64), `path_chars` + UTF-16 путь, `save_encoding/save_bom/
  eol_policy`, `disk {exists, size, mtime}`, вид (`caret_affinity` — u32 после
  `v_scroll`), `WINDOWPLACEMENT`; затем core-blob. `REC_VERSION` 2: v1-файлы не
  читаются и остаются foreign (не удаляются); миграции нет (проект не бета).
  Валидация: `path_chars < MAX_PATH`, `snapshot_len` в пределах файла, `header_size`
  совпадает с ожидаемым, `caret_affinity <= 1`.
- API:
  - `bool win_recovery_write(BrdDoc *doc, const RecoveryInfo *info, WCHAR inout_file[MAX_PATH]);`
  - `bool win_recovery_claim_next(const WCHAR *only_path, WCHAR out_claim[MAX_PATH]);`
    — скан `*.brd`, валидация заголовка, выбор совпавшего пути (`win_path_equal`) или
    самого нового, атомарный rename в `<name>.<pid>.claim`.
  - `bool win_recovery_peek(const WCHAR *file, RecoveryInfo *info);`
  - `bool win_recovery_unclaim(const WCHAR *claim, WCHAR out_file[MAX_PATH]);`
    — после успешной загрузки вернуть `.brd` и использовать как tracked.
  - `bool win_recovery_child_file(WCHAR out[MAX_PATH]);` — прочитать и очистить env.
  - `BrdDoc *win_recovery_load(const WCHAR *file, FloPool *pool, RecoveryInfo *info,
    BrdFile **out_file);`
  - `bool win_recovery_spawn(const WCHAR *claim);` — `CreateProcessW` с
    `STARTF_USESHOWWINDOW`/`SW_SHOWNOACTIVATE`, env `BRED4_RECOVER_FILE` выставляется
    перед запуском и снимается после; при ошибке claim возвращается в `.brd`.
  - `void win_recovery_delete(const WCHAR *file);`
  - `void win_recovery_cleanup(void);` — битые `.brd` удалить; `.tmp` старше суток
    удалить; `.claim` старше суток — unclaim обратно в `.brd`; **валидные `.brd`
    по возрасту не удаляются** (это несохранённая работа).
- Тест `tests/test_recovery_win32.c` (каталог в `%TEMP%`, env-override): write → claim по
  другому регистру/слэшам/относительному пути и по чужому пути → peek/load (текст,
  метаданные, геометрия) → unclaim; повторная запись поверх tracked оставляет ровно один
  файл; `win_path_canonical/equal` для относительного/абсолютного/`..`/регистра;
  delete; битый файл игнорируется и удаляется.

## win: пути, маркер, активация

- `win_file_io.c/h`:
  - `bool win_path_canonical(const WCHAR *path, WCHAR out[MAX_PATH]);` —
    `GetFullPathNameW`; при существующем файле `GetFinalPathNameByHandleW(h,
    VOLUME_NAME_DOS)` (8.3, симлинки, junction'ы), срезать `\\?\` (`\\?\UNC\` → `\\`);
    если открыть не удалось — результат `GetFullPathNameW`.
  - `bool win_path_equal(const WCHAR *a, const WCHAR *b);` — канонизировать оба,
    `CompareStringOrdinal(..., TRUE) == CSTR_EQUAL`.
- Скрытый child главного окна: класс `Bred4DocPath` (`DefWindowProc`), `WS_CHILD` без
  `WS_VISIBLE`, нулевой размер; заголовок = канонический путь (пусто для NoName).
  `update_doc_marker()` вызывать из `meta_after_load`, `meta_after_new`,
  `write_and_commit_meta` (после смены пути) и `recovery_install`.
- Активация при старте с CLI-путём: канонизировать; перебрать
  `FindWindowExW(NULL, ..., L"Bred4MainWnd", NULL)` (своё скрытое окно пропустить),
  у каждого `FindWindowExW(main, NULL, L"Bred4DocPath", NULL)`, `GetWindowTextW`,
  сравнить `win_path_equal`. При совпадении: `ShowWindowAsync(SW_RESTORE)` если
  `IsIconic`, `SetForegroundWindow` (при неудаче `FlashWindowEx`), лог и выход без окна
  и без recovery. Ни `WM_COPYDATA`, ни `SendMessageTimeout`; UIPI не мешает.
- Активация — только для CLI-пути (как bred3). Open/DnD с путём, открытым в другом
  экземпляре, — Backlog. Hardlink'и с разными путями не объединяются.
- Почему не свойство окна: `SetProp` хранит HANDLE значения, а не строку; указатель
  на путь из чужого процесса невалиден; глобальный атом ограничен 255 символами
  (путь до 259); `SetProp` подчиняется UIPI. Cross-process `GetProp` для строк не
  документирован как поддерживаемый.

## win_main: интеграция

Точки в текущем коде: `DocMeta` 47-56; `meta_after_load` 138-158; `meta_after_new`
160-173; `doc_load_enc` 175-231 (install-блок 219-230); `prompt_save_changes` 240-252;
`app_close_request` 255-258; `doc_new` 260-270; `write_and_commit_meta` 297-352;
`save_as_flow` 379-397; `reload_as_flow` 401-428; `WM_CLOSE` 728-732;
`WM_QUERYENDSESSION` 734-737; `WM_ENDSESSION` 739-740; старт `wWinMain` 889-1008
(CLI 956-961, layout 972-975, `ShowWindow` 977, `SetFocus` 981).

- `static WCHAR g_recovery_file[MAX_PATH];`
- `recovery_forget()` удаляет tracked-файл. Вызывать: после успешного
  `write_and_commit_meta`; в `doc_new`; при успешной установке нового документа в
  `doc_load_enc` (перед `free_doc`, только после успешной сборки); в `WM_CLOSE` после
  успешного `prompt_save_changes()`; при успешной записи recovery, если старый tracked
  отличается (перезапись поверх делает это ненужным).
- `recovery_write_if_dirty()`: если `g_doc && g_meta.dirty` — собрать `RecoveryInfo`
  (путь канонизировать, `disk = g_meta.disk`, вид активной панели через
  `win_edit_get_view`, текущий `WINDOWPLACEMENT`), вызвать `win_recovery_write` с
  `g_recovery_file` (пусто — создать), запомнить файл, лог `recovery: wrote <file>`.
  Иначе — `recovery_forget()`.
- `WM_QUERYENDSESSION`: вызвать `recovery_write_if_dirty()`, залогировать `lParam`
  (`ENDSESSION_LOGOFF/CRITICAL/CLOSEAPP`), вернуть `TRUE` всегда.
- `WM_ENDSESSION`: только лог `wParam`; при отменённом выключении recovery остаётся.
- `recovery_install(file)`: `win_recovery_load` → `win_recovery_unclaim` →
  `free_doc()`/`flo_squeeze` → `g_file`/`g_doc` → `panes_set_doc` →
  `brd_grid_recompute_max_cells`; `g_meta` из `RecoveryInfo` (путь, encoding, bom,
  eol_policy, disk), `dirty = saved_once = true`, `notified_changed = false`,
  `paste_eol = eol_policy` при политике ≠ NONE; `update_title`/`update_status_doc`;
  `g_recovery_file` = unclaimed `.brd`; `update_doc_marker()`; вид и placement
  отложить до раскладки/показа. Тост при старте — сводный (см. ниже).
- Стартовая последовательность (после панелей и разбора CLI; CLI-путь сохранить в
  локальный буфер до `LocalFree`):
  1. если CLI-путь непуст — проверка активации чужого окна; при попадании teardown
     (освободить assets, pool, лог) и `return 0`;
  2. `win_recovery_cleanup()`;
  3. если `win_recovery_child_file(claim)` — восстановить только его, не сканировать;
     при ошибке `win_recovery_delete(claim)` и выйти без окна;
  4. иначе: при CLI-пути `win_recovery_claim_next(path)` (провал install → удалить и
     `doc_load_enc(path, BRD_DET_AUTO)`), без пути `claim_next(NULL)` (провал →
     следующий, иначе пустой NoName);
  5. веер: `while (win_recovery_claim_next(NULL, claim)) win_recovery_spawn(claim);`
     считать успешные install/spawn;
  6. `SetWindowPlacement` (если восстановлен placement), первичный `WM_SIZE`, отложенный
     вид через `win_edit_restore_view_at_cell` (`win_edit.c:2563`), `ShowWindow`,
     `SetFocus`, затем сводный тост.
- Сводный тост: если восстановлен ровно один документ — `Restored unsaved changes: <путь>`
  (NoName — без пути), иначе `win_toast_show(L"Restored N unsaved document(s).")`.
  Дети тостов не показывают. Показывать после раскладки.
- Open/DnD: `claim_next(path)` → `peek` → сравнить `win_file_stat(path)` с `info.disk`
  (`win_file_stat_equal`): совпало — `install`; расходится — MessageBox
  `The file has changed on disk since the unsaved changes were captured.` с
  Yes = восстановить буфер, No = открыть диск и удалить recovery (только после успешной
  загрузки), Cancel = ничего не делать (unclaim, текущий документ остаётся).
  Debug-assets, `Reload As` и перезагрузка по mtime recovery не трогают.
- Геометрия: `WINDOWPLACEMENT` из `RecoveryInfo`; `SetWindowPlacement` до `ShowWindow`;
  normal rect клампить к рабочей области (смена мониторов). Для Open/DnD не применять.
- Split-состояние и выделение не восстанавливаются (`win_edit_restore_view` выделение
  очищает), undo-история не переносится.

## Поведение при повторных сеансах

- Нетронутое восстановленное окно остаётся dirty (`*`); следующий `WM_QUERYENDSESSION`
  перезаписывает **тот же** tracked-файл (атомарная замена), нового файла нет.
  Базовый `disk` не меняется; внешнее изменение файла ловится тостом при активации и
  конфликтом при Ctrl+S.
- Отменённое выключение (`WM_ENDSESSION` FALSE): recovery остаётся актуальным.
- Обычное закрытие: Save — пишет и удаляет tracked; Don't save — удаляет; Cancel —
  оставляет всё как есть.
- Убийство процесса посреди записи: атомарная замена оставляет старый файл целым,
  `.tmp` убирает cleanup. Падение приложения (не session end) сохраняет уже лежащий
  recovery — он будет восстановлен при следующем старте.

## Изменения в существующих файлах

- `CMakeLists.txt`: `src/core/brd_snapshot.c` в `bred4_core`;
  `src/platform/win32/win_recovery.c` в `bred4`; `bred4_add_test(test_brd_snapshot)`;
  новый `test_recovery_win32` (как `test_render_win32`: `win_recovery.c`,
  `win_file_io.c`, `win_log.c`, `${VMEM_SRC}`, `bred4_core`, `WIN_LOG_TEST`).
  ctest станет 23/23.
- `win_file_io.c/h`: `win_path_canonical`, `win_path_equal`.
- `win_main.c`: маркер/класс, активация, recovery-хуки и стартовая последовательность,
  `WM_QUERYENDSESSION`/`WM_ENDSESSION`/`WM_CLOSE`, `update_doc_marker` в meta-функциях.
- `docs/notes/acceptance_m5.md`:
  - §5, пункт про завершение сеанса переписать: модального вопроса нет; recovery
    пишется; после запуска документ восстановлен с путём и `*`; Ctrl+S в исходный файл;
    внешнее изменение — обычный конфликт.
  - Добавить: веер 2–3 dirty-окон (файлы + NoName, разные позиции/размеры) поднимается
    отдельными окнами с геометрией и одним сводным тостом; повторный logoff без правок
    не добавляет файлов; stale-случай на Open (Yes/No/Cancel).
  - §11: повторный запуск того же файла (другой регистр/относительный путь/слэши)
    активирует открытое окно, второго не создаёт.
- `docs/PLAN.md`: M5 (строка ~159-163) — «WM_CLOSE → промпт; завершение сеанса →
  тихий recovery + восстановление веером окон». Backlog: периодический autosave для
  крашей (сейчас снимок только на session end), восстановление split/выбора,
  различение NoName-окон (первая строка/номер), Open/DnD-активация. В пункте
  «Сохранение без прав» сделать `runas`-перезапуск основным вариантом, Save As —
  запасным (аргумент автора: иначе файл потом искать и заменять).
- `memo.md`: запись `## YYYY-MM-DD — recovery на завершении сеанса` (что сделано,
  сборка/тесты, ограничения).

## Тесты и проверки

```
cd E:/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
cd E:/cpp/work/bred4/build
"C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --output-on-failure
```

- Ожидание: Debug `/W4` чисто (кроме прежних C4996/C4100 в `test_brd_doc.c`),
  ctest 23/23.
- `bred4.exe` запускать **только по явному разрешению автора** (AskUserQuestion +
  дождаться ответа). Закрытие — по PID: `tasklist //FI "IMAGENAME eq bred4.exe"`, затем
  `taskkill //PID <pid>` (без `/F`, без `//IM`). Лог — `build/bred4_dbg.log`, после
  прогона `flo exit: 0` без новых ERROR/AV/OOM.
- SVN-репозиторий модифицирует только автор; ничего не коммитить.

## Сценарии ручной приёмки

1. **Активация:** при открытом `assets\win1251.txt` повторный
   `bred4.exe "assets\win1251.txt"` (и варианты `.\assets\win1251.txt`,
   `assets/win1251.txt`, другой регистр) не создаёт второе окно, а поднимает
   существующее (в т.ч. из minimized).
2. **Session end:** 2–3 dirty-окна (два файла + NoName, разные позиции/размеры) →
   logoff/выключение. Модальных окон нет; в логе `recovery: wrote …` для каждого окна.
   Без реального logoff: `tools\sim_session_end.ps1` (шапка файла) — пишет recovery
   и закрывает процесс; дальше проверяются сценарии 3 и 5.
3. **Восстановление:** запуск bred4 → все окна подняты, каждое с `*`, исходным путём,
   кареткой/скроллом и прежней геометрией; один сводный тост
   `Restored N unsaved document(s).`
4. **Повторный logoff без правок:** файлов не прибавилось (перезапись того же
   tracked), следующий запуск снова восстанавливает.
5. **Stale Open:** изменить/сохранить файл другим редактором после снимка, открыть его
   в bred4 → вопрос Yes/No/Cancel; No открывает диск и удаляет recovery, Yes — буфер,
   Cancel — ничего не меняется.
6. **Обычное закрытие:** File → Exit/крестик по-прежнему спрашивают; после Save или
   Don't save recovery-файла нет. `Reload As` после восстановления даёт диск.
7. **Лог:** после всех прогонов нет новых ERROR/AV/OOM; `flo exit: 0 live blocks, 0 bytes`.

## Границы и Backlog

- Краши и принудительное убийство покрываются, только если recovery уже лежит на диске
  (после восстановления или отменённого выключения); периодический autosave с debounce —
  Backlog.
- Split-состояние, выделение, undo-история не переносятся.
- NoName-окна пока неразличимы по заголовку (все `NoName`) — Backlog: первая строка/номер.
- Open/DnD-активация уже открытого в другом экземпляре файла — Backlog.
- Остаточный same-path edge (два recovery на один путь из легаси/крайнего случая) не
  дедуплицируется; новый запуск того же пути теперь активирует окно.
- Hardlink'и с разными путями канонизация не объединяет (разные имена — разные окна).
- Recovery-файл может быть до ~256 МБ; запись на session end — best effort, без UI,
  ошибки только в лог.
