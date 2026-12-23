# План: три класса слово-ранов в `brd_word` (2026-12-23)

Ред. 2: поправки независимого аудита `docs/notes/audit_plan_word_classes_2026-12-23.md`
(verdict approve-with-changes, P1 нет) внесены в шаги 1-6, список тестов и риски.

## Симптом и причина

Строка `"\t\t\t\t\t$r=2"`, каретка в col 0, Ctrl+Del — удаляются 5 табов и `$`.
VS Code удаляет только табы.

`brd_word` (`src/core/brd_word.c:13-30`) делит текст на два класса: WORD
(Alphabetic | Nd | `_` + графемные extends) и «всё остальное» — пробелы, табы,
пунктуация, эмодзи и byte-escapes в одном не-слово-ране. `es_delete_word`
(`src/core/brd_edit_core.c:1488-1549`) удаляет ровно один ран, который пересекает
word-move; для этой строки из col 0 не-слово-ран = 5 табов + `$` (стоп на `r`),
удаляются все 6 байт.

Та же слитность даёт соседние дефекты:

- Ctrl+Del от col 0 на `"// comment"` удаляет `"// "` (VS Code — `"//"`);
- Ctrl+Backspace в `"foo;  "` с конца удаляет `";  "` (ожидается — только
  пробелы);
- внутренняя несогласованность: `"    foo"` → Ctrl+Del удаляет только пробелы
  (стоп на `f`), `"    $r"` → пробелы вместе с `$`.

## Решение

Трёхклассная модель по форме VS Code: `WordCharacterClassifier` относит к
Whitespace ровно Space и Tab, к WordSeparator — пунктуацию, к Regular — слово;
ран никогда не пересекает границу класса. В `brd_word` вводится третий класс:

- **WORD** — буквы/цифры/`_` с графемными extends (без изменений);
- **WS** — ровно `0x20` и `0x09` (как Whitespace=Space/Tab в VS Code);
- **OTHER** — пунктуация, эмодзи, byte-escapes, Unicode-пробелы (U+00A0 и др.).

Контракт «перемещение, double-click и word-delete = ровно один ран» сохраняется:
`es_delete_word`, `es_word_move`, `es_caret_cluster_strict` не меняются.

**Точная формулировка удаления.** Delete удаляет `[каретка, граница рана)` вперёд
и `[начало рана, каретка)` назад; при каретке внутри таба backward-guard удаляет
таб целиком (`es_caret_cluster_strict`, `brd_edit_core.c:1504-1513`) — это
существующее исключение. EOL-склейка (1 байт), виртуальная позиция и undo не
затрагиваются. Win32/TTY/mac зовут один `brd_edit_cmd`, правка в ядре общая.

**Границы паритета с VS Code.** Совпадает форма классов (Whitespace = Space/Tab)
и для ASCII-классов — диапазон Ctrl+Del/Ctrl+Backspace на проверенных случаях.
Наполнение классов иное: у VS Code класс по умолчанию Regular для любого cp вне
ASCII-списка разделителей, т.е. NBSP, эмодзи и типографская пунктуация там
Regular/word, у нас OTHER. Ctrl+Backspace у VS Code включает whitespace-эвристику
только при ≥2 пробельных символах, при одном идёт WordStart и захватывает
предыдущий ран вместе с пробелом — наше осознанное отличие. Ctrl+Del на EOL у
VS Code съедает перевод строки и ведущие пробелы следующей строки, у нас — 1 байт
(существующее расхождение, за скобками). Навигация VS Code пробелы перепрыгивает,
у нас — один ран за нажатие. «Как в VS Code» к этим пунктам не применять.

## Шаг 0 — аудит плана (выполнено)

Отчёт — `docs/notes/audit_plan_word_classes_2026-12-23.md`: verdict
approve-with-changes, P1 нет; поправки P2/P3 внесены в эту редакцию до первой
строки кода.

## Шаг 1 — модель в `brd_word`

`src/core/brd_word.c`:

- файловый enum классов WORD/WS/OTHER;
- `cluster_class()` (`:15`) отдаёт класс: `t[off]==0x09 → WS`; иначе декодированный
  cp: `0x20 → WS`, `cp_is_word() → WORD`, иначе `OTHER`; условие WORD сохраняет
  `c.kind == BRD_CLUSTER_NORMAL` — документированный инвариант «byte escapes never
  words» (`brd_word.h:28`, тест `ByteEscapeIsNeverAWord`);
