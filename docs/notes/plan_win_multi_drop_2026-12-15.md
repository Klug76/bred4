# План: мульти-файловый DnD в win32 (2026-12-15, ред. 2 после аудита)

Вход: `docs/notes/drag-and-drop-ux-spec.md` (ответ внешнего — вход, не власть),
`docs/notes/audit_plan_win_multi_drop_2026-12-15.md` (must-fix учтены),
решения автора 2026-12-15, `docs/PLAN.md:1333`, `docs/REQUIREMENTS.md:16` (О6:
один файл = один процесс), `docs/ARCHITECTURE.md` §2.1 и `docs/PLAN.md` M5.6
(«не будить HDD»), код: `win_main.c:1284-1294`, `:1749-1752`, `:1828-1830`,
`:1846-1848`, `:1894-1895`, `:1936-1948`, `win_edit_input.c:1127`,
`win_recovery_spawn.c:47-82`, `win_main.c:511-522`, `win_main_mru.c:193-207`,
`win_session.c:497-522`, `win_mru.c` (mutex `Local\Bred4Mru`, merge, cap 16),
`win_main_save.c:200-202`, `win_file_io.c:706-768`, `win_session.h:101,110,130,
133`.

## Решения автора (2026-12-15)

- **N=1, другой файл** — как сейчас: `mru_capture_view` → `prompt_save_changes`
  → `doc_open_with_recovery` → `mru_touch_current`. Папка отсеивается до
  промпта (см. ниже), чтобы не «сохранить, а потом не открыть».
- **N=1, тот же файл** — алерт вместо silent no-op. Один `win_file_stat`
  текущего документа (class 1, он «горячий»; активация всё равно его делает):
  - без изменений: info «This file is already open.» [OK] (dirty — «…with
    unsaved changes.», «Your edits are kept.»);
  - изменён: clean «This file has changed on disk.» [Reload] [Keep Current];
    dirty «…and has unsaved changes.» [Reload and Discard] [Keep Current],
    default Keep Current; на Keep — `win_session_note_disk_notice`, чтобы
    закрытие алерта не вызвало второй диалог через `activate_disk_check`;
    на Reload — `doc_reload_preserve_view`. MRU не трогаем.
- **N≥2** — все выбранные файлы в новых окнах, текущий документ не трогаем;
  пустое безымянное окно (`!path && !dirty && !win_session_has_text`) забирает
  первый файл. Исключение из «не трогаем» — same-file алерт для текущего файла.
- **N≥4 (eligible)** — диалог-список до открытия: все отмечены (до лимита),
  Open (N) / Select all ↔ Clear all / Cancel; 16+ — предупреждение; папки
  серые и неотмечаемые.
- **Лимит 32** — отметить больше нельзя; при eligible>32 первые 32 отмечены,
  кнопка массового выбора называется «Select First 32». Hard-refuse нет.
- **Папки** — классифицируются для всех N (см. §3), исключаются из
  спавна/MRU; пропущенные — тост со счётчиком; если файлов не осталось —
  тост, ничего не открываем. Прежнее «как сегодня, ошибка открытия» отменено
  (аудит M4/m8: папка попадала в MRU, а save-промпт был лишним).
- **MRU** — все открытые файлы на fixed/ramdisk: родитель штампует выбранные
  пути одним сохранением в обратном порядке (первый наверху); текущий файл не
  штампуется; дети на старте молчат; save в окне поднимает файл (существующий
  `mru_touch_current`). Файл, уже открытый в другом окне, штампуется (его
  явно перетащили; «не бампать» из v1 нереализуемо без немодифицирующего
  скана — аудит M3).
- **CLI/иконка (multi-path)** — отдельный этап, вне плана.
- **Спека** остаётся входом; расхождения: (а) same-file clean — алерт, не
  no-op; (б) алерт учитывает состояние диска (без изменений — только OK);
  (в) checkbox list вместо simple confirm; (г) cap 32 вместо «никогда не
  отказывать»; (д) диалог с 4+, не с 6+.

## Правила

