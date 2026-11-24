# Handoff: TTY — контролы документа не доходят до терминала; доставка на CentOS — 24.11.2026 (b)

Снапшот поверх `handoff_mac_tty_2026-11-24.md`, заменяет его как текущее
состояние mac/tty. Закрыт баг «бинарный файл в br4: мусор в терминале +
dirty»: причина — сырые C0/C1-байты документа в потоке терминала, а на
стороне ввода — answerback PuTTY на `ENQ`. Срез: `ctest -LE perf` 55/55,
Linux CI 46/46, `test_tty_app` 128/128, `test_tty_decode` 24/24; живая
приёмка на CentOS (автор): писков нет, dirty нет. `main` на `13c671f`,
этот handoff — следующий коммит. Доставка на шаре обновлена (§4).

## 0. Баг и причина (знать целиком)

- **Симптом.** `br4 <бинарник>`: мусор в терминале, бипы, документ сразу
  `M` (dirty) — без единого нажатия.
- **Механизм.** Документ открывается как текст (win-паритет, byte-exact
  save), но `fill_entry` отдавал кластер сырыми байтами (`seq`), а
  `paint_run` писал их в терминал как есть. Уходили `BEL` (бип), `SO`/`SI`
  (charset shift, переживает выход), `VT`/`FF` (прокрутка, о которой
  инкрементальный diff не знает), `ENQ` (0x05).
- **Dirty — цепочка.** Терминал автора — **PuTTY**: на `ENQ` он отвечает
  строкой answerback `PuTTY` (зашито, настройки нет). Ответ приходил на
  stdin, декодер видел printable ASCII и вставлял в документ; каждая
  перерисовка снова отправляла ещё видимые `ENQ` → лавина: 22 ответа в
  первом кадре, всего **243 ответа/1215 байт за 0.44 с**. `y` на
  quit-промпте перезаписало бы файл испорченным текстом (автор ответил `n`).
  Трейс — `br4-read.txt` на шаре; снят `strace_br4.sh`.
- **Почему файловые `ESC[` не выполнялись.** Painter ставит CUP перед
  каждой клеткой с `seq` (включая ASCII), поэтому `ESC` из файла всегда
  стоит перед `ESC[…H` приложения. Это **случайная** защита, см. §2.

## 1. Что сделано в коде

- **Инвариант вывода** (`tty_paint.{c,h}`): `tty_paint_cp_safe(cp)` —
  false для всего `< 0x20`, `0x7F` и C1 (`0x80..0x9F`). В debug-сборках
  (`FLO_DEBUG_MODE`) `paint_check` в `paint_run` делает `abort` с
  `br4: control codepoint in the terminal stream (cell U+XXXX)`; проверяет
  и `cp`, и байты `seq` (C1 — пара `C2 80..9F`).
- **Рендер документа** (`tty_render.c::fill_entry`): кластер-контрол
  рисуется без `seq` — C0/DEL caret-нотацией `^X`/`^?`, C1 знаком `×` с
  филлером; DIM плюс REVERSE в выделении. Core отводит этим кластерам две
  клетки. NUL — исключение: небезопасен, но рисуется пустой клеткой
  (у него одна клетка).
- **Текст интерфейса** (`tty_render_text_utf8`, `utf8_width`): тот же
  предикат; контрольные codepoint'ы → `?` шириной 1 (раньше C1 шёл сырым
  и шириной 2).
- **Тост** (`tty_session.c`): `session_error` переименован в
  `session_message` (поведение то же: hold `TTY_MSG_HOLD_US` = 7 с);
  открытие бинарника показывает `Binary file shown as text.` при
  `is_binary` и не-UTF-16 (условие как в `win_main.c`); `reloaded` снова
  снимает hold.
- **Декодер** (`tty_decode.{c,h}`): поле `x10_left`; голый `CSI M`
  (`len == 1`) глотает следующие 3 байта payload (блок 0b в
  `tty_decode_feed`). SS3 `ESC O M` (keypad) и параметризованный
  `CSI … M` (urxvt 1015) текст не трогают. **DCS не глотать**:
  `ESC P` — это ещё и Alt+Shift+P, редактор оглохнет до следующего Esc.
- **Тесты.** `TtyApp.ControlUnitsNeverReachTheTerminal` (фикстура с
  `ENQ`; клетки `^G/^N/^E/^[/^?/×`; `out_is_control_free` — поток минус
  CSI приложения без C0/DEL/C1; `dirty=0` без ввода),
  `TtyApp.BinaryOpenShowsToast` (текст, hold, автоснятие, UTF-16 без
  тоста), `TtyDecode.MouseX10PayloadIsNotTyped` (целый и побайтовый
  feed; SS3 и urxvt не глотают).