- `run_start_before()`, `brd_word_next()`, `brd_word_prev()`, `brd_word_expand()`
  (`:56-144`) сравнивают класс на равенство вместо `bool word`; структура обхода,
  snap в extends и byte offsets не меняются;
- `brd_word_cluster_is_word*()` остаются предикатом «класс == WORD» — whole-word
  поиск не меняется;
- комментарии `brd_word.c:13-14` и `brd_word.h:6-13` — три класса; в
  `brd_word_expand` оговорить принятую границу: combining-mark сразу после таба
  (snap уводит на таб) возвращает таб-ран; позиция нулевой ширины мышью
  недостижима, код не усложняем.

Не меняются: `es_delete_word`, `es_word_move`, `es_caret_cluster_strict`; Swift и
TTY-код.

## Шаг 2 — тесты

`tests/test_brd_word.c` (`fast;core`, все платформы):

- шапка файла — три класса;
- `EmojiRunsAsNonWord` (`:117`): `"ok " + 😀 + "!"` → `expand(3)=[3,8)`,
  `next(2)=3`, `prev(8)=3`; пробел больше не входит в ран эмодзи;
- новый `WhitespaceRunsSplit` на `{'a',' ',0x09,'$','b'}`: `expand(1)=[1,3)`,
  `expand(2)=[1,3)`, `expand(3)=[3,4)`, `next(0)=1`, `next(1)=3`, `next(3)=4`,
  `prev(4)=3`, `prev(3)=1`, `prev(1)=0`;
- новый `SpaceWithCombiningMarkIsWhitespace` на `{' ',0xCC,0x81,'$'}`: WS-кластер
  длиной 3, `expand(0)=[0,3)`, `expand(1)=[0,3)` (snap по mark);
- `TabIsNonWord` и остальные тесты — прежние ожидания (проверено по каждому).

`tests/test_edit_state.c` (`fast;core`, покрывает ядро и на Windows, и на mac):

- `DeleteWordFwdSkipsIndentPunctuation`: `"\t\t\t\t\t$r=2"`, (0,0) → `"$r=2"`
  (`es_cmd(BRD_EDIT_CMD_DELETE_WORD_FWD)`);
- `DeleteWordFwdPunctuationRun`: `"// comment"`, (0,0) → `" comment"`;
- `DeleteWordBackWhitespaceRun`: `"foo;  "`, (0,6) → `"foo;"`, каретка (0,4),
  undo возвращает строку;
- `WordRightStopsAtWhitespaceBoundary`: `"\t$r"`, (0,0) → `es_move(&e,
  BRD_EDIT_MOVE_WORD_RIGHT, false)` даёт (0,1) (инвариант delete = move).

`tests/test_edit_matrix_win32.c`, группа `k_word_delete` (`:711`): `cdel-indent-punct`
(`"\t\t\t\t\t$r=2"`, NO_SEL(0,0) → `"$r=2"`), `cdel-space-punct` (`"a  $r"`,
NO_SEL(0,1) → `"a$r"`), `cdel-punct-run` (`"// comment"`, NO_SEL(0,0) →
`" comment"`), `cbs-punct-space` (`"foo;  "`, NO_SEL(0,6) → `"foo;"`),
`cdel-indent-word` (`"\tfoo"`, NO_SEL(0,0) → `"foo"`), `cdel-mixed-ws`
(`" \t$r"`, NO_SEL(0,0) → `"$r"` — пробел+таб один WS-ран); все с `UNDO_OK`
(10 → 16 кейсов внутри теста, ctest-число не меняется).

Без правок, должны остаться зелёными (полный охранный набор): `BrdWord.AsciiRuns`,
`CjkRunsSplitAtSeparators`, `HanAndLatinWithoutSeparatorIsOneRun`,
`DigitsAndUnderscoreJoinWords`, `CombiningMarkStaysWithBase`,
`ByteEscapeIsNeverAWord`, `TabIsNonWord`, `EmptyTextEdges`;
`EditState.ExtendWordLeft` (:296), `WordRightCrossesEol`/`WordLeftCrossesEol`/
`WordRightInLine` (:326/:338/:350), `CtrlBackspaceInsideTabDeletesTab` (:1364),
`DeleteWordBack`/`DeleteWordFwd` (:1407/:1420), `DoubleClickSelectsWordAndDrag`
(:3243), `MovementInvariantSweep` (:858); `Edit.DoubleClickSelectsWord` (:900),
`WordDragExtendsToPointerWord` (:921), `CtrlBackspaceDoesNotLeakControlChar`
(:3174), `CtrlBackspaceDeletesOneWordRun` (:3192),
`CtrlDeleteDeletesWordAndMerges` (:3212); matrix `k_move` word-кейсы (:834-839,
868-871), `k_bindings` (:992-994), invariant-sweep (:1124-1137);
`FindFixture` prefill (`test_find_win32.c:305,724,1070`); `SearchFixture`
whole-word, включая `WholeWordPunctuation` (`test_brd_search.c:368-382,385,731`);
`TtyApp.DoubleClickDragExtendsByWords` (:5538), TTY find-prefill (:3960,5024,
6394,6433); monkey `cbs`/`cdel` (`monkey_common.c:341-342`); mac Swift
`testWordDelete` (:3220), `testWordLineClicks` (:239), word-движение (:177-180) —
не трогаются. Replay-корпус без word-команд.

