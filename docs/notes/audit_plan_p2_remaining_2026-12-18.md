# Аудит плана: остаточные P2 Win32 — 2026-12-18

**Вход:** `docs/notes/plan_p2_remaining_2026-12-18.md` (ред. 1).
**Метод:** независимый статический аудит по коду HEAD `55cc8187`, без сборки и
запуска. **Вердикт:** REJECT (ред. 1); правки внесены в ред. 2 плана.
**Дельта (ред. 2 → ред. 3):** APPROVE-WITH-CHANGES; P1 нет, шесть P2 —
существующие ветки `WM_COMMAND`, актуальный снапшот для отката, read-only
`settings.ini` вместо каталога в тесте, таблица FL, проброс эффективного
размера target, prune завершившихся orphan'ов; правки — в ред. 3 плана.

## P1 — блокеры

1. **A1: тест диалога не собирается.** `test_prefs_win32` линкует
   `win_dlg_settings.c`, но не ресурсы: `IDD_SETTINGS` есть только в
   `res/bred4.rc`, а он подключён лишь к `bred4.exe` (`CMakeLists.txt:831`);
   шаблон использует `SysTabControl32`, `InitCommonControlsEx` зовётся только
   в `win_main.c:1769`, `comctl32` к тесту не линкуется. Плюс
   `settings_proc` делает `SetFocus` (`win_dlg_settings.c:538`).
   **Требование:** не создавать диалог в тесте; вынести решение Apply/OK в
   чистый модуль и тестировать его.
2. **A1: `MessageBoxW` на ошибке заблокирует тест** и покажет модальное окно.
   **Требование:** ошибку показывает только диалог; тестируется чистое
   решение (SAVE_FAILED), без окна.
3. **B3/C1: швы под `WIN_LOG_TEST` в TU, которые его не компилируют.**
   `win_edit_input.c` и `win_d2d_wrap.cpp` живут в `bred4_edit_objs` /
   `bred4_render_diag_objs` без этого define — символы не слинкуются.
   **Требование:** безусловный debug-аксессор по образцу
   `win_edit_debug_focus`; render-швы — под `BRED4_RENDER_DIAGNOSTICS`.

## P2 — существенное

4. **A1: частичное применение при отказе записи.** `win_prefs_set` пишет
   `g_current` до сохранения (`win_prefs.c:1092-1094`), `settings_apply`
   применяет UI независимо от результата (`win_main.c:941-974`); Cancel не
   откатывает, выход может досохранить через `win_prefs_flush`.
   **Требование:** откат памяти (`win_prefs_restore`) и ранний выход без
   UI-мутаций.
5. **A1: противоречивые возвраты `settings_apply_pressed`** (TRUE при ошибке
   и «IDOK только при ok»). **Требование:** enum-действие, не bool.
6. **A3: предикат не учитывает 4-байтный заголовок и `5*nseg`.**
   Многострочный клип с пустыми сегментами переполняет `5*nseg` при малой
   сумме. **Требование:** `total = 4 + 5*nseg + pads + sum_len` в `uint64_t`,
   тест с огромным `nseg`.
7. **B3: release при wrap on→off оставит drag без capture.**
   `win_edit_set_wrap` завершает drag только при включении wrap
   (`win_edit_ctl.c:186-188`). **Требование:** release только в ветке, где
   реально вызван `brd_edit_drag_end`; тест on→off.
8. **B4: ленивый re-init без guard.** Если стартовый init не удался,
   `g_parent/g_inst` нули. **Требование:** guard и явное поведение.
9. **C1: кламп 16384 неверен для FL9–10 и применён не везде.** Устройство
   перебирает FL 9.1–11.1 (`win_d2d_wrap.cpp:1162-1167`) и не хранит уровень;
   путь пересоздания идёт через `brd_d2d_create_target` с `GetClientRect`,
   минуя кламп в `brd_d2d_target_resize`. **Требование:** хранить лимит
   устройства и клампить оба пути, возвращать эффективный размер.
10. **C1: тест пойдёт не по D3D.** `BRED4_EXPECT_D3D` только проверяет выбор
    backend в одном кейсе; весь набор идёт по D3D лишь при
    `BRED4_RENDERER=d3d`. **Требование:** отдельная ctest-запись с
    `BRED4_RENDERER=d3d` и skip, если target не D3D.
11. **C3: одного слота orphan мало.** После handoff `g_sess == NULL`, новое
    окно печати разрешено; замена слота теряет прежний worker.
    **Требование:** список orphan'ов (bounded) и ожидание всех, либо запрет
    новой сессии при живом orphan.

## P3 — мелочи

- A1: ссылки `settings_apply_cb` — `win_main.c:981-988`, `settings_apply` —
  `:927-975` (`win_prefs_set` `:941`), `settings_flow` — `:990-1011`.
- A1: `settings_collect` падает только на NULL `values`
  (`win_dlg_settings.c:281-283`) — ветку не изобретать.
- A2: `C:\` теряет папку, `C:foo.txt` даёт невалидное имя; развести
  «папка/имя» и покрыть тестами; утверждение про legacy-диалог не проверено.
- A2/C1: ссылка `win_d2d_wrap.cpp:1415-1435`.
- B1: путь `NONE` — через `app_shutdown`/cleanup, не голый `DestroyWindow`.
- B2: `\\?\C:\...` лексически классифицируется REMOTE; различать
  `\\?\UNC\` и `\\?\X:`.
- B4: на `WM_NCDESTROY` сохранить историю (`remember_find`) и сбросить
  find-open панели.
- C2: `WM_APP_PRINT_PROGRESS` тоже без токена — проверять generation.
- C3: описать отказ `orphan_track` и лог «нет слота»; тест без
  `GetProcessHandleCount`.
- C4: `adopt_lock`/`timed_mutex`, `extern "C"`, все `lock_guard` на
  `work_mutex`, без `Sleep` на UI.
- CMake: новые таргеты `test_panes_win32` и (если останется) `test_print_ui_lock`
  перечислить в плане.
- A3: проверять `GlobalSize` до копии; в ядре отсекать `sum_len + pads >
  BRD_MAX_DOC_BYTES`, а не только 4 ГиБ.
