# План: остаточные P2 Win32-аудита — 2026-12-18 (ред. 3)

**Вход:** `docs/notes/audit_2026-12-14.md` P2 №4, 5, 10–18 — 11 пунктов.
P1-трио и data-loss №6–9 закрыты (`0946ee0d`, `662cf69c`). Фактчек на HEAD
`55cc8187`: все 11 подтверждены в текущем коде; ссылки аудита сдвинуты,
ниже — актуальные. Аудит плана: `docs/notes/audit_plan_p2_remaining_2026-12-18.md`
(ред. 1 — REJECT, дельта — APPROVE-WITH-CHANGES; замечания учтены здесь).

**Границы:** только эти 11. P3 (14 CONFIRMED + 5 LIKELY + 2 SUSPECT) —
backlog, в план не входят. №18 — минимальная граничная проверка без
`size_t` и без изменения API/формата blob (решение 18.12).

**Инварианты:** Win7-пол (`_WIN32_WINNT=0x0601`), core остаётся C17 без
`windows.h`, тесты герметичны (окна не показываются, фокус не меняется),
policy-гейты не ослабляются. Новые швы — по существующим прецедентам:
`WIN_LOG_TEST` для find/edit/dialog-тестов, `BRED4_RENDER_DIAGNOSTICS` для
рендерера, безусловные debug-аксессоры по образцу `win_edit_debug_focus`.
Каждый фикс — отдельный коммит с регресс-тестом; исключение — C4: у
WinRT-сессии нет линкуемого в тесты TU, поэтому там детерминированный WARN-лог
и VM-сценарий (оговорено в разделе). После каждого этапа — `build.bat Debug`
+ `test.bat fast`; конец плана — `test.bat full`, `gate.bat`, Asan (потоки/COM
затронуты в C2–C4).

## Этап A — сохранение и границы (A1–A3)

### A1. Ошибка записи Settings проглатывается (P2 №4)

**Сейчас.** `win_dlg_settings.c:566-575`: результат `s_dlg.apply(...)`
отбрасывается, `IDOK` вообще не зовёт apply (только `settings_collect`), хотя
контракт `win_dlg_settings.h:12-14` обещает «false — диалог остаётся
открытым». `settings_apply_cb` (`win_main.c:981-988`) уже возвращает bool от
`settings_apply` (`:927-975`, `win_prefs_set` — `:941`). `settings_flow`
(`:990-1011`) после `IDOK` делает повторный `settings_apply`.

**Дизайн.**
- **Чистый модуль решения** `win_dlg_settings_flow.{h,c}`:
  ```c
  typedef enum {
      WIN_DLG_SETTINGS_NOT_HANDLED = 0,
      WIN_DLG_SETTINGS_STAY,          /* Apply: применить и остаться */
      WIN_DLG_SETTINGS_SAVE_FAILED,   /* остаться + показать ошибку     */
      WIN_DLG_SETTINGS_CLOSE_OK,
      WIN_DLG_SETTINGS_CLOSE_CANCEL,
  } WinDlgSettingsAction;
  typedef struct {
      void *ctx;
      bool (*collect)(void *ctx);
      bool (*apply)(void *ctx, const WinSettings *values);
      WinSettings *values;
  } WinDlgSettingsFlow;
  WinDlgSettingsAction win_dlg_settings_action(WinDlgSettingsFlow *f, int id);
  ```
  Логика: `IDCANCEL` → `CLOSE_CANCEL`; `IDC_SETTINGS_APPLY` — применить и
  `STAY`; `IDOK` — применить и `CLOSE_OK`; любой другой id → `NOT_HANDLED`.
  collect false → `STAY` (не закрывать); `apply == NULL` → Apply-ветка
  `STAY`, OK — `CLOSE_OK` (production всегда передаёт callback, NULL —
  только для тестов; в коде — `assert`-подобная проверка не нужна, но
  комментарий-контракт в заголовке обязателен); apply false → `SAVE_FAILED`;
  иначе Apply → `STAY`, OK → `CLOSE_OK`.