## Шаг 3 — Win32: сборка, тесты, VM-приёмка

1. `build.bat Debug`; `test.bat fast`; `gate.bat` (Debug + полный ctest +
   non-blocking perf).
2. `build.bat DebugStatic` — требование VM-харнесса.
3. Сценарий **S11 «word delete»**:
   - в существующий `Add-Type` (`driver.ps1:20-87`) добавить P/Invoke
     `keybd_event` (и `MapVirtualKey`, если понадобится), в шапку — строку
     сценария, в диспетчер (`:2014-2026`) — ветку `if (Want 'S11')`;
   - `Invoke-S11` пишет свой файл `C:\testshare\apps\worddel.txt`
     (`[IO.File]::WriteAllText`, UTF-8 без BOM, `"\t\t\t\t\t$r=2"` + CRLF),
     поднимает **свой** экземпляр через `Start-AppEx` (главный `doc.txt` не
     трогает; второй экземпляр допустим, как в S10);
   - `SetForegroundWindow` + обязательный `Step` на `GetFocusOf(main) == edit
     pane` — иначе клавиши уйдут не туда;
   - Ctrl+Del: `VK_CONTROL` down, `VK_DELETE` down/up с `KEYEVENTF_KEYUP`,
     control up; Ctrl+S; чтение байт в госте → `"$r=2\r\n"`;
   - зеркально: файл `"foo;  "` + CRLF, `VK_END`, Ctrl+Backspace, Ctrl+S →
     `"foo;\r\n"`;
   - скриншоты, закрытие своего экземпляра через `Close-App`; если Ctrl+S не
     сработал, dirty-закрытие упрётся в диалог и `close` станет FAIL — это
     ожидаемый сигнал, а не неясность;
   - README: полный абзац в формате S9/S10, не одна строка.
4. Запуск: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\accept_vm\run-acceptance.ps1 -Mode all -Scenarios S11,S5 -Config DebugStatic`
   (если VM дня поднята — `-Mode smoke`). `-Mode all` не обязан быть elevated:
   пользователь в Hyper-V Administrators (`memo/facts-windows.md:109`).
   Проверить `result.json` = PASS, `flo exit: 0`, нет `LEAK`; артефакты —
   `C:\HyperV\WinRT\projects\bred4win32\results\<VmName>\<tag>\`.
5. Оставшиеся `bred4.exe` закрывать только по PID (`tasklist`, затем
   `taskkill //PID`, без `/F`).

## Шаг 4 — TTY в WSL

Ubuntu-24.04, out-of-tree сборка на ext4 (`memo/facts-windows.md:37,108`), после
правок `--clean-first` из-за 9p mtime skew, точечные цели — полная сборка падает
на уже существующем `-Werror=format-truncation` в `tests/test_tty_file_io.c`:

```
wsl.exe -d Ubuntu-24.04 -- bash -c 'cmake -S /mnt/e/cpp/work/bred4 -B $HOME/bred4-build -DCMAKE_BUILD_TYPE=Debug'
wsl.exe -d Ubuntu-24.04 -- bash -c 'cmake --build $HOME/bred4-build --clean-first --parallel 12 --target test_brd_word test_edit_state test_tty_app test_tty_decode test_tty_prompt test_tty_scan test_tty_term test_tty_paint test_tty_clip'
wsl.exe -d Ubuntu-24.04 -- bash -c 'ctest --test-dir $HOME/bred4-build -R "test_brd_word|test_edit_state|test_tty_" --output-on-failure'
```

