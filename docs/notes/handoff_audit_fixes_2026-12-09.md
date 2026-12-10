# Handoff: фиксы по аудиту bred4 — этапы 1–6

Дата: 2026-12-09. Ветка `main`, рабочее дерево чистое. Этап 1 закрыт
коммитами `af863c5` (код) и `4d6fa2d` (живая приёмка); этот handoff —
следующий коммит.
Статус: **этап 1 (tty safety) закрыт и принят живьём**; следующий —
этап 2 (recovery snapshot v2). Полный аудит проекта выполнен четырьмя
read-only срезами (core, platform, tests/CI, docs/deps); его находки
сведены в этапы ниже.

Обновление 10.12: этапы 1–4 закрыты; актуальный handoff —
`docs/notes/handoff_stages5_6_2026-12-10.md`.

## 0. Как пользоваться

- Читать: этот файл; `docs/notes/plan_tty_safety_2026-12-09.md`
  (этап 1, редакция 2) и `docs/notes/audit_plan_tty_safety_2026-12-09.md`.
- Ритм работы автора: **план → аудит плана независимым read-only
  срезом → реализация → гейты → живая приёмка**. Аудит плана пишется
  в `docs/notes/audit_plan_*.md`, план — в `docs/notes/plan_*.md`.
- Запуск `br4`/`bred4.exe` для живой приёмки — только с явного
  разрешения автора (AskUserQuestion). Тестовые exe — без спроса.
- Этап 4 (Win32) выполняется на Windows-машине; на mac его код не
  собирается. Этапы 1–3, 5–6 — на mac-машине.

## 1. Состояние на 09.12

- Debug: `ctest -LE perf` **71/71** + strict perf **2/2**.
- DebugAsan **59/59**, UBSan **59/59**, TSan **59/59**.
- `fs_policy_tty`, `test_hermetic`, `fs_policy` — зелёные.
- Живая приёмка этапа 1: pty-драйвер **21/21**, Terminal.app — кадр
  `Overwrite .../exists.txt? (y/n/Esc)`, после `n` файл цел,
  `flo exit: 0 live blocks, 0 bytes`.
- Аудит-находки **не исправлены** вне этапа 1: этапы 2–6 ниже.

## 2. Этап 1 — сделано (tty: защита данных и базовый UX)

Поведение:

- Save As и Print to PDF при существующей цели спрашивают
  `Overwrite <brief>? (y/n/Esc)`; `n`/Esc возвращают в тот же промпт с
  набранным путём. `confirm_goal` не подменяется — отдельный
  `confirm_target`/`confirm_path`/`confirm_target_resume`; resume —
  исчерпывающий switch, `quit` только для `TTY_CONFIRM_QUIT`.
- Save As по текущему пути не спрашивает; `sess.path` уже канонический,
  lexical-first, `stat`/`realpath` — только для явно введённой цели.
  MRU/path-history не резолвятся и не статятся (инвариант «не будить
  диск»).
- Ctrl+S на Untitled открывает Save As (через `tty_session_save_flow`,
  `save_resume` для dirty-goal).
- File→New живой: `TTY_ACT_NEW`, `TTY_CONFIRM_NEW`, dirty-confirm;
  текст вопроса в `tty_render.c`.
- PDF: `tty_print_pdf_page_begin` до рядов, поэтому пустые/таб-страницы
  не теряются; футер перед `N / M` явно ставит `0 0 0 rg`.
- Конфиг-коммиты (`settings.ini`, `find.ini`, `mru.ini`, `paths.ini`,
  `clear_mru`) — под общим `<dir>/state.lock` (`flock`, владелец
  `tty_file_io`, лок нереентрантный; `try_acquire` — для теста
  конкуренции). `clear_mru` остаётся blind overwrite — лок защищает
  только read-merge-write.

Ключевые точки кода:

- `tty_prompt.{h,c}`: `TTY_CONFIRM_NEW`,
  `tty_minibuf_confirm_apply`, `same_as_session`, `target_exists`,
  `save_as_commit`, `print_pdf_commit`, `begin_target_confirm`.
- `tty_keys.{h,c}`: `TTY_ACT_NEW`, target/NEW-ветки confirm,
  исчерпывающий `tty_keys_confirm_resume`.
- `tty_app.h`: `confirm_target*`, `save_resume`.
- `tty_file_io.{h,c}`: `TtyFileLock`, acquire/try/release.
- `tty_print.c`: page_begin и чёрный футер.
- Тесты: `test_tty_app` +7, `test_print_tty` +2,
  `test_tty_file_io` +2.
