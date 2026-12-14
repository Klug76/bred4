# План: мульти-файловый DnD в win32 (2026-12-15)

Вход: `docs/notes/drag-and-drop-ux-spec.md` (ответ внешнего — остаётся входом,
финальные решения ниже), решения автора 2026-12-15, `docs/PLAN.md:1333`
(старый backlog «берём первый файл»), `docs/REQUIREMENTS.md:16` (О6: один файл =
один процесс), `docs/ARCHITECTURE.md` §2.1 и `docs/PLAN.md` M5.6 (инвариант
«не будить HDD»), код: `win_main.c:1284-1294` (`WM_DROPFILES`), `:1828-1830`
(`DragAcceptFiles`), `:1750` (`InitCommonControlsEx`), `win_edit_input.c:1127`
(форвард панелей), `win_recovery_spawn.c` (`CreateProcessW`), `win_main.c:511,
1840` (`activate_existing`), `win_main_mru.c:193` + `win_session.c:497`
(активационная политика диска), `win_mru.c` (MRU: mutex `Local\Bred4Mru`,
merge, cap 16), `win_main_save.c:200` (touch на save), `win_path_canonical`
(`win_file_io.c:706`, `CreateFileW`).

## Решения автора (2026-12-15)

- **N=1, другой файл** — как сейчас: замена текущего документа,
  `prompt_save_changes` при dirty.