- Диалог (`WM_COMMAND`) сначала выполняет существующие ветки
  `IDC_SETTINGS_HL_AUTO..HL_OFF` и `IDC_SETTINGS_DIAG_ERRORS`
  (`win_dlg_settings.c:557-565`, вызовы `hl_lang_sync`/`diag_sync`), затем
  делегирует flow и исполняет действие: `CLOSE_*` → `EndDialog`;
  `SAVE_FAILED` → `MessageBoxW(hdlg, L"Could not save the settings. Check
  that the settings folder is writable.", L"Bred4", MB_OK | MB_ICONERROR)`;
  `STAY` → перекраска + `settings_update_apply` (как сейчас для Apply);
  `NOT_HANDLED` → `FALSE` (прочие команды диалога).
- **Откат при отказе записи.** Новый `win_prefs_restore(const WinSettings *v)`
  в `win_prefs.{h,c}`: пишет только `g_current` (без диска), `g_loaded_values`
  не трогает. `settings_apply` перед записью снимает **актуальный** снапшот
  `const WinSettings before = *win_prefs_get();` и при `win_prefs_set(s) ==
  false` делает `win_prefs_restore(&before); return false;` **до**
  UI-мутаций. Снапшот на момент отказа, а не `st.applied`: пока диалог открыт,
  `g_current` могут менять другие писатели (print-callback `win_main.c:306`,
  split-ratio `:1050`, line-numbers `:1445`), и старый `st.applied` их бы
  затёр. Так Cancel честен, а `win_prefs_flush` на выходе не досохраняет
  отвергнутые значения.
- `settings_flow`: убрать повторный `settings_apply(&st.applied, &s)` после
  `IDOK` — значения применил диалог.

**Тест.** `test_prefs_win32` (модуль `win_dlg_settings_flow.c` добавляется в
его sources): `SettingsFlow.*` с фейковыми collect/apply, без окон и
ресурсов — Apply fail → `SAVE_FAILED`; OK fail → `SAVE_FAILED`; OK ok →
`CLOSE_OK`; Cancel → `CLOSE_CANCEL`; collect fail → `STAY`; чужой id →
`NOT_HANDLED`; `apply == NULL`. Плюс `PrefsRestore.*`: существующий паттерн
`FILE_ATTRIBUTE_READONLY` на самом `settings.ini` (как
`tests/test_file_io_win32.c:723-733`; read-only каталог запись не блокирует)
→ `win_prefs_set` false, `win_prefs_restore(&before)`,
`win_prefs_get()` равен before, `win_prefs_flush()` — no-op. Проводка
`WM_COMMAND` в диалоге юнит-тестом не покрывается (диалог не создаётся:
нет `res/bred4.rc`/comctl32 в таргете) — покрытие обеспечивает flow-таблица
плюс код-ревью; это осознанная граница.

### A2. Системный Save As теряет имя для пути без разделителя (P2 №5)

**Сейчас.** `win_dlg_system.cpp:596-610`: `SetFileName` вызывается только
внутри `if (slash)`, поэтому `bred4 foo.txt` открывает диалог с пустым именем.
`meta_set_load_path` (`win_session.c:302-316`) и CLI (`win_cli.c:260`)
сохраняют путь как есть.