- Доки: `docs/keys.md` (Файлы/Печать/Состояние), `docs/ARCHITECTURE.md`
  (tty-состояние и state.lock), `memo/facts-common.md`,
  `memo/facts-macos.md`, `memo/log-macos.md` (две записи: реализация и
  живая приёмка).

## 3. Как проверить этап 1

```sh
./build.sh Debug
ctest --test-dir build -LE perf --output-on-failure
ctest --test-dir build -L perf --repeat until-pass:3 --output-on-failure
./build.sh DebugAsan && ctest --test-dir build/DebugAsan -LE perf
./build.sh UBSan   && ctest --test-dir build/UBSan -LE perf
./build.sh TSan    && ctest --test-dir build/TSan -LE perf
```

Живая приёмка (по разрешению автора):

- pty-драйвер: `python3 -I /tmp/br4_safety/tools/drive.py` —
  **21/21**; сценарии: Save As existing `n`/`y`, Ctrl+S Untitled,
  New dirty, PDF existing `n`/`y`, same path.
- Terminal.app: `/tmp/br4_safety/show.command`; кадр подтверждения
  сохранялся в `shot_confirm2.png`, завершение — `shot_done.png`.
  Артефакты в `/tmp` — временные; при потере сценарии восстанавливаются
  по `drive.py`/`show_safety.py` (простые pty-обвязки).

## 4. Этап 2 — следующий (план ещё не написан)

Решение автора: **snapshot v2 с checksum сразу** (не только валидация).
Перед кодом — план и аудит плана по тому же ритму.

Объём:

1. **Snapshot v2.** Writer пишет v2: checksum по header/index/body;
   reader принимает v2 по checksum, v1 — по legacy-пути с усиленной
   валидацией (совместимость старых recovery сохраняется). Проверять:
   каждый `off` — граница UTF-8/escape, `EOL_NONE` только у последней
   строки, сумма длин/тела. Битый снимок — `NULL` до
   `brd_doc_from_file`, без `abort`; recovery-flow — понятное сообщение.
   Файлы: `brd_snapshot.{h,c}`, `RecoveryStore.swift`,
   `test_brd_snapshot`, `test_recovery_mac`, ARCHITECTURE/факты.
2. **`text_bytes` после restore.** Считать с EOL-единицами (или
   инвалидировать кэш); сейчас `content_version == text_bytes_version
   == 0` даёт cache-hit и занижает лимиты/lex-капы.
3. **Escape-счётчик в `brd_doc_replace_spans`.** Учитывать escape'ы в
   replacement (forward — add, undo — sub); тест с внутренними
   escape-байтами и `brd_doc_verify`.
4. **OOM в `brd_wrap_line_edited`.** При отказе
   `wrap_walk`/`breaks_compose`/`block_set_breaks` инвалидировать
   строку, как split/merge; тест с инъекцией отказа.
5. **Контракты:** `brd_doc_set_paste_eol` не принимает `EOL_NONE`;
   multi-step edit после удаления либо нотифицирует фактическую дельту,
   либо явно документирует частичное применение; `NULL` query в
   `brd_find_search`; кламп `tab_size` в print-layout; guard
   `brd_doc_from_file` по `need + header`.

Гейты: Debug + Asan/UBSan/TSan; recovery-приёмка (испортить байт/
индекс, v1-снимок) — с разрешения автора на запуск app.

## 5. Этапы 3–6 (из плана аудита)

### Этап 3 — тестовая инфраструктура и Release-верность mac

- Mac Swift-тесты линкуют production `bred4_core`; перевести на
  `bred4_glyphs_test` (verify-цепочка в Release).
- `bred4_mac_smoke`: убрать side-effect-вызовы из Swift `assert`
  (`main.swift:5-21`) — в `-O` они исчезают.
- `fs_policy_mac` регистрировать на `APPLE` независимо от
  `BRED4_MAC_SWIFT` (он сканирует исходники, не цели).
- Filtered ctest при нуле совпадений проходит: добавить проверку
  `Running 0 test cases` (обёртка/utest-флаг); применить к
  `test_brd_doc_threads`, perf-фильтрам.
- Grid-тест мегастроки: искать `assets/perf/sample_minified.js`
  (сейчас `assets/sample_minified.js` → skip), отсутствие ассета в
  блокирующем наборе — fail.
- `check_test_hermetic`: сканировать `tests/*.h`, добавить
  clipboard/exec-токены; убрать живое чтение клипборда из
  `test_tty_clip`.

