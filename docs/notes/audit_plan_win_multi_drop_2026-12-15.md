# Аудит плана мульти-файлового DnD (win32), 2026-12-15

Объект: `docs/notes/plan_win_multi_drop_2026-12-15.md` (далее «план»).
Вход UX: `docs/notes/drag-and-drop-ux-spec.md` (контекст, не власть).
Смежные документы: `docs/ARCHITECTURE.md` §2.1, `docs/PLAN.md` M5.6 и backlog 1333,
`docs/REQUIREMENTS.md` О6.

Метод: прочитан план и все упомянутые им файлы; утверждения сверены по коду
`src/platform/win32/*`, `src/core/brd_mru.*`, `res/*`, `CMakeLists.txt`,
`tests/check_fs_policy.cmake`, `tests/check_test_hermetic.cmake`; API-факты — по
документации Microsoft (LVS_EX_CHECKBOXES, DragQueryFileW). Код и план не менялись.

**Вердикт: approve-with-changes.** Механика в целом реализуема, но план в нынешнем
виде оставляет неопределённым владение posted-сообщением при вложенных модалках
(риск use-after-free), противоречит сам себе в семантике MRU для уже открытых файлов
и опирается на неверный способ определения папок (`win_file_stat` папку не видит).
Перечисленные ниже must-fix обязательны до начала реализации.

---

## 1. Блокеры

### B1. Владение posted-payload и повторный вход через вложенный цикл модалки не определены

План (§1) копирует пути, делает `DragFinish` и `PostMessageW(g_main, WM_APP_DROP, … p)`,
а обработчик освобождает payload «на всех ветках, включая shutdown» (§ Риски).
Но обработчик открывает модальный диалог (`DialogBoxParamW`, как в `win_dlg_goto.c:72`
и `win_dlg_settings.c:574`), а `DialogBoxParamW` крутит **собственный** цикл сообщений.
В нём будет диспетчеризован второй `WM_APP_DROP` (и второй `WM_DROPFILES` — см. код
цикла `win_main.c:1955-1966`: это обычный `GetMessage`/`DispatchMessage`). Если
реализация выберет «очередь» с одним слотом и заменит payload первого дропа, указатели
на пути, которые держит открытый диалог, станут висячими. Если «отказ» — это тоже надо
написать явно. План оставляет выбор открытым («очередь (или отказ, если печатается/
модалка)», § Риски), а наивная реализация даёт UAF.

Доказательства:
- `win_main.c:1284-1294` — текущий синхронный обработчик; `DragFinish` в конце.
- `win_main.c:1955-1966` — единственный цикл; posted `WM_APP_DROP` попадает и во
  вложенный цикл модалки.
- `win_main.c:1960-1963` — печать/поиск обрабатываются в этом же цикле; печатный
  диалог — **модальный по своему циклу** нет, он modeless (`win_print_gdi_window.c:1024`),
  но `win_session_set_replace_hook` абортит печать при замене документа — это надо
  учитывать отдельно.
- `win_main_mru.c:195` — существующий прецедент защиты от модалки: `if (… ||
  g_dlg_depth > 0) return;`.
- Mac-прецедент: дроп **отклоняется**, если открыта модалка или активна печать
  (`FileDropView.swift:48-53`, `AppController.swift:658-661`).

Fix (до реализации): ввести `g_drop_busy` и один слот ожидающего payload. Пока
`g_drop_busy` или `g_dlg_depth > 0` — не запускать executor, а (а) освободить новый
payload с тостом «Finish the current dialog first» **или** (б) сохранить его в слот
и перепостить после выхода; владелец payload — обработчик, освобождение только после
возврата диалога. В `app_shutdown` (`win_main.c:1618-1655`) добавить
`win_drop_shutdown()` — освободить слот и слить очередь (posted-сообщение к уже
уничтоженному `g_main` будет отброшено, память иначе утечёт). Политику «модалка/печать»
зафиксировать (рекомендую mac-вариант: отказ), иначе она останется недетерминированной.

### B2. Идентичность через canonical для каждого упавшего пути — доступ и подвисание до подтверждения

План §3: «Лексическое сравнение с `g_session.meta.path`; `win_path_canonical`
(`CreateFileW`) — только при несовпадении». Для набора из N разных файлов лексическое
сравнение с текущим документом не совпадает **для каждого** пути, значит canonical
(`CreateFileW`, `win_file_io.c:706-741`) выполняется до N раз. Для N=512 это 512
открытий на UI-потоке; на спящем HDD — пробуждение, на мёртвом UNC — SMB-таймаут.
Это прямо противоречит приёмке «нет доступа к упавшим файлам до подтверждения диалога»
и «спящий HDD не будится» (§ Тесты), а для N≥4 — порядку «алерт после диалога» (§6):
если canonical сделан на приёме, он происходит до подтверждения.

Доказательства:
- `win_file_io.c:706-741` — `win_path_canonical` реально открывает файл через
  `CreateFileW` (desired access 0, `FILE_FLAG_BACKUP_SEMANTICS`).
- `win_main.c:511-522` — `activate_existing` канонизирует **один** запрошенный путь;
  это и есть паттерн M5.6, а не N путей.
- `win_recovery.c:774` — `win_recovery_claim_next(only_path)` тоже канонизирует путь,
  если не нашёл лексического совпадения; это ещё одно открытие на каждый Open/дроп.
- `docs/PLAN.md:269-273` (M5.6): «канонизирует только запрашиваемый файл».

Fix: зафиксировать порядок и количество.
- N=1: один canonical допустим (это и есть «запрашиваемый файл»).
- N=2–3: не более 2–3 canonical; перед canonical делать дешёвый префильтр
  (совпадение имени листа с текущим файлом без учёта регистра, `CompareStringOrdinal`)
  либо вовсе не канонизировать, а полагаться на `activate_existing` ребёнка.
- N≥4: canonical только после диалога и только для отмеченных строк; до диалога —
  только лексика (и, при необходимости, `GetFileAttributesW` для папок — см. M1).
- Для remote/removable в диалоге не делать `GetFileAttributesW`/canonical на UI-потоке:
  класс носителя (`win_path_media_class`, `win_file_io.c:743-762`) определяется без
  сети и без медиа; строку можно показать как файл, а папку определить уже в ребёнке.
  Иначе диалог зависнет на мёртвом UNC до возврата из `WM_INITDIALOG`.

