# Контракт MRU-ключа: регистр, ссылки и запрет ФС в UI — 25.11.2026

**Ревизия 2** по уточнению автора: фризы недопустимы, дубликаты из-за
символических и жёстких ссылок — приемлемы. Отсюда: канонизация пути
(`GetFinalPathNameByHandleW`, `realpath` на load, `resolvingSymlinksInPath`)
ненужна нигде; ключ — абсолютный путь в том написании, в котором файл
открыли или сохранили; регистр решается свёрткой в ядре. Ревизия 1
(канон из сессии) и `plan_win_mru_canon_2026-11-24.md` §3–§4 (W1–W4)
отменены; резюме win-аудита `audit_mru_api_summary_2026-11-25.md` §3 и
§4.3–§4.5 уточнено так же.

## 0. Требование

Формулировка автора: не делать фризов в UI — никогда не обращаться к файлу,
который не открываем и не записываем. Это уже записано в шапке
`tests/check_fs_policy.cmake:3-8`:

> Allowed to touch user media: the current document, the file the user
> explicitly opens/saves, and app-state files (settings/recovery/log).
> Everything else must be compared as stored strings, never canonicalized
> or stat'ed.

Разрешено: документ, который открывают/сохраняют прямо сейчас; собственные
state-файлы (`mru.ini`, lock/tmp рядом); классификация носителя по букве
диска (`GetDriveTypeW` — mount manager, не медиа). Запрещены
`CreateFileW`, `GetFinalPathNameByHandleW`, `stat`, `realpath`,
`GetFileAttributesW`, `GetShortPathNameW` и проверки существования по путям
из списка MRU — на load, в меню, на save, на forget и на touch.

## 1. Решение

- **Ключ = абсолютный путь** в написании вызывающего на момент open/save.
  Win — `win_path_lexical` (чистая алгебра путей поверх `GetFullPathNameW`),
  tty — путь сессии, уже абсолютный (`realpath` там остаётся, но только на
  open/save: он нужен для абсолютности, а не для MRU), mac — путь из
  `NSOpenPanel`/`NSSavePanel`.
- **Идентичность = сравнение с учётом регистра ФС.** Ядро получает флаг
  `fold_case`: true на Windows (NTFS) и macOS (APFS/HFS+ по умолчанию),
  false на Linux. Включённая свёртка идёт простым Unicode case fold
  (CaseFolding C+S) — таблица `brd_uni_fold` в ядре уже есть.
- **Ссылки и 8.3 не схлопываются.** Симлинк, жёсткая ссылка, короткое имя и
  иная Unicode-нормализация дают отдельные записи — принято. Это убирает
  массовую канонизацию и все `CreateFile`/`realpath` из списка.
- **Дубли по регистру схлопываются сравнением**, в том числе легаси-записи
  из старого `mru.ini` — без ФС. При совпадении запись усыновляет новое
  написание (последнее, которым файл открыли), чтобы подпись в меню не
  застревала на старом варианте.

## 2. Инвентарь (как сейчас)

| Платформа | Ключ записи | Где | ФС в MRU-модуле |
|---|---|---|---|
| core | непрозрачная строка | — | нет по контракту (`brd_mru.h:7-19`) |
| win | лексический абсолют | `win_mru.c:184-188` | только `mru.ini`; `GetDriveTypeW` на touch |
| tty | `realpath` при open/save | `tty_session.c:170-199`, `:236`, `:316` | `mru.ini` + **`realpath` всех записей на load** (`:411-430`) |
| mac | путь из панели как есть | `MacSession.swift:55`, `:265` | только `mru.ini` (`MruStore.swift:82-102`) |

## 3. Находки

**A1 [high, core]. `path_eq` сворачивает только A-Z** (`brd_mru.c:9-23`).
На Linux склеивает разные файлы (`README`/`readme`); на NTFS/APFS не
склеивает не-ASCII регистр (`Привет`/`привет` — один файл, две записи).
Тесты фиксируют именно ASCII-свёртку (`test_brd_mru.c:99,115,158`). Нужен
флаг `fold_case` и Unicode-свёртка вместо жёсткой A-Z.

