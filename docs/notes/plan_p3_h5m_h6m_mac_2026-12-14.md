# План: P3-гигиена, mac-срез H5M + H6M (2026-12-14)

Вход: `docs/notes/plan_p3_h5_tty_2026-12-13.md` (§H5M),
`docs/notes/plan_p3_h6_perf_2026-12-13.md` (§H6M),
`docs/notes/audit_2026-12-11.md` (mac-специфика, производительность),
`handoff/handoff-2026-12-14-000829.md`, `memo/facts-macos.md`.
Ритм: план → независимый read-only аудит плана → правки плана → коммит
«план+аудит» → реализация → mac-гейт → memo.

**Состояние до правок.** После pull mac-дерево собирается:
`./build.sh Debug` — зелёный (459 шагов, core.smoke ok); блокирующий
ctest — **76/76** (policy 11/11, tty 11/11), strict-perf — 2/2; печать
baseline — 38 страниц, layout 6.3 мс, последняя страница 9.8 мс Debug.
Windows-сессия H5/H6/H8 mac-код не компилировала, поэтому верификация
H1/H4/H8 входит в этот срез отдельным разделом.

**Границы.** Срез только mac: Swift-код, `RecoveryStore`, mac-тесты.
Core-правка одна — экспорт CRC32-хелпера из `brd_snapshot` (снимок уже
считает CRC; контейнер получит тот же алгоритм). tty/win32 не трогаются.