| Ситуация | Поведение |
|---|---|
| 1 другой файл | open в текущее окно; dirty-промпт; MRU touch; папка → тост |
| 1 тот же файл | алерт по состоянию диска (см. решения); MRU не трогаем |
| 2–3 файла | все в новые окна; текущее окно не трогаем (пустое NoName забирает первый); MRU: все opened, первый наверху |
| ≥4 файла | диалог-список → execute; 16+ предупреждение; >32 — cap; все папки → тост без диалога |
| тот же файл в batch | не спавним, не штампуем; алерт к текущему окну после диалога (если выбран); остальные — окна |
| уже открыт в другом окне | для спавнутых файлов ребёнок `activate_existing` → фокус/flash, без дубля; MRU штампуется. N=1 и первый файл пустого окна — как сейчас (дубль возможен, backlog) |
| папки | серые без чекбокса; не спавнятся, не штампуются; при N≤3 — тост |
| ошибка spawn | toast + лог; остальные окна живут |

## Механика

1. **Приём.** `WM_DROPFILES`: если `g_drop_busy || g_dlg_depth > 0` —
   `DragFinish` + тост «Finish the current dialog first», выход (mac-паритет;
   печать не блокирует — см. §10). `count = DragQueryFileW(hdrop,
   0xFFFFFFFF, NULL, 0)`; `count > 512` → сообщение, `DragFinish`, выход.
   Для каждого i — length-query: `need = DragQueryFileW(h, i, NULL, 0)`;
   `need == 0 || need >= MAX_PATH` → лог и пропуск (без обрезки); иначе
   `DragQueryFileW(h, i, path, need + 1)`. `DragFinish` **сразу**. Heap
   `WinDropPayload` → `g_drop_pending` → `g_drop_busy = true` →
   `PostMessageW(g_main, WM_APP_DROP, 0, (LPARAM)p)`. Posted-обработчик
   забирает payload, владеет им до конца (включая модалку) и освобождает;
   `g_drop_busy = false`. `win_drop_shutdown()` в `app_shutdown` освобождает
   `g_drop_pending` (posted-сообщение к уничтоженному окну отбрасывается).
2. **Политика** (`win_drop_policy.c/h`, pure): на входе уже нормализованные
   `win_path_lexical` строки; сравнение — `CompareStringOrdinal(…, TRUE)`, не
   `_wcsicmp`; без `win_file_io`/окон/настроек. Дедуп (case-insensitive),
   `eligible`, режим DIRECT (1..3) / DIALOG (≥4), дефолтная маска (первые
   min(32, eligible)), порядок штамповки (обратный).
3. **Классификация** (executor, `win_main_drop.c`): `win_path_lexical`; media
   class (`win_path_media_class` — mount manager, не сеть/медиа); папка —
   только для fixed/ramdisk через новый `win_path_is_directory`
   (`win_file_io.c`, `GetFileAttributesW`); remote/removable не статятся:
   считаются файлами, ошибку даст ребёнок (как сегодня). Папки исключаются;
   счётчик пропущенных — тост.
4. **Identity.** Сравнение листа с текущим файлом (`CompareStringOrdinal`,
   без регистра); canonical (`win_path_canonical`, `CreateFileW`) — только
   если лист совпал. N=1 — один canonical допустим; N=2–3 — prefilter
   ограничивает; N≥4 — только после диалога и только по отмеченным строкам.
   Symlink/junction разворачиваются canonical; hardlink — нет (backlog).
5. **Диалог** (`win_dlg_drop.c/h`, `IDD_DROP_LIST` 2190, ids с 2191,
   `res/bred4.rc`): `ListView` `LVS_REPORT|LVS_SINGLESEL|LVS_EX_CHECKBOXES|
   LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER`; колонки Name/Folder; папки —
   `INDEXTOSTATEIMAGEMASK(0)` + `LVN_ITEMCHANGING`-veto + серый текст через
   `NM_CUSTOMDRAW`; 32-cap — veto на 33-й, bulk-цикл проверяет лимит сам;
   `LVN_ITEMCHANGED` — «Open (N)»/disabled; `LVN_KEYDOWN` — Ctrl+A; Space
   нативный; Enter=Open, Esc=Cancel; фокус в списке; имя списка для UIA;
   per-item description нет — различает колонка Folder (+infotip). Обёртка
   `win_modal_enter/leave`; `win_chrome_theme_window(hdlg)` в
   `WM_INITDIALOG`. Тёмные state-иконки dmlib — только Win11; на Win10
   проверка читаемости, при необходимости свой state image list (2 иконки,
   UIA сохраняется). `ICC_LISTVIEW_CLASSES` в `InitCommonControlsEx`
   (`win_main.c:1749-1752`).
6. **Same-file алерт** — `dlg_buttons` (сам делает modal-depth), owner
   `g_main`, тексты/кнопки по состоянию диска (см. решения); `Keep` →
   `win_session_note_disk_notice(&g_session, &cur)`; `Reload` →
   `doc_reload_preserve_view((int)g_session.meta.encoding)`; ошибка — штатный
   тост `doc_load_enc_err`. MRU не трогаем.
