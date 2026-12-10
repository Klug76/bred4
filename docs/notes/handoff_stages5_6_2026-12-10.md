# Handoff: этапы 5–6, Windows-проверка тест-инфры и открытые приёмки

Дата: 2026-12-10. Ветка `main`, HEAD `467bd7b`, рабочее дерево чистое.
Статус: этапы 1–4 аудита закрыты (1 — tty safety, 2 — recovery
snapshot v2, 3 — тестовая инфраструктура/Release mac, 4 — Win32).
Следующий — этап 5 (документация и провенанс), затем этап 6
(низкоприоритетная гигиена). Windows-машина уже подтянула `467bd7b` и
прогнала тесты (10.12): правки этапа 3 (`asset_exit_code` 78,
`--fail-on-empty`) собраны и проверены, `gate.bat release` зелёный.

## 0. Как пользоваться

- Читать: этот файл; исходный
  `docs/notes/handoff_audit_fixes_2026-12-09.md`; планы/аудиты этапов:
  `plan_recovery_snapshot_v2_2026-12-09.md`,
  `audit_plan_recovery_snapshot_v2_2026-12-09.md`,
  `plan_test_infra_2026-12-10.md`,
  `audit_plan_test_infra_2026-12-10.md`; Windows-этап 4:
  `plan_win32_audit_fixes_2026-12-09.md`,
  `audit_plan_win32_audit_fixes_2026-12-09.md`.
- Ритм автора: план → независимый read-only аудит → реализация → гейты
  → живая приёмка. Новый этап начинать с плана и аудита.
- Запуск `br4`/`bred4.exe`/`bred4.app` — только с явного разрешения
  автора (AskUserQuestion). Release-сборка и Release-тесты — тоже
  только по явному указанию.
- Этапы 5–6 — mac-машина; Windows-проверка — Windows-машина.

## 1. Состояние на 10.12

Mac (Debug/Release, текущий HEAD):

- Debug: `ctest -LE perf` **71/71** + strict perf **2/2**.
- Release: **71/71**, `release gate: no skipped tests`, strict perf
  **2/2**.
- DebugAsan **60/60**, UBSan **60/60**, TSan **60/60**; `fs_policy_mac`
  теперь есть и в sanitizer-деревьях (было 59).
- Линковка Release-тестов: `text_verify` есть у
  `test_edit_mac`/`test_render_mac`/`test_recovery_mac` (2 символа), у
  `test_perf_mac` — 0 (production-ядро намеренно).

Windows (после pull `467bd7b`): `test.bat fast` 67/67, strict perf
4/4; `gate.bat release` — Debug blocking 69/69 + perf 4/4, Release
69/69 + `release gate: no skipped tests` + 4/4 perf. Проверены asset-78
(render → exit 78 без ассета), `--fail-on-empty`, `test_hermetic` с
новыми токенами, `test_brd_grid` с `BRED4_TEST_ASSETS_DIR`.

Живая приёмка recovery (09.12, mac): битый байт снимка → Restore →
alert «The recovered buffer could not be restored…», контейнер `.bad`,
открытие дисковой копии; валидный v1-снимок восстановлен. Скриншоты
`/tmp/br4_rec_live/shot_{prompt,alert,done,v1_prompt,v1_done}.png`
(временные).

## 2. Этап 3 — сделано

- **Линковка.** `bred4_add_test_mac` принимает `PROD`; все Swift-тесты
  mac, кроме `test_perf_mac`, линкуют `bred4_glyphs_test` →
  `bred4_core_test` (`FLO_DEBUG_MODE=2`, verify-цепочка). `test_perf_mac`
  — на production `bred4_glyphs` (`PROD`), иначе self-test режима 2
  искажает perf-бюджеты. `test_perf_mac_strict` использует тот же
  бинарник.
- **Доказательство линковки.** Только `text_verify` (определён при
  `FLO_DEBUG_MODE > 0`) отличает test-ядро в Release; `nm`/`otool -L` на
  статические библиотеки не годятся.
- **Smoke.** `src/platform/mac/smoke/main.swift` — `guard`/`if` +
  `exit(1)` вместо side-effect `assert` (в `-O` assert исчезал).
