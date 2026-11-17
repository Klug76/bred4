## 2026-11-17 — Исправления по аудиту E6/paste + block-monkey

**A1 (P2) исправлен.** Paste-конверсия при клипе с завершающим EOL больше не трогает строку-хвост приёмника: в `win_edit_cmd_paste` флаг `clip_ends_with_eol` (пустой последний сегмент, `pad_last == 0`) снимается до `free(seg)`, `conv_r1` уменьшается на 1. Тесты `Edit.PasteTrailingEolKeepsTailLineIndent`, `Edit.PasteTrailingEolKeepsLineRemainder` (одна undo-запись, хвост байт-в-байт). Первая версия патча читала `seg` после `free` — поймано новыми тестами.

**A2/A4 закрыты доками, A3 поправлен.** ARCHITECTURE §10: тай Auto (spaces==tabs → табы), мега-строки не образцы, multi-step OOM-конвенция paste. handoff §2: `Edit.Paste*` = 12 (8 конверсионных + 4 общих). В аудит добавлен раздел «Статус исправлений» с A1–A5.

**A5 (P2, новая находка block-monkey).** `exec_block_move` клампил строку только снизу: `Alt+Shift+↓` на последней строке строил BLOCK с `blk_r1 >= line_count` (инвариант поймал на сиде 0x12345678). Добавлен верхний кламп в `win_edit_move.c`; тест `Edit.BlockMoveClampsAtLastLine`. Edit-набор теперь 251/251.

**Новый monkey.** `tests/test_monkey_block_win32.c` (+ CMake, метка fast;win32): `MonkeyBlock.sample_lang_jpBlockPasteOps`, 2 фазы × 1200 ops, сид 0x5EEDB10C (env-override). Поток `MONKEY_OPS_BLOCK` в `monkey_common.c` (режимное поле; базовые потоки не изменены): явные BLOCK-прямоугольники через `win_edit_debug_set_block`, `BRED4CMD_BLOCK_*`, block-ввод/Delete, Tab/Shift+Tab через `win_edit_debug_tab`, случайные STREAM-выделения, copy/cut/paste; клип с ведущими пробелами/табами, в ~50% с хвостовым EOL — прямо упражняет A1; по фазам чередуются explicit Tabs/Spaces и vspace. В `monkey_invariants` добавлены BLOCK-проверки (ряды в документе, `c0 <= c1`, `caret_cell >= 0`, BLOCK не под wrap). Прогнано с `BRED4_MONKEY_VALIDATE=1`: default, 0xDEADBEEF, 0x12345678, 0xA5A5A5A5, 0xFFFFFFFF; базовый и split monkey зелёные.

**Верификация.** `build.bat Debug`; `test.bat fast` 51/51; `gate.bat` **52/52 + perf 3/3** (stress 12,68 с); ctest 55 записей, ARCHITECTURE §11 обновлён (52 блокирующие, fast 51, Win32 18). Release/ASan не запускались. **Ротация memo:** запись аудита → `archive/memo-full-2026-11-17e.md`; файл по-прежнему ~48 КБ из-за разросшегося «Дежурного» — нужна ручная чистка.

## 2026-11-17 — аудит плана column clipboard (Т14) без реализации

Аудит `docs/notes/plan_column_clipboard_2026-11-17.md` против кода (`win_edit_clipboard.c`, `win_edit_block.c`, `win_edit_cmd_paste`, `can_copy`) и исходников VS Code (`clipboardUtils.ts`, `cursorTypeEditOperations.ts` `PasteOperation`, `columnSelectionPasteCommand.ts`, `viewModelImpl.getPlainTextToCopy`). Реализация не начата.