- **Доки.** `docs/keys.md` (раздел TTY, пункт «Рендер текста», дата
  раздела 24.11); реестр §3.1 в `plan_tty_2026-11-20.md` (строки
  Invisibles и «Плавающие виджеты»).

## 2. Инварианты, которые нельзя сломать

- **Ни одна клетка не кладёт в поток C0/DEL/C1** — ни `cp`, ни байты
  `seq`. Новый источник клеток обязан проходить `tty_paint_cp_safe`;
  debug-сборки падают при нарушении.
- **CUP перед каждой клеткой с `seq` — не защита, а совпадение.** Если
  кто-то оптимизирует painter под ASCII-прогоны (комментарий «Plain
  ASCII always advances exactly one cell» намекает на такое желание),
  безопасность даёт только инвариант, не отсутствие CUPs.
- **TAB и CR/LF до предиката не доходят**: TAB — отдельный вид кластера
  (`→`/пробелы), CR/LF — разделители строк. Не переносить их в предикат.
- **NUL**: небезопасен, но остаётся пустой клеткой — `^@` требует смены
  ширины в core (NUL 1 клетка против 2 у прочих контролов), это задело
  бы GUI/mac-паритет. Решение 24.11: не делать.
- **`is_binary` — по-прежнему только по NUL** в окне скана. ANSI-логи
  (`ESC[31m` и т.п.) — валидный текст и должны подсвечиваться; расширять
  определение бинарности на «любой C0» без решения автора нельзя.
- **Документ хранит байты как есть** (byte-exact save) — «невалидность»
  касается только терминального потока, не модели и не GUI.
- **X10-глотание — только для голого `CSI M`.** У `SS3 M` и
  параметризованных форм payload нет; глотать там — съедать ввод.

## 3. Проверки (все выполнены 24.11)

- **mac:** `cmake --build build --parallel`; `ctest -LE perf` — 55/55;
  `test_tty_app` 128/128 (было 126, +2 кейса), `test_tty_decode` 24/24
  (+`MouseX10PayloadIsNotTyped`).
- **Мутационная проверка тестов:** без ветки в `fill_entry` тест умирает
  от `paint_check`; без `paint_check` — FAIL на собственных assert'ах
  клеток. Обе линии защиты рабочие.
- **Linux CI** (gcc строже mac-clang): run `45438986009`, 46/46,
  предупреждений нет (core+policy+tty, perf исключён).
- **Живая приёмка CentOS (автор):** `unpack_bred4.sh` → `grep
  tty_paint_cp_safe` = 2; открытие `/netdir/files/bred4/bred4.exe` —
  писков нет, dirty нет. Трейс-подтверждение причины — `br4-read.txt`.
- **Доставка:** патч наложен на дерево из прежнего архива обоими путями
  (`git apply` и `patch -F0`), повтор — `already applied`; наложенное
  дерево побайтово = HEAD; Release-сборка пропатченного дерева + 55/55.

## 4. Доставка на CentOS (шара) — состояние

С mac `/Volumes/netdir/bred4/`, на CentOS `/netdir/files/bred4/`:

- **`bred4-src.tar.gz`** — снимок `main` `ee3b042`, 984 файла, 11.4 МБ,
  `sha256 2956e810…a5f2f40f`. **Собирается из git, не tar'ом из дерева:**
  `git archive --format=tar.gz -o /tmp/bred4-src.tar.gz HEAD -- . ':(exclude)archive'`.
  Прежний архив вёз мусор (`.cache/clangd` 253, `.zcode/plans` 6,
  `tools/__pycache__` 4) — в новом его нет.
- **`fix-2026-11-24-find-erase.patch`**, **`fix-2026-11-24-tty-controls.patch`**
  (`sha256 6e718d36…254fd625`) — source-only, plain unified diff, только
  `src/platform/tty/`; оба уже входят в архив (на нём дают `already applied`).
- **`apply_fix.sh`** (переписан, `sha256 3db3c3d7…523ea7d6`): три исхода —
  `applied` / `already applied` (строгая обратная проверка
  `git apply --reverse --check` / `patch -R -F0 --dry-run`) /
  `DOES NOT APPLY` с первой строкой ошибки и подсказкой взять свежий
  архив. No-git ветка — `patch -p1 -N -s -F0` (fuzz выключен: иначе дрейф
  ложно считается наложенным). Проверено на трёх деревьях × два пути.
- **`strace_br4.sh`** (`sha256 f5fcf386…195016f5`) — диагностика stdin:
  дефолт `/netdir/files/bred4/bred4.exe`, `strace -f -tt -e trace=read
  -s 64`, печатает путь/mtime бинаря и первые `read(0,`.