---

## 2. Крупные (major)

### M1. `win_file_stat` не умеет определять папку; fs_policy потребует правки двух списков

План §4: «Stat папок — только здесь (N≥4)». Если исполнитель возьмёт существующий
`win_file_stat`/`win_file_stat_ex`, папка будет классифицирована как «не существует»:
`win_file_stat_ex` открывает `CreateFileW(path, 0, …, OPEN_EXISTING,
FILE_ATTRIBUTE_NORMAL, …)` **без** `FILE_FLAG_BACKUP_SEMANTICS`
(`win_file_io.c:506-532`), а открыть каталог так нельзя (ERROR_ACCESS_DENIED;
`win_file_stat_ex` возвращает false с пустым baseline). Нужен `GetFileAttributesW`
(атрибуты), как уже сделано для превью в `win_dlg_open.c:124-129`, либо новый
обёрточный helper в `win_file_io.c`.

Дополнительно: `tests/check_fs_policy.cmake` устроен не так, как описано в плане
(«добавить owner»):
- `fs_owner_paths` (`:59-63`) освобождает от **сырых** FS-вызовов, включая
  `GetFileAttributesW` (`:80`); новый `win_dlg_drop.c` с ним должен быть добавлен
  в этот список **или** звать helper из `win_file_io.c`;
- `win_path_canonical` ограничен отдельным `canonical_owner_paths` (`:65`), и
  добавление в `fs_owner_paths` его **не** разрешает; канонизацию лучше оставить в
  `win_main.c`/`win_session.c`;
- `win_file_stat` — обёртка с owner-списком `wrap_win_file_stat` (`:144`);
  `win_dlg_drop.c` туда не входит; `win_file_stat_ex` — `:145`;
- скрипт сканирует и **комментарии/строки** (`check_fs_policy.cmake:13`): упоминание
  `GetFileAttributesW(` в комментарии нового файла уронит сборку, если файл не owner.

Fix: добавить в `win_file_io.c` маленький helper `win_path_is_directory` (owner-файл,
`GetFileAttributesW` + `FILE_ATTRIBUTE_DIRECTORY`) и звать его из `win_dlg_drop.c`;
канонизацию — только из `win_main.c`/`win_session.c`; в плане перечислить правки
`fs_owner_paths`/`canonical_owner_paths`/`wrap_*` и предупреждение о комментариях.

### M2. `DragQueryFileW` с буфером `MAX_PATH` молча обрезает длинный путь

План §1 копирует «до count путей (MAX_PATH; длинные/пустые — лог)». `DragQueryFileW`
копирует в буфер не более `cch` символов; чтобы узнать требуемую длину, нужен
отдельный вызов с `lpszFile = NULL` (документация: «If this parameter is NULL,
DragQueryFile returns the required size»). Без этого длинный путь будет обрезан, лог
не сработает, а обрезанный префикс может совпасть с другим существующим файлом —
тогда откроется не тот файл. Текущий код (`win_main.c:1285-1286`) тоже обрезает, но
план обещает «длинные — лог» и вводит набор, где ошибка масштабируется.

Fix: для каждого i: `UINT need = DragQueryFileW(h, i, NULL, 0); if (need == 0) { log;
continue; } if (need >= MAX_PATH) { log "too long"; continue; } DragQueryFileW(h, i,
path, need + 1);`. (MAX_PATH как ограничение остаётся backlog, но обрезка должна быть
явной.)

### M3. MRU: «родитель штампует всех» против «уже открыт в другом окне — не бампаем»

§ MRU: «все открытые файлы: родитель штампует выбранный список одним сохранением».
Таблица правил: «уже открыт в другом окне → ребёнок `activate_existing` → фокус, без
дубля; MRU не бампается». Родитель не может знать, что файл открыт в другом окне,
не просканировав маркеры; `activate_matching` (`win_main.c:484-509`) — статическая
функция, которая **активирует** окно (побочный эффект), и из нового модуля недоступна.
В итоге строка таблицы нереализуема как написано: либо родитель штампует (и бампает),
либо нужен отдельный немодифицирующий проход по маркерам.

Fix: решить одно.
(а) Убрать строку «MRU не бампается»: файл был явно перетащен пользователем — бамп
согласуется с конвенцией «Recent = Recently Opened». (б) Добавить в `win_main.c`
немодифицирующий маркер-скан (`FindWindowExW`/`GetWindowTextW`, как в
`activate_matching`, без `SetForegroundWindow`) и исключать найденные пути из
штамповки. Вариант (а) дешевле и честнее.

### M4. Папки при N≤3 попадают в MRU

§ Правила: «папки … при N≤3 — как сегодня (ошибка открытия)». §8: родитель штампует
«для каждого выбранного». Папка при N≤3 выбранная, стата нет, `win_mru_touch` её
примет: `win_path_media_store_allowed` смотрит только тип диска
(`win_file_io.c:743-768`), каталог на C: — FIXED → запись в Recent. Позже клик по
Recent попытается открыть папку как файл. Это не «как сегодня»: сегодня дроп папки
не доходит до MRU, потому что open падает до `mru_touch_current` (`win_main.c:1289-1290`).

Fix: перед штамповкой отбрасывать каталоги (`win_path_is_directory`, class 2;
для N≤3 это 2–3 атрибута — допустимо) либо штамповать только после успешного
открытия/спавна. Минимум — явно записать в план «папки в MRU не попадают».

### M5. Пустое безымянное окно: первый файл не будет в MRU/наверху без явного touch

§6: «…первый файл через `doc_open_with_recovery` в него (сначала parent-стамп
остальных, чтобы первый оказался наверху)». `doc_open_with_recovery`
(`win_main.c:659-715`) MRU не трогает; текущий дроп-код делает
`mru_touch_current()` **после** успешного open (`win_main.c:1289-1290`). Если новый
executor этого не сделает (план этого не пишет), первый файл вообще не попадёт в
Recent; если сделает — `mru_touch_current` сам вызовет `win_mru_save`
(`win_main_mru.c:51-72`), и отдельный `win_mru_save` из §8 станет вторым сохранением
(безвредно, но противоречит «одним сохранением»).