Если `test_tty_file_io` не собирается из-за известного предупреждения — исключить
из набора и записать это в handoff (не выдавать за полный `-L tty`).

## Шаг 5 — docs, memo, коммит

- `docs/keys.md:16-17` — «удалить слово-ран; пробельно-табовый ран — отдельно»;
  `:46` — «граница класса: слово / пробелы / прочее».
- `docs/keys_mac.md:41-42,72` — те же оговорки (только текст).
- `memo/facts-common.md` — добавить новый durable-факт о трёх классах и правиле
  «один ран» (существующего описания word-семантики нет).
- `memo/log-windows.md` — запись `## 2026-12-23 — Word: три класса слово-ранов`
  (заголовок по-русски), черновик в temp → `cat <tmp> >> memo/log-windows.md`.
- Коммит и push (сообщение на английском).

## Шаг 6 — handoff в macOS

Новый `handoff/handoff-2026-12-23-HHMMSS.md` (русский, 1-3 страницы), коммит+push:
статус (ядро/Win32/TTY проверены, mac нет), что изменилось и какие клавиши/жесты
затронуты (`⌥Delete`, `⌥Fn+Delete`, `⌥←/→`, double-click), что Swift не менялся;
проверено (Windows gate + счётчики, VM S11/S5 PASS + `flo exit: 0`, WSL counts);
осталось на mac: `./build.sh Debug`, **`ctest --test-dir build -LE perf
--output-on-failure`** (Debug-дерево — `build/`, `build.sh:12`;
`memo/facts-macos.md:11`), включая `test_brd_word`/`test_edit_state`; GUI-проверки
(`⌥Delete`/`⌥Fn+Delete` на `"\t\t\t\t\t$r=2"` и `"// comment"`, `⌥←/→` на границе
пробелов/пунктуации, double-click по отступу); entry points, риски, «не проверено
на mac».

## Поведенческие следствия

1. Ctrl+Del на `"\t\t\t\t\t$r=2"` из начала удаляет только 5 табов, `$` остаётся.
2. Ctrl+Del на пунктуации больше не съедает следующий пробел: `"// comment"` →
   `" comment"`; `"foo; bar"` с `;` → `"foo bar"`.
3. Ctrl+Backspace симметрично: `"foo;  "` с конца → `"foo;"`.
4. Ctrl+←/→ и double-click получают границу между пробелами и прилегающей
   пунктуацией: `"\t$"` — два шага вместо одного (следствие «один ран за
   нажатие»).
5. Одиночный пробел перед словом по-прежнему удаляется отдельно (`"foo bar"` из
   col 4 → `"foobar"`): отличие от `WordStart` VS Code осознанное, зафиксировано
   тестами.
6. Unicode-пробелы и byte-escapes остаются в OTHER (WS — только Space/Tab).

## Риски и принятые границы

- **Движение и double-click.** Дополнительные остановки WS↔OTHER осознаны; на
  пунктуации рядом с пробелом double-click даёт более короткое выделение
  (`"foo, bar"`: было `", "`, станет `","`) — существующие тесты это не пинуют,
  записать в handoff.
- **TTY find prefill.** `tty_prompt.c:170` без word-guard: Ctrl+F в отступе
  префиллит только таб-ран (раньше — таб+пунктуацию); оба не-WORD, регрессии нет,
  поведение нетестировано.
- **`brd_word_expand` + mark после таба.** Принятая граница: snap уводит на таб,
  возвращается таб-ран; позиция нулевой ширины мышью недостижима, guard не
  добавляем, оговорка в `brd_word.h`.
- **EOL и backward-guard.** Склейка остаётся 1-байтовой (расхождение с VS Code
  существующее); Ctrl+Backspace внутри таба удаляет таб, сразу после таба — весь
  WS-ран; асимметрия существующая, в доках не обещать «ровно ран» для этого
  случая.
- **Производительность/wrap/vspace.** Вызовов `cluster_class` не больше, раны
  короче, аллокаций нет; `es_word_move` — по логической строке, `caret_col <= len`.

## Файлы

`src/core/brd_word.c`, `src/core/brd_word.h`; `tests/test_brd_word.c`,
`tests/test_edit_state.c`, `tests/test_edit_matrix_win32.c`;
`tools/accept_vm/guest/driver.ps1`, `tools/accept_vm/README.md`;
`docs/keys.md`, `docs/keys_mac.md`; `memo/facts-common.md`,
`memo/log-windows.md`; `handoff/handoff-2026-12-23-*.md`.