**Подтверждения плана.** VS Code пишет `vscode-editor-data` всегда при copy из редактора (JSON version 1); колоночный copy действительно рвёт строки без добивки (строки блока = отдельные range'ы мультикурсора), `isBlock` = column-select. Дефолт `multiCursorPaste='spread'`: при `isBlock` + одном курсоре — колонковая вставка; `multicursorText.length==M` — распределение построчно; иначе — весь текст в каждый курсор (Совпадает с матрицей для немаркированных клипов). За EOF VS Code дописывает строки с паддингом — как в плане.

**Отличия от VS Code (найдены в аудите):** (1) маркерный клип N≠M на BLOCK — план клиппит (N<M очистка остатка, N>M игнор), VS Code на M курсорах дублирует весь текст; несимметрично с собственной веткой «без маркера N≠M → дубль»; (2) колоночная вставка в каретку — план вставляет рваные строки как есть, VS Code добивает до прямоугольника (`_padTextToBlockWidth` до max ширины строк клипа); (3) под wrap план деградирует в потоковую вставку, VS Code вставляет колонкой; (4) нет `pasteOnNewLine`/`emptySelectionClipboard` (копирование пустого выделения строкой); (5) overtypeOnPaste не поддержан; (6) VS Code срезает хвостовой EOL в spread-режиме перед подсчётом строк — план считает пустой хвостовой сегмент строкой.

**Пробелы матрицы:** пустой клип + BLOCK (сейчас drop_block без правок — надо no-op без снятия блока); маркер + stream-выделение (VS Code: первая строка заменяет выделение, остальные колонкой); indent-конверсия для «маркер|каретка» явно не зафиксирована; позиция каретки при N≠M-дубле («активная строка» + N−1 строк) неоднозначна; лимит на M×N-дублирование не оговорён.

## 2026-11-17 — уточнения по column clipboard: табы, клавиши, каретка, undo

Уточнения к аудиту плана (ответы на вопросы автора). **Табы:** copy разворачивает в пробелы ЛЮБОЙ таб внутри прямоугольника (не только краевой): `win_block_copy_text` — `spaces = cl->kind == BRD_CLUSTER_TAB` (win_edit_block.c:461); при delete/cut полностью покрытый таб удаляется, краевой режется на пробелы (`block_row_span`); paste вставляет табы клипа байтами, поэтому round-trip copy→paste табы не восстанавливает (становятся пробелами) — формулировку плана «краевой таб» надо расширить. **Клавиши:** блок — Shift+Alt+стрелки (win_edit_edit.c:1523-1526), Alt+drag (win_edit_input.c:988), Shift+клик при активном блоке двигает активный угол (win_edit_input.c:980); Shift+Alt+клик попадает в ветку `if (shift)` и работает как Shift+клик (Alt игнорируется), т.е. создать блок этим жестом с нуля нельзя. **Снятие:** обычный ЛКМ-клик, Esc (BRED4CMD_ESCAPE), навигация без Shift (drop_block, win_edit_move.c:139), любая правка; copy блок не снимает, cut снимает. **Каретка:** после вставки — одна, в конце вставленного на активной строке (план); многострочная каретка = мультикурсор Т14 backlog, в этом этапе нет. **Undo:** одна группа для всех веток матрицы (включая N≠M: серия удалений + вставки), pre-snapshot с BLOCK возвращает блок и каретку; redo — тоже одна запись; round-trip без правок не создаёт undo-записи.

## 2026-11-17 — план column clipboard: приняты правки (добивка, wrap)

По итогам обсуждения план `docs/notes/plan_column_clipboard_2026-11-17.md` уточнён (реализация не начата). **Правая добивка:** при вставке маркерного клипа в каретку все строки добиваются пробелами до ширины самой длинной (клетки от `c0`, tab-aware; как `ColumnSelectionPasteCommand` в VS Code), включая EOF-дописывание; при замене BLOCK правой добивки нет — payload заменяет `[c0,c1)` как есть, round-trip сохраняется. **Word wrap:** маркер больше не игнорируется — колоночная вставка в каретку идёт по логическим строкам, клетка каретки через `edit_cell_of_col` (BLOCK под wrap недоступен, поэтому других веток нет); тост не нужен. Обновлены матрица, Past-EOL, части 2–4, риски и статус плана; тесты: добавить правую добивку ragged-клипа, её отсутствие в BLOCK, колоночную вставку под wrap.

## 2026-11-17 — пустой клип при BLOCK: решение

Принято правило: paste = замена выделения содержимым буфера. Клип 0 байт на BLOCK (`c1>c0`) очищает прямоугольник построчной заменой пустого payload (эквивалент Delete), одна undo возвращает текст и блок; без выделения пустой клип — no-op. Клип из одних EOL (`"\r\n"`) пустым не считается: N пустых строк по общей матрице (на BLOCK — очистка, на каретке — колоночная вставка пустых строк). Блок нулевой ширины в bred4 не существует (degenerate снимается), поэтому «ширина 0 → no-op» сводится к «нет выделения». План обновлён: решения автора, матрица/общее правило, Часть 2 (n==0 до drop_block), Часть 3 (тесты), Часть 4, статус.

## 2026-11-17 — маркер над stream-выделением: решение

Принято: MSDEV-маркер приоритетнее типа выделения. При stream-выделении сначала штатно удаляется выделение (каретка после `edit_txn_delete` уже в начале диапазона), затем выполняется колоночная вставка от этой клетки — как VS Code/VS/N++/Scintilla. Отдельная логика «первая строка заменяет выделение» не нужна: удаление+вставка от начала даёт тот же текст. План обновлён: матрица (новая строка «Маркер | Stream-выделение»), решения автора, Часть 2, Часть 3 (тесты: однострочное и многострочное выделение, схлопывание), Часть 4, статус.

## 2026-11-17 — N≠M на BLOCK: выбран VS Code-дубль

Решение: для маркерного клипа N≠M поверх BLOCK (и немаркированного — единая семантика) весь фрагмент заменяет прямоугольник на каждой из M строк, рост (N−1)·M, одна undo; каретка — одна, в конце последнего дубля на активной строке блока (`active_row + N − 1`), мультикурсор не создаётся. Маркер на BLOCK-цель не влияет (BLOCK = M курсоров). Классическая прямоугольная модель (VS/N++: удалить весь прямоугольник, вставить N строк сверху, хвост M−N теряет текст; VS-каретка — вертикаль N строк) ушла в backlog как опция Classic. Матрица упрощена: строки «маркер/без маркера» для BLOCK объединены. План обновлён: матрица, Общее, Части 2–4, риски, статус.

## 2026-11-17 — табы при copy и хвостовой EOL: уточнение плана

**Табы:** при copy таб, целиком лежащий в `[c0,c1)`, сохраняется как `\t` (как VS Code/VS/Scintilla); таб, разрезанный границей, разворачивается в пробелы на выбранных клетках. Текущий `win_block_copy_text` разворачивает все табы — при реализации менять условие `spaces` на `!full` для таба; существующий тест `BlockCopyTabsWideShortRows` (разрезанный таб) не меняется, добавить `BlockCopyFullTabKeepsTab`. **Хвостовой EOL:** при вставке в BLOCK один завершающий EOL (CRLF как один) отбрасывается до разбора, и для N, и для payload: `"x\r\n"` на 2 строки → N=1 → `x` в обе; `"X\r\nY\r\n"` → `X`/`Y`. В каретку/stream EOL не отбрасывается. План обновлён: решения автора, семантика copy, абзац про EOL, Части 3–4, статус.

## 2026-11-17 — multiCursorPaste: plain-команда; overwrite-paste в Т14

Решение по `multiCursorPaste`: отдельной настройки нет, по умолчанию spread; добавлена команда «Paste as Plain Text» (Ctrl+Shift+V — проверено, свободна; пункт меню Edit `IDM_EDIT_PASTE_PLAIN`), которая игнорирует MSDEV/vscode-editor-data и форсирует full: на BLOCK весь фрагмент вставляется в каждую строку (в т.ч. при N==M, без распределения), на каретке/stream/wrap — обычная потоковая вставка с E5. Затронуты `win_edit_edit.c` (команда/шорткат), `win_main.c`, `win_main_internal.h`, `win_main_menu.c`, опционально `win_toolbar.c`.

Уточнение по табам: по исходникам VS Code `ColumnSelectionPasteCommand` использует `columnFromVisibleColumn`, которая НЕ расщепляет таб, а округляет к ближайшей границе символа; расщепление таба в клетке вставки — поведение bred4, оно точнее держит визуальную колонку, поэтому оставлено, из отличий убрано. Метаданные обычного copy (vscode-editor-data для stream) не добавляем — принято.

Overwrite-paste включён в Т14: раздел «Overwrite-paste (OVR)» в плане (stream без выделения — затирание len кластеров без EOL; выделение приоритетно; BLOCK — как обычная замена; колоночная вставка — построчно, таб по клеткам, wide/суррогат кластером целиком; одна undo). План обновлён: матрица (plain), Части 2–4, файлы, статус.

## 2026-11-17 — Т14 clipboard: реализация колоночного copy/paste

**Форматы.** `win_edit_clipboard.c`: ленивая регистрация `MSDEVColumnSelect`/`vscode-editor-data`, BLOCK-copy пишет оба поверх `CF_UNICODETEXT` (JSON `version:1,isBlock:true,multicursorText`), чтение — MSDEV присутствует ИЛИ JSON `version==1 && isBlock`; fake clipboard получил флаг колонки (`win_edit_use_fake_clipboard_ex`, `win_edit_fake_clipboard_is_column`); `win_edit_can_copy` разрешает BLOCK с `c1>c0`. **Copy.** vspace off — без добивки, vspace on — до `c1`; таб целиком — `\t`, разрезанный — пробелы; частичный wide — пробелы. **Paste (block).** `win_block_paste_rows` в `win_edit_block.c`: N==M/N==1 — построчная замена (per-row payload в `block_build_spans`), иначе full-дубль M×(N−1) через удаление прямоугольника + `brd_doc_insert_block` снизу вверх, одна undo, каретка в конце дубля на активной строке; пустой клип очищает прямоугольник; хвостовой EOL отбрасывается только у клипа без маркера; plain-команда форсирует full. **Paste (каретка/stream).** Колоночная вставка `paste_column`: клетка из `caret_cell`/`edit_cell_of_col` (работает под wrap), split таба, левый паддинг, правая добивка до max ширины, EOF-дополнение, stream-выделение сначала удаляется; plain — потоковая. **Overwrite-paste.** Stream затирает len кластеров первого сегмента (EOL не съедается), выделение приоритетнее, tab-split — сам перезапись; колоночная — построчно тем же правилом. **UI.** `BRED4CMD_PASTE_PLAIN`, Ctrl+Shift+V, пункт Edit «Paste as Plain Text», IDM_EDIT_PASTE_PLAIN. **Попутно:** `restore_sel_state` не восстанавливает BLOCK при включённом wrap (инвариант monkey). **Тесты:** 276 кейсов `test_edit_win32` (новые: маркер/fake, полный таб, block-матрица и dup, пустой клип/past-EOL, EOL-правила, column/каретка/stream/wrap/EOF, plain+hotkey, JSON payload, overwrite stream/column/selection), monkey block 5 сидов + base/split 3 сида с `BRED4_MONKEY_VALIDATE=1` — зелёные. `gate.bat`: 52/52 + perf 3/3. **Ручная проверка:** CUA в сессии недоступен (`requestAccess` → unavailable), exe запускался и закрыт штатно (flo exit: 0), но UI-сценарии и real-clipboard interop не прогонялись — нужен рестарт сессии с Computer Use или ручная приёмка автором (VS Code/Notepad++).

## 2026-11-17 — Т14 clipboard: Release и ASan

**Release:** `gate.bat release` — сборка чистая (`/WX` в Release), 52/52 ctest, perf 3/3. **ASan:** `build.bat DebugAsan` + `test.bat full Asan` — 52/52, отчётов AddressSanitizer/runtime error нет, известный флейк `sample_minified_h_scroll_frames` не проявился. UI-проверка и real-clipboard interop отложены (Computer Use в сессии недоступен).

## 2026-11-17 — миграция SVN → Git

**Что сделано.** Проект `^/bred4` перенесён в Git с сохранением истории: 214 ревизий (r137–r357), авторы и даты сохранены. Клон — `E:\cpp\work\bred4_git`, ветка `main`. SVN-репозиторий заморожен как архив истории до миграции.

**Как переносили.** `git svn clone -r 137:HEAD --trunk=bred4 --authors-file=...`; URL `svn+ssh://svn@192.168.1.6/cpp`, доступ через `C:\Prog\TelNet2\PLINK.EXE` и Pageant (git-svn не принимает `SVN_SSH` с аргументами — воспринимает всю строку как путь к exe). Старая инкарнация `^/bred4` (прототип, r100) исключена: к r136 путь удалён, текущий проект создан в r137. Сообщения 212 коммитов в SVN были пустыми — subject'ы переписаны в `rN` через `filter-branch`, строка `git-svn-id` сохранена в теле; деревья не изменились (tree hash до и после совпал).

**Проверка.** 756 отслеживаемых файлов побайтово совпали с рабочей копией r357 (смешанная 217:357; клон с `core.autocrlf=false`). В клоне: `build.bat Debug` + `test.bat fast` — 51/51.

**Оформление.** Добавлены `README.md` (EN), `README_RU.md`, `LICENSE` (MIT, © 2026 Klug76), `.gitignore` (svn:ignore + артефакты VS/CMake) и `.gitattributes` с `* -text`: в SVN файлы лежат со смешанными переводами строк (`build.bat` — LF, `CMakeLists.txt` — CRLF), автоконверсия git их бы испортила.

**Правила.** В `AGENTS.md` раздел «Контроль версий» переведён на Git (push выполняет только пользователь); в «Дежурном» memo убрано упоминание модификации SVN-репозитория.

**Следующий шаг.** Подмена рабочего каталога `E:\cpp\work\bred4` на git-клон и настройка удалённого репозитория (GitHub).

## 2026-11-17 — миграция SVN → Git: завершение

**Подмена каталога.** Версионированный снимок r357 сохранён в `E:\cpp\work\bred4_svn_frozen` через `svn export` (756 файлов). Git-репозиторий наложен на `E:\cpp\work\bred4`; staging-каталог `bred4_git` удалён. `git status` чистый, `test.bat fast` в рабочем каталоге — 51/51 (существующая сборка `build\` от r357 осталась валидной).

**GitHub.** Добавлен remote `origin` = `https://github.com/Klug76/bred4.git` (приватный репозиторий создаёт пользователь); push выполняет пользователь.

**Ограничение SVN-рабочей копии.** После подмены корень `E:\cpp\work` рассинхронизирован: `svn update` из корня восстановит версионный `bred4` поверх git. Обновлять только подкаталоги других проектов (например, `lex_probe1`), не корень.

## 2026-11-17 — SVN: ^/bred4 удалён из HEAD

**Защита от root update.** `svn:ignore` не действует на версионированные пути, поэтому `^/bred4` удалён из SVN HEAD: узел каталога поднят до r357 (`svn update --depth=empty`), затем `svn rm --keep-local` и commit — **r358**. Локальный каталог (2 ГБ, включая `build` и `.git`) не тронут; `git status` чистый. История r137–r357 остаётся в старых ревизиях и в dump-бэкапе. `svn update` в корне `E:\cpp\work` больше не восстанавливает `bred4`: путь неверсионирован (в `svn status` виден как `?`, как и `bred4_svn_frozen`). Для защиты ignore не нужен.

## 2026-11-17 — CI: релиз по тегу

**GitHub Actions.** `.github/workflows/release.yml`: push тега `v*` (или ручной `workflow_dispatch`) → checkout, CMake configure/build Release x64 (VS generator), `ctest -L core -LE slow` и `-L policy`, stage `bred4-x64.exe`, upload artifact и GitHub Release (`softprops/action-gh-release@v2`, release notes генерируются). Win32-тесты в CI не запускаются — остаются в локальном гейте. Release использует динамический CRT, как локальная Release-сборка.

## 2026-11-17 — CI: проверка workflow

**Ручной запуск.** `workflow_dispatch` (run 44138177548) — 1m53s: Configure, Build Release, Test core, Test policy, Stage, Upload — зелёные; Publish release пропущен (нет тега). Артефакт `bred4-x64.exe` собран на `windows-latest`. Push тега `v*` запускает тот же workflow и публикует GitHub Release.

## 2026-11-17 — правило: commit messages на английском

**AGENTS.md.** В раздел «Контроль версий» добавлено требование: сообщения коммитов — на английском языке. Push разрешён; тег — только по указанию пользователя.

## 2026-11-17 — handoff Т14

Создан `docs/notes/handoff_t14_clipboard_2026-11-17.md`: состояние clipboard-части Т14 (форматы, copy-правила, BLOCK-матрица, колоночная вставка, plain/overwrite, инвариант undo+wrap), точки в коде, зафиксированные решения, остаток (ручная UI-приёмка, real-clipboard interop, мультикурсор/Classic backlog) и команды верификации. Проект уже на Git: рабочее дерево до handoff чистое, HEAD `08711b1`; файл handoff не закоммичен.

## 2026-11-17 — очистка приватных ассетов

**GitHub.** История переписана `git filter-repo`: удалены 9 файлов из приватных проектов (API-dump, PHP/JS/JSON/XML-образцы, WinSCP-скрипт, Haxe-локализация, C++-корпус, CSV-телеметрия); приватные имена и пути заменены нейтральными во всех коммитах. Добавлены сгенерированные аналоги: `sample_mega.json` (1.05 МБ, одна строка), `sample_minified.js` (2.35 МБ, одна строка, ASCII), `sample_lang_jp.hx` (522 строки, CJK), `sample_lang.json`, `sample_lib.xml`, `sample_server.php`, `winscp_sample.txt`, `bench/sample.cpp`, `telemetry.csv`. Тесты и CMake переведены на новые имена, perf-фильтры обновлены. Проверка: `build.bat Debug`, `test.bat fast` — 51/51; старые blob'ы в истории отсутствуют. GitHub-репозиторий пересоздан, запушен чистый `main` (225 коммитов).
