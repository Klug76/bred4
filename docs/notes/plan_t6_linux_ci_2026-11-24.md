# T6 — Linux CI и F-клавиши Linux-консоли — 24.11.2026

T6 — последний незакрытый пункт T4 (отложен автором 21.11): Ubuntu-CI
для портируемого ядра, policy и TTY плюс проверка доставки F-клавиш в
Linux-терминале. Источники: `handoff_tty_t4_2026-11-21.md` §6.10,
`handoff_mac_tty_2026-11-24.md` §3, `audit_backlog_2026-11-23.md` §3.

## 1. Сделано

- **Workflow.** `.github/workflows/linux-core.yml`: `ubuntu-latest`,
  Debug/Ninja, `ctest --test-dir build -LE perf --output-on-failure
  --no-tests=error`, job timeout 30 мин. Триггер — только
  `workflow_dispatch`; push/PR с path-фильтрами (`src/core`,
  `src/platform/tty`, `tests`, `CMakeLists.txt`) лежат закомментированными,
  как у `macos-core`. Linux-сборка не требует правок CMake: `NOT WIN32`
  уже выбирает `tests/posix_vmem.c` и tty-таргеты.
- **F-клавиши Linux-консоли (headless-часть T4.12).** Консоль
  (`TERM=linux`) шлёт F1–F5 как `ESC [ [ A` … `ESC [ [ E`. Второй `[`
  (0x5B) попадал в диапазон финальных байт CSI, `seq_complete` закрывал
  последовательность на `ESC[[`, и F1 печатал `A` в документ. Теперь
  `ESC[[` не считается завершённой CSI (ждём четвёртый байт), а
  `csi_dispatch` отображает `A..E` в F1..F5. Тест —
  `TtyDecode.LinuxConsoleFunctionKeys` (`test_tty_decode` 22/22).
  xterm/VTE (`ESC OP..OS`, `ESC[15~..24~`), kitty (`CSI u`) и rxvt
  (`ESC[11~..14~`) покрыты прежними тестами и не менялись.

## 2. Что нашёл GCC (прогоны 24.11)

MSVC и clang эти диагностики не выдают, поэтому win-гейт и mac-гейт их
не видели. Это ценность T6: Linux-сборка ловит переносимость.

- `-Wtype-limits` — `brd_snapshot.c`: `(uint64_t)body_len > SIZE_MAX - 2`
  всегда ложно при 64-битной `size_t`; заменено на проверку переноса
  суммы `raw_len = body_len + 2`.
- `-Wsign-compare` — `brd_diag_json.c`/`brd_diag_css.c` (`uint16_t n` +
  `1024u`), `tty_render.c` (`style - 2` vs `BRD_LEX_SYNTAX_COUNT`,
  тернарник `int32_t sel_col1` vs `uint32_t brd_doc_line_len`).
- `-Wimplicit-fallthrough` — `brd_diag_csv.c`: комментарий
  `fall through: …` не матчится уровнем 3 GCC (двоеточие запрещено,
  нужен `-` или конец комментария) → `fall through - …`.
- `-Wformat-truncation` — `tty_render.c` `render_status`: (а) путь
  обрезался по 768 байтам, даже когда в строке было место, и мог резать
  UTF-8 посередине; (б) `text[1024]` не вмещал `pbuf` (768) + `"  "` +
  `det` (320). Теперь `text[1152]`, `room` клампится к `sizeof pbuf - 1`,
  обе вставки через `%.*s` — обрезки стали явными, а не случайными.
- **Линковка** — `tests/ubench.h` вызывает `sqrt`: на Linux нужен `-lm`
  (macOS берёт из libSystem, MSVC не нужно). `if (UNIX AND NOT APPLE)` →
  `m` для `bred4_bench` и `bench_search`.

## 3. Состояние

- mac: сборка без предупреждений, `ctest -LE perf` 55/55.
- Linux: прогон 24.11 — **46/46 passed** (core + policy + tty;
  `test_brd_doc_stress` 17.7 с, весь шаг 57 с). Портативное ядро и TTY
  на glibc/GCC собираются и проходят набор без платформенных допущений.
- Workflow включён, триггер — только `workflow_dispatch` (push/PR-блок
  закомментирован, как у `macos-core`), поэтому автозапусков и писем нет.
  Запуск: `gh workflow run linux-core.yml --ref main`. Если автозапуск
  понадобится — раскомментировать push/PR-блок с path-фильтрами;
  `ubuntu-latest` — GitHub-hosted, очередь не проблема (в отличие от
  macOS-раннеров приватного репо).
- **Локальная сборка на CentOS 7 (24.11):** gcc 8 (devtoolset-8),
  CMake 3.28, glibc 2.17 — собралось после двух патчей (ширина `%*d`
  в гуттере и `cmake_minimum_required` в policy-скриптах), `ctest`
  46/46, `br4` запускается и работает. Доставка — архив + патчи через
  шару (git-bundle несовместим с git 1.8).
- **Осталось за автором:** живая приёмка — F-клавиши (в т.ч. консольные
  `TERM=linux` F1–F5), мышь/Alt+Enter/F9/F10/F6, палитра в xterm/VTE.
  Автор отметил заметные недоделки; список ещё не получен — проверка
  отложена.