**A2 [high, tty]. Load канонизирует все записи** (`tty_session.c:411-430`
→ `mru_canon` `:180-192` → `realpath`), а вызывается он на старте
(`tty_app.c:119`). Это до 16 обращений к файлам, которые никто не открывает;
на мёртвом NFS/SMB-хоме первый кадр повиснет. При новом контракте проход не
нужен вовсе: записи уже абсолютные, регистр схлопнет сравнение.

**A3 [high, win plan]. W4 (канонизация на save)** — до 16
`CreateFileW`+`GetFinalPathNameByHandleW` на каждый save, синхронно в
UI-потоке (`win_main_save.c:192` → `mru_touch_current` → `win_mru_save`),
под `Local\Bred4Mru`. При новом контракте не нужна: дубликаты ссылок
приемлемы, регистр закрывает свёртка.

**A4 [medium, политика]. `win_path_canonical` ограничен четырьмя файлами**
(`check_fs_policy.cmake:64-73`); `win_mru.c` в списке нет. W1/W2 плана
потребовали бы ослабить гейт — ещё один довод не приближаться к
канонизации вообще.

**A5 [medium, tty политика]. `realpath(` не входит в fs_tokens**
(`check_fs_policy_tty.cmake:24-29`). После переноса вызова в FS-owner
(`tty_file_io.c`) токен надо добавить — иначе будущий `realpath` на load
снова пройдёт незамеченным.

**A6 [medium, mac]. `view(for:)` и `touch` сравнивают строки точно**
(`MruStore.swift:46-68`). При свёртке в ядре `touch` сам найдёт запись по
другому регистру и усыновит написание, но `view(for:)` вызывается **до**
`touch` (`AppController.swift:787-792`) и должен искать тем же правилом,
иначе сохранённый вид не восстановится.

**A7 [medium, core]. `stamp` предполагает максимум в начале**
(`brd_mru.c:49-53`). «Будущий» `used_ft` после `lift_to_front` ломает
инвариант, следующий parse/save переставит запись вниз. Фикс — максимум по
списку.

**A8 [medium, контракт]. `merge`/`dedupe` сравнивают написание**
(`brd_mru.h:52-62`). Надо зафиксировать: сравнение — по идентичности
платформы (регистр), ключи абсолютные, ссылки/8.3/нормализация могут давать
отдельные записи, `dedupe` — страховка от дублей по идентичности.

**A9 [info, mac-проба]. `realpath` на macOS нормализует симлинки,
`/tmp`→`/private/tmp` и регистр каждого компонента** (`readme` →
`.../README`, `subdir/file.txt` → `.../SubDir/File.txt`). Для tty это значит,
что при open/save ключ и так нормализован; на идентичность это больше не
опирается — load его не вызывает.

**A10 [low, доки]. Версия и правило ключа описаны неверно.** Код пишет
`version=2` (`brd_mru.c:290`), `PLAN.md:219` говорит `version=1` и
«нормализуется лексически»; правило сравнения не зафиксировано ни там, ни в
`ARCHITECTURE.md`.

**A11 [info, сборка]. Поле в `BrdMru` меняет раскладку структуры для Swift**
(`MruStore.swift:9`) — после правки заголовка удалить старые `*.swift.o`,
иначе SIGTRAP layout-mismatch (правило из `memo/facts-macos.md`).

## 4. Контракт

`brd_mru.h`:

- ключи — абсолютные пути, непрозрачные для ядра; list-операции не трогают
  пользовательские файлы;
- `BrdMru.fold_case` — семантика регистра ФС; ставится платформой до
  `parse`/`merge` (`brd_mru_set_fold_case`); по умолчанию false (байтовое
  сравнение — Linux);
- включённая свёртка — простой Unicode case fold (C+S, 1:1), тот же класс,
  что таблицы upcase у NTFS/APFS; полные раскрытия (`ß`→`ss`) и туркские
  частные правила не участвуют;