### Этап 4 — Win32 (отдельная фаза на Windows)

- Release-гейт: гонять не только `core/policy`, но и Win32-набор
  (`ctest -LE perf`/`test.bat full Release`), `--no-tests=error`,
  проверять skipped; убрать skip-as-success на release.
- GDI `--out`: temp+rename через `win_file_io` (или явное policy-
  исключение) вместо `StartDocW` поверх пользовательского пути.
- Печать: проверять `win_print_show`, тост на ошибки старта и
  `Completed(Failed/Abandoned)`; pending-повтор `SetJobPageCount`.
- `$schema`: bounded read ≤1 МБ до аллокации, отказ UNC/сетевых путей
  (сейчас документ может заставить UI-поток читать до 256 МБ).

### Этап 5 — документация и провенанс

- README/README_RU: mac-сборка/`.app`, лимиты 256 МБ и 32 МиБ undo,
  Win7-печать через GDI, убрать «единственный C++ TU».
- REQUIREMENTS/ARCHITECTURE/PLAN: статусы CI/TTY/D3D, M8.5
  «реализовано vs принято», Win7 Print, числа ctest, `-Werror`,
  путь к докам в AGENTS.
- Encoding-hint: одна таблица/генерация; паритет
  `.ps1/.psm1/.psd1/.reg/.cmake`.
- `tools/grammars/manifest.json`: `shellscript/` → `sh/`, битые пути;
  ctest `--check` для lex-таблиц/lang-таблицы/font-блоба.
- UCD: одна версия (сейчас CaseFolding 18.0, EAW/Derived 16.0),
  Unicode-раздел и лицензия в `docs/third_party.md`.

### Этап 6 — низкоприоритетная гигиена

- Мёртвые `PrintJobContext::owner/ascent/font_px`, дублированный
  комментарий `win_vmem.c`, неиспользуемый `win_path_equal_canonical`.
- Кириллица в комментариях кода (`win_edit_input.c`, `brd_view.h`,
  `win_edit_renderer.h` и др.) — только английский.
- `build.sh`: требовать Ninja на Apple или явно предупреждать, что
  GUI/Swift-цели не собраны.
- tty exec: таймаут `lp`/`lpstat`; PATH-поиск clipboard-инструментов.
- `.git` ~189 МБ из-за больших генерируемых lex-таблиц — решение
  LFS/генерации на build только по желанию автора.

## 6. Открытые приёмочные пункты

- Windows: физический принтер Q10; ручная приёмка печати/отмены;
  реальный `gate.bat release`/ReleaseStatic перед публикацией.
- mac GUI: реальный logout/shutdown/restart и fast user switching
  (recovery), физический принтер.
- tty/CentOS 7: реальный `lp` на бумажный принтер.
- CI: push/PR-триггеры остаются отключёнными (решение автора);
  план этапов 3–4 усиливает release- и локальные гейты, не включая
  очередь раннеров.

## 7. Ловушки

- **Stale build после pull/rebase.** mtime исходников обновляется, а
  `build/br4` может остаться старым; живая приёмка пошла по неверным
  пунктам меню. После `git pull --rebase` — полная `./build.sh Debug`
  и сверка `ls -l build/br4` с исходниками.
- **Serena/EOL:** правки Serena могут перевернуть LF-файлы в CRLF;
  перед коммитом — `git ls-files --eol`/`git diff --numstat`. Новые
  `.c` — как соседи (tty LF), plan/audit/handoff — LF.
- **FS policy:** `open(` и другие FS-токены — только в
  `tty_file_io.c`; `popen` ловится как подстрока `open(`, кроме
  владельца clipboard. Новый FS/exec-код — через швы.
- **`tty_file_lock` non-reentrant:** не брать лок внутри commit,
  который уже под локом; все ранние выходы должны release.
- **Живая приёмка app — только с разрешения автора.**

## 8. Ссылки

- Аудит-план этапа 1:
  `docs/notes/plan_tty_safety_2026-12-09.md`,
  `docs/notes/audit_plan_tty_safety_2026-12-09.md`.
- Полный аудит: четыре read-only среза 09.12 (core, platform,
  tests/CI, docs/deps); его находки сведены в этапы 2–6 выше.
- TTY line: `docs/notes/plan_tty_2026-11-20.md`, `docs/keys.md`.
- Печать: `docs/notes/plan_tty_print_2026-12-09.md`,
  `docs/ARCHITECTURE.md` §13.
- Факты/логи: `memo/facts-common.md`, `memo/facts-macos.md`,
  `memo/log-macos.md` (09.12).
