# Handoff: сценарный replay-тест — найден, win-гейт закрыт — 30.11.2026

Развитие `handoff_scenario_test_search_2026-11-30` (первая версия писалась
до синхронизации с origin и искала тест по локальному снимку `f314119`).
**Разрешение: тест существует** — он был сделан на mac-машине и приехал
через git (`1fc64c2` план, `54e39b4` реализация, окно 28.11); локальный
`main` просто отставал. Ответы на вопросы автора:

- **«Три файла?» — нет, четыре** (`tests/test_edit_replay_data.c`,
  `replay_cases[]`): `src/platform/tty/tty_session.c` (5 шагов),
  `src/platform/win32/win_file_io.c` (6, CRLF),
  `src/core/brd_search.c` (5), `docs/ARCHITECTURE.md` (6, кириллица) —
  итого 4 кейса / 22 шага. «Тройка» из памяти — вероятно, смешалась с
  тремя цепочками monkey (base/BLOCK/split) или тремя `sample_*` в
  корне `assets/`.
- **Какие команды покрывает** — словарь ops (`tests/test_edit_replay_data.h`):
  CARET, SELECT (stream; `row=-1` = до EOF), SELECT_BLOCK, INSERT
  (однострочный UTF-8 через `brd_edit_text`), DELETE_SEL (`DELETE_FWD`
  поверх выделения), CUT, PASTE (многострочный, `brd_edit_paste_bytes`),
  UNDO/REDO; после каждого шага — байт-точный serialize против следующей
  ревизии, на однооперационных шагах — undo/redo-раундтрип (`undo_check`).
  Фактический корпус использует CARET (47), SELECT (86), PASTE (132),
  DELETE_SEL (1); INSERT/CUT/SELECT_BLOCK/явные UNDO/REDO в словаре есть,
  корпусом не задействованы.

## 1. Что сделано на Windows (30.11)

- **Win-гейт replay-теста закрыт** (в плане — «ближайший проход
  win-линии», §1.6 `plan_edit_replay_2026-11-28.md`): Debug-сборка MSVC
  падала на сгенерированных данных — **C4125** («decimal digit terminates
  octal escape sequence») под `/W4 /WX`: трёхзначный октал (`\247`)
  буквально followed by десятичная цифра (`§3` → `\2473`). clang/gcc не
  предупреждают, mac-гейт это не ловит — класс «ловит только /WX».
- **Фикс в генераторе** (`tools/gen_edit_replay.py`, `c_string`): после
  октал-эскейпа токена литерал рвётся перед цифрой (разрыв = конец
  строкового токена, соседние литералы конкатенируют значения — байты не
  меняются, предупреждения нет). Корпус перегенерирован той же командой:
  `python -I tools/gen_edit_replay.py --revs 6 --file
  src/platform/tty/tty_session.c --from-sha 629f5f7 --file
  src/platform/win32/win_file_io.c --from-sha c1a39eb --file
  src/core/brd_search.c --file docs/ARCHITECTURE.md` — аргументы
  восстановлены воспроизведением до байт-в-байт совпадения с
  закоммиченным файлом (окна анкоров от tip не зависят, корпус стабилен).
- **Гейт:** `build.bat Debug` чисто, `test.bat fast` — **53/53**,
  `test_edit_replay` 0.27 с (все 22 шага байт-точны с undo/redo-раундтрипами).
  Точная команда корпуса — в `memo/facts-common.md`.

## 2. Что проверить mac-машине

1. `git pull` — забрать фикс генератора и перегенерированный корпус;
   убедиться, что локальный `build/` пересобирается и `test_edit_replay`
   зелёный (`ctest --test-dir build -R test_edit_replay`).
2. Если на mac остались незакоммиченные правки replay-теста
   (`git status` в рабочей копии) — доехать/сбросить по смыслу.
3. Идея на будущее (не срез): расширение корпуса операциями INSERT/CUT
   и добавление кейса с однострочными диффами, чтобы словарь не был шире
   фактического покрытия; маски покрытия команд — §3.

## 3. Покрытие команд: тест против других уровней

Replay-тест — ядро (`brd_edit_state`), не клавиатура: он проверяет
**семантику правок** (байты документа, EOL, undo-группировку) на
реалистичных траекториях. Не покрывает и не должен: клавиатурный
роутинг (это `test_view_mac.testKeyRouting` и win-матрица), find/replace
(свой API нет в core — `REPLAY_REPLACE_ALL` убран), IME, рендер.
Полный список непокрытых клавиш mac-роутинга — в первой версии этого
handoff (git-история файла) и в `docs/keys_mac.md`.

## 4. Проверки

Windows: `build.bat Debug` + `test.bat fast` — 53/53 (см. §1).
mac: `./build.sh Debug`, `ctest --test-dir build -LE perf` — ожидаемо
57/57 + перегенерированный корпус без изменений поведения.