- при совпадении по идентичности `touch`/`update_view`/`set_lang` заменяют
  сохранённое написание написанием вызывающего (OOM — оставить старое);
- `dedupe`/`merge` сравнивают по идентичности и сортируют по `used_ft`;
  `dedupe` не канонизатор: ссылки, 8.3 и NFC/NFD-варианты остаются
  отдельными записями.

## 5. План

### M0. Ядро (S)

- `BrdMru`: поле `bool fold_case` + `brd_mru_set_fold_case` (до
  `parse`/`merge`). `path_eq` — байтовое сравнение при false, иначе
  посимвольное `brd_uni_fold` поверх `brd_sesc_seq_len`/`brd_sesc_cp_at`
  (битые байты сравниваются как есть).
- Усыновление написания в `touch`/`update_view`/`set_lang`; `stamp` —
  максимум по списку.
- Контракт в `brd_mru.h`.
- Тесты (`tests/test_brd_mru.c`):
  `CaseVariantsDifferWhenExact` (fold off: `README`/`readme` — две записи),
  `FoldMergesAsciiAndCyrillicCase` (fold on: `C:\Привет.txt` и
  `c:\привет.TXT` — одна запись),
  `TouchAdoptsTheCallerSpelling` (подпись — последнее написание),
  `StampUsesListMax`; существующие кейсы с `c:\A.TXT` (`:99,115,158`)
  переводятся на fold on или одинаковое написание.

### M1. Win (S)

- `win_mru_load`, а также локальные `BrdMru disk` в `save_internal` и
  `forget`: `brd_mru_set_fold_case(m, true)` после `brd_mru_init` (helper
  `win_mru_init`). Больше ничего: ключ остаётся лексическим, канонизации
  нет, W1/W2/W4 не реализуются.
- Тесты (`tests/test_mru_win32.c`):
  `LoadCollapsesLegacyCase` (`mru.ini` с `C:\FOO.TXT` и `C:\foo.txt` →
  одна запись, без ФС),
  `TouchCollapsesCyrillicCase` (реальные `Привет.txt`/`привет.txt` на NTFS —
  одна запись, написание с диска/вызывающего),
  `LoadKeepsRemoteEntriesQuickly` (UNC и несуществующие пути: <100 мс,
  список цел),
  `TouchWorksAfterTheFileIsGone` (открыть, удалить, сменить язык — запись
  обновляется: touch не открывает путь).
  Кейсы W6 про 8.3 и канонический ключ не переносятся.

### M2. tty (S)

- `tty_file_io.{h,c}`: `tty_file_canonical` (`realpath`) как FS-owner;
  `tty_session.c` зовёт его только на open/save (`session_abs_path`), второй
  вызов в `mru_touch_path` убирается — ключ уже в `s->path`.
- `tty_session_load_mru`: убрать проход `mru_canon`/`rekey`; после parse —
  отбросить записи без ведущего `/` (чистая строка), `brd_mru_dedupe`
  (fold on mac по флагу).
- Флаг: в инициализации `a->mru` и в локальном `disk` в `commit_mru` —
  `brd_mru_set_fold_case(&m, BRED4_PATH_FOLD)`; значение
  `#if defined(__APPLE__)` true, иначе false (одна константа в
  `tty_session.c` с пояснением).
- Политика: `realpath(` в fs_tokens `check_fs_policy_tty.cmake` (владелец
  `tty_file_io.c`).
- Тесты (`tests/test_tty_app.c`): `MruLoadKeepsMissingEntries` (пути,
  которых нет, переживают load, <100 мс), `MruLoadDropsRelativeEntries`,
  на mac — `MruLoadMergesCaseVariants` (две записи, отличающиеся регистром →
  одна), на Linux — обратное (две записи).

### M3. mac GUI (S)

- `MruStore.init`: `brd_mru_set_fold_case(&mru, true)` после `brd_mru_init`.
- `MruStore.view(for:)`: сравнение `String.compare(options:
  .caseInsensitive)` (каноническая эквивалентность Unicode — по умолчанию).
