
## 2026-12-16 — tty recovery (T19)

**План и аудит.** По handoff 2026-12-16 написан формальный
`docs/notes/plan_recovery_tty_2026-12-16.md` (этапы R1–R6, формат TCR4 v1,
store/scheduling/restore/cleanup, границы) и независимый аудит
`audit_plan_recovery_tty_2026-12-16.md` (approve-with-changes). До кода
внесены P1: cleanup **до** claim (иначе cleanup снимает lock живого
процесса без контейнера), лимит чтения ≥ signal-снапшота (16/64 MiB —
только пороги записи), приватный writer/reader без резолва симлинков,
source-claim перед restore/delete (два инстанса), retry после ошибки
записи, `recovered`-хелпер, `eol_policy`/`apply_policy` на restore.

**Хранилище (R1).** Новый `src/platform/tty/tty_recovery.{c,h}`: 132-байтный
заголовок `TCR4` v1 (CRC32, timestamp, pid/session_start, path,
encoding/BOM/`eol_policy`, `lang`/`lang_manual`, `BrdViewPersist`, baseline,
snapshot_len) + `BDR4` v2 `brd_doc_snapshot`; каталог
`${XDG_STATE_HOME:-~/.local/state}/bred4/recovery` 0700/0600,
`BRED4_RECOVERY_DIR` override, claim на `flock(<container>.lock)`.
`tty_file_io` получил приватные обёртки (`state_dir`, `make_dirs`,
`write_atomic_private` с двумя диапазонами и `rename` без резолва,
`read_limited`/`read_prefix` с `O_NOFOLLOW` + `S_ISREG`, `remove`, `move`,
`lock_path`); `check_fs_policy_tty` расширен, `test_tty_recovery` 8 кейсов
(roundtrip/CRC/version/order/lock/cleanup/symlink).

**Планировщик и сигналы (R2–R3).** `note_edit` → debounce 3 с + hard
deadline 15 с; `tty_recovery_tick` в конце iterate; periodic ≤16 MiB
(один раз `recovery paused: document >16 MiB`, уменьшение снимает паузу),
suspend ≤64 MiB, сигналы/EOF без лимита. Ошибка записи оставляет dirty и
повторяет через 3 с, notice один раз; signal-ошибка печатается в stderr
после alt-screen, suspend — notice после resume. Save/reload/New/discard-
quit/undo-clean удаляют контейнер (`.done` при неудаче),
`tty_app_install` дропает старый; `tty_session_dirty` = `saved_once ||
recovered` (восстановленный буфер dirty до Save).

**Restore UX (R4–R5).** Загрузка/установка/принятие контейнера с
encoding/BOM/eol, языком контейнера (выше MRU), view и baseline; источник
удаляется только после успешной записи собственного снимка. Старт:
`startup_prepare` до alt-screen (ошибка CLI сохраняет stderr/exit 1),
`startup_begin` после; один контейнер — 3-кнопочный prompt, несколько —
список (новейший сверху), requested path — Restore/Discard/Cancel или
Restore Buffer/Open from Disk/Cancel (без файла кнопка скрыта). In-app
Open/Open Recent идут через `tty_recovery_open_request`; Cancel возвращает
к текущему документу. `File → Recovery...` (menu-only, после Open Recent,
`rec_avail` probe при открытии меню) при dirty спрашивает обычный
Save/Discard/Cancel; в списке Enter/d/Esc, `d` — с подтверждением.
Новые режимы `TTY_MODE_REC_PROMPT`/`TTY_MODE_REC_LIST` рисуются поверх
кадра, меню-бар в них притушен (общий модальный гейт).

**Тесты и гейт.** `test_tty_recovery` 8; `test_tty_app` вырос до 221
(+20 recovery-кейсов). Полный Debug **77/77**, strict perf **2/2**,
DebugAsan `-L tty` **12/12**, `fs_policy_tty`/`test_hermetic` зелёные.
Швы: `tty_recovery_debug_set_limits`, `tty_recovery_debug_set_timestamp`;
тесты ставят `BRED4_RECOVERY_DIR` в `mkdtemp` (реальный state-каталог не
трогают), cleanup получает `now_unix` параметром.

**Документы.** REQUIREMENTS **T19**, ARCHITECTURE «tty recovery», keys.md
(меню и клавиши), PLAN (статус 16.12), этот лог и `facts-macos`.
**Осталось:** живая приёмка Terminal.app/WSL — `kill -KILL` (контейнер
остаётся, следующий старт предлагает), Ctrl+Z + `fg`, закрытие
Terminal.app, два инстанса, restore → Save → файл, Not now; Release не
собирался (только по указанию).

## 2026-12-16 — Живая приёмка tty-recovery в Terminal.app

**Стенд.** Изолированные `XDG_CONFIG_HOME=/tmp/bred4-acc/cfg` и
`XDG_STATE_HOME=/tmp/bred4-acc/state`, файлы в `/tmp/bred4-acc/files`;
`./build/br4` из Debug-сборки, новый окно Terminal.app на каждый инстанс.
Управление — Computer Use (набор/стрелки/F9/Enter/Esc), состояние store
проверялось из shell (`ls`, `pgrep`, `kill`). После прогона стенд удалён,
процессов br4 нет.