7. **Исполнение.** Порядок: диалог (если ≥4) → identity по отмеченным →
   same-file алерт (если текущий файл выбран) → MRU-штамп остальных
   (`mru_ensure_loaded` + `win_mru_touch(..., BRD_ENC_AUTO, NULL, NULL)` в
   обратном порядке, пропуск папок/media-disallowed/текущего; `false` не
   рвёт цикл) → открытие первого в пустое окно (`doc_open_with_recovery` +
   `mru_touch_current`, который сохранит и заштампованное; иначе один
   `win_mru_save`) → `CreateProcessW` остальных. Команда:
   `WCHAR cmd[2 * MAX_PATH + 16]`, `"<exe>" "<path>"`, хвостовой `\`
   удваивается; `SW_SHOWNOACTIVATE`, `bInheritHandles=FALSE`, close handles;
   failure — toast+лог, цикл продолжается. Env вокруг спавна ставится и
   снимается на всех выходах.
8. **Дети.** `BRED4_OPEN_DROP_CHILD=1` (читать/снимать рядом с
   `win_recovery_child_file`): подавить стартовый `mru_touch_current`
   (`win_main.c:1894-1895`), `win_recovery_cleanup()` (`:1848`) и
   `win_recovery_spawn_all` (`:1912`) — дроп не воскрешает чужие recovery-
   документы; свой claim по пути остаётся. После показа drop-ребёнок уводит
   своё окно в `HWND_BOTTOM` (`SWP_NOACTIVATE`): своя же window-операция, без
   гонок с поздним показом; целевое окно остаётся сверху. Recovery-child
   сохраняет прежний insert-below-parent (`:1936-1948`).
9. **MRU.** `win_mru_touch` не открывает файл (lexical + media class);
   `view=NULL` сохраняет view/encoding существующих записей; `win_mru_save`
   мержит диск. Предфильтр `win_path_media_store_allowed` — не звать touch
   для network/removable (иначе `forget`-save на каждый путь, аудит m13).
   Одно сохранение на штамп; `mru_touch_current` для первого файла пустого
   окна сохраняет сам (не более двух записей).
10. **Печать.** Новый guard не добавляем: GDI-диалог печати modeless, дроп
    во время печати идёт как сегодня (замена документа абортит печать через
    `print_on_doc_replace`); WinRT-сессия защищена `s_sess`. Зафиксировано
    как осознанное решение, не регресс.

## FS/HDD (§2.1, M5.6)

| Доступ | Когда | Класс |
|---|---|---|
| HDROP / DragQueryFileW | приём | нет I/O |
| lexical (`GetFullPathNameW`) | нормализация, дедуп | нет I/O |
| media class (`GetDriveTypeW`/UNC) | классификация | нет файла/сети |
| `GetFileAttributesW` (папка) | только fixed/ramdisk, только перетащенные пути, до диалога | 2 |
| canonical (`CreateFileW`) | N=1 до открытия; N≥4 после диалога, только отмеченные | 1/2 |
| stat текущего документа | same-file алерт; активация всё равно статит | 1 |
| stat в `doc_open_with_recovery` при claim | N=1 / дети после подтверждения | 2 |
| чтение содержимого | N=1 в родителе; дети после подтверждения | 2 |
| recovery scan/claim в детях | старт ребёнка; cleanup/fan-out подавлены флагом | 3 |
| `mru.ini`/MRU touch | после подтверждения | 3 |

Приёмка: до подтверждения диалога — только атрибуты перетащенных путей
(fixed/ramdisk), без чтения содержимого и без canonical; canonical — после
диалога по отмеченным; чтение — только N=1 в родителе и в детях после
подтверждения; `mru.ini`/Recovery (class 3) могут читаться и раньше.
Спящий HDD не будится для путей, которые не перетаскивали; перетащенные —
явное действие. `tests/check_fs_policy.cmake`: `win_main_drop.c` добавить в
`canonical_owner_paths` и `wrap_win_file_stat`; `win_path_is_directory` — в
`win_file_io.c` (уже owner); в новом коде не должно быть сырых токенов
`GetFileAttributesW(`/`CreateFileW(` даже в комментариях (скрипт сканирует
комментарии).

## Тесты и приёмка

- `win_drop_policy` pure + `tests/test_win_drop_win32.c` (образец
  `test_cli_win32`, `LABELS "fast;win32"`, `bred4_warnings_as_errors`,
  include `src`): дедуп (регистр, слэши), N=0/все-папки, 1/3/4, 32/33, маска,
  папки + маска, первый выбранный, same-file lexical, blank-window, порядок
  штамповки; empty/too-long входы. Canonical/short-name — живая приёмка.
- `test_hermetic`: pure-модуль без окон/настроек/фокуса/запрещённых API.
- Живая приёмка (VM, изолированный `BRED4_SETTINGS_DIR`): drop 1/2/3/4/10/33,
  папка в наборе и только папки, дубли, same-file clean/dirty × диск
  changed/unchanged (все кнопки, без второго диалога), batch с текущим
  файлом, уже открыт в другом окне (фокус/flash, без дубля), MRU (все, первый
  наверху, дети молчат, same-file не бампает, папки не попадают), второй drop
  во время диалога (отказ), целевое окно остаётся сверху (drop-дети
  `HWND_BOTTOM`), recovery предзаполнен (нет
  N+K), `C:\` и путь с пробелами, длинный путь (пропуск+лог), spawn failure,
  папка N=1 (тост без save-промпта), тёмная/светлая тема Win10+Win11, DPI
  150/200%, UIA Toggle (Narrator/Inspect), Process Monitor по §FS.
- Гейт: `build.bat Debug`, `test.bat fast`; конец этапа — `gate.bat`;
  Release — по указанию.

## Риски

- ListView state-иконки в тёмной теме: dmlib — Win11; на Win10 при
  нечитаемости свой state image list (UIA сохраняется), owner-draw — крайний
  fallback.
- 32-cap: veto 33-й + bulk-проверка; «Select First 32» при >32.
- Payload/reentrancy: `g_drop_busy`, отказ при модалке, drain в shutdown.
- Spawn burst: N процессов; recovery fan-out/cleanup подавлены флагом, MRU —
  один save; mutex на отсечённые пути не берётся.
- z-order: drop-дети уходят в `HWND_BOTTOM` (своё окно, без гонок), целевое
  окно остаётся сверху; recovery-дети — прежний insert-below; между собой
  drop-дети могут совпасть по позиции (каскад — не этот этап).
  (каскад — не этот этап).
- Print: без нового guard (существующее поведение replace-hook).
- Hardlink identity, MAX_PATH, сетевые пути — как сейчас, backlog.
- «Без дубля» верно только для спавнутых файлов; N=1 и первый файл пустого
  окна сохраняют существующее поведение (backlog).

## Правки по аудиту

| Пункт | Решение |
|---|---|
| B1 payload/reentrancy | `g_drop_busy` + один pending, отказ при модалке, `win_drop_shutdown` |
| B2 canonical до подтверждения | листовой префильтр; N=1 один canonical; N≥4 — после диалога по отмеченным; remote не статится |
| M1 папка/fs_policy | новый `win_path_is_directory` в `win_file_io.c`; owner-списки `canonical_owner_paths`/`wrap_win_file_stat` |
| M2 длинные пути | length-query, `>= MAX_PATH` — лог и пропуск |
| M3 MRU уже открытых | штампуем (см. решения) |
| M4 папки в MRU | папки отсеиваются до штамповки |
| M5 первый файл пустого окна | `mru_touch_current` после успешного open |
| M6 дубли N=1/пустое окно | сузили обещание до спавнутых |
| M7 recovery fan-out | `BRED4_OPEN_DROP_CHILD` подавляет cleanup/fan-out |
| M8 cmd/кавычки | `2*MAX_PATH+16`, удвоение хвостового `\` |
| M9 z-order | drop-дети `HWND_BOTTOM`; recovery — прежний insert-below |
| M10 второй диалог о диске | stat до алерта + `note_disk_notice` на Keep |
| M11 критерий FS | переформулирован (см. §FS/HDD) |
| M12 modal enter/leave | диалог списка обёрнут; алерт — на `dlg_buttons` |
| m4/m15–m19 | «Select First 32», state image 0 + veto + custom draw, UIA на отмечаемых, Win10/DPI в приёмке |
| m6 | `WM_APP+16` |
| m20/m30 | pure-политика без `win_file_io`; CMake-списки по образцу `test_cli_win32` |
| m32 | печать — без нового guard (решение) |

## Не входит

CLI multi-path / drop на иконку, mac-изменения, tabs, >MAX_PATH,
hardlink identity (symlink/junction разворачиваются), toast с кнопкой
действия, drag-out, drop текста, каскад окон детей.