Fix: зафиксировать последовательность: штамп остальных в обратном порядке
(в памяти) → `doc_open_with_recovery(first)` → при успехе `mru_touch_current()` →
спавн остальных; отдельный `win_mru_save` не нужен, если он уже сделан внутри
`mru_touch_current` (для случая «все остальные отсечены media-политикой» — один
`win_mru_save` без touch).

### M6. «Без дубля» верно только для детей; N=1 и первый файл в пустое окно дублируют

Таблица: «уже открыт в другом окне → ребёнок `activate_existing` → фокус, без дубля».
Но:
- N=1 в текущее окно открывается напрямую (`doc_open_with_recovery`), без
  `activate_existing`; если файл уже открыт в другом экземпляре, получится второй
  экземпляр того же файла. Это существующее поведение (backlog `docs/PLAN.md:1287-1289`:
  «Open/DnD файла, уже открытого в другом экземпляре, окно не активирует (только CLI)»),
  и план его не меняет.
- Пустое окно забирает первый файл тоже без `activate_existing`; если он уже открыт
  в другом окне, дубль создаётся прямо в родителе — ребёнка, который бы сработал как
  защита, нет.

Fix: либо сузить строку таблицы до «файлы, открываемые детьми», либо вызвать
`activate_existing(first)` для пустого окна и решить fallback (следующий файл /
оставить окно пустым и сфокусировать существующее). Для N=1 — отдельное решение:
оставить «как сейчас» и убрать обещание «без дубля» для этого случая.

### M7. Каждый ребёнок запускает recovery-cleanup и весь fan-out — окон может быть N+K

План § Риски: «N процессов, каждый recovery-scan на старте». На деле каждый
не-recovery-child (а дроп-ребёнок именно такой: `child_mode == false`) выполняет:
- `win_recovery_cleanup()` (`win_main.c:1848` → `win_recovery.c:884-942`) —
  сканирование/карантин/удаление stale `.tmp`/`.claim`; N параллельных cleanup
  (безопасно лишь благодаря grace-периодам, но это не «primary-only», как обещает
  `docs/ARCHITECTURE.md`/M5.6);
- `win_recovery_spawn_all` (`win_main.c:1912`) — после открытия своего файла ребёнок
  забирает **все оставшиеся** recovery-снимки и спавнит по окну на каждый. Итог:
  дроп N файлов при K незакрытых recovery-документах даёт N+K окон, а не N.
  Acceptance «drop 10» в изолированном `BRED4_SETTINGS_DIR` (пустой Recovery) этого
  не поймает.

Fix: либо явно принять и описать в правилах/приёмке («N + восстановленные»), либо
подавить fan-out/cleanup в дроп-детях тем же env-протоколом, что и `BRED4_OPEN_NO_MRU`
(новый флаг «drop child: no recovery fan-out»), и добавить тест/приёмку с
предзаполненным Recovery.

### M8. Командная строка ребёнка: размер буфера и кавычки для путей с `\` на конце

`win_recovery_spawn.c:47-49` выделяет `WCHAR cmd[MAX_PATH + 3]` — этого хватает
только на `"<exe>"`. Плану нужно `"<exe>" "<path>"`, т.е. ~`2*MAX_PATH + 8`.
Отдельно: `CommandLineToArgvW` (`win_main.c:387-398`) трактует `\"` как
экранированную кавычку; путь `C:\` (корень диска) в кавычках `"C:\"` развалит
разбор, ребёнок получит мусор (`C:"`). Корневая папка — реальный кейс дропа
(«папки при N≤3 не фильтруются»). Пути с пробелами/UNC обрабатываются кавычками
корректно; метасимволы не страшны, `CreateProcessW` не проходит через shell.