## H5M. Mac-специфика (E22-2..E22-8)

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `src/platform/mac/io/RecoveryStore.swift:35-44,143-170,300-366` (E22-2) | заголовок `MCR4` = magic+version+размеры+path+метаданные, без контрольной суммы; валидируются только диапазоны | флип байта `time`/`disk_size`/`view` в заголовке проходит сканирование (кроме значений, ломающих диапазоны). Заголовок не защищён ни на одной платформе: win32 `win_recovery.c:18-36` тоже без CRC и полагается только на CRC вложенного снимка (`audit_2026-12-11.md:230` в этой части неверен); это mac-only hardening, win32 — отдельный долг | CRC32 заголовка: v2, `pre = 32` (magic, version, reserved, header_size, snap_len, time, path_len, **crc32**), путь и post-метаданные входят в CRC; поле пишется нулём, CRC считается по `[0,28) + [32,header_size)` и патчится в 28..32. Чтение: сначала 28-байтный префикс, version 1 → `pre = 28` (без CRC), version 2 → дочитать `[28,32)` и `pre = 32`; `expected`/разбор пути — от своего `pre`. Другие версии отвергаются. Core: `BRD_CRC32_INIT 0xFFFFFFFFu` (литерал, импортируется в Swift) + `brd_crc32_update(crc, data, len)` + `brd_crc32_final(crc)` (финальный XOR `~crc`) в `brd_snapshot.{h,c}`; `snapshot_crc` переводится на них. Снимок сохраняет собственный CRC — заголовок и тело проверяются независимо. `tests/test_recovery_mac.swift:658-666` (`setTime`) обязан пересчитывать CRC после патча `time` (или патчить заголовок через тестовый шов) |
| 2 | `src/platform/mac/app/MacSession.swift:334` (E22-3) | guard «тот же путь» — сравнение строк `path == target` | case-вариант пути на APFS (case-insensitive) и симлинк не считаются тем же файлом: save-as guard (changed/removed/unverified) пропускается, изменённый на диске target перезаписывается молча (для симлинка/сейс-варианта; хардлинк — alias переустанавливается новым inode, оригинал сохраняет изменённое содержимое) | `MacFileStat.sameFile(a,b)` в `io/FileState.swift`: `a == b` (для уже удалённого файла) либо `stat` обоих путей и равенство `st_dev`+`st_ino` **при `st_ino != 0`** (SMB/NFS дают 0 разным файлам); guard в `saveChecked` — по нему. Case-вариант и симлинк становятся тем же файлом; на case-sensitive ФС разные файлы остаются разными. `MacFileStat.sameFile` добавляется в `mac_wrappers`/`wrap_`-allow-list `tests/check_fs_policy_mac.cmake` (callers `io/FileState.swift;app/MacSession.swift`) |
| 3 | `src/platform/mac/app/AppController.swift:1031,1037-1093` (E22-4) | `updateBOMBox` для UTF-16 ставит on, для legacy — off, для UTF-8 только включает чекбокс | выбор BOM теряется после disabled-прогона: UTF-8 (BOM on) → 866 (принудительно off) → UTF-8 даёт off; обратный прогон через UTF-16 даёт on | `SaveBomPolicy` (новый `io/SaveBomPolicy.swift`, зарегистрировать в `bred4_mac` и `BRED4_MAC_TEST_SOURCES`): `preferred` инициализируется из `session.bom`, action чекбокса обновляет его только при `enabled`, `apply(encoding)` возвращает `(on, enabled)` — UTF-16 **LE и BE** on/disabled, UTF-8 preferred/enabled, legacy off/disabled; финальный `bom = on && hasBOM(encoding)` сохраняется. `encodingHasBOM` переезжает в политику; в AppController остаётся вывод |
| 4 | `src/platform/mac/app/SettingsStore.swift:51-55,140-185,200-222` (E22-5) | загрузка принимает любой ключ с префиксом `vspace./syntax./diag.`, включая пустой суффикс; `extKey` берёт `pathExtension` как есть | имя файла с переводом строки/`=`/control-символом в расширении при сохранении настроек пишет мусорную строку: override теряется (`syntax.b` без `=`, остаток уходит в default), файл остаётся разбираемым; пустой суффикс даёт ключ `syntax.=` | Одно правило: **пустой суффикс — drop, непустой невалидный (control/`=`) — drop** при загрузке; `extKey` санирует расширение (control/`=` → `_`, пустое → `untitled`) для записи, `clamp`/`save` защитно фильтруют карты. Применяется ко всем трём префиксам. Дискриминирующий тест — round-trip `extensionKey(forPath:)` с именем файла, содержащим `\n` в расширении: reload отдаёт санированный ключ (старый код его теряет), а не «файл разбирается» |
| 5 | `src/platform/mac/app/AppController.swift:529-559` (E22-6) | `flushRecovery(force:)` при `force` пропускает документ > 64 МиБ с одной строкой в лог; `force: true` зовут и session end, и resign-active/reload-failure | на session end грязный буфер больше 64 МиБ молча теряется; при этом `force` на каждом Cmd-Tab (resign-active) уже сейчас ограничен 64 МиБ, а снятие порога сделало бы полный `brd_doc_snapshot` на каждый уход в фон (синхронно, main thread) | предел переносится в `MacRecoveryPolicy.shouldSnapshot(bytes:trigger:)` (`io/RestorePolicy.swift`) по причине: `.periodic` — 16 МиБ (таймер), `.background` — 64 МиБ (resign-active, reload-failure), `.sessionEnd` — без порога (power-off, session-resigned, terminate). `flushRecovery(trigger:)` заменяет `force: Bool`; вызовы `:209,235,598,603,742`. `RecoveryStore` остаётся жёстким cap'ом (`maxBytes`) и логирует отказ. Граница — `<=` включительно |
| 6 | `src/platform/mac/app/AppController.swift:806-825,1851-1854` (E22-7) | чекмарк View → Show Invisibles/Crosshair читает `session.state` — состояние первой панели; toggle флипает от него же | дефект латентный: все писатели invisibles/crosshair ставят значение всем панелям (`:806-825,920-921,1597-1614`), `showSplit` берёт настройки, `BrdViewPersist` этих флагов не несёт — сегодня панели не расходятся. Но меню зависит от панели 0: любой будущий точечный путь (или рассинхрон состояний) даст неверный чекмарк/переворот | источник — `activePane?.state`, fallback `session?.state`; toggle флипает от активной панели и по-прежнему применяет ко всем панелям (window-wide). Код-онли: `AppController` не входит в тест-таргет (см. «Тесты»). `toggleLineNumbers` (`:801`, `view = panes.first`) — тот же класс, но `view` общий для окна; не трогаем в этом срезе |
| 7 | `src/platform/mac/app/AppController.swift:466-514,666-689` + `io/FileErrors.swift` (E22-8) | `prepareOpen` возвращает `.failed` без ошибки; `openRecent` на любом `.failed` удаляет запись из MRU | временная сетевая ошибка (ETIMEDOUT/ENETUNREACH/EIO) или EACCES выкидывает живой Recent-путь навсегда; win32 удаляет только gone-класс (`win_mru_error_is_gone`) | `PrepareOutcome.failed(NSError)`; `FileErrors.isGone(kind)` = `NOT_FOUND`/`PATH_NOT_FOUND`; поверх — чистый `MacRecentPolicy.forgets(kind:)` в `io/RestorePolicy.swift` (тестируемо), `openRecent` забывает только при `true`. `DEVICE_NOT_READY` (ENXIO/ENODEV) **не** входит: win32 `ERROR_NOT_READY` тоже не gone, съёмный том может вернуться; расхождение с `INVALID_DRIVE`/`BAD_NETPATH` осознанное (на mac нет отдельного класса «шары нет»). `NETWORK`/`ACCESS_DENIED`/`OTHER` запись сохраняют. Диалог ошибки уже показан в `prepareOpen` — второй alert не добавляется |

