## 2026-12-14 — P3-H5M/H6M: mac-долги после аудита 2026-12-11

**Ритм.** План `docs/notes/plan_p3_h5m_h6m_mac_2026-12-14.md`, независимый аудит `docs/notes/audit_plan_p3_h5m_h6m_mac_2026-12-14.md` (approve-with-changes: v2 ломает тестовый `setTime`, новый Swift-файл вне CMake, `force`=resign-active нельзя делать безлимитным, ложный win32-паритет, три недискриминирующих теста). Коммиты: `8ee8ab9` (план+аудит), `19d6d47` (CRC), `7444e30` (same-file guard), `40c6353` (BOM), `ff8af35` (INI-ключи), `fd1e7d1` (recovery-триггеры), `194706f` (Recent), `ec3313e` (active pane + PrintPainter).

**E22-2 (CRC контейнера).** `MCR4` v2: заголовок 32 байта, CRC32 в `[28,32)`, покрытие `[0,28)+[32,header_size)`; v1 (без CRC) читается. Core: `brd_crc32_update`/`brd_crc32_final`/`BRD_CRC32_INIT` в `brd_snapshot.{h,c}`, `snapshot_crc` переведён на них (формат снимка не изменился). Тесты: `HeaderCrcRejectsMetadata` (флип `time` ловится только CRC; снятие проверки дало `FAIL crc rejected/quarantined`), `V1ContainerStillLoads`; `setTime` пересчитывает CRC после патча. Чек-лист end-session обновлён на `MCR4 0200`.

**E22-3 (save-as identity).** Guard `saveChecked` — `MacFileStat.sameFile` (строка или `stat` dev+ino при `st_ino != 0`): case-вариант, симлинк и хардлинк считаются тем же файлом; wrapper добавлен в `check_fs_policy_mac.cmake` (caller `app/MacSession.swift`). Тест `SaveConflictAlias` (симлинк/хардлинк: `.changed`, затем `overwrite`); на старом `path == target` — `FAIL symlink/hardlink conflict detected`.

**E22-4 (BOM).** `SaveBomPolicy` (`io/SaveBomPolicy.swift`, в обоих списках CMake): `preferred` из `session.bom`, action обновляет только при enabled; UTF-16 LE/BE — on/disabled, UTF-8 — preferred, legacy — off/disabled; финальный `bom = on && hasBOM`. Тест: UTF-8 on → 866 → UTF-8 снова on (старая логика давала off).

**E22-5 (INI-ключи).** `SettingsStore`: `safeExtension` санирует control/`=` → `_`, пустое расширение → `untitled`; `storedExtension` дропает пустой/невалидный суффикс при загрузке; clamp/save фильтруют карты. Тест: имя файла с `\n` в расширении → ключ `tx_t` и round-trip; `vspace./syntax./diag.=` игнорируются; на старом `extKey` — 4 `FAIL settings …`.

**E22-6 (recovery на session end).** `MacRecoveryPolicy` по причине: periodic 16 MiB, background (resign-active/reload-failure) 64 MiB, sessionEnd без порога; `flushRecovery(trigger:)` вместо `force`. Тест `testRecoveryPolicy` (границы `<=`). Вызовы: `:211` background, `:236/:598/:603` sessionEnd, `:742` background.

**E22-7 (меню).** View-тоглы invisibles/crosshair читают активную панель (fallback `session.state`) и по-прежнему применяются ко всем панелям. Код-онли (`AppController` не входит в тест-таргет); дефект был латентный — все писатели уже синхронизировали панели.

**E22-8 (Recent).** `PrepareOutcome.failed(NSError)`, `FileErrors.isGone`/`MacRecentPolicy.forgets` — забывают только NOT_FOUND/PATH_NOT_FOUND; NETWORK/ACCESS_DENIED/DEVICE_NOT_READY/OTHER сохраняют запись. Тест `GoneClassifier`; проводка `openRecent` — код-онли.

**E24-1 (печать).** `PrintPainter` переиспользует `out16/raw/clusters/styles` на страницу; per-row CoreText-шейпинг не менялся. Perf `PrintPage` (sample_lang, 10 повторов): median 16.32–17.34 мс Debug (бюджет 150 мс), старый painter 17.00 мс — выигрыш ниже шума; остаток (per-cluster `CTLine`) — долг.

**Верификация долгов.** H1: `-L policy` 11/11 + `test_print_tty`; H4: `test_find_mac`; H8: `test_flo_pool`, `test_brd_doc_threads`, `mac_vmem` 16 KiB; H6-ядро: `test_brd_doc`/`test_brd_wrap`/`test_brd_lex` — всё зелёное на mac после pull.

**Гейты.** `./build.sh Debug` зелёный; блокирующий ctest **76/76** (fast 73, policy 11, tty 11, slow 3); strict-perf 2/2 (`--repeat until-pass:3`; `print_page` 16.32 мс, `lex_scan` 210 мс). Лог mac ротирован в `archive/memo-log-macos-2026-12-14.md`.

**Дальше.** Хвосты H1–H8 из handoff 2026-12-14: E7-6/E7-7 (pin-слоты, `a_oom`), A1-2/A1-7/A1-9, полнота policy-списков, CI slow/perf/sanitizer, рост replay-корпуса, E15-2/3/5 (win32-рендер), E7-4 (golden-полы), E24-1 per-cluster. Release/Asan на mac — по указанию.