- **`unpack_bred4.sh`**, mc-скрипты — без изменений. **`br4-read.txt`** —
  трейс PuTTY-answerback, можно удалить.
- **Архив отстаёт от main на memo/docs/тест-фикстуру** (коммиты после
  `ee3b042` код не меняют). Пересобирать при следующей значимой доставке.
- **Грабли:** `./build.sh Release` без `./install.sh` оставляет в PATH
  старый `~/.local/bin/br4` — признак старой сборки: бипы на бинарнике
  (`BEL` из файла) и `M`. Проверка — `ls -l "$(command -v br4)"`.
- **SMB:** `._*` рядом с файлами создаёт сервер шары (AppleDouble);
  удалять после своих записей, `unpack_bred4.sh` чистит распакованное.

## 5. Что дальше (по приоритету)

1. **Паритет уведомления на GUI-линиях.** Win уже показывает тост
   `Binary file shown as text.`; mac GUI (M9) — проверить, есть ли
   аналог; если нет — кандидат на симметрию. Решение о «тексте-бинарнике»
   принято (открывать как текст), менять его не нужно.
2. **Мелкая зачистка декодера (опционально):** CPR-ответ терминала
   `CSI r;c R` сейчас превращается в F3 (Find Next). Дропать
   CPR-образные отчёты (2 числовых параметра, row ≥ 2) — если решим, что
   ложный Find Next хуже потери редкой клавиши.
3. **X10 decode vs swallow (опционально):** сейчас payload глотается;
   полноценное декодирование дало бы мышь в терминалах без SGR 1006
   (screen 4.x, древний PuTTY). Нужна реальная цель для проверки — у
   автора PuTTY SGR поддерживает.
4. **Задолженности mac/tty из `handoff_mac_tty_2026-11-24.md`:**
   проверка доставки F-клавиш на Linux (отложена автором), Q1 («поиск в
   выделении») в tty-промпте (ядро готово), T5.4 registry closure,
   mac GUI T5.3 (миграция `EditState*` на `BrdEditState`).
5. **Не делать без решения автора:** `^@` для NUL (смена ширины в core);
   расширение `is_binary` на любые C0; глотание DCS.

## 6. Где что лежит

- Инвариант/предикат: `src/platform/tty/tty_paint.{c,h}` (`tty_paint_cp_safe`,
  `paint_check`).
- Рендер: `src/platform/tty/tty_render.c` (`fill_entry`, `utf8_width`,
  `tty_render_text_utf8`).
- Сессия/тост: `src/platform/tty/tty_session.c` (`session_message`,
  `tty_session_open_file`).
- Декодер: `src/platform/tty/tty_decode.{c,h}` (`x10_left`, блок 0b,
  `case 'M'`).
- Тесты: `tests/test_tty_app.c` (два новых UTEST + хелпер
  `out_is_control_free`), `tests/test_tty_decode.c`.
- Доки: `docs/keys.md` (TTY, «Рендер текста»), `docs/notes/plan_tty_2026-11-20.md`
  §3.1, `docs/BUILD_LINUX.md` §9 (патчи, три исхода).
- Доставка: шара (§4), скрипты только там; поведение и sha256 — в
  `memo/facts-macos.md` и `memo/log-macos.md` 24.11.

## 7. Команды

mac (сборка/тесты):

```
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

Пересборка архива доставки (после значимых правок):

```
git archive --format=tar.gz -o /tmp/bred4-src.tar.gz HEAD -- . ':(exclude)archive'
tar -tzf /tmp/bred4-src.tar.gz | grep -c '\.cache/\|__pycache__\|^\.zcode/\|\._'
```

Linux CI: `gh workflow run linux-core.yml --ref main`, результат —
`gh run watch <id> --exit-status`.

CentOS: `sh /netdir/files/bred4/apply_fix.sh` (или
`unpack_bred4.sh`) → `scl enable devtoolset-8 bash` →
`./build.sh Release && ./install.sh`.

## 8. Git

Ветка `main`, всё запушено, тегов нет. Коммиты этой сессии:
`8ad6ff6` — фикс контролов/тост/X10; `ee3b042` — запись Linux CI;
`bf4ba39`, `852c092` — доставка (git-архив, снапшот-коммит);
`bef3c70` — `strace_br4.sh` и улика по бипам; `8f4e79e` — `ENQ` в
фикстуре и причина (PuTTY-answerback); `13c671f` — три исхода
`apply_fix.sh` и приёмка. Перед push — `git fetch`/`pull --rebase`
(Windows-линия активна). Следующий коммит на mac — по §5.