**Сценарии (все зелёные).** Правка → через 3 с контейнер
`rec-<pid>-<start>.tcr` 247 Б и lock 0600 в state-каталоге. `kill -KILL`:
контейнер остался, lock снят ядром; повторный запуск с тем же путём дал
prompt `Restore / Discard / Cancel`, строка «Disk: unchanged since the
snapshot», Enter восстановил текст, каретку и `M`, Ctrl+S записал файл и
удалил контейнер. `kill -TERM` сразу после правки: контейнер записан без
дебаунса, процесс вышел чисто, lock удалён. Startup-Cancel (Esc): пустой
редактор, контейнер на месте. `File → Recovery...` (F9, File, пункт
четвёртый, enabled при живом контейнере) открыл список из одного элемента,
Enter восстановил. Startup без аргумента с одним контейнером: prompt
`Restore / Discard / Not now`, Esc = Not now оставил контейнер и пустой
редактор. `kill -TSTP`: br4 снял снимок (248 Б) и встал в `T`; `fg`
вернул экран и dirty-буфер. Два инстанса: A с контейнером + B без
аргумента — B стартовал пустым (залоченный контейнер A пропущен), затем
оба писали свои контейнеры/локи; после `kill -KILL` A список в B показал
только контейнер A (свой залоченный скрыт), dirty-confirm `n` → список →
Enter восстановил A поверх пустого B, старый контейнер B и источник A
удалены, adopt записал 248 Б в контейнер B. `kill -HUP` и реальное
закрытие окна Terminal (Cmd+W → Terminate) после правки: контейнер
получил последнюю правку, процесс завершился, lock снят. Финальный
restore → Ctrl+S → Esc Esc: файл `XYZWalpha`, recovery-каталог пуст,
`flo exit: 0 live blocks, 0 bytes`.

**Наблюдения.** Ctrl+Z в br4 — Undo (CUA), а не SIGTSTP: suspend
проверяется только внешним `kill -TSTP`/job control; чеклист «Ctrl+Z +
fg» исправлен в плане/требованиях/keys. Startup-prompt для запрошенного
пути (`br4 FILE`) отличается от старта без аргумента (`Cancel` vs
`Not now`) — совпало с решениями. Список показывает только
незалоченные контейнеры, свой живой скрыт. После adopt источник
удаляется, свой контейнер перезаписывается тем же снимком.

**Осталось.** WSL — на Windows-машине (параллельно, за автором);
Release не собирался (только по указанию).
## 2026-12-16 — Базовая линия ряда print accessory и Settings

**Причина:** `NSTextField(labelWithString:)` рисует текст от верха ячейки, а bezel-поле — ниже; ручные frame'ы в `PrintAccessoryController` (лейблы y=25/h=20 против полей y=22/h=22) давали подписи «Margins (mm):», «L/R», «T/B» на ~4 pt выше текста полей, заголовки чекбоксов — на 1.5 pt. Замер offscreen-рендером 2x: базовые линии 32.8 у лейблов, 29.8 у чекбоксов, 28.3 у текста полей.

**Правка:** ряд собран `NSStackView` (`alignment = .firstBaseline`, `spacing = 6`, поля `widthAnchor = 34`), стек прижат leading и top +2 (в AppKit положительная константа у `topAnchor` идёт вниз); корень остался 460×48 — панель обрезает низ accessory. Все базовые линии теперь на 29.4, intrinsic лейбла 92 pt больше не режет ':' в «Margins (mm):». В `SettingsWindow` строки margin/font/columns переведены с `.centerY` на `.firstBaseline`: аудит показал, что расхождения там не было (все контролы intrinsic-высоты, базовая линия 35.0 у лейблов, полей, popup и push-кнопки), смена — семантика, не визуальная правка.

**Тест:** новый `tests/test_print_accessory_mac.swift` (исходник контроллера добавлен в `BRED4_MAC_TEST_SOURCES`): собирает настоящий `PrintAccessoryController` без `NSApplication`/окна, probe-view'ом на `firstBaselineAnchor` проверяет совпадение базовых линий всех 7 контролов (≤0.01 pt), отсутствие обрезки лейблов, влезание ряда в 460×48 и полосу `minY ≥ 20`. Полный прогон `ctest -LE perf` — 78/78.

**Живая приёмка:** `open build/bred4.app --args /tmp/print_sample.txt`, ⌘P — в панели ряд на одной базовой линии: «Margins (mm): L/R», «T/B» и текст полей «20»/«15» совпадают, двоеточие у «Margins (mm):» больше не обрезано; Cancel → `print: done success=false`, `flo exit: 0 live blocks, 0 bytes`, код выхода 0. Запуск через `open -a <bundle> <file>` (без `--args`) даёт системный alert «The document … could not be opened»: приложение берёт стартовый путь только из argv (`StartupPathPolicy`), odoc-событие не обрабатывает.
## 2026-12-16 — Margins второй строкой в print accessory