- **fs_policy_mac** регистрируется на `APPLE`, а не только при
  `BRED4_MAC_SWIFT`; скрипт сканирует исходники, Swift-цели не нужны.
- **Фильтры.** `utest --fail-on-empty` (exit 1 при нуле совпадений)
  стоит во всех пяти `--filter=`-записях ctest: `test_brd_doc_perf`,
  `test_brd_doc_threads`, `test_render_win32_perf`,
  `test_render_win32_perf_big`, `test_edit_win32_perf`.
- **Ассеты.** Grid-тест ищет `assets/perf/sample_minified.js` через
  `asset_find_path` и падает жёстко; у `test_brd_grid` появился
  `BRED4_TEST_ASSETS_DIR`. `test_perf_mac` без ассетов — exit 1, не 0.
  На Windows `asset_exit_code` возвращает **78** (ассет — не
  environment skip), `SKIP_RETURN_CODE 77` у render/edit убран; 77
  остался ADS/hard-link/D2D.
- **Hermetic.** `check_test_hermetic.cmake` сканирует `tests/*.h` и
  clipboard/exec-токены (`OpenClipboard`, `GetClipboardData`,
  `SetClipboardData`, `CloseClipboard`, `popen\(`, `system\(`, `execl`,
  `execv`, `posix_spawn`); из `test_tty_clip` удалено живое чтение
  production-backend.
- **Доки.** `memo/facts-common.md` и `memo/facts-macos.md` обновлены;
  запись этапа — в `memo/log-macos.md` (10.12).

## 3. Windows: проверено 10.12

1. Pull до `467bd7b`, полная `build.bat Debug` — чисто (`/WX`).
2. `test.bat fast` — 67/67, включая `test_hermetic` с новыми токенами и
   `test_brd_grid` с `BRED4_TEST_ASSETS_DIR`; strict perf — 4/4.
3. `gate.bat release` (по разрешению автора) — Debug blocking 69/69 +
   perf 4/4; Release blocking 69/69, `release gate: no skipped tests`,
   Release perf 4/4.
4. Asset-78: без `assets/perf/sample_minified.js` grid → exit 1,
   `test_render_win32 --filter=render.sample_minified*` → exit 78; ctest
   считает это падением, не skip; ассет возвращён.
5. `--fail-on-empty`: пустой фильтр → exit 1; `threads.*`, `--help` — 0.
6. Сообщения «not found, skipping» в render/edit заменены на
   «missing checked-in asset» (этап 3, 171d127); EOL render-файла
   вернули в LF после Serena.

**Осталось на Windows:** живая приёмка GDI `--out`
(`--print --printer "Microsoft Print to PDF" --out <temp>.pdf`),
физический Q10, ручная печать/отмена, ReleaseStatic перед публикацией.

## 4. Этап 5 — документация и провенанс

- **README/README_RU.** mac-сборка и `.app`, лимиты 256 МБ документа и
  32 МиБ undo, Win7-печать через GDI, убрать утверждение «единственный
  C++ TU».
- **REQUIREMENTS/ARCHITECTURE/PLAN.** Статусы CI/TTY/D3D; M8.5
  «реализовано vs принято»; Win7 Print; актуальные числа ctest
  (разделять mac/Windows: Debug blocking 71 vs 69, sanitizer 60 vs 69);
  `-Werror`; путь к докам в `AGENTS.md`.
- **Encoding-hint.** Одна таблица/генерация вместо рассинхрона; паритет
  `.ps1/.psm1/.psd1/.reg/.cmake`.
- **`tools/grammars/manifest.json`.** `shellscript/` → `sh/`, битые
  пути; ctest `--check` для lex-таблиц, lang-таблицы и font-блоба.
- **UCD.** Одна версия: сейчас CaseFolding 18.0, EAW/Derived 16.0;
  Unicode-раздел и лицензия в `docs/third_party.md`.

## 5. Этап 6 — низкоприоритетная гигиена

- Мёртвые `PrintJobContext::owner/ascent/font_px`, дублированный
  комментарий `win_vmem.c`, неиспользуемый `win_path_equal_canonical`.
- Кириллица в комментариях кода (`win_edit_input.c`, `brd_view.h`,
  `win_edit_renderer.h` и др.) — только английский.