## H6M. Производительность печати (E24-1)

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 8 | `src/platform/mac/print/PrintPainter.swift:43-98` | на каждую строку страницы создаются `out16` (`sliceLen*2+8`), `raw` (`sliceLen+8`), `clusters` и `styles`; `GridMetrics`/тема — раз на страницу | аллокации и копирование `comp`-массивов на каждой строке страницы; на страницу из ~60 рядов — 240+ malloc/free, длинные строки дают крупные буферы | буферы `out16`/`raw`/`clusters`/`styles` заводятся один раз на страницу и переиспользуются: растут только при нехватке (`sliceLen`), `clusters`/`styles` очищаются с `keepingCapacity`; `compCells`/`compU16` остаются (формат `RowDisplayData.Cluster`). Per-row CoreText-шейпинг не трогается: это семантика fallback'а, уменьшение аллокаций — частичный фикс E24-1, остаток (per-cluster `CTLine`) — долг в memo/handoff. Перф-кейс — regression-baseline, не доказательство (см. «Дискриминация») |

## Верификация отложенных mac-долгов (без правок, если зелено)

- **H1:** `ctest -L policy` на mac — `fs_policy_mac`, `core_pure`,
  `core_layers`, `test_hermetic`, `generated_tables`/`generated_lex_vm`,
  `grammars_manifest`; `test_print_tty` **отдельно** (`ctest -R
  test_print_tty` или `-L tty`: метка `fast;core;tty`, в `-L policy` не
  входит). Красное — фикс в этом же срезе с пометкой в memo.
- **H4:** `test_find_mac` (FindController OOM-статус, шов
  `brd_search_debug_fail_collect_once`).
- **H8 (mac-компиляция):** `test_flo_pool` (page_size/refusal),
  `test_brd_doc_threads` (TSan-кейс), `mac_vmem.c` page_size на 16 KiB
  Apple Silicon; `test_brd_doc`/`test_brd_wrap` (H6A/H8 core-правки).
- **H6:** `test_brd_lex`/`test_brd_lex_a_doc` (бюджет `scan_md`,
  `lex_gen`), `test_brd_doc` (`LineLenDoesNotFlatten`), `test_brd_wrap`
  (`single_row_edits_allocate_no_breaks`).

## Тесты и гейты