**Проверка гипотезы.** Отдельный временный probe (`/tmp`, не проект) собрал `NSPrintPanel` с тем же accessory, но 460×84: лист вырос до 780×529 против 780×493 при view 48, т.е. панель растит область под высоту view. Важная поправка: AX-рамки существуют и у обрезанного контента — первый живой скриншот двухрядной панели показал только чекбоксы, второй ряд был обрезан при переходном кадре листа 780×495; после стабилизации секции лист 780×530 и видны оба ряда. Старый факт «панель обрезает низ accessory» относился к контенту ниже view и к переходному кадру.

**Правка.** `PrintAccessoryController.loadView` — два `NSStackView` (`.firstBaseline`, `spacing = 6`): ряд чекбоксов и ряд Margins; высота корня считается из `fittingSize` строк (2+16+6+24+2 = 50 pt), без магической константы; поля по-прежнему 34 pt. Тест `test_print_accessory_mac` переписан под два ряда: 2 и 5 контролов, общая базовая линия внутри каждого ряда, ряды не пересекаются и влезают в ширину, высота view 48..64; печатает фактические рамки (`view=(460,50) toggles=(0,32,219,16) margins=(0,2,220,24)`).

**Живая приёмка.** `open build/bred4.app --args print_sample.txt`, ⌘P: лист 780×530 (было 493), в секции bred4 две строки — «Syntax colors / Page numbers» и «Margins (mm): L/R 20 T/B 15», подписи и текст полей на одной линии; повторное открытие даёт сразу 530; Cancel, ⌘Q — штатно. Полный `ctest -LE perf` — 78/78.
## 2026-12-16 — Начальная высота print accessory под два ряда

**Диагноз.** Двухрядный accessory при первой правке открывался с листом 780×495, и Margins уходил под фолд: высоту листа AppKit считает от высоты view (замеры: view 48 → 493, 50 → 495, 84 → 529), но секция accessory обрезает ~29 pt над нижней кромкой view на первом лэйауте и сама не дорастает — видимый пояс = высота view минус 29. Ручной раздвиг до 530, которым пользователь раскрыл Margins, — обход этого дефекта, а не штатное поведение; AX-рамки второго ряда при этом существовали (обрезанный контент рамки сохраняет), поэтому проверять видимость нужно пиксель-скриншотом.

**Правка.** В `PrintAccessoryController.loadView` к высоте view добавлен `foldSlack = 36` pt (контент 48 pt + слак; view 460×86). Лист открывается сразу 780×530, оба ряда выше фолда; пустой слак лежит ниже фолда и в первом кадре не виден. Тест дополнен: высота view ≥ 78 (иначе второй ряд снова уедет под фолд), фактические рамки печатаются (`view=(460,86) toggles=(0,68,219,16) margins=(0,38,220,24)`).

**Приёмка.** `open build/bred4.app --args print_sample.txt`, ⌘P без ручного раздвига: лист 780×530, в секции bred4 сразу обе строки — «Syntax colors / Page numbers» и «Margins (mm): L/R 20 T/B 15» на одной базовой линии; Cancel, ⌘Q штатно. Полный `ctest -LE perf` — 78/78. Проверено и на временном probe-приложении (view 84, лист 529): оба ряда в первом кадре видимы, без ручного растяжения.
## 2026-12-16 — Живая приёмка logout на текущей сборке

**Стенд.** `build/bred4.app` открыт с `~/bred4_accept/logout_sample.txt` (persistent-каталог, не `/tmp` — macOS 27 чистит `/tmp` при загрузке), в буфер введён маркер `LOGOUT-ACCEPT-161216`; dirty, через 3 с debounce появился контейнер `rec-4462-1797430265.brd` (286 байт, 0600) в `~/Library/Application Support/Bred4/Recovery`.

**Logout.** Apple → Log Out → диалог loginwindow (галочка «Reopen windows» снята) → подтверждение: bred4 завершился без диалога, контейнер пережил выход; после входа `who` — console 18:12, на диске файл без маркера.

**Restore.** Старт без аргумента → prompt `Restore / Discard / Cancel` (одиночный контейнер, как в дизайне). Restore вернул буфер: окно `logout_sample.txt`, каретка Ln 2 Col 3, текст с маркером; лог `recovery: restored untitled` — это no-arg ветка `startupUntitled` (путь берётся из метаданных контейнера), не дефект. Save записал файл (первая строка `LOGOUT-ACCEPT-161216`), контейнер удалён; Quit → `flo exit: 0 live blocks, 0 bytes`, exit 0.

**План.** Пункт «реальный logout/shutdown mac» в шапке `PLAN.md` и строка про recovery-приёмку в разделе M9 были устаревшими (реальный logout/shutdown/restart и fast user switching пройдены 11.12/14.12, теперь повторены 16.12) — поправлены; закрытие — без правок кода.
## 2026-12-16 — CentOS `lp` перенесён в backlog