- `build.sh`: требовать Ninja на Apple или явно предупреждать, что
  GUI/Swift-цели не собраны.
- tty exec: таймаут `lp`/`lpstat`; PATH-поиск clipboard-инструментов.
- `.git` ~189 МБ из-за больших генерируемых lex-таблиц — LFS/генерация
  на build только по желанию автора.

## 6. Открытые приёмочные пункты

- **Windows:** физический принтер Q10; ручная приёмка печати/отмены;
  GDI `--out` live (этап 4 отложил только код/тесты); ReleaseStatic
  перед публикацией (release-гейт `gate.bat release` пройден 10.12).
- **mac GUI:** реальный logout/shutdown/restart и fast user switching
  (recovery), физический принтер; recovery live 09.12 уже пройден.
- **tty/CentOS 7:** реальный `lp` на бумажный принтер.
- **CI:** push/PR-триггеры остаются отключёнными (решение автора);
  локальные гейты усилены, очередь раннеров не включалась.

## 7. Ловушки

- **Stale build после pull/rebase.** mtime исходников обновляется, а
  `build/br4`/`bred4.exe` может остаться старым; после `git pull` —
  полная сборка и сверка времени бинарника с исходниками.
- **Serena/EOL.** Правки Serena переворачивают LF-файлы в CRLF; перед
  коммитом `git ls-files --eol` / `git diff --numstat`; LF-файлы
  возвращать `perl -pi -e 's/\r\n/\n/g'`. В этапе 3 это дало лишние
  коммиты нормализации.
- **FS policy.** `open(` и другие FS-токены — только в владельцах
  (`tty_file_io.c`, `DocLoader`/`MacSession`/`FileWriter`, win-модули);
  `popen` ловится как подстрока `open(`, кроме владельца clipboard.
  Новый FS/exec-код — через швы.
- **Запуск GUI mac.** Только `open -n --env KEY=V build/bred4.app --
  args <file>`; прямой запуск `Contents/MacOS/bred4` даёт лишний
  LaunchServices-инстанс без env/args и пишет в real Application
  Support. System Events не нажимает кнопки NSAlert (`click button`
  не работает); Return — `key code 36`, меню — через `menu item`.
- **Release** — только по явному указанию автора; на mac Release-гейт
  сейчас ручной (`ctest --output-junit` + `tests/check_ctest_skips.cmake`),
  `build.sh` ctest не запускает.
- **Тест-инфра.** `--fail-on-empty` обязан оставаться у всех
  `--filter=`-записей; пропажа ассета — fail, не skip (78 Windows,
  жёсткий assert mac); не возвращать `SKIP_RETURN_CODE 77` render/edit.
- **`test_perf_mac` — PROD.** Не переводить его на test-ядро: режим 2
  добавит self-test при дефрагментации и сломает бюджеты.
- **Windows-песочница.** Одна на машину, общий лок
  `%USERPROFILE%\.wsb\wsb_lock.py`; `WindowsSandboxServer.exe` — broker,
  не маркер занятой VM; чужие процессы не убивать.
- **Живая приёмка app** — только с разрешения автора; закрывать по PID.

## 8. Ссылки

- Исходный handoff: `docs/notes/handoff_audit_fixes_2026-12-09.md`.
- Этап 2: `plan_recovery_snapshot_v2_2026-12-09.md`,
  `audit_plan_recovery_snapshot_v2_2026-12-09.md`.
- Этап 3: `plan_test_infra_2026-12-10.md`,
  `audit_plan_test_infra_2026-12-10.md`.
- Этап 4: `plan_win32_audit_fixes_2026-12-09.md`,
  `audit_plan_win32_audit_fixes_2026-12-09.md`.
- Windows-лог/факты: `memo/log-windows.md`, `memo/facts-windows.md`.
- Mac-лог/факты: `memo/log-macos.md`, `memo/facts-macos.md`,
  `memo/facts-common.md`.
- Печать: `docs/ARCHITECTURE.md` §13, `docs/notes/print_probe_*`.
- TTY: `docs/keys.md`, `docs/notes/plan_tty_2026-11-20.md`.