- CMake: `io/SaveBomPolicy.swift` — в список `bred4_mac` и в
  `BRED4_MAC_TEST_SOURCES` (явные списки, glob'а нет). Новые файлы
  создавать Write/Edit, не Serena: `.serena/project.yml` пишет CRLF, а
  `src/platform/mac/**`/`tests/*.swift` — LF.
- Обязательный mac-прогон: `./build.sh Debug` (Swift-таргеты, stale-object
  хук build.sh), затем `ctest --test-dir build -LE perf --output-on-failure`
  (блокирующий набор) и strict-perf
  `ctest --test-dir build -L perf --output-on-failure --repeat until-pass:3`
  (флейк на перегруженной машине; практика `memo/facts-macos.md`).
- Новые/расширенные кейсы:
  - `test_recovery_mac`: `HeaderCrcRejectsMetadata` — флип байта `time`
    (валиден по диапазонам, ловится только CRC) → скан не видит файл,
    он в `.bad`; старый код файл принимает. `V1ContainerStillLoads` —
    v2-байты минус `[28,32)`, version=1, `header_size−4` → скан и `load`
    зелёные (регрессия совместимости, на старом коде тоже обязана быть
    зелёной). `testCorrupt`: invalid version = 3, `preSize`/`flagsOffset`
    учитывают v2. `setTime` пересчитывает CRC после патча `time` (иначе
    `testNewest`/`testNewestForPath` упадут). `RecoverySizePolicy` —
    граница `<=` 16 МиБ: periodic true на ровно 16 МиБ, false на +1,
    background 64 МиБ, sessionEnd true.
  - `test_session_mac`: `SaveConflictAlias` — симлинк и хардлинк на
    открытый файл, изменение файла на диске, `saveChecked(to: alias)`
    бросает `.changed` (старый код пишет); `overwrite: true` проходит.
    `SaveBomPolicyRoundTrip` — UTF-8 on → 866 → UTF-8 восстанавливает on
    (старый код off), UTF-16 LE/BE on/disabled, legacy off/disabled,
    `action` при disabled не меняет preferred. `SettingsStore` дополняется:
    имя файла с `\n` в расширении даёт санированный ключ, round-trip
    сохраняет override; рукописный `syntax.=` игнорируется.
  - `test_file_errors_mac`: `GoneClassifier` — ENOENT/ENOTDIR true;
    ETIMEDOUT/ENETUNREACH/EACCES/ENXIO/ENOMEM false; `MacRecentPolicy`
    забывает только gone-класс (проводка `openRecent` — код-онли, как #6).
  - `test_perf_mac`: `PrintPage` — layout страницы из
    `assets/perf/sample_lang.json`, median времени `PrintPainter.drawPage`
    (10 повторов), baseline печатается; strict-бюджет калибруется после
    первого замера с запасом (ориентир ≤ 150 мс/страница Debug, старый
    baseline ~9.8 мс для простого документа). До/после фиксируется в memo.
- Дискриминация: поведенческие кейсы (`HeaderCrcRejectsMetadata`,
  `SaveConflictAlias`, BOM-round-trip, `RecoverySizePolicy`, SettingsStore
  round-trip) обязаны падать при откате своего фикса; для них снимать
  правку и гонять точечный тест. Без требования падения:
  `V1ContainerStillLoads` (совместимость), `PrintPage` (перф-baseline),
  `SaveBomPolicy`/`MacRecoveryPolicy`/`MacRecentPolicy` (новые чистые
  типы — старого API нет). Для code-only #6/#7-проводки — обоснование:
  `AppController` не входит в тест-таргет, live-приёмка — GUI.
- Release/Asan — вне этого среза (по указанию автора в конце крупного
  этапа); WSL/Windows не затрагиваются, но после pull обязателен
  `git pull --rebase` перед push.
- Чек-лист `docs/notes/checklist_mac_end_session_2026-11-30.md` проверяет
  `MCR4 0100`; обновить на `MCR4 0200` (v1 ещё читается).


## Риски

- #1: CRC покрывает заголовок, не тело — тело уже покрыто CRC снимка;
  двойная порча отвергается двумя проверками. v1-контейнеры читаются без
  CRC до естественного вытеснения; запись всегда v2. Любой патч заголовка
  обязан пересчитывать CRC — это касается и тестового `setTime`.
- #2: identity по `stat` корректна и на case-sensitive ФС; «тот же файл»
  через хардлинк означает конфликт changed/removed, как у обычного пути,
  но запись переустанавливает alias, а не изменённый inode. `st_ino == 0`
  (SMB/NFS) всегда false — ложный «новый файл», но не ложный конфликт.
  NSSavePanel по-прежнему сам спрашивает про существующий файл — guard
  остаётся авторитетной проверкой сессии.
- #3: выбранный BOM не персистится (как и раньше), живёт в пределах
  одного Save As; UTF-16 LE/BE принудительно on, legacy off.
- #4: непустые невалидные ключи из файла дропаются, а не санируются;
  два разных «странных» расширения могут сойтись в один санированный
  ключ (`_`); теряется только override, файл и настройки целы.
- #5: forced-снимок большого буфера на session end может занять секунды:
  `flushRecovery` синхронный, в обработчике `NSWorkspace`/
  `applicationShouldTerminate` на main thread (beachball и риск не успеть
  до kill); путь на logout может сработать дважды (resign-active +
  terminate). `.background` cap 64 МиБ сохраняет частый путь дешёвым;
  `RecoveryStore.maxBytes` — жёсткий предел, отказ логируется.
- #7: gone-класс уже, чем «любая ошибка»: битая запись с EACCES/ENXIO
  останется в списке; это осознанный паритет с win32 (`ERROR_NOT_READY`
  тоже не gone).
- #8: бюджет печати — PROD-тест и bitmap-контекст; strict-бюджет с
  запасом, strict-прогон с `--repeat until-pass:3`. Per-row CoreText-
  шейпинг (per-cluster `CTLine`) остаётся долгом — зафиксировать в memo и
  handoff; текущая правка снимает только аллокационный шум.

## Правки после аудита

Независимый аудит — `docs/notes/audit_plan_p3_h5m_h6m_mac_2026-12-14.md`
(approve-with-changes). Внесено: `SaveBomPolicy.swift` в оба списка CMake;
`setTime` пересчитывает CRC (иначе `testNewest`/`testNewestForPath`
падают); финализация CRC (`brd_crc32_final`, литерал `BRD_CRC32_INIT`);
снят ложный win32-паритет (там заголовок тоже без CRC); `force` разделён
на причины (resign-active 64 МиБ, session end без порога); INI-правило
«пустой/невалидный суффикс — drop, extKey — санитайз»; дискриминация
разделена на поведенческие/совместимость/perf/spec; #6 переписан как
латентный; `MacFileStat.sameFile` в fs-policy wrapper, `st_ino != 0`;
BOM-детали LE/BE и init; `RecoverySizePolicy` в `test_recovery_mac`;
`test_print_tty` отдельной командой; `MacRecentPolicy` — чистый хелпер;
`MCR4 0200` в чек-листе; E24-1 помечен частичным.

## Результат реализации (2026-12-14)

- Коммиты: `19d6d47` (CRC), `7444e30` (same-file guard), `40c6353` (BOM),
  `ff8af35` (INI-ключи), `fd1e7d1` (recovery-триггеры), `194706f`
  (Recent gone-класс), `ec3313e` (active pane + PrintPainter), плюс
  план/аудит `8ee8ab9`.
- Дискриминация проверена снятием фикса: alias-тест — `FAIL symlink/
  hardlink conflict detected`; CRC-тест — `FAIL crc rejected/quarantined`;
  INI-тест — `FAIL settings sanitizes/weird round-trip`.
- Гейт: `./build.sh Debug` зелёный; блокирующий ctest **76/76** (policy
  11/11, tty 11/11); strict-perf 2/2 (`--repeat until-pass:3`).
- Печать: `PrintPage` median 16.32–17.34 мс Debug (бюджет 150 мс); старый
  painter на том же кейсе 17.00 мс — выигрыш ниже шума, правка снимает
  per-row аллокации, per-cluster `CTLine` остаётся долгом E24-1.
- Отложенные долги закрыты верификацией: H1 (`-L policy` + `test_print_tty`),
  H4 (`test_find_mac`), H8 (`test_flo_pool`, `test_brd_doc_threads`,
  `mac_vmem` 16 KiB), H6-ядро (`test_brd_doc`/`test_brd_wrap`/`test_brd_lex`).