**Решение.** Живая приёмка tty-печати (`br4` → `lp` CUPS → бумажный принтер) на CentOS 7 снята с открытых приёмок и перенесена в backlog: Linux-машины с принтером нет ни у автора, ни у тестеров. Код пути готов (`tty_print`/`tty_print_exec`, exec `lp`/`lpstat` без shell), что можно было проверить без железа — проверено 09.12 (PDF/FontFile2/CUPS-фильтр, `docs/notes/print_probe_tty_2026-12-09.md`).

**Что ждём.** GitHub issue от тестеров, если на их Linux/CUPS печать поведёт себя не так; при появлении железа — прогон `lp` на реальный принтер и отдельно машина без cups-filters (ожидается внятный отказ `TTY_PRINT_SUBMIT`, без зависания).

**Документы.** PLAN: пункт убран из шапки живых приёмок, добавлен в «Backlog (после v1)»; REQUIREMENTS T17 — строка статуса дополнена. Код не менялся.
## 2026-12-16 — mac-принтер в backlog, разбор cancel и live GDI `--out`

**mac-принтер.** Принтера на mac-машине нет (как и Linux-машины с принтером); живая приёмка mac-печати на бумаге снята с открытых и перенесена в backlog с чеклистом на будущее (PHYSICALOFFSET, рамка/поля, 300/600/1200 dpi, copies/collate, дуплекс, отмена из очереди CUPS, спул); до появления железа — GitHub issue от тестеров. PLAN/REQUIREMENTS поправлены, код не менялся.

**Cancel — что и где проверяемо.** На mac своего cancel у приложения нет: `NSPrintOperation`/AppKit владеет заданием, наш код только `abort()` на quit/close; Cancel в панели до печати уже прогнан живьём — отдельная проверка на принтере ничего не добавит. На Windows отмена — наша: в GDI-цикле атомарный флаг между страницами + `SetAbortProc` (возврат `!cancel`, `SP_OUTOFDISK → FALSE`), ровно один `AbortDoc`, HDC/DEVMODE освобождаются на UI-потоке после join; в окне печати IDOK во время задания = Cancel, Close/Esc — cancel+close. WinRT — `Cancel()` между `AddPage` (проба A2: S_OK ~0.5 мс, Close → `0x8007003F`, частичный PDF 0 байт). Проверяется без бумаги на Windows: длинный документ (1000 страниц ≈ 100 с) на «Microsoft Print to PDF»/XPS Writer → Cancel в окне посреди задания, а также пауза очереди и отмена из очереди (путь abort-proc). Делать это на Windows-машине/VM по §8 handoff'а GDI; на mac проверять нечего.

**live GDI `--out`.** Headless-путь Win7 GDI: `bred4.exe --print FILE --printer "<driver>" --out x.pdf` — `DOCINFO.lpszOutput` пишет в sibling temp, после `EndDoc` `win_file_temp_commit` (ReplaceFileW/MoveFileExW) двигает файл на запрошенный путь; «live» = через реальный драйвер (MS Print to PDF/XPS), не через фейковые ops `test_print_gdi_win32`. Windows-only, бумага не нужна; цель — подтвердить на релизной сборке, что GDI-задание и commit `--out` живы с настоящим драйвером.

## 2026-12-18 — mac-прогон после этапа P2 Win32: 78/78

**Что притянуто.** `git pull` `e79269b..5d0e8cd` (73 файла, +5861/−158): остаточные P2 Win32-аудита 14.12 (Settings при отказе записи, promotion pane, activation-stat для remote, capture при wrap-toggle, Alt+F4/SC_CLOSE find-попапа, D3D max_dim по feature level + кламп/пересоздание target, GDI-печать поколениями + orphan-список, WinRT `try_to_lock`), живая приёмка Win7 (GDI/`ReleaseStatic`/XPS), стенд `tools/accept_win7`, handoff 15:58. Mac эту партию ещё не видел: в `main` есть core-правки (`brd_edit_clip.c` — граничный guard clipboard, `brd_edit_move.c`/`brd_edit_state.h` — two-stage Home/End), которые гонялись только на Windows.

**Сборка.** `./build.sh Debug` — exit 0, 119 шагов, все шесть Swift-таргетов и `bred4.app` собраны; единственное сообщение — `ld: warning: ignoring duplicate libraries: 'libbred4_core_test.a'` при линковке `test_tty_app` (предупреждение линкера, не `-Werror`-диагностика). Полная пересборка, а не инкремент — после pull'а это обязательно (mtime-ловушка из facts-macos).