- Пути не канонизируются; `MacSession` не меняется.
- Тесты (`tests/test_session_mac.swift:295-338`): `touch` другим регистром
  не плодит запись и обновляет написание; `view(for:)` находит вид по
  старому написанию; симлинк и цель — две записи (принятое поведение,
  фиксируется тестом, чтобы не «чинили» канонизацией).

### M4. Доки и handoff (S)

`PLAN.md:219` (v2, ключ — абсолютный путь, сравнение по регистру ФС,
ссылки/8.3 могут дублироваться), `ARCHITECTURE.md` (правило в описании
записи), handoff, `memo/log-*.md`.

## 6. Целевая матрица ФС

| Операция | win | tty | mac |
|---|---|---|---|
| load списка | `mru.ini` | `mru.ini` | `mru.ini` |
| построение меню | память | память | память |
| touch по open/save | `GetDriveTypeW` + `mru.ini` | `mru.ini` | `mru.ini` |
| touch по смене языка | `GetDriveTypeW` + `mru.ini` | `mru.ini` | — |
| save/clear/forget | `mru.ini` + lock | `mru.ini` | `mru.ini` |
| абсолютность пути | `GetFullPathNameW` (алгебра) | `realpath` на open/save | панель даёт абсолютный |

Ни одна строка не открывает и не проверяет файл из списка.

## 7. Риски и компромиссы

- **Дубликаты ссылок, 8.3, NFC/NFD** остаются и не лечатся: так решено.
  Регистр лечится сравнением, в том числе у легаси-записей на load.
- **Регистр на case-sensitive томах mac** (нестандартный APFS) и в
  case-sensitive каталогах Windows: свёртка может схлопнуть две записи
  разных файлов, отличающихся только регистром. Редкость; файл откроется
  снова. Linux не затронут (fold off). **Кандидат (замечание автора 25.11):**
  точный ответ даёт `GetFileInformationByHandleEx(..., FileCaseSensitiveInfo,
  FILE_CASE_SENSITIVE_INFO)` — флаг `FILE_CS_FLAG_CASE_SENSITIVE_DIR`
  (SDK 10.0.26100: `WinBase.h:9099`, `winnt.h:15557`; info-класс гейтится
  `NTDDI_WIN10_19H1`, сама per-directory sensitivity — с 1803). Спрашивать
  у каталога документа в момент open/save — файл всё равно открыт, policy
  это разрешает; пути MRU-списка по-прежнему не трогаются. Ограничения:
  Win7/сетевые ФС/не-NTFS — мягкий откат к платформенному правилу;
  `BrdMru.fold_case` — флаг списка, а не записи, поэтому точная схема
  «по каталогу» потребует per-entry правила в ядре (или отдельного
  списка) — отдельная правка, не сейчас.
- **Case-insensitive монтирования Linux** (vfat/exFAT) при fold off могут
  дать дубли по регистру. Редкость; политика — по семантике платформы.
- **Подпись в меню** — написание последнего открытия; это и есть желаемое.
- Формат не меняется, откат — revert; старые сборки читают ключи как
  обычные абсолютные пути.

## 8. Гейты и порядок

1. M0 + M2 + M3 (mac): удалить stale `*.swift.o` (A11), `cmake --build
   build`, `ctest -LE perf`, `test_tty_app`, `test_session_mac`,
   `test_brd_mru`, `gen_fold_table.py --check` (таблица не менялась).
2. M1 (Windows): `git pull --rebase`, `build.bat Debug`, `test.bat fast`,
   `gate.bat`; Release — по указанию в конце этапа.
3. M4: доки, handoff, коммиты (ядро — отдельно от платформ).

## 9. Вне рамок

Точная идентичность через volume serial + file id (формат v3, требует
`CreateFileW`), схлопывание симлинков/жёстких ссылок/8.3, длинные пути,
политика съёмных и сетевых носителей, серые пункты меню, Unicode-нормализация
ключей. Отдельно проверить (не MRU): `Data.write(.atomic)` на mac может
заменять симлинк обычным файлом при сохранении.