- **N=1, тот же файл** — алерт вместо silent no-op (silence выглядит глюком):
  clean → «This file is already open.» [Reload] [Keep Current]; dirty → «This
  file is already open with unsaved changes.» [Reload and Discard] [Keep
  Current]; default Keep Current. Кнопки Save нет: Save+Reload — нулевой
  выигрыш и сброс undo (позиция аудита спеки). mac-паритет (Save/Cancel/
  Don't Save) — альтернатива, если понадобится буквально.
- **N≥2** — все выбранные файлы в новых окнах, текущий документ не трогаем;
  пустое безымянное окно (NoName, не dirty, пусто) забирает первый файл.
- **N≥2, среди выбранных файл текущего окна** — дубль не спавним; к текущему
  окну применяем тот же алерт (если файл остался выбранным после диалога),
  batch продолжается.
- **N≥4** — диалог-список до открытия: все отмечены (до лимита), Open (N) /
  Select all ↔ Clear all / Cancel; 16+ — предупреждение в диалоге; папки
  серые.
- **Лимит 32** — больше 32 отметить нельзя; при N>32 первые 32 подходящих
  отмечены, остальные сняты, в диалоге пояснение. Hard-refuse нет.
- **MRU** — все открытые файлы: родитель штампует выбранный список одним
  сохранением в обратном порядке (первый наверху), дети на старте молчат;
  save в окне поднимает файл (существующий `mru_touch_current`). Same-file
  drop Recent не бампает (ни Keep, ни Reload).
- **CLI/иконка (multi-path)** — отдельный этап, вне плана.
- **Спека** остаётся входом; расхождения (checkbox list vs simple confirm,
  cap 32 vs «никогда не отказывать», 4+ vs 1–5) — действуют решения выше.

## Правила

| Ситуация | Поведение |
|---|---|
| 1 другой файл | open в текущее окно; dirty-промпт; MRU touch как сейчас |
| 1 тот же файл | алерт (clean/dirty); Reload → `doc_reload_preserve_view`; Keep → ничего; MRU не трогаем |
| 2–3 файла | все в новые окна; текущее окно не трогаем (пустое NoName забирает первый); MRU: все opened, первый наверху |
| ≥4 файла | диалог-список → тот же execute; 16+ предупреждение; >32 — cap |
| тот же файл в batch | не спавним; алерт к текущему окну (после диалога, если выбран); остальные — окна |
| уже открыт в другом окне | ребёнок `activate_existing` → фокус, без дубля; MRU не бампается |
| папки | в диалоге серые без чекбокса (stat только при N≥4); при N≤3 — как сегодня (ошибка открытия) |
| ошибка spawn | toast + лог; остальные окна живут |

## Механика

1. **Приём.** `WM_DROPFILES`: `count = DragQueryFileW(hdrop, 0xFFFFFFFF, NULL,
   0)`; если count > `WIN_DROP_COLLECT_MAX` (512) — сообщение, `DragFinish`,
   ничего не открываем. Иначе копируем до count путей (MAX_PATH; длинные/
   пустые — лог), `DragFinish` **сразу**, heap `WinDropPayload` →
   `PostMessageW(g_main, WM_APP_DROP, 0, (LPARAM)p)`; модалки/открытие — только
   в posted-обработчике (не держим drag-loop Explorer'а).
2. **Политика** (`win_drop_policy.c/h`, pure): дедуп лексический
   case-insensitive, отбрасывание пустых, `eligible` (папки — когда stat уже
   сделан), режим (`ALERT`/`DIRECT`/`DIALOG`), дефолтная маска (все, до 32),
   первый выбранный, порядок stamping. Окна/файлы не трогает.
3. **Same-file identity.** Лексическое сравнение с `g_session.meta.path`;
   `win_path_canonical` (`CreateFileW`) — только при несовпадении: паттерн
   M5.6/`activate_existing`. Hardlink не разворачивается — известное
   ограничение (как `activate_existing`).
4. **Диалог** (`win_dlg_drop.c/h`, `IDD_DROP_LIST` в `res/bred4.rc`, ids в
   `res/dlg_ids.h`): `ListView` `LVS_REPORT|LVS_SINGLESEL|LVS_EX_CHECKBOXES`;
   `ICC_LISTVIEW_CLASSES` в `InitCommonControlsEx` (`win_main.c:1750`); строки
   имя + папка, полный путь в описании; UIA: имя списка, Toggle на строке;
   фокус в списке, Space, Enter=Open, Esc=Cancel, Ctrl+A; «Open (N)» disabled
   при 0; 16+ предупреждение; >32 — запрет 33-й галочки + пояснение. Stat
   папок — только здесь (N≥4), пути — только упавшие (класс 2 §2.1). Тёмная
   тема через dmlib/`win_dark_theme_window`; проверка в VM, fallback
   owner-draw (потеря UIA toggle) — только если чекбоксы нечитаемы.
5. **Same-file алерт** — `dlg_buttons` (TaskDialog, dark), owner `g_main`,
   `win_modal_enter/leave`; default Keep Current; без stat до выбора. Reload →
   `doc_reload_preserve_view((int)g_session.meta.encoding)`; ошибка — штатный
   тост `doc_load_enc_err`. MRU не трогаем.
6. **Исполнение.** Если текущее окно пустое безымянное — первый файл через
   `doc_open_with_recovery` в него (сначала parent-стамп остальных, чтобы
   первый оказался наверху). Иначе все — `CreateProcessW` с командной строкой
   `"<exe>" "<path>"`, `SW_SHOWNOACTIVATE`, `bInheritHandles=FALSE`, env
   `BRED4_OPEN_NO_MRU=1` (ставить/снимать вокруг цикла, как recovery), close
   handles; failure → toast + лог. Порядок: алерт текущего файла → стамп MRU →
   открытие/спавн.
7. **Child.** Рядом с `win_recovery_child_file`: читать/снимать
   `BRED4_OPEN_NO_MRU`; подавлять только `mru_touch_current()` на старте
   (`win_main.c:1895`). Save/Save As продолжают бампать
   (`win_main_save.c:200`).
8. **MRU stamping.** `mru_ensure_loaded` + `win_mru_touch` (encoding AUTO,
   lang NULL, view NULL — сохраняет view существующих записей) для каждого
   выбранного, кроме текущего файла; один `win_mru_save`. Network/removable
   отсекаются существующей политикой `win_mru_touch` (может дать
   forget-save — как сейчас).

## FS/HDD (§2.1, M5.6)

| Доступ | Когда | Класс |
|---|---|---|
| HDROP / DragQueryFile | приём | нет I/O |
| lexical | identity, дедуп, MRU | нет I/O |
| canonical (`CreateFileW`) | только lexical-mismatch для текущего документа/упавшего пути | 1/2 |
| stat папок | только диалог N≥4, только упавшие пути | 2 |
| reload | только явная кнопка Reload | 1/2 |
| spawn/open | дети читают свои пути | 2 |
| MRU touch | lexical + media class (drive type), без открытия файла | 3 |
| `activate_existing` | заголовки; lexical-first, canonical только для своего пути | 1/2 |

Никаких таймеров, фоновых сканов, recovery-записей не добавляется. Same-file
алерт не делает ни stat, ни open — в отличие от сегодняшнего drop, который
перечитывает файл всегда. `tests/check_fs_policy.cmake`: если новый executor
начнёт звать stat/canonical — добавить owner; политика остаётся чистой.

## Тесты и приёмка

- `win_drop_policy` pure + `tests/test_win_drop_win32.c` (по образцу
  `test_cli_win32.c`): порог 1/3/4, дубли (регистр), cap 32 (маска), папки
  (eligible), первый выбранный, same-file lexical, blank-window, порядок
  stamping; CMake-списки.
- `test_hermetic`: pure-модуль без окон/настроек/фокуса.
- Живая приёмка (VM, изолированный `BRED4_SETTINGS_DIR`): drop 1/2/3/4/10/33,
  папка в наборе и только папки, дубли, same-file clean/dirty (обе кнопки),
  batch с текущим файлом, уже открыт в другом окне (фокус, без дубля), MRU
  (все в списке, первый наверху, дети молчат на старте, same-file не
  бампает), тёмная/светлая тема, DPI, клавиатура/UIA, Process Monitor: нет
  доступа к упавшим файлам до подтверждения диалога; same-file алерт без
  доступа до Reload; спящий HDD не будится.
- Гейт: `build.bat Debug`, `test.bat fast`; конец этапа — `gate.bat`;
  Release — по указанию.

## Риски

- ListView checkboxes в тёмной теме; fallback owner-draw теряет UIA toggle.
- 32-cap: Select all отмечает 32; 33-я галочка отклоняется с пояснением;
  тест на границу.
- Spawn burst: N процессов, каждый recovery-scan на старте; MRU-шторма нет;
  mutex MRU берётся один раз.
- Окна детей: сохранённый placement → стопкой; каскад — не этот этап;
  `SW_SHOWNOACTIVATE`, фокус остаётся в текущем окне.
- Blank-window: детект `!path && !dirty && пусто`; пустое, но с текстом
  (dirty) — не забирает.
- PostMessage payload: освобождение на всех ветках, включая shutdown; второй
  drop до обработки — очередь (или отказ, если печатается/модалка).
- Алерт без Save отличается от mac; при необходимости добавить третий button.
- Hardlink identity, MAX_PATH, сетевые пути — как сейчас, backlog.
- Папки при N≤3 не фильтруются: ребёнок/текущее окно получат штатную ошибку
  открытия.

## Не входит

CLI multi-path / drop на иконку, mac-изменения, tabs, >MAX_PATH,
hardlink/symlink identity, toast с кнопкой действия, drag-out, drop текста.