**Гейт.** `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed**, 87.6 с (core 66, fast 75, policy 11, slow 3, tty 12). Число совпало с Windows-прогоном 18.12 (78 блокирующих). Core-правки на mac-линии чисты; блокер «mac-прогон до тега» снят.

**Дальше.** Бамп 0.3.0, release notes, `gate.bat release`, `ReleaseStatic` + full, tty Release в WSL, `VersionInfo`, тег — на Windows-машине и только по явному указанию автора. Код после этого прогона не меняется.

## 2026-12-18 — Отображаемое имя Bred4 (mac bundle) и tty About

**Задача автора.** В отображаемых именах — `bred4` с большой буквы: `Bred4`. Название проекта, exe/ELF, идентификаторы, пути и имена файлов не трогать. Выбранные поверхности: имя приложения в mac-GUI (CFBundleName) и строка About-бокса в tty.

**Правки.** `CMakeLists.txt` — `MACOSX_BUNDLE_BUNDLE_NAME bred4` → `Bred4` (шаблон `Info.plist.in` подставляет его и в `CFBundleName`, и в `CFBundleDisplayName`): меню app-меню теперь «About Bred4»/«Hide Bred4»/«Quit Bred4», так же About-панель и имя в Dock; `OUTPUT_NAME` остался `bred4`, поэтому бандл — `bred4.app`, исполняемый — `Contents/MacOS/bred4`. `AppController.swift` — фолбэк `appName` `"bred4"` → `"Bred4"` (срабатывает только если в бандле нет CFBundleName). `tty_settings.c` — строка About-бокса `br4 <ver> - bred4 terminal line` → `br4 <ver> - Bred4 terminal line`; `br4` в ней — имя ELF и оставлено.

**Проверка.** `./build.sh Debug` — exit 0; в собранном `build/bred4.app/Contents/Info.plist` `CFBundleName`/`CFBundleDisplayName` = `Bred4`, `CFBundleExecutable` = `bred4`. `ctest -LE perf` — **78/78** (75.6 с), включая `TtyApp.AboutOverlayShowsVersionAndCloses`. Windows-линия не менялась: там титул уже `... - Bred4 <version>`, About-заголовок `About Bred4`.

## 2026-12-18 — GUI-приёмка mac: отображаемое имя Bred4

**Запуск.** По прямой просьбе автора: `open -n build/bred4.app --args /tmp/bred4_gui_accept/accept.txt` (два инстанса за прогон, оба закрыты через меню).

**Имя.** Система регистрирует приложение как `Bred4` (`listApps`: `com.bred4.app` → `Bred4`); app-меню — «About Bred4», «Hide Bred4», «Quit Bred4»; на скриншоте menubar читается `Bred4 File View Edit`. Панель About: иконка, «Bred4», «Version 0.2.1 (1)», «Copyright © 2026 Klug76. MIT License.». Заголовок окна документа не менялся — имя файла (`accept.txt`).

**Рендер и ввод.** Кириллица, CJK, ZWJ-эмодзи с RI-флагом, табы, trailing spaces — рисуются; `End` двигает каретку (`Ln 1, Col 21`), статус-бар: `UTF-8`, `LF`. **`1 err` в статус-баре — не дефект имени:** в приёмочном файле есть строка с табами, `brd_lang_sniff` (`src/core/lex/brd_lang.c:163-176`) определяет содержимое как TSV, а TSV-валидатор видит разное число колонок.

**Выход.** Оба инстанса закрыты пунктом меню; в unified log по одному `flo exit: 0 live blocks, 0 bytes` (16:12:10 и 16:12:28), приёмочный файл не изменён (239 Б, mtime тот же).

## 2026-12-19 — pull 0.3.0: починена mac-сборка (include и bridging)

**Что притянуто.** `git pull` `58d4647..0ce2696` (48 файлов, +4938/−1182, тег `v0.3.0`): релиз 0.3.0, SystemVerilog-диагностика и лексер (missing semicolon/comma/separator, assertions и новые ключевые слова, checker/endchecker, inline instances и header imports), подсветка вложенных и несбалансированных скобок, вписывание цветных эмодзи в слот, планы/аудит поднятия прав при сохранении, стенды accept_vm/accept_win7.

**Что сломалось на mac.** `./build.sh Debug` упал на `tty_render.c`: `BRD_BRACKET_MATCH`/`BRD_BRACKET_UNMATCHED` без `#include "core/brd_bracket.h"`. После починки упали Swift-таргеты: `EditView.swift` ссылается на `BRD_BRACKET_MATCH`/`BRD_BRACKET_UNMATCHED`, но bridging-umbrella `bred4core.h` не включал `core/brd_bracket.h`.

**Правки.** Добавлены include `core/brd_bracket.h` в `src/platform/tty/tty_render.c` и в `src/platform/mac/bridging/bred4core.h`.