Fix: буфер `WCHAR cmd[2 * MAX_PATH + 16]`; экранировать хвостовой `\` удвоением
(если путь кончается на `\`, писать `…\\"`), либо передавать путь не в командной
строке, а через env/временный state-файл; добавить приёмку `C:\` и `C:\dir\`.

### M9. Z-order и placement детей: «сохранённый placement → стопкой» неверно

У обычного запуска (не recovery-child) нет сохранённого placement: `g_main` создаётся
с `CW_USEDEFAULT` (`win_main.c:1767-1769`), `ShowWindow(g_main, show)` (`:1930-1934`).
Логика «вставить ребёнка под родителя» есть **только** в `if (child_mode)`
(`win_main.c:1936-1948`); дроп-ребёнок в неё не попадает. При `SW_SHOWNOACTIVATE`
(`win_recovery_spawn.c:71`) фокус действительно не крадётся, но окно создаётся в
верху z-order и может накрыть родителя; все дети с `CW_USEDEFAULT` встанут друг на
друга. План пишет «сохранённый placement → стопкой» — это не соответствует коду.

Fix: передать pid родителя/флаг (новый env или расширить `BRED4_RECOVER_PARENT`
отдельным флагом) и для дроп-детей выполнить тот же `find_main_window_for_pid` +
`SetWindowPos(… parent … SWP_NOACTIVATE)`, что в `win_main.c:1938-1948`; либо явно
принять «дети накрывают родителя» и проверить это в приёмке.

### M10. Same-file алерт и `activate_disk_check`: возможен второй диалог про диск

§5: алерт не делает ни stat, ни open. Но после закрытия TaskDialog владелец
реактивируется, приходит `WM_ACTIVATE` (`win_main.c:1503-1508`) → `activate_disk_check`
(`win_main_mru.c:193-207`), который делает `win_file_stat` текущего пути и при
расхождении показывает «The file has changed on disk…» (или тост). Сценарий
«дроп того же файла, файл изменён на диске, пользователь выбрал Keep» даст два
диалога подряд. Кроме того, «no stat» для текущего документа бессмысленно: он
«горячий», class 1, и stat всё равно произойдёт на активации.

Fix: решить явно. Вариант (а): перед алертом прочитать `win_file_stat` и вшить
состояние диска в текст/кнопки (одно окно). Вариант (б): после Keep записать
`win_session_note_disk_notice(&g_session, &cur)` — подавить немедленный повтор
(`win_session.c:472-477`, `win_session.c:497-522`). Приёмку «same file + changed on
disk» добавить.

### M11. Приёмка «нет доступа до подтверждения» противоречит статам в диалоге

§ Тесты: «Process Monitor: нет доступа к упавшим файлам до подтверждения диалога».
Но §4 сам требует `GetFileAttributesW` для каждой строки диалога **до** подтверждения
(иначе папки не посереть), а §3 — canonical для identity. Для N≥4 до нажатия Open
будут как минимум атрибуты всех путей (class 2), а если identity оставить на приёме —
и N открытий. Критерий в текущей формулировке невыполним.

Fix: переформулировать: «до подтверждения — только атрибуты dropped-путей (без чтения
содержимого и без canonical); canonical/identity — после диалога, только по отмеченным;
чтение содержимого — только в родителе для N=1 / в детях после подтверждения».
Отдельно зафиксировать, что `mru.ini`/Recovery (class 3) читаются и до подтверждения
(ленивая загрузка MRU, recovery-скан в `doc_open_with_recovery`/детях) — это нормально,
но Process Monitor это увидит.

### M12. `win_modal_enter/leave` перепутаны местами

План §5 навешивает enter/leave на same-file алерт, но `dlg_buttons` уже делает это
сам (`win_main.c:222-224`); двойной вход безвреден, но лишний. А для **диалога списка**
(`DialogBoxParamW`) план enter/leave не упоминает, хотя все существующие модалки
обёрнуты: `open_flow` (`win_main.c:758-762`), `settings_flow` (`:986-989`),
`goto_line_flow` (`:1000-1003`), `about` (`:789-791`). `g_dlg_depth` — единственный
стоп-кран для `activate_disk_check` (`win_main_mru.c:195`) и для защиты от реентри
дропа (B1).

Fix: `win_dlg_drop` вызывать внутри `win_modal_enter()`/`win_modal_leave()`;
same-file алерт оставить на `dlg_buttons` без внешней обёртки.

---

## 3. Мелкие (minor)

1. **Обоснование posted-обработчика неточно.** §1: «модалки/открытие — только в
   posted-обработчике (не держим drag-loop Explorer'а)». `WM_DROPFILES` приходит уже
   posted'ом от shell drop-target; цикл `DoDragDrop` источника к этому моменту
   завершён. Posting всё равно правилен (реентри/порядок `DragFinish`), но мотив
   нужно переписать, иначе следующий читатель сделает неверный вывод.
2. **«Same-file алерт не делает ни stat, ни open» неточно.** При другом написании
   пути (короткое имя, регистр) identity-канонизация делает `CreateFileW`
   (`win_file_io.c:714`). Правильная формулировка: «не читает содержимое и не делает
   stat; canonical — только как identity».
3. **Ссылки плана:** `win_main_save.c:200` — это `recovery_forget()`, touch на
   `:202`; `InitCommonControlsEx` вызывается на `:1752` (`:1750` — строки инициализации
   `icc`). Остальные ссылки верны (`:1284-1294`, `:1828-1830`, `:511`, `:1840`,
   `win_main_mru.c:193`, `win_session.c:497`, `win_file_io.c:706`).
4. **«Select all» при >32.** Кнопка не может отметить все; риск-строка это признаёт
   («Select all отмечает 32»), но спецификация диалога продолжает называть её
   «Select all». Переименовать («Check first 32») или заблокировать с пояснением.
5. **«Полный путь в описании» для UIA.** Нативный ListView не имеет per-item
   description; `LVN_GETINFOTIP` — это tooltip, не UIA-описание. Полагаться на
   видимую колонку «папка» (различает одноимённые файлы) или писать свой provider
   (вне этапа). Убрать «в описании» из UIA-ожиданий.
6. **`WM_APP_DROP` без реестра.** В проекте значения разбросаны: `win_edit.h:24-81`
   (`WM_APP+1..15`, включая сообщения главного окна), `win_print.cpp:257`
   (`WM_APP+20`), `win_print_gdi_window.c:25-26` (`+0/+1` на своём окне). Взять
   свободное (например, `WM_APP+16`), определить в одном заголовке с комментарием;
   не переиспользовать `+20`.
7. **Все папки при N≥4.** Диалог откроется с нулём доступных строк; «Open (0)»
   выключен, единственный выход — Cancel. Определить: показывать сообщение/тост
   вместо диалога или оставлять диалог с пояснением.
8. **Папка при N≤3: лишний save-промпт.** Текущий/новый N=1 путь сначала спрашивает
   `prompt_save_changes`, потом падает на открытии каталога. Дешёвая проверка
   `win_path_is_directory` (class 2) до промпта избавит от «сохранил, а открыть нельзя».
9. **«symlink identity — backlog» неточно.** `win_path_canonical` через
   `GetFinalPathNameByHandleW` разворачивает symlink/junction; не разворачиваются
   только hardlink'и (совпадает с `win_main.c:482-483`). Поправить «не входит».
10. **Конфликт правил 2–3 файлов и «файл текущего окна в наборе».** Первое правило
    говорит «текущее окно не трогаем», второе — «применяем алерт, Reload может
    заменить документ». Указать приоритет (алерт — исключение).
11. **«Одно сохранение MRU» в пустом окне.** `mru_touch_current` сам сохраняет
    (`win_main_mru.c:71`); отдельный `win_mru_save` в §8 может стать вторым. Уточнить
    последовательность (см. M5).
12. **«MRU — все открытые файлы» vs media-политика.** `win_mru_touch` отсекает
    network/removable (`win_mru.c:198-201`, `win_file_io.c:764-768`). Писать «все
    открытые файлы на fixed/ramdisk»; для отсечённых — `win_mru_forget` (может
    перезаписать mru.ini) на каждый путь, см. M13.
13. **«Mutex MRU берётся один раз» неверно для отсечённых путей.**
    `win_mru_touch` → `win_mru_forget` (`win_mru.c:199`) берёт `Local\Bred4Mru`,
    читает и мержит **на каждый** disallowed путь (`win_mru.c:115-149`); `win_mru_save`
    — ещё один. 32 сетевых/съёмных пути = до 33 циклов lock/read/commit. Предфильтровать
    `win_path_media_store_allowed` в родителе и не звать touch для отсечённых; поправить
    риск-строку.
14. **`win_mru_touch` false не должен прерывать цикл штамповки.** Для media-политики
    это нормальный отказ; цикл обязан продолжить, иначе часть набора выпадет из MRU.
15. **«Папки серые без чекбокса» — реализуемо, но механизм не описан.** Официально:
    LVS_EX_CHECKBOXES создаёт state image 1 = unchecked, 2 = checked; state image 0
    убирает чекбокс (Microsoft Learn, Extended List-View Styles). Нужны:
    `ListView_SetItemState(i, INDEXTOSTATEIMAGEMASK(0), LVIS_STATEIMAGEMASK)` для
    папок + `LVN_ITEMCHANGING`-veto (Space/клик не должны вернуть состояние) +
    custom draw серого текста. В плане это стоит зафиксировать; «просто серые» без
    veto оставит папку отмечаемой с клавиатуры.
16. **32-cap и bulk-операции.** `LVN_ITEMCHANGING` veto работает для пользовательских
    кликов/Space; для программной «Select all» (32 из N) лимит надо проверять в самом
    цикле, не полагаясь на нотификацию (`ListView_SetCheckState` может не прислать
    `LVN_ITEMCHANGING`). Тест на границу 32/33.
17. **UIA Toggle.** Для чекбоксов нативного ListView Toggle-паттерн ожидаем, но в
    проекте нет ни одного UIA-шва и теста (grep по `UIAutomation`/`WM_GETOBJECT` пуст);
    это только живая проверка Narrator/Inspect. У папок с state image 0 Toggle не
    будет — ожидание «Toggle на строке» сузить до «на отмечаемых строках».
18. **Тёмные чекбоксы зависят от версии.** dmlib 0.77 (`third_party/darkmodelib/
    UPSTREAM.txt`) подменяет state-иконки только на Windows 11
    (`Darkmodelib.cpp:3029-3034`, `setDarkListViewCheckboxes` `:3140-3149`); на Win10
    остаются штатные. Приёмка «тёмная тема» обязана включать Win10 (минимальная ОС —
    Win7, `REQUIREMENTS.md` О5) или явно ограничить.
19. **DPI state-иконок.** LVS_EX_CHECKBOXES создаёт иконки 16×16; на 150–200% они
    могут не масштабироваться (dmlib Win11 использует размер theme part, Win10 — нет).
    Живая проверка в VM на 150/200%.
20. **`win_path_lexical` в «чистом» модуле.** Если `win_drop_policy.c` зовёт
    `win_path_lexical`, тест по образцу `test_cli_win32` (CMakeLists.txt:1073-1079)
    потянет `win_file_io.c` (а с ним log/shell32), и «pure» перестанет быть pure.
    Либо принимать уже нормализованные строки, либо явно описать линковку. Для
    сравнения путей использовать `CompareStringOrdinal`/`brd_uni_fold`, а не
    `_wcsicmp` (локаль).
21. **`GetDriveTypeW` — не class §2.1.** В FS-таблице строка «MRU touch … (drive type)»
    помечена классом 3; 3 — это служебные файлы (`mru.ini`), а `GetDriveTypeW` — запрос
    mount manager, не файл. Разделить «mru.ini — 3» и «media class — без файла/сети».
22. **«Stat только упавшие пути»** двусмысленно: «упавшие» здесь = dropped, но stat
    нужен для **каждого** пути, чтобы понять, папка ли это; ничего не «упало» до стата.
    Переписать «перетащенные».
23. **Clean same-file [Reload] на неизменённом файле** перечитывает и сбрасывает undo
    без выигрыша (спека §1a рекомендует no-op). Решение автора оставить алерт — ок, но
    кнопку Reload имеет смысл скрывать/дизейблить, когда stat совпал (связано с M10).
24. **`mru_capture_view` для N=1 не упомянут.** §6 описывает open/spawn, но не
    `mru_capture_view` перед заменой текущего документа; правило «как сейчас»
    (таблица) это подразумевает, а механика — нет. Явно добавить.
25. **`DragQueryFileW(…, 0xFFFFFFFF, NULL, 0)`** — идиома верна (подтверждено
    документацией); замечаний нет. `ICC_LISTVIEW_CLASSES` действительно отсутствует
    (`win_main.c:1749-1752`), `res/app.manifest` уже несёт comctl32 v6 — ListView
    доступен.
26. **`SW_SHOWNOACTIVATE` + `SetFocus` ребёнка.** `SetFocus` (`win_main.c:1952`) не
    крадёт foreground у другого процесса; фокус остаётся у родителя — утверждение
    плана верно, но z-order — см. M9.
27. **Повторный дроп до обработки — «очередь».** Даже без модалки два `WM_APP_DROP`
    в очереди обработаются последовательно; проблема только с вложенным циклом (B1).
28. **`WM_APP_DROP` и `app_shutdown`.** Если `GetMessage` вернул 0/`WM_QUIT` при
    непрочитанном `WM_APP_DROP`, сообщение отбросится при `DestroyWindow`
    (`win_main.c:1621-1625`), память не освободится; нужен drain (B1).
29. **Тесты: «same-file lexical» не покрывает canonical-identity.** Чистый модуль может
    проверить только лексику; короткое имя/симлинк — только живая приёмка или
    интеграционный тест с `win_session`; добавить кейс в приёмку.
30. **CMake-списки.** Новые файлы должны попасть в `bred4` (`CMakeLists.txt:775-819`),
    `test_win_drop_win32` — по образцу `test_cli_win32` (`:1073-1079`) с
    `LABELS "fast;win32"`, `bred4_warnings_as_errors`, include `src`; иначе тест не
    зарегистрируется/не соберётся. План говорит «CMake-списки» без конкретики.
31. **`IDD_DROP_LIST`/ids.** `res/dlg_ids.h` занят до 2189; новые id — с 2190,
    `res/bred4.rc` — `DIALOGEX … DS_SETFONT` (шаблон `IDD_GOTO_LINE`) и
    `ListView` с `WS_TABSTOP|WS_VSCROLL`; `LVS_EX_FULLROWSELECT`/`DOUBLEBUFFER`
    не упомянуты, а без full-row select кликабельна только первая колонка/чекбокс.
32. **Печать.** План считает печать «модалкой» (§ Риски), но GDI-диалог печати —
    modeless (`win_print_gdi_window.c:1024`), а WinRT-печать может быть модальной
    отдельно. Решить: дроп при активной печати заменяет документ (сработает
    `print_on_doc_replace`, `win_main.c:1700`) или отклоняется (mac-вариант). Сейчас
    это недетерминировано.
33. **Спека vs решения.** В списке расхождений (§ Решения) нет двух существенных:
    (а) same-file clean **алерт** вместо no-op/фокуса (спека §1a/§2 рекомендует no-op);
    (б) алерт игнорирует состояние диска (спека §1b требует reload при changed).
    Добавить, чтобы решения были явными.

---

## 4. Проверка фактических утверждений плана

| Утверждение | Статус | Доказательство |
|---|---|---|
| `WM_DROPFILES` в `win_main.c:1284-1294` | верно | `win_main.c:1284-1294` |
| `DragAcceptFiles` на main+panes `:1828-1830` | верно | `win_main.c:1828-1830` |
| `InitCommonControlsEx` `:1750`, нет `ICC_LISTVIEW_CLASSES` | верно; вызов на `:1752` | `win_main.c:1749-1752` |
| Панель форвардит `WM_DROPFILES` (`win_edit_input.c:1127`) | верно | `win_edit_input.c:1127-1129` |
| `activate_existing` `:511`, вызов `:1840` | верно | `win_main.c:511-522`, `:1840` |
| `activate_disk_check` `win_main_mru.c:193`, `win_session.c:497` | верно | `win_main_mru.c:193-207`, `win_session.c:497-522` |
| `mru_touch_current` на старте `:1895`, подавление только там | верно | `win_main.c:1894-1895` |
| touch на save `win_main_save.c:200` | неточно: touch на `:202` | `win_main_save.c:200-202` |
| `win_path_canonical` `win_file_io.c:706` = `CreateFileW` | верно | `win_file_io.c:706-741` |
| MRU mutex `Local\Bred4Mru`, merge, cap 16 | верно | `win_mru.c:14`, `:25-65`; `brd_mru.c:26`, `:147-150`, `:256-312` |
| `win_mru_touch` с `view=NULL` сохраняет view/encoding существующих | верно | `win_mru.c:204-213`; `brd_mru.c:57-64`, `:121-132` |
| `win_mru_touch` не сохраняет сам (только `win_mru_save`) | верно для allowed; для disallowed — `win_mru_forget` сохраняет | `win_mru.c:88-91`, `:198-201`, `:115-149` |
| `win_mru_touch` отсекает network/removable | верно | `win_mru.c:198`; `win_file_io.c:743-768` |
| `win_mru_save` мержит диск и cap 16 | верно | `win_mru.c:25-65`; `brd_mru.c:256-312` |
| Save/Save As бампают MRU | верно | `win_main_save.c:200-202` |
| `doc_reload_preserve_view` — штатный reload | верно | `win_main_save.c:67-110` |
| `doc_open_with_recovery` не трогает MRU | верно | `win_main.c:659-715` |
| Blank-детект `!path && !dirty && пусто` возможен | верно; пустота — `win_session_has_text`; dirty untitled sticky | `win_session.h:26-29`, `:127-130`; `win_session.c:479-482` |
| `CreateProcessW` env-наследование, `bInheritHandles=FALSE`, `SW_SHOWNOACTIVATE` | верно | `win_recovery_spawn.c:67-79` |
| `win_recovery_spawn` очищает env после запуска | верно (per child) | `win_recovery_spawn.c:78-79` |
| `win_recovery_spawn` хватает `MAX_PATH+3` для дропа | неверно для `"<exe>" "<path>"` | `win_recovery_spawn.c:47` |
| `CommandLineToArgvW` разбирает кавычки | верно; хвостовой `\` ломает | `win_main.c:387-398` |
| Ребёнок читает/снимает env рядом с `win_recovery_child_file` | возможно; `win_recovery_child_file` на `:1847` | `win_main.c:1846-1848` |
| Дети «молчат» на старте, если подавить только `mru_touch_current` | верно | `win_main.c:1894-1895` |
| 32-cap через veto | реализуемо: `LVN_ITEMCHANGING` | docs |
| Папка без чекбокса | реализуемо: state image 0 | docs (Extended List-View Styles) |
| Тёмные чекбоксы через dmlib | частично: Win11 only | `darkmodelib/src/Darkmodelib.cpp:3029-3149` |
| `dlg_buttons` сам входит в modal-depth | верно; внешняя обёртка лишняя | `win_main.c:222-224` |
| Диалог списка — `DialogBoxParamW` | прецедент есть | `win_dlg_goto.c:72`, `win_dlg_settings.c:574` |
| `win_dlg_*` зовут `win_chrome_theme_window` в `WM_INITDIALOG` | прецедент есть | `win_dlg_goto.c:28`, `win_dlg_settings.c:499` |
| fs_policy: «добавить owner» достаточно | неверно: 3 списка + комментарии | `check_fs_policy.cmake:59-65`, `:144-145`, `:13` |
| `win_file_stat` видит папку | **неверно** | `win_file_io.c:506-532` |
| Mac same-file drop = Save/Cancel/Don't Save | верно (reload+confirmDirty) | `AppController.swift:657-667` |
| Mac отклоняет дроп при модалке/печати | верно — хороший прецедент | `FileDropView.swift:48-53`, `AppController.swift:658-661` |

---

## 5. FS/HDD-аудит (§2.1, M5.6)

Классы §2.1: 1 — текущий документ; 2 — файл явного действия (Open/MRU/DnD/CLI/Save As);
3 — служебные файлы; 4 — shell-диалоги.

| Доступ | Когда по плану | Класс | Замечание |
|---|---|---|---|
| `DragQueryFileW` | приём | — (нет I/O) | нужен length-query, M2 |
| lexical (`GetFullPathNameW`) | дедуп/identity/MRU | — (нет I/O) | ок |
| `win_path_canonical` (`CreateFileW`) | «lexical-mismatch» | 1/2 | B2: N открытий до подтверждения; ограничить порядком/префильтром |
| `GetFileAttributesW` папок | диалог N≥4 | 2 | до подтверждения; M1/M11; remote-пути могут подвиснуть (B2) |
| recovery-скан в `doc_open_with_recovery`/детях | parent N=1, дети | 3 (+2 canonical) | `win_recovery.c:709-811`; в FS-таблице не отражён; каждый ребёнок сканирует Recovery |
| `win_file_stat` в `doc_open_with_recovery` при наличии claim | parent N=1 | 2 | `win_main.c:675`; до диалога Restore/Discard — норм |
| чтение при open/спавне | parent N=1 / дети | 2 | ок |
| reload | явная кнопка | 1/2 | ок |
| MRU touch | lexical + drive type | 3 | без открытия файла; forget-save на каждый disallowed (M13) |
| `activate_existing` | маркеры + canonical своего пути | 1/2 | ок; маркеры — не FS |
| recovery cleanup/fan-out в детях | старт каждого ребёнка | 3 | `win_main.c:1848`, `:1912`; не «primary-only» (M7) |

Вывод: таблица плана в целом соответствует §2.1, но (а) не учитывает recovery-скан и
canonical внутри `claim_next`, (б) допускает N canonical до подтверждения (B2),
(в) стат папок в диалоге неизбежно происходит до подтверждения (M11), (г) remote-стат
на UI-потоке может зависнуть (B2). «Спящий HDD не будится» верно только для
неперетащенных путей; для dropped-путей пробуждение неизбежно (это явное действие),
критерий надо переформулировать.

---

## 6. MRU-аудит

Подтверждено кодом:
- `win_mru_touch` не открывает файл; media-класс — `GetDriveTypeW`/UNC-префикс
  (`win_mru.c:187-214`, `win_file_io.c:743-768`);
- для существующей записи `view=NULL` сохраняет view/encoding/lang
  (`brd_mru.c:57-64`, `:121-132`); для новой — AUTO/пустой lang/нулевая view
  (`brd_mru.c:134-142`, `win_mru.c:204-213`);
- `stamp()` гарантирует монотонность, поэтому обратный порядок даёт «первый наверху»
  (`brd_mru.c:66-72`); cap 16 с вытеснением хвоста (`brd_mru.c:147-150`), merge по
  `used_ft` (`:256-312`);
- `win_mru_touch` сам не сохраняет; `win_mru_save` — один lock/read/merge/commit
  (`win_mru.c:25-65`, `:88-91`); `mru_touch_current` сохраняет внутри
  (`win_main_mru.c:51-72`).

Проблемы: M3 (уже открыт — не бампается), M4 (папки), M5 (первый файл пустого окна),
M13 (lock на каждый disallowed), m14 (false не должен рвать цикл), m12 (media).
Отдельно: `win_mru_save` мержит диск; если другой процесс добавил запись **после**
загрузки родителя, touch с `view=NULL` создаст новую запись с нулевой view и более
свежим `used_ft`, и merge оставит её, потеряв view из диска. Для батча дропа это
редкий edge (пути либо уже в памяти, либо новые) — достаточно знать.

---

## 7. Spawn-аудит

- env: `SetEnvironmentVariableW` + `CreateProcessW(lpEnvironment=NULL)` — ребёнок
  наследует копию env; `bInheritHandles=FALSE`; `SW_SHOWNOACTIVATE` — подтверждено
  (`win_recovery_spawn.c:51-79`). Ставить/снимать вокруг цикла можно; обязательно
  снимать на **всех** ранних выходах, включая ошибку `CreateProcessW`
  (иначе флаг утечёт в recovery-fan-out детей).
- argv: `win_cli_parse` берёт только первый не-флаговый токен, лишние —
  `WIN_CLI_ISSUE_EXTRA_ARG` (в editor-режиме не fatal) — `win_cli.c:220-231`;
  один путь на ребёнка корректен.
- `cmd` буфер/кавычки — M8.
- cwd: `lpCurrentDirectory=NULL` — наследует cwd родителя; путь к exe/документу
  абсолютный — ок. (Для CLI-относительного пути `meta.path` останется относительным;
  identity через `meta.canon` это покрывает.)
- handles: закрываются (`win_recovery_spawn.c:81-82`) — ок.
- failure: toast+log, цикл продолжается — ок; но родитель уже заштамповал MRU, см. M4/M5.
- recovery в детях: свой claim по пути (`win_main.c:1864-1877`) — корректно; плюс
  fan-out/cleanup — M7.
- taskbar/z-order: M9; фокус — `SW_SHOWNOACTIVATE` и `SetFocus` не крадут foreground,
  но `activate_existing` (`SetForegroundWindow` из фонового процесса) может не сработать
  и уйти в `FlashWindowEx` (`win_main.c:474-478`, `:497-504`) — приёмка «фокус» должна
  допускать flash.

---

## 8. Диалог: выполнимость спецификации

| Требование | Выполнимо? | Комментарий |
|---|---|---|
| ListView `LVS_REPORT|LVS_SINGLESEL|LVS_EX_CHECKBOXES` в модальном диалоге | да | comctl32 v6 в манифесте; добавить `ICC_LISTVIEW_CLASSES` (`win_main.c:1749-1752`) |
| Папки серые без чекбокса | да | state image 0 убирает чекбокс (docs); плюс `LVN_ITEMCHANGING`-veto и custom draw (m15) |
| 32-cap: veto 33-й | да | `LVN_ITEMCHANGING` return TRUE; bulk-цикл проверяет лимит сам (m16) |
| Select all/Clear all | да, но «Select all» при >32 — ложь | переименовать/пояснить (m4) |
| Ctrl+A | да | через `LVN_KEYDOWN` (native Ctrl+A не отмечает); не забыть про LVS_SINGLESEL |
| Space | да | нативный toggle |
| Enter=Open | да | ListView не возвращает DLGC_WANTALLKEYS; Enter идёт в default button |
| «Open (N)» live + disabled при 0 | да | `LVN_ITEMCHANGED` → SetWindowText/EnableWindow |
| Тёмная тема чекбоксов | частично | dmlib: Win11 — да (`Darkmodelib.cpp:3140-3149`), Win10 — штатные (m18) |
| UIA Toggle | вероятно, живая проверка | нет UIA-шва/тестов в проекте (m17) |
| UIA «полный путь в описании» | нет нативного API | колонка «папка»/infotip или свой provider (m5) |
| DPI | риск | state-иконки 16×16; живая проверка 150/200% (m19) |
| Модальность/owner | да | `DialogBoxParamW(g_inst, IDD_DROP_LIST, g_main, …)`, `win_modal_enter/leave` (M12) |
| Тема диалога | да | `win_chrome_theme_window(hdlg)` в `WM_INITDIALOG` (прецедент `win_dlg_goto.c:28`) |

---

## 9. Тесты, CMake, герметичность

- Чистый `win_drop_policy` тестируем под `test_hermetic`, если не тянет
  `win_path_lexical`/`win_file_io` (m20) и не зовёт запрещённые API
  (`check_test_hermetic.cmake`: SetFocus/GetKeyState/QPC/Sleep/TaskDialog/…).
  Для сравнения путей — `CompareStringOrdinal` или `brd_uni_fold`, не `_wcsicmp`.
- CMake: `bred4` (`CMakeLists.txt:775-819`) + `test_win_drop_win32` по образцу
  `test_cli_win32` (`:1073-1079`, `LABELS "fast;win32"`, `bred4_warnings_as_errors`,
  include `src`); `res/bred4.rc`/`res/dlg_ids.h`; `fs_policy`/`policy_selftest`
  правок не требуют, если owner-списки обновлены (M1).
- Юнит-кейсы плана в целом различающие, но неполные: нет N=0/все-папки, N=32/33,
  >512, дублей со слэшами/короткими именами, пустых путей, interplay папок и маски
  32, cap 16+reverse-stamping, same-file-in-batch. `same-file lexical` не проверяет
  canonical (m29).
- Живая приёмка плана не покрывает: дроп при модалке/печати, второй дроп до
  обработки, z-order/накрытие родителя, recovery fan-out (N+K), root-folder `C:\`,
  длинный путь, spawn failure с продолжением, папку при N≤3 и MRU, double prompt
  same-file+changed, Win10-тему и DPI state-иконок. Добавить.

---

## 10. Пропуски и несогласованности (сводка)

1. B1: политика «модалка/второй дроп/shutdown» не решена; владение payload не задано.
2. B2: identity-canonical для каждого пути до подтверждения; порядок с диалогом не задан.
3. M1: `win_file_stat` не видит папку; fs_policy — три списка, не один.
4. M2: обрезка длинных путей.
5. M3: «уже открыт — не бампать» vs «штампуем всех».
6. M4: папки в MRU при N≤3.
7. M5: первый файл пустого окна без явного touch.
8. M6: «без дубля» не выполняется для N=1 и первого файла пустого окна.
9. M7: recovery fan-out/cleanup в каждом ребёнке → N+K окон.
10. M8: размер `cmd` и хвостовой `\`.
11. M9: z-order/placement детей.
12. M10: второй диалог о диске после алерта.
13. M11: противоречие приёмки FS.
14. M12: enter/leave не у диалога списка.
15. m4/m5/m15-m19: UI-детали (>32 label, description, state image 0, bulk cap, UIA,
    Win10, DPI).
16. m16/m29/m30: тесты/CMake.
17. m33: не перечислены расхождения спеки (алерт вместо no-op; игнор changed-on-disk).

---

## 11. Must-fix до реализации

1. **B1**: зафиксировать владельца payload на всё время диалога; `g_drop_busy` +
   один слот; политика при `g_dlg_depth>0`/печати (рекомендую отказ, как mac);
   `win_drop_shutdown()` в `app_shutdown`.
2. **B2**: порядок identity: N=1 — один canonical; N≥4 — только после диалога и
   только по отмеченным; до диалога — лексика; remote/removable не статить на UI-потоке.
3. **M1**: helper `win_path_is_directory` в `win_file_io.c`; правки
   `fs_owner_paths`/`canonical_owner_paths`/`wrap_*`; предупреждение о комментариях.
4. **M2**: length-query `DragQueryFileW` + явный отказ/лог для `>= MAX_PATH`.
5. **M3/M4/M5**: одно решение по MRU: (а) бампать уже открытые (убрать строку), (б)
   немодифицирующий marker-скан; папки не штамповать; первый файл пустого окна —
   явный `mru_touch_current` после успешного open, без второго `win_mru_save`.
6. **M6**: сузить/усилить «без дубля»; решить пустое окно и N=1.
7. **M7**: описать/принять recovery fan-out и cleanup в детях; тест с
   предзаполненным Recovery.
8. **M8**: `cmd[2*MAX_PATH+16]` + экранирование хвостового `\`; приёмка `C:\`.
9. **M9**: вставка дроп-детей под родителя (pid/env) или явный отказ от этого в
   приёмке.
10. **M10**: одно окно про диск или подавление повторного `activate_disk_check`.
11. **M11**: переписать FS-критерий приёмки (что именно запрещено до подтверждения).
12. **M12**: `win_modal_enter/leave` вокруг `win_dlg_drop`; не дублировать для
    `dlg_buttons`.

---

## 12. Только живая проверка (не утверждается аудитом)

- UIA Toggle на чекбоксах нативного ListView (Narrator/Inspect); accessible name
  списка.
- Тёмная тема state-иконок на Win10 и Win11; читаемость серых папок.
- DPI 150/200%: размер чекбоксов и колонок.
- Поведение `SetForegroundWindow` ребёнка при `activate_existing` (фокус vs flash).
- Реальный z-order накрытия родителя N детьми.
- `SW_SHOWNOACTIVATE` + taskbar-кнопки детей.
- Процесс-монитор: какие именно пути/файлы читаются до подтверждения (после
  переформулировки M11).
- Спящий HDD/мёртвый UNC: identity/canonical и диалоговый стат.
- Root-folder и путь с пробелами в командной строке (M8).
- Win10-поведение dmlib для ListView (чекбоксы/заголовок).

---

## 13. Вердикт

**Approve-with-changes.** Направление верное: N=1 сохраняет текущую семантику,
N≥2 уходит в отдельные процессы (О6), MRU-штамповка и подавление старта у детей
опираются на существующие механизмы, диалог на ListView с state image 0 и
`LVN_ITEMCHANGING` реализуем, тёмная тема и компиляторные контроли (manifest v6,
`ICC_LISTVIEW_CLASSES`, fs_policy) учтены. Но в текущем виде план нельзя реализовывать
без риска UAF/реентри (B1) и без нарушения инварианта M5.6 из-за N canonical до
подтверждения (B2); плюс фактические ошибки в способе определения папок (M1),
длине путей (M2) и семантике MRU (M3–M5). После закрытия must-fix из §11 план
готов к реализации; остальное — уточнения и приёмка.
