# Аудит плана P3-H5M/H6M (mac-срез): CRC контейнера, save-as identity, BOM, INI, recovery-лимит, меню, Recent, печать (2026-12-14)

**Вход:** `docs/notes/plan_p3_h5m_h6m_mac_2026-12-14.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены
`RecoveryStore.swift`, `brd_snapshot.{c,h}`, `test_recovery_mac.swift`,
`MacSession.swift`, `FileState.swift`, `FileWriter.swift`,
`test_session_mac.swift`, `AppController.swift`, `SettingsStore.swift`,
`brd_ini.c`, `RestorePolicy.swift`, `FileErrors.swift`, `PrintPainter.swift`,
`CoreTextGrid.swift`, `brd_glyphs.c`, `brd_print_row.c`,
`test_perf_mac.swift`, `test_print_tty.c`, `CMakeLists.txt`, policy-скрипты и
метки ctest; win32-паритет перепроверен по `win_recovery.c`/`win_mru.c`.
Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — производственные правки #1–#8 по существу
верны (диагнозы #2–#8 подтверждены кодом, #1 — с оговоркой о win32), но план в
текущем виде ломает существующие recovery-тесты, не собирает новый
Swift-файл и распространяет «forced без порога» на частый путь resign-active;
правило дискриминации невыполнимо для трёх заявленных кейсов.

## Blocker

1. **#1: `setTime` — прямая запись в заголовок без CRC; `testNewest` и
   `testNewestForPath` упадут.** `tests/test_recovery_mac.swift:658-666`
   патчит `time` (`data.replaceSubrange(16..<24, with: $0)`), CRC не трогает.
   После перехода writer на v2 (`RecoveryStore.swift:37-38` сейчас
   `version: UInt16 = 1`, `preSize = 28`; чтение — `:336-339`) `readHeader`
   начнёт проверять CRC по всему заголовку, патченный `time` даст mismatch →
   `candidates()` (`:255-257`) отправит файл в `.bad`, `store.newest()`
   вернёт nil. Оба теста (`:263,266` и `:288`) упадут на «newest by header
   time» / «path match ignores a newer file». **Правка:** пересчитывать CRC
   в `setTime` (новым `brd_crc32_update` + `BRD_CRC32_INIT`) или заменить
   `setTime` тестовым швом магазина; в плане назвать хелпер явно. Это не
   только тест: любой патч заголовка обязан обновлять CRC.

2. **#3: новый `io/SaveBomPolicy.swift` не зарегистрирован в CMake.**
   `CMakeLists.txt:432-473` (app) и `:502-541` (`BRED4_MAC_TEST_SOURCES`) —
   явные списки, glob'а нет; `test_session_mac` компилируется только из
   `BRED4_MAC_TEST_SOURCES` (`:545`). Без двух строк `AppController` не
   соберётся, а `SaveBomPolicyRoundTrip` не скомпилируется. **Правка:**
   добавить файл в оба списка в разделе «Тесты и гейты».

## Major

3. **#1: win32-контейнер заголовок тоже не защищает — паритет в плане
   мнимый.** `src/platform/win32/win_recovery.c:18-33` перечисляет поля
   заголовка (`u32 magic … WCHAR path[path_chars]`), CRC там нет;
   `REC_VERSION 4u` (`:35`), чтение валидирует только диапазоны (`:235-261`) —
   как mac. Фраза плана «win32-контейнер выводит CRC из снимка, mac-заголовок
   своей проверки не имеет» читается как «у win32 проверка есть», хотя win32
   тоже полагается только на CRC вложенного снимка; ссылка на
   `audit_2026-12-11.md:230` («win32 — с CRC») прямо неверна. **Правка:**
   переписать «Факт»: заголовок не защищён ни на одной платформе, это mac-only
   hardening; win32 при желании — отдельный долг.

4. **#1: экспорт `brd_crc32_update` без финализации не даёт «тот же
   алгоритм».** `snapshot_crc` (`src/core/brd_snapshot.c:82-89`) делает
   `crc = 0xFFFFFFFF; feed…; return ~crc`; в плане — только
   `brd_crc32_update(crc, data, len)` + `BRD_CRC32_INIT`. Без финального XOR
   контейнер получит самосогласованный, но другой CRC (не равный CRC снимка
   и не стандартный IEEE); `HeaderCrcRejectsMetadata` этого не поймает — обе
   стороны будут согласованы. **Правка:** добавить `brd_crc32_final`/one-shot
   либо явно записать финальный XOR в план и в комментарий заголовка;
   `BRD_CRC32_INIT` — простой литерал (не `UINT32_C`), чтобы Swift его
   импортировал.

5. **#5: `force: true` — не только session end; resign-active получит снимок
   без порога.** `applicationDidResignActive` зовёт `flushRecovery(force:
   true)` (`AppController.swift:209-210`) на каждом уходе приложения в фон;
   сейчас это ограничено 64 МиБ (`:539`), после правки — нет. 100-МиБ буфер
   будет полностью сериализоваться на каждый Cmd-Tab (синхронно, main
   thread), а на logout путь может сработать дважды (resign-active +
   `applicationShouldTerminate`, `:235`). Хуже: `RecoveryStore` проверяет
   `snapLen`/`maxBytes` уже **после** `brd_doc_snapshot`
   (`RecoveryStore.swift:131-141`), поэтому буфер больше 805 МиБ на каждом
   уходе сначала аллоцирует полный снимок, а затем логирует отказ. Тезис
   плана «периодическая запись по-прежнему не гоняет мега-буферы» верен
   только для таймера. **Правка:** политика по причине (`resignActive` —
   сохранить cap, `sessionEnd` — без порога, `reloadFailure` — по месту), а
   не `forced: Bool`.

6. **#4: правило загрузки и риск #4 противоречат друг другу.** Правка требует
   «`load` игнорирует ключи с пустым/невалидным суффиксом», риск #4 —
   «санитайз применяется и к уже загруженным ключам». При
   `safeExtensionKey("") = "untitled"` загрузка пустого суффикса даст
   `syntaxOverrides["untitled"]`, а не игнор; тест «`syntax.=` игнорируется»
   упадёт. **Правка:** зафиксировать одну функцию: пустой суффикс — drop;
   непустой — либо drop при несовпадении с каноном, либо sanitize (с
   документированной коллизией). Применить ко всем трём картам (`vspace.`,
   `syntax.`, `diag.`, `SettingsStore.swift:156-167`), не только к syntax.

7. **Дискриминация: правило «каждый новый кейс падает на старом коде»
   невыполнимо для трёх кейсов.** `V1ContainerStillLoads` — регрессионный
   тест совместимости: старый writer уже пишет v1, поэтому при
   version-agnostic фикстуре он зелёный на старом коде и обязан быть зелёным;
   `test_perf_mac.PrintPage` — бюджетный baseline, старая и новая версии с
   равной вероятностью пройдут откалиброванный бюджет; `SaveBomPolicy` /
   `MacRecoveryPolicy` — новые чистые типы, у старого кода нет API, против
   которого тест падает (нужна временная инъекция старой формулы).
   **Правка:** в «Дискриминации» разделить поведенческие кейсы (`HeaderCrc…`,
   `SaveConflictAlias`, BOM-round-trip, size policy, SettingsStore round-trip)
   и совместимость/perf/spec-кейсы без требования падения.

8. **#6: диагноз верен по объекту чтения, но дефект латентный — UI сегодня не
   врёт.** `session.state` — состояние первой панели (`install`:
   `first.attach(session: fresh, state: fresh.state)`,
   `AppController.swift:1604-1609`), меню читает его (`:1852,1854`). Но все
   писатели invisibles/crosshair ставят значение всем панелям (`:806-825`,
   `:920-921`, `:1597-1614`), `showSplit` берёт настройки, а `BrdViewPersist`
   этих флагов не несёт (`brd_view_persist.h:13-19`), т.е. панели не
   расходятся; «после точечной установки» такого пути нет. **Правка:**
   переписать «Факт» как латентную зависимость от панели 0 (fix всё равно
   правильный), код-онли обоснование сохраняется. Симметричный
   `toggleLineNumbers` (`:801`) читает `view = panes.first` (`:42`) — если
   трогать, то оба.

## Minor

9. **#2: `sameFile` — новый fs-wrapper вне allow-list; identity без
   `st_ino != 0`.** `check_fs_policy_mac.cmake:92-103` перечисляет
   `MacFileStat.capture/isDirectory`; гейт не упадёт (FileState —
   `stat`-owner, `check_fs_policy_mac.cmake:63`), но новый обёрточный вызов из
   `MacSession` останется вне политики. Добавить `MacFileStat.sameFile` в
   `mac_wrappers` с теми же callers. На SMB/NFS `st_ino` бывает 0 у разных файлов — при равенстве двух
   нулей guard посчитает разные файлы одним; безопаснее требовать `ino != 0`
   (иначе false).

10. **#2: факт про хардлинк неточен.** Для симлинка `FileWriter.resolveTarget`
    (`FileWriter.swift:73-86`) резолвит в целевой файл и `rename` (`:59-62`)
    перезаписывает изменённый target — данные теряются, как в плане. Для
    хардлинка `realpath` возвращает сам alias, `rename` заменяет *имя* alias
    новым inode; оригинальный путь сохраняет изменённое содержимое. Тест
    `SaveConflictAlias` (ожидание `.changed` на обоих) остаётся верным, но
    «изменённый на диске файл перезаписывается молча» верно только для
    симлинка/case-варианта; хардлинк — «alias переустанавливается». Уточнить,
    иначе ревью теста будет спорить о семантике.

11. **#3: BOM-политика недоспецифицирована.** UTF-16 — это `UTF16_LE` и
    `UTF16_BE` (сейчас `updateBOMBox`, `AppController.swift:1078-1081`, и
    `encodingHasBOM`, `:1090-1093`, покрывают оба); `preferred`
    инициализируется из `session.bom`; action чекбокса обновляет `preferred`
    только когда `enabled`; финальный `bom` остаётся `on &&
    encodingHasBOM` (`:1031`). В плане «UTF-16 on/disabled» без BE и без
    начального значения — добавить.

12. **#4: «ломающую INI» — завышено; тест «INI остаётся разбираемым»
    недискриминирующий.** `brd_ini_w_key_i32` не экранирует ключ
    (`brd_ini.c:74-88`), но парсер режет только по LF (`:177-216`), а
    `version=1` — первая непустая строка (`:152-175`), поэтому файл остаётся
    разбираемым; реальный эффект — потерянный override + мусорная строка
    (`syntax.b` без `=`, `c=7` в default). Дискриминирующая проверка —
    санированный ключ и round-trip (`extensionKey(forPath:)` → запись →
    reload), а не «parseable».

13. **#5: тест политики — в `test_recovery_mac`, граница и лог.**
    `MacRecoveryPolicy` живёт в `io/RestorePolicy.swift`, там же
    `MacRestorePolicy` с тестом `testRestorePolicy`
    (`test_recovery_mac.swift:406-423`); логичнее туда, а не в
    `test_session_mac` (оба таргета содержат файл, так что это стиль).
    Зафиксировать `<=` для ровно 16 МиБ и проверить, что `RecoveryStore`
    логирует отказ (`RecoveryStore.swift:137-141`).

14. **#5: «UI не блокируется» неверно.** `flushRecovery` синхронный, в
    обработчике `NSWorkspace`/`applicationShouldTerminate` на main thread;
    атомарность (temp+rename) защищает файл, но beachball и риск не успеть до
    kilла реальны; на logout путь может сработать дважды (см. Major #5).
    Переформулировать риск.

15. **#8: perf-кейс недискриминирующий и бюджет без запаса.** `PrintPage`
    калибруется после фикса, старая версия почти наверняка пройдёт тот же
    бюджет — это regression-baseline, не доказательство #8 (нормально, но
    должно быть сказано, см. Major #7). 150 мс/страница Debug для ~60 рядов ×
    ~80 кластеров с per-cluster `CTLine` (`CoreTextGrid.drawUnit`) может быть
    тесно — брать замер с запасом; strict-проход гонять
    `--repeat until-pass:3` (практика `memo/facts-macos.md:82`), иначе флейк.
    Переиспользование буферов корректно: `brd_glyphs_build` пишет все поля
    каждого кластера (`brd_glyphs.c:67-85`), `drawClusters` читает только
    `u16Off/u16Len` и `styles[index < count]` (`CoreTextGrid.swift:23-55`),
    `out16_cap`/`max` — элементы, а не байты.

16. **H1: `test_print_tty` не входит в `ctest -L policy`.** Метка —
    `fast;core;tty` (`CMakeLists.txt:863`), tty-таргеты — `NOT WIN32`
    (`:353`); `-L policy` его не запустит. Дать отдельную команду
    (`ctest -R test_print_tty` или `-L tty`); H1-кейс
    `Font.Fmt4RejectsOutOfTableOffset` (`test_print_tty.c:85-104`) на месте.

17. **#7: код-онли нужно распространить на `openRecent`; gone-класс уже
    win32.** `PrepareOutcome.failed` (`AppController.swift:346-350`) и
    удаление на любом `.failed` (`:675-678`) — проводку меняем, но тест
    `GoneClassifier` проверяет только `FileErrors.isGone`; сам забывающий путь
    не покрыт (AppController не в тест-таргете). Либо явное обоснование как
    для #6, либо чистый хелпер (например, `MacRecentPolicy.forgets(error:)`)
    и тест на него. Паритет: `win_mru_error_is_gone` (`win_mru.c:239-251`)
    включает `ERROR_BAD_NETPATH`/`BAD_NET_NAME`/`INVALID_DRIVE`; mac
    `ENXIO/ENODEV → DEVICE_NOT_READY` (`FileErrors.swift:51`) в gone не
    входит — мёртвая запись с исчезнувшего тома останется. Решить:
    добавлять `DEVICE_NOT_READY` в gone или зафиксировать расхождение.

18. **EOL/доки.** `src/platform/mac/**` и `tests/*.swift` — LF (проверено
    `file`), `.gitattributes` — `* -text`, а `.serena/project.yml:65` —
    `line_ending: crlf` (`memo/facts-common.md:48`): создавать
    `SaveBomPolicy.swift` Write/Edit-инструментом, не Serena.
    `docs/notes/checklist_mac_end_session_2026-11-30.md:57,210,221` проверяет
    `MCR4 0100`; после v2 ожидание — `MCR4 0200` (обновить, если чек-лист ещё
    используется).

19. **#1: v1-ветку чтения нужно описать точнее.** Одного `preSize` мало:
    `readHeader` обязан сначала прочитать 28-байтный префикс, проверить
    magic/version, затем для v2 дочитать CRC в `[28,32)` и использовать
    `pre = 32`, для v1 — `pre = 28` (путь с 28, `expected = 28+pathLen+88`).
    Сейчас `:326-348` строит всё от одного `preSize`; при наивной замене
    константы v1-контейнер будет разобран как v2. Дописать в правку #1 и в
    `V1ContainerStillLoads` (фикстура — v2-байты минус `[28,32)`, version=1,
    `header_size−4`, затем проверка скана и `load`).

## Без находок

- **#1:** layout/арифметика верны: 28-байтный префикс + crc32 в `[28,32)` =
  `pre 32`; `expected = pre + pathLen + post` (`RecoveryStore.swift:338`),
  `postSize = 88` (`:39`); v1 — тот же layout без 4 байт. `brd_snapshot.h` в
  umbrella (`bridging/bred4core.h:14`) — символ и макрос импортируются
  автоматически, modulemap не меняется. `crc32_feed`
  (`brd_snapshot.c:66-80`) без состояния (static const table), вынос
  безопасен; `snapshot_crc` не читает `[26,32)`, так что перевод на общий
  feed не меняет формат снимка. Флип `time` диапазонами не ловится —
  CRC-тест дискриминирует (старый код файл принимает).
- **#2:** guard реален (`MacSession.swift:334`); `stat` следует симлинку
  (`FileState.swift:24-35`), `dev+ino` различает case-вариант/симлинк/
  хардлинк; на case-sensitive ФС разные файлы остаются разными; существующий
  `testSaveConflict` («Save As to a new path») не ломается: новый путь не
  существует → `sameFile` false. `FileWriter` атомарен, симлинк сохраняется.
  Диалог `handleSaveConflict` (`AppController.swift:1129-1182`) остаётся
  связным для alias-цели: `saveChecked` меняет `path` только после успешной
  записи (`MacSession.swift:373-377`), поэтому «Reload from Disk» читает
  исходный путь сессии, а не alias.
- **#3:** диагноз воспроизведён кодом: UTF-8-ветка `updateBOMBox` только
  `box.isEnabled = true` (`:1082-1084`), состояние остаётся off после legacy;
  обратный прогон через UTF-16 даёт on (`:1078-1081`). Чекбокс без action
  (`:1062`), финальный гейт `encodingHasBOM` на месте.
- **#4:** имя с `\n`/`=` реально достижимо (`NSString.pathExtension`,
  `SettingsStore.swift:53`); `extKey` отдаёт суффикс как есть (`:51-55`);
  `load` принимает любой суффикс (`:156-167`); writer не экранирует
  (`brd_ini.c:74-88`). Round-trip тест возможен через публичный
  `extensionKey(forPath:)`.
- **#5:** `RecoveryStore.maxBytes = 3*256 МиБ + 4096` (`:41-43`) — реальный
  жёсткий cap, и он логирует (`:137-141`); после снятия 64 МиБ periodic
  16 МиБ остаётся; `brd_doc_text_bytes` уже считается для порога.
- **#7:** `PrepareOutcome.failed` без error (`:346-350`), `openRecent` удаляет
  на любом `.failed` (`:675-678`); `ENOENT/ENOTDIR` →
  `NOT_FOUND/PATH_NOT_FOUND` (`FileErrors.swift:39,42`),
  `ETIMEDOUT/ENETUNREACH` → `NETWORK` (`:52-53`), `EACCES` →
  `ACCESS_DENIED`; набор `isGone` для mac корректен.
- **#8:** переиспользование безопасно (см. Minor #15); `PrintPainter` /
  `PrintJob` / `PrintGeometry` / `mac_vmem.c` в тест-сорсах,
  `test_perf_mac` — PROD (`CMakeLists.txt:570`), `PrintJob.update` требует
  main thread (`PrintJob.swift:61`) — `main()` теста на main thread.
  Ассет берётся тем же `asset()` (`test_perf_mac.swift:28-37`), cwd не
  меняется; `test_perf_mac` в блокирующем наборе не strict
  (`LABELS "fast;core"`, `:557`), бюджет проверяет только `_strict`.
- **Гейты:** `./build.sh Debug` чистит Swift-объекты по core-заголовкам
  (`build.sh:47-59`) — правка `brd_snapshot.h` попадёт; `ctest -LE perf` —
  блокирующий набор (mac-тесты `fast;core`, `:557`), `-L perf` —
  `test_perf_mac_strict` + `test_brd_doc_perf`; новые кейсы в существующих
  `@main`-бинарниках регистрируются без CMake (кроме нового файла,
  Blocker 2). fs-policy: `RecoveryStore`/`SettingsStore`/`FileState` — owners
  (`check_fs_policy_mac.cmake:56-63`), новых fs-вызовов нет; hermetic: новые
  кейсы не используют запрещённые Swift-токены
  (`check_test_hermetic.cmake:64-78`).

## Открытые вопросы

- `DEVICE_NOT_READY`/`ENXIO` в gone-класс? (win32 `INVALID_DRIVE`/
  `BAD_NETPATH` — gone; mac сейчас нет.)
- `load` санитайзит или дропает неканоничные сохранённые ключи? (коллизии.)
- resign-active: сохранять 64 МиБ или другой cap?
- E24-1 (per-row CoreText-проход) остаётся долгом — зафиксировать явно?