**Проверка.** `./build.sh Debug` — exit 0; `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed**, 94.0 с.

## 2026-12-19 — mac DebugAsan после pull 0.3.0: 66/66

**Запуск.** `./build.sh DebugAsan` — exit 0, Swift/GUI-таргеты в санитайзер-дерево не собираются; smoke `test_core` прошёл.

**Результат.** `ctest --test-dir build/DebugAsan -LE perf --output-on-failure` — **66/66 passed**, 99.0 с; ошибок ASan нет. Покрыты новые `test_brd_bracket`, `test_brd_diag`, `test_brd_lex_a_doc` и остальной блокирующий набор.

## 2026-12-19 — GUI-приёмка mac: подсветка вложенных и несбалансированных скобок

**Запуск.** По разрешению автора: `open -n build/bred4.app --args /tmp/bred4_gui_accept/brackets.txt` (`alpha (beta [gamma {delta}]) omega`, `unclosed (paren here`, `stray ] closer here`, `matched [pair] here`).

**Проверка.** Каретка в `gamma` (без скобки под кареткой): подсвечена охватывающая пара `[` `]` цветом bracket; каретка на `[` в `matched [pair]`: подсвечена пара `[` `]`; каретка на одиночной `(` в строке 2 и одиночной `]` в строке 3: подсветка цветом ошибки (только сама скобка). Позиции в статус-баре подтверждены (`Ln 1, Col 15`; `Ln 2, Col 10 U+0028`; `Ln 3, Col 7 U+005D`; `Ln 4, Col 9 U+005B`).

**Выход.** `Cmd+Q`, процесс завершён; в unified log `flo exit: 0 live blocks, 0 bytes`; приёмочный файл не изменён.

## 2026-12-19 — mac: усилена волнистая линия диагностики и бейдж номера строки

**Что сделано.** В `RowPainter.drawDiags` параметры зигзага масштабируются от `metrics.scale`: толщина `1.5 * unit`, амплитуда `1.5 * unit`, шаг полуволны `3 * unit`, round join/cap (было 1 px / 1 px / 2 px). В `drawGutter` убран `drawDiagMarker` (красный квадрат у левого края); для `row.isLineStart && row.hasDiag` под номером рисуется полупрозрачный `theme.error` (alpha 0.22) rounded rect: `padX = min(2 * unit, max(1, gutterPad - unit))`, `padY = unit`, радиус `min(3 * unit, height / 2)`. Номер рисуется поверх обычным цветом; wrapped-продолжения без номера бейдж не получают. Изменены только `src/platform/mac/render/RowPainter.swift` и `tests/test_render_mac.swift`.

**Тесты.** `testDiagPainting` проверяет усиленный зигзаг (пиксели выше старой амплитуды), tint-бейдж справа от номера и у верха, белые поля сверху/снизу и слева, тёмные пиксели цифры поверх фона. `./build.sh Debug` — exit 0; `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed**, 81.9 с.

**GUI-приёмка.** `build/bred4.app` с `/tmp/bred4_gui_accept/diag.json` (ошибки на строках 2, 3, 12, 13): в светлой и тёмной теме видны усиленные красные волны и розовые rounded-rect подложки под номерами (1- и 2-значными), красной точки слева нет; тема возвращена в System; `Cmd+Q` → `flo exit: 0 live blocks, 0 bytes`, файл не изменён.

## 2026-12-21 — pull f51e612: проверка mac после win32/tty-правок

**Что притянуто.** `git pull` `5eddb55..f51e612` (45 файлов, +2037/−143): Win-лог перенесён в `%LOCALAPPDATA%\Bred4\bred4_dbg.log` + `BRED4_LOG_FILE`, тихий Release-выход tty, Win32-диагностика (бейдж под номером и масштабируемый зигзаг), рекурсивный `win_file_dir_ensure`, рекурсивный `tty_file_make_dir`, `tty_render` красит номера строк с диагностикой в `theme.error`, планы/аудит/handoff. Mac-код (`src/platform/mac`, `src/core`) не менялся, но затронуты разделяемые tty-исходники (`tty_app.c`, `tty_render.c`, `tty_file_io.c`, `tty_main.c`), tty-тесты (`test_tty_app`, `test_tty_file_io`, `test_tty_scan`), `CMakeLists.txt` (win-цели) и `tests/check_fs_policy.cmake`.

**Проверка.** Переконфигурен `build/` (Ninja Debug), `cmake --build build --parallel` — без ошибок; `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed** (82.4 с), `ctest -L perf --repeat until-pass:3` — **2/2 passed** (4.3 с). Правок для mac не потребовалось.

## 2026-12-21 — Release-прогон перед тегом 0.3.1: починен swiftc-краш `GlyphBatch`

**Что случилось.** По просьбе автора (на Windows-машине готовится тег 0.3.1) запущен Release-набор: `cmake -S . -B build/Release -G Ninja -DCMAKE_BUILD_TYPE=Release`, сборка упала — `swiftc` 6.4.2 (Xcode 27.2, macOS 27.2.1) падал с `signal 6` / `SIL verification failed: read-only scope invalidated by a local write` в `EditView.draw(_:)`; все Swift-цели (9 mac-тестов и `bred4_mac`) не собирались. Mac-исходники pull не менял — дефект пришёл с E24-2 (`cfbc0f1`, 14.12): после того коммита Release не собирался.

**Причина и фикс.** В `CoreTextGrid.GlyphBatch.append` (`src/platform/mac/render/CoreTextGrid.swift`) заполнение переиспользуемого массива `scratch` шло поэлементной записью `scratch[index] = CGPoint(...)` в цикле; под `-O -wmo` оптимизатор оставлял `load_borrow` и делал `load [take]` того же storage, SIL-верификатор падал. Заполнение переведено на `scratch.withUnsafeMutableBufferPointer { buf in ... }` — тот же буфер без COW-мутации в цикле.

**Проверка.** Release: сборка 115/115; `ctest --test-dir build/Release -LE perf --output-on-failure` — **78/78 passed** (80.7 с), `ctest -L perf --repeat until-pass:3` — **2/2 passed** (1.8 с). Debug после правки: сборка без ошибок, **78/78 passed** (82.3 с), perf **2/2 passed** (4.2 с).

## 2026-12-22 — mac: WARN-диагностики (severity, жёлтая волна/бейдж, статус, tooltip)

**Что сделано.** После pull `39f39d8..78ddea06` (Win32/TTY уже с WARN, mac в handoff) реализован mac-срез: `DiagMark.severity` (default error) и `PaintRow.diagSeverity: UInt8?` в `RowSource.swift`; `RowPainter.Theme.warn` (light `0.749/0.533/0.012` = #BF8803, dark `0.800/0.655/0.000` = #CCA700), `diagSegments` вычитает error-клетки из warning-интервалов, error-зигзаг рисуется красным, warning — жёлтым, бейдж gutter выбирает `theme.warn`/`theme.error` по severity логической строки (`isLineStart`). `EditView.diagnostics()` мапит `span.severity`, считает severity всей логической строки (для wrapped-строк), `updateStatus` пишет `N err`/`M warn` с `+` при truncation, `view(stringForToolTip:)` при перекрытии предпочитает error (gutter — первый error-спан). `MacSession.diagCounts` отдаёт `(errors, warnings)` через `brd_diag_counts`; `diagCount` остался общим для меню/F8.

**Тесты.** `test_render_mac`: `testDiagPainting` обновлён под `diagSeverity`; добавлены `testDiagWarningPainting` (`/ x` в SV → 0 err / 1 warn, жёлтый зигзаг и жёлтый tint-бейдж, не красный) и `testDiagErrorWinsOverWarning` (HTML `<div><legend>x\n` → 2 err / 1 warn, красный зигзаг без жёлтого, красный бейдж). `test_view_mac`: `testDiagWarnStatusAndTooltip` — CSV `a,b,c\nx,y\n` → статус `1 warn` и tooltip спана/gutter; HTML → `2 err 1 warn`, tooltip в перекрытии и gutter отдают error. `./build.sh Debug` — exit 0 (Swift warnings нет); `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed** (93.1 с).

## 2026-12-22 — GUI-приёмка mac: WARN-диагностики (жёлтая волна/бейдж, статус, приоритет error)

**Запуск.** По просьбе автора (`Проведи GUI приемку`) `build/bred4.app` открыт тремя инстансами: `open -n build/bred4.app --args <fixture>`; окна закрыты штатно через Cmd+Q (CUA), каждое завершилось `flo exit: 0 live blocks, 0 bytes` в unified log.

**Проверка.** CSV `warn.csv` (`a,b,c\nx,y\n`): на строке 2 жёлтая волна под `x`, жёлтый полупрозрачный бейдж за номером 2, статус `1 warn`. HTML `overlap.html` (`<div><legend>x\n`): красные волны под `<div` и `<legend`, предупреждение перекрыто ошибкой и жёлтым не рисуется, бейдж строки 1 красный, статус `2 err 1 warn`. SV `warn.sv` (`/ x\na / b\n`): на строке 1 жёлтая волна под `/` и жёлтый бейдж, строка 2 `a / b` без диагностики, статус `1 warn`. Файлы не изменялись (Save disabled). Тултип мышью через CUA не проверялся (hover-действия нет), покрыт `test_view_mac`.

## 2026-12-22 — mac: display-чекбоксы Settings (Line Numbers / Word Wrap / Show Invisibles)

**Что сделано.** В `SettingsWindow.swift` добавлены три display-чекбокса `Line Numbers` / `Word Wrap` / `Show Invisibles` (высота окна 360 → 460): `show()` заполняет их из store, `displayChanged()` пишет `lineNumbers`/`wrap`/`invisibles` через `settings.update` и зовёт `onChange`, `syncViewToggles()` обновляет чекбоксы из store. `AppController.settingsChanged()` теперь разносит display-значения store по всем панелям через новый `EditView.applyDisplay(lineNumbers:wrap:invisibles:)` (`setShowLineNumbers`/`setWordWrap` + `state.setShowInvisibles` с `refreshStatus`/`needsDisplay`), так что переключатель из Settings действует и в split; View-тоглы (`toggleLineNumbers`/`toggleInvisibles`/`toggleWordWrap`) после записи store зовут `settingsWindow?.syncViewToggles()`. View-меню и Settings пишут одни поля, checkmark меню читает обновлённые значения панелей.

**Тесты.** `test_view_mac`: новый `testSettingsDisplaySync` — на split-панелях применяются оба набора (off/on/on и on/off/off), проверяются `showLineNumbers`/`wordWrap`/`state.showInvisibles` обеих панелей; persist этих полей уже покрыт `testSettingsStore` в `test_session_mac`. `./build.sh Debug` — exit 0 (Swift warnings нет); `ctest --test-dir build -LE perf --output-on-failure` — **78/78 passed** (84.3 с). Живая GUI-приёмка окна Settings (клики/чекбоксы/View-меню) не запускалась — только с разрешения автора.

## 2026-12-22 — GUI-приёмка mac (Settings display toggles) и TTY-приёмка (br4 view toggles) + фикс wrap-полей

**GUI-приёмка mac.** Запуск `open -n build/bred4.app --args /tmp/bred4_gui_accept_2026-12-22/settings_toggle.txt`; Settings открыт ⌘, (CUA/AX): чекбоксы Syntax highlighting / Structural diagnostics / Error tooltips / Line Numbers / Word Wrap / Show Invisibles, окно 679×492 без обрезки. Снятие Line Numbers убирает gutter в редакторе; снятие Word Wrap/Show Invisibles — длинная строка перестаёт переноситься, точки/стрелки исчезают. View-меню (⌘⇧L) при открытом Settings возвращает Line Numbers в редактор и чекбокс в Settings = 1 (`syncViewToggles`). После ⌘Q в `settings.ini` записано `line_numbers=0, wrap=0, invisibles=0`; после перезапуска состояние восстановлено (gutter/wrap/invisibles off), чекбоксы Settings 0/0/0. Оба инстанса завершились `flo exit: 0 live blocks, 0 bytes` (unified log, subsystem com.bred4.app); App Support восстановлен из бэкапа после приёмки.

**TTY-приёмка (pty, реальный `build/br4`).** Одноразовый `/tmp/bred4_tty_accept_2026-12-22/accept.py` (pty 24×90, `XDG_CONFIG_HOME` во временном каталоге с копией `settings.ini`; пользовательский `~/.config/bred4` не трогался). Сценарий: старт (gutter on, invis on, wrap off) → Ctrl+_ split (обе панели) → Alt+Z wrap on (WRAP в статусе, перенос в обеих панелях) → Alt+8 invis off (маркеры исчезли в обеих) → View → Show Line Numbers снять (в обеих панелях номера исчезли) → Ctrl+Q. После выхода `settings.ini`: `invisibles=off wrap=on gutter=off`, `color`/`ambiwidth` и значения `[print]` сохранены (`on/off` нормализованы в `1/0`); `flo exit: 0 live blocks, 0 bytes`. Перезапуск: WRAP восстановлен, invisibles off, gutter off; выход чистый, `settings.ini` не изменился. Итог 28/28 проверок.

**Найден и исправлен баг wrap-полей.** Под wrap строки экрана ниже документа повторяли последнюю строку: `brd_wrap_visual_to_row` клампит `vrow >= brd_wrap_total_rows` к последней строке, а `tty_render.c` (`fill_row`, `render_gutter`) не проверял диапазон — на пустой последней строке повторялся номер гуттера, на текстовой — текст. Фикс: guard `(int64_t)vrow < (int64_t)brd_wrap_total_rows(wrap_state)` в обеих ветках; регресс `TtyApp.WrapRowsBelowDocumentStayBlank` (alpha/beta + Alt+Z, строки 3+ пусты, нет текста/номера). После фикса pty-прогон 28/28; `./build.sh Debug` ок, полный `ctest --test-dir build -LE perf` — **78/78 passed** (79.7 с).

**Terminal.app smoke.** `run.command` с временным `XDG_CONFIG_HOME`: br4 рисуется в Terminal.app (гуттер 1..5, invisibles ·/↓/→, статус), Ctrl+Q — штатный выход, в окне `flo exit: 0 live blocks, 0 bytes`; Term.app закрыт, фоновых процессов не осталось.

## 2026-12-23 — pull v0.3.2 / TTY elevated-save: mac-сборка и тесты

**Что притянуто.** `git pull --rebase` `9c2056e2..59e96561` (30 файлов, +4616/−45; тег `v0.3.2`): TTY elevated-save Linux-first (`tty_elevate.[ch]`, `tty_sha256.[ch]`, расширение `tty_file_io.[ch]`, `TTY_CONFIRM_ELEVATE` в `tty_prompt`/`tty_keys`/`tty_session`/`tty_main`, `tests/test_tty_elevate.c`, 4 новых `Elevate*` сценария в `test_tty_app`), план ред. 3, архитектура/факты/лог, handoff `handoff-2026-12-23-145614.md`.

**Что починил для mac.** 1) `tests/test_tty_elevate.c`: `Sha256Fd` был под `#if defined(__linux__)` внутри тела — на mac `utest_result` неиспользуем и `-Werror` валит сборку; тело разгваржено (tty_sha256_fd — общий POSIX pread). 2) `tests/test_tty_app.c` `ElevateSaveAsRollsBackPathOnCancel`: после `tty_app_load` `sess.path` канонизирован `realpath` (`/var/folders` → `/private/var/folders`), сравнение с исходной строкой `orig` падало; сравнение переведено на `realpath(orig)` (как в тесте симлинк-канонизации).

**Проверка.** `./build.sh Debug` — exit 0; `ctest --test-dir build -LE perf --output-on-failure` — **79/79 passed** (82.3 с), включая `test_tty_elevate` (на mac 5 обще-POSIX кейсов), `test_tty_app` (232/233 + фикс = 233/233), `fs_policy_tty`, `test_hermetic`, `policy_selftest`. Ручной sudo-чек-лист плана (Linux-only) на mac неприменим — остаётся WSL/Linux.