**Дизайн.** Чистый хелпер в `win_dlg_filters.c/h`:
`bool win_dlg_sys_initial_names(const WCHAR *path, WCHAR *folder,
size_t folder_cap, WCHAR *name, size_t name_cap)` — разбор с учётом
drive-префикса: `folder` — всё до последнего `\`/`/` включительно (без
хвостового разделителя, если он не единственный), `name` — последний
компонент; возвращает `true` для непустого разобранного пути (папка и имя
могут быть пустыми), `false` — только для пустого пути. Вызывающий решает
по выходам: папка непустая — `set_initial_folder`, имя непустое —
`SetFileName`.

**Тест.** `test_dlg_filters_win32`: `foo.txt` → папка `""`, имя `foo.txt`;
`sub\foo.txt` → `sub` + `foo.txt`; `C:\` → папка `C:\`, имя пусто;
`C:foo.txt` → папка `C:`, имя `foo.txt`; `\\srv\share\a.txt` →
`\\srv\share` + `a.txt`; `a/b/c.txt` (смешанные слэши); пустой путь — false.

**Риски.** Голое имя открывается в папке диалога по умолчанию; поведение
legacy-диалога в этом плане не утверждается (не проверялось).

### A3. Clipboard: переполнение `uint32_t` в core-блобе (P2 №18)

**Сейчас.** `win_edit_clipboard.c:497-506`: лимит `UINT32_MAX/4` символов,
затем копия и `malloc(wlen*4+4)`; `brd_edit_clip.c:138-141`: `uint32_t len =
4 + pads + Σ(5 + seg_len)` без проверки; cap документа 256 МиБ
(`BRD_MAX_FILE_SIZE`/`BRD_MAX_DOC_BYTES`) проверяется только в
`brd_doc_insert_block` — после записи в blob.

**Дизайн.**
- Ядро: `total = 4 + 5*nseg + pad_first + pad_last + sum_len` в `uint64_t`.
  Два отказа: `total > UINT32_MAX` (иначе переполнение blob) и
  `sum_len + pad_first + pad_last > BRD_MAX_DOC_BYTES` (вставка всё равно
  будет отвергнута). Чистый хелпер
  `bool brd_edit_paste_blob_fits(uint32_t nseg, uint64_t sum_len,
  uint64_t pads, uint64_t *out_total)` в `brd_edit_state.h` используют билдер
  и тесты; при отказе — `brd_oom_report("limit", "brd_edit.paste.blob",
  total, "paste blob exceeds the document cap")` и `NULL`. Проверка
  `sum_len + pads > BRD_MAX_DOC_BYTES` консервативна: `blob_result_extra`
  добавляет EOL, поэтому валидная вставка не отсекается.
- Платформа: до `malloc`/`memcpy` прочитать `GlobalSize` с guard `>= 2`,
  символы = `size/2 - 1`, отклонить против `BRD_MAX_FILE_SIZE`; копировать
  не больше cap; в цикле конвертации прервать и освободить, как только
  `n > BRD_MAX_FILE_SIZE`. Чистый хелпер `bool win_clip_paste_size_ok(size_t
  chars, size_t bytes)` объявляется в `win_edit_clipboard.h` **безусловно**
  (TU живёт в `bred4_edit_objs` без `WIN_LOG_TEST`; тесты зовут его через
  edit-объекты).

**Тест.** `test_edit_state`: нормальный fits; `total > UINT32_MAX`;
огромный `nseg` с нулевыми сегментами (переполнение `5*nseg` при малой
сумме); `sum_len + pads >` cap; переполнение pad. `test_edit_win32`:
границы `win_clip_paste_size_ok` (256 МиБ проходит, +1 — нет; байты и
символы). Гигабайтных аллокаций нет.

**Риски.** Клипы 256 МиБ–1 ГиБ отклоняются раньше и с внятным логом; API и
формат не меняются.

## Этап B — UI lifecycle (B1–B4)

### B1. Отказ pane 0 оставляет приложение без редактора (P2 №11)

**Сейчас.** `win_main.c:1816-1824`: при `!g_panes[0]` только ERROR-лог,
`g_active_pane = g_panes[0]` (NULL); `win_main_layout.c:24` выходит по
`!g_panes[0]`; `SetFocus(NULL)` (`win_main.c:1979`); файл грузится в невидимую
панель (`panes_set_doc` пропускает NULL, `:156-157`).

**Дизайн.** Маленький чистый модуль `win_panes.{h,c}`:
```c
typedef enum { WIN_PANES_OK, WIN_PANES_PROMOTED, WIN_PANES_NONE }
WinPanesResolve;
WinPanesResolve win_panes_resolve(HWND *panes);
```
`panes[0] == NULL && panes[1]` — swap, `PROMOTED`; оба NULL — `NONE`.
В старте: resolve **до** `win_edit_set_pane_index`; `PROMOTED` — WARN + тост
«Only one editor pane is available.»; `NONE` — TaskDialog с иконкой ошибки,
затем **штатный `app_shutdown`** (лог флашится; класс окна снимет процесс)
и выход 1. `app_shutdown` на этой точке безопасен (аудит проверил порядок:
`win_session_init`/`win_prefs_load` уже прошли, `win_find_destroy` до init —
no-op, toolbar/MRU/drop zero-safe).

**Тест.** Новый `tests/test_panes_win32.c` (`fast;win32`, sources:
`win_panes.c`): оба живы — `OK`; `panes[0] == NULL` — `PROMOTED` и swap;
оба NULL — `NONE`; лишний `panes[1]` — `OK`.

**Риски.** Порядок pane index/DDX после swap; фатальный выход при обоих NULL
меняет поведение при транзиентном OOM (retry не делаем осознанно).

### B2. Синхронный stat на мёртвом UNC вешает UI (P2 №12)

**Сейчас.** `win_main_mru.c:193-201` (`activate_disk_check`) на каждый
`WM_ACTIVATE` (`win_main.c:1518-1522`) зовёт `win_file_stat` →
блокирующий `CreateFileW` (`win_file_io.c:509-512`). MRU уже отказывает
remote-путям через `win_path_media_class` (`:751-776`), activation-путь —
нет.

**Дизайн.** Чистый хелпер `bool win_file_stat_worth_checking(const WCHAR
*path)` в `win_file_io.c/h`: `\\?\UNC\...` и прочие REMOTE — `false`;
`\\?\C:\...` (extended-length локальный) — `true`, для этого снять
`\\?\`-префикс до классификации (кроме `UNC`); иначе — по
`win_path_media_class`. `activate_disk_check` начинает с этой проверки.

**Тест.** `test_mru_win32`: `\\server\share\a.txt` — false;
`\\?\UNC\server\share\a.txt` — false; `\\?\C:\a.txt` — true;
`C:\a.txt` — true; относительный — true.

**Риски.** Сетевые файлы больше не авто-детектят внешние изменения на
активации; ручной Reload и открытие работают. Записать в PLAN/README при
обновлении доков.

### B3. Захват мыши переживает смену wrap во время drag (P2 №13)

**Сейчас.** `win_edit_input.c:952-958`: `edit_mouse_up` выходит по
`!brd_edit_drag_active` и не отпускает capture; `win_edit_ctl.c:186-188`:
`win_edit_set_wrap` вызывает `brd_edit_drag_end` **только при включении
wrap**, `ReleaseCapture` не делает; `WM_CAPTURECHANGED`
(`win_edit_input.c:1325-1329`) не приходит — capture не терялся.

**Дизайн.** Общие (не static) аксессоры `win_edit_capture_set(HWND)` /
`win_edit_capture_release(HWND)` в `win_edit_input.c` — единственное место
`SetCapture`/`ReleaseCapture`, плюс логический владелец `g_capture_owner` для
headless; объявления — в `win_edit.h` рядом с `win_edit_debug_focus` (файл
уже включают и `win_edit_input.c`, и `win_edit_ctl.c`). `win_edit_capture_release`
снимает capture только при `GetCapture() == hwnd` (в headless — при
`g_capture_owner == hwnd`). `edit_mouse_up`: `drag_end` при активном drag,
затем `win_edit_capture_release(st->self)` независимо от core-флага.
`win_edit_set_wrap`: release **только в ветке, где реально вызван
`brd_edit_drag_end`** (включение wrap), а не при выключении. Безусловный шов
`HWND win_edit_debug_capture_owner(void)` по образцу `win_edit_debug_focus`
(`win_edit.h:354`).

**Тест.** `test_edit_win32`: `WrapToggleDuringDragReleasesCapture` — drag,
`win_edit_set_wrap(on)` → `win_edit_debug_capture_owner() == NULL`;
`WrapOffKeepsDrag` (on→off не завершает drag и не снимает capture, owner
остаётся панелью); обычный mouse-up снимает capture; mouse-up без drag не
трогает capture другой панели (owner до/после равен исходному).

**Риски.** Порядок «drag_end → release», иначе `WM_CAPTURECHANGED` повторно
завершит drag.

### B4. Alt+F4 на find-попапе оставляет мёртвый виджет (P2 №14)

**Сейчас.** `win_find.c:1027-1170`: в `find_proc` нет `WM_CLOSE`,
`WM_SYSCOMMAND`, `WM_NCDESTROY`; `DefWindowProc` уничтожает HWND, но
`F.self`/`F.combo_*` висят, `F.inited`/`F.open` остаются; следующий Ctrl+F
пишет в мёртвые HWND, Esc потребляется (`win_find_open` `:1419-1467`,
`win_find_destroy` `:1342-1351`).

**Дизайн.** Файл-статики `g_parent`/`g_inst` при успешном init. `find_proc`:
`WM_CLOSE` → `win_find_close()` (он зовёт `remember_find`, пока контролы
живы), `return 0`; `WM_SYSCOMMAND` с `(wp & 0xFFF0) == SC_CLOSE` — то же;
`WM_NCDESTROY` — **без** `remember_find` (дочерние контролы уже
уничтожены, текст не прочитать), `win_edit_set_find_open(F.pane, false)`,
отменить count-таймер, удалить `F.font` (guard по NULL), обнулить хендлы и
`F.inited/F.open`, затем `DefWindowProc`. `win_find_open`: если `!F.inited`
— при `g_parent && g_inst` вызвать `win_find_init(g_parent, g_inst)`,
иначе тихий выход; после init продолжить открытие. `win_find_destroy`
чистит статики.

**Тест.** `test_find_win32`: `WmCloseHidesAndReopens` — `WM_CLOSE`,
`!win_find_is_open()`, окно живо, повторный `win_find_open` показывает;
`SysCommandClose` — `SC_CLOSE`; `ExternalDestroyRecreates` — `DestroyWindow`
попапа, следующий open создаёт живой виджет; шов
`HWND win_find_debug_popup(void)`.

**Риски.** Двойное удаление шрифта — guard; abnormal destroy (не через
`WM_CLOSE`) теряет набранный запрос, потому что историю пишет только
`win_find_close` при живых контролах — принято.

## Этап C — печать и рендер (C1–C4)

### C1. Отказ D3D-resize оставляет target без bitmap (P2 №10)

**Сейчас.** `win_d2d_wrap.cpp:1415-1435`: старый target отпускается, затем
`ResizeBuffers`; при ошибке — `return` без rebind; `d3d_bind_target`
(`:1143-1157`) при отказе тоже оставляет `target_bitmap == NULL`.
`d2d_resize` (`win_edit_renderer_d2d.c:2413-2432`) освобождает ресурсы только
для recreate-класса HRESULT; `d2d_draw` (`:1928`) пересоздаёт только при
`!r->rt`; пересоздание идёт через `brd_d2d_create_target` с `GetClientRect`
(`:1396-1400`), минуя кламп resize-пути.

**Дизайн.** При создании device сохранить выбранный feature level и лимит
стороны в самом target (`BrdRenderTarget.max_dim`): 9.1 → 2048, 9.2/9.3 →
4096, 10.0/10.1 → 8192, 11.x → 16384 px (`win_d2d_wrap.cpp:1162-1167`
перечисляет FL 9.1–11.1, выбор хранится в локальной `got`). Клампить размер
в **обоих** путях — `brd_d2d_create_target` и `brd_d2d_target_resize`;
добавить аксессор `void brd_d2d_target_size(const BrdRenderTarget *rt,
UINT *out_w, UINT *out_h)`, чтобы `create_device_resources`
(`win_edit_renderer_d2d.c:1396-1400`) и `d2d_resize` записывали эффективный
размер в `r->width/height` (bitmap и отрисовка — по клампу).
`d2d_resize` при **любом** `FAILED(hr)` идёт путём recreate-класса:
`release_device_resources(r)` + `InvalidateRect`, WARN один раз на пару
hr/размер. Швы под `BRED4_RENDER_DIAGNOSTICS`:
`void brd_d2d_test_fail_next_resize(HRESULT hr)` и
`bool brd_d2d_debug_target_alive(void)`.

**Тест.** Новый ctest-прогон `test_render_d3d_win32` — тот же
`test_render_win32` с `ENVIRONMENT "BRED4_RENDERER=d3d"`; кейс skip, если
созданный target не D3D. Инжектировать `E_OUTOFMEMORY` на resize → paint →
`target_alive()`, размер равен клампу/окну. В обычном наборе (HWND-путь)
кейс пропускается.

**Риски.** На FL9.x окно шире лимита рендерится только в пределах клампа;
лог один раз, без цикла пересоздания.

### C2. Чужой `WM_APP_PRINT_DONE` в переиспользованном HWND (P2 №15)

**Сейчас.** `win_print_gdi_window.c:328-334`: worker постит результат без
токена; `:898-900` берёт `s` из `DWLP_USER` нового окна и зовёт
`job_finished` — новое окно может закрыться или показать чужой тост.
`WM_APP_PRINT_PROGRESS` (`:890-896`) так же беz токена.

**Дизайн.** `uint32_t gen` в `PrintSession`, выдаётся при создании из
процессного `InterlockedIncrement`; **оба** сообщения несут
`LPARAM (s->gen)`. Обработчики: `if (s && win_print_gdi_msg_matches(s->gen,
lp))` — обработать, иначе WARN `print: gdi: stale done/progress (gen %u,
want %u)`; при `s == NULL` — отдельная ветка `print: gdi: stale done/progress
(no session)` без разыменования. Хелпер `bool
win_print_gdi_msg_matches(uint32_t session_gen, LPARAM msg_gen)` (равенство
и `msg_gen != 0`) — в `win_print_gdi_handoff.{h,c}`.

**Тест.** `test_print_gdi_win32` (`Handoff`): совпадение true; меньше/больше
и 0 — false; обе категории сообщений используют один матчер.

**Риски.** uninitialized gen невозможен (выдаётся при create); 32-битный
счётчик с запасом.

### C3. GDI-shutdown не ждёт осиротевший worker (P2 №16)

**Сейчас.** `win_print_gdi_window.c:781-804` (`session_teardown`): ждёт 2 с,
затем handoff; при `WORKER_FREE` сессию освобождает worker. `:1146-1164`:
после handoff `g_sess == NULL`, abort/shutdown сразу возвращаются; контракт
«bounded, 5 s» (`win_print.h:78-80`) не выполняется; при этом `:1045-1049`
разрешает новую сессию, пока старый worker жив.

**Дизайн.** В handoff-модуле — список orphan'ов (8 слотов):
`bool win_print_gdi_orphan_track(HANDLE thread)` (`DuplicateHandle`,
добавляет; при полном списке — `false` и WARN), `void
win_print_gdi_orphan_prune(void)` (закрывает уже сигнальные хендлы и
уплотняет слоты), `size_t win_print_gdi_orphan_count(void)` (после prune —
только живые), `void win_print_gdi_orphan_wait_all(DWORD ms)` (снять все
слоты, `WaitForMultipleObjects`, закрыть все хендлы; при таймауте — WARN).
В `session_teardown` после неудачного `worker_finish(2000)` и **до**
`win_print_gdi_handoff_ui` (сессия ещё наша) — `orphan_track(s->job_thread)`;
при `false` — WARN. `win_print_gdi_show` зовёт `orphan_prune()` и отказывает
с тостом, только если после prune `orphan_count() == 8`. `win_print_gdi_shutdown` —
`orphan_wait_all(5000)`; cancel через сессию после handoff не трогаем (гонка
с освобождением), выход процесса оборвёт задание.

**Тест.** `test_print_gdi_win32` (`Handoff`): два dummy `_beginthreadex`-потока
— track обоих, `wait_all(1000)` даёт 0, слоты пусты; спящий дольше бюджета —
ненулевой результат и WARN; завершившийся поток — `prune()` уменьшает
`count`; `track` сверх лимита — false и счётчик не растёт.

**Риски.** Shutdown может блокироваться до 5 с на зависшем принтере;
дубликаты хендлов закрываются на всех путях.

### C4. UI-поток ждёт pool весь блокирующий `Close` (P2 №17)

**Сейчас.** `win_print.cpp:625`: `build_and_publish` на UI берёт
`std::lock_guard<std::mutex> work(ctx->work_mutex)`; `make_page`
(`:1260-1275`) держит тот же mutex вокруг `brd_print_machine_paint_page`, а
`brd_print_job_close` (`win_d2d_print.cpp:681-685`) держит `m->lock` весь
`Close` (0.6–10 с). Политика «UI never waits» заявлена для
`InvalidatePreview` (`win_print.cpp:177-181`), но не для relayout.

**Дизайн.** Одна неблокирующая попытка, без sleep и без
`timed_mutex`/`adopt_lock`:
```cpp
std::unique_lock<std::mutex> work(ctx->work_mutex, std::try_to_lock);
if (!work.owns_lock()) {
    win_log(WIN_LOG_WARN, "print: ui relayout skipped: the job holds the pool");
    return NULL;
}
```
`NULL` — уже штатный «failed round» (как при 30-с таймауте), но без
UI-фриза. Уточнение путей: UI-поток зовёт `ensure_layout` только на
стартовом `win_print_show` (`win_print.cpp:2041`) и в direct-печати
(`:2285`); на старте pool-worker'а ещё нет, а при отказе
`win_print_show` штатно завершается сообщением «Print layout failed», не
оставляя зависшее окно. Смена полей/стилей идёт через
`publish_style`/`invalidate_preview` (`:1623-1628`) и `work_mutex` не берёт.
Очередь Paginate/MakePage при занятом мьютексе получает `NULL` → `E_FAIL`,
опубликованный layout остаётся прежним. WARN rate-limit'ится (не чаще раза
в секунду), чтобы не спамить при серии пропусков. Остальные `lock_guard` на
`work_mutex` (`:1095`, `:1260`) не меняются — тип остаётся `std::mutex`.

**Тест.** Автоматического нет: `bred4_print_fe_objs` (WinRT-сессия) не
линкуется ни в один тест, а выносить мьютекс-политику в отдельный C-модуль
ради одного `try_lock` — лишняя абстракция. Проверка: WARN-строка в
`bred4_dbg.log` в VM-сценарии «смена полей во время активного `Close`»
(по разрешению автора), плюс код-ревью. Оговорка зафиксирована в
инвариантах.

**Риски.** `E_FAIL` от Paginate при долгом `Close` вместо фриза — осознанно;
бюджет/повтор можно добавить после VM-прогона.

## Не входит

- P3-таблица аудита 14.12 — backlog без GitHub issues (решение 18.12).
- `size_t`/смена формата blob и API `brd_edit_paste_bytes` — отклонено.
- Новые фичи, локализация, физические принтеры.

## CMake

- Новый таргет `tests/test_panes_win32.c` (`fast;win32`, source `win_panes.c`).
- `win_dlg_settings_flow.c` добавляется в sources `test_prefs_win32`.
- Новая ctest-запись `test_render_d3d_win32` — тот же `test_render_win32` с
  `ENVIRONMENT "BRED4_RENDERER=d3d"` (`fast;win32`, skip не-D3D).
- `win_panes.c` — в sources `bred4`; `win_dlg_settings_flow.c` — в `bred4` и
  `test_prefs_win32`.
- `test_print_ui_lock` не создаётся (см. C4).

## Проверка по завершении

1. После A, B, C — `build.bat Debug` + `test.bat fast`.
2. `test.bat full` + `gate.bat` (Debug; Release — по отдельному указанию).
3. `build.bat DebugAsan` + `test.bat full Asan` — C2–C4 трогают потоки/COM.
4. `test_render_d3d_win32` входит в `fast`; на машине без D3D кейс skip.
5. Headless GDI `--out` смоук — после плана, по разрешению автора.
6. Доки: `docs/PLAN.md` (дата статуса, строка P2), `docs/REQUIREMENTS.md`
   (T16/T18/T19 — только фактическое состояние), memo-лог.
