# Повторный аудит MRU-ключа: кросс-платформенность и запрет ФС в UI — 25.11.2026

Заменяет §3–§4 и W1–W4 в `plan_win_mru_canon_2026-11-24.md`, а также §3 и
§4.3–§4.5 в `audit_mru_api_summary_2026-11-25.md`: ключ по-прежнему
канонический, но канонизация **не в `win_mru`** и **не на save**. Аудит кода
ядра и трёх фронтендов (win/tty/mac), проба `realpath` на mac; win-линия
читалась по коду и политике, не собиралась.

## 0. Требование

Формулировка автора: не делать фризов в UI — никогда не обращаться к файлу,
который не открываем и не записываем. Это уже записано в шапке
`tests/check_fs_policy.cmake:3-8`:

> Allowed to touch user media: the current document, the file the user
> explicitly opens/saves, and app-state files (settings/recovery/log).
> Everything else must be compared as stored strings, never canonicalized
> or stat'ed.

Разрешено: документ, который открывают/сохраняют прямо сейчас (включая
канонизацию его пути, пока файл только что прочитан или записан);
собственные state-файлы (`mru.ini`, lock/tmp рядом); классификация носителя
по букве диска (`GetDriveTypeW` — mount manager, не медиа,
`win_file_io.h:95-98`). Запрещены `CreateFileW`,
`GetFinalPathNameByHandleW`, `stat`, `realpath`, `GetFileAttributesW`,
`GetShortPathNameW` и проверки существования по путям из списка MRU — на
load, в меню, на save и на forget.

## 1. Инвентарь (как сейчас)

| Платформа | Ключ записи | Где вычисляется | ФС в MRU-модуле |
|---|---|---|---|
| core | непрозрачная строка | — | нет по контракту (`brd_mru.h:7-19`) |
| win | лексический абсолют | `win_mru.c:184-188` (`win_path_lexical`) | только `mru.ini`; `GetDriveTypeW` на touch |
| tty | `realpath` | `tty_session.c:180-192`, `:239`, `:320` | `mru.ini` + **`realpath` всех записей на load** (`:411-430`) |
| mac | путь из панели как есть | `MacSession.swift:55`, `:265` | только `mru.ini` (`MruStore.swift:82-102`) |

Канон win уже живёт в сессии и пересчитывается ровно там, где файл трогают:
`meta_canon` (`win_session.c:296-302`) при install/open (`:304-321`,
`:352-379`) и после записи (`:413-419`).

## 2. Находки

**A1 [high, core]. `path_eq` сворачивает только A-Z** (`brd_mru.c:9-23`).
На case-sensitive ФС это склеивает разные файлы (`README`/`readme` —
`find_mut`, `remove`, `normalize`, `merge`); на NTFS не склеивает не-ASCII
регистр; на case-insensitive APFS — тоже не склеивает не-ASCII. Тесты
фиксируют это поведение (`test_brd_mru.c:99,115,158`). Канонические ключи
делают свёртку ненужной и вредной: два разных файла на Linux имеют разные
канонические строки, и ядро обязано их различать.

**A2 [high, tty]. Load канонизирует все записи** (`tty_session.c:411-430`
→ `mru_canon` `:180-192` → `realpath`), а вызывается он на старте
(`tty_app.c:119`). Это ровно запрещённое: до 16 `realpath` по файлам,
которые никто не открывает. На мёртвом NFS/SMB-хоме первый кадр повиснет;
записи с исчезнувшим файлом остаются со старым написанием (realpath
отказал — строка не тронута), то есть проход ещё и не делает того, ради
чего написан.

**A3 [high, win plan]. Канонизация на save (W4)** — `plan_win_mru_canon_2026-11-24.md:199-218`:
до 16 `CreateFileW`+`GetFinalPathNameByHandleW` на каждый save, в UI-потоке,
под мьютексом `Local\Bred4Mru`. На fixed-томе с мёртвой точкой монтирования
в сеть или под фильтр-драйвером антивируса это фриз сохранения; и это
обращение к файлам, которые не открывают и не сохраняют. План прямо
противоречит шапке `check_fs_policy.cmake` и собственному обещанию
`win_mru.h:7-13` («paths are never opened, stat'ed or canonicalized here»).

**A4 [medium, политика]. `win_path_canonical` уже ограничен четырьмя
файлами** (`check_fs_policy.cmake:64-73`: `win_file_io/win_main/win_recovery/
win_session`); `win_mru.c` в списке нет. W1/W2 плана (ключевой хелпер внутри
`win_mru`) потребовали бы расширить allowlist — открыть дверь именно тому
паттерну, который запрещён. Единственная легальная точка канонизации win —
сессия, и она уже это делает.

**A5 [medium, tty политика]. `realpath(` не входит в fs_tokens**
(`check_fs_policy_tty.cmake:24-29`), поэтому нарушение A2 гейт не видит.
Токен надо добавить, владелец — `tty_file_io.c` (FS-owner tty-слоя).

**A6 [medium, mac]. Канонического ключа нет.** `MacSession.open(path:)`
(`MacSession.swift:54-57`) и `save(to:)` (`:243-271`, `path = target`) хранят
путь как пришёл из панели; `MruStore.view(for:)` и `touch` сравнивают
строки точно (`MruStore.swift:46-68`). Следствие: симлинк и цель — две
записи; `..`-написание — ещё одна; сохранённый вид не находится, если файл
в следующий раз открыт другим написанием. `AppController.install` читает
`view(for:)` **до** `saveViewState()` (`AppController.swift:787-792`),
поэтому адаптация в `touch` должна покрывать и `view(for:)`.

**A7 [medium, core]. `stamp` предполагает максимум в начале**
(`brd_mru.c:49-53`). «Будущий» `used_ft` (часы другой машины, правка файла
руками) после `lift_to_front` ломает инвариант, и следующий parse/save
переставляет запись вниз. Фикс — максимум по списку (16 элементов).

**A8 [medium, контракт]. `merge`/`dedupe` сравнивают написание, а не
идентичность** (`brd_mru.h:52-62`). С точным сравнением это надо записать
явно: ключи обязаны быть каноническими, `dedupe` — страховка от точных
дублей, а не канонизатор.

**A9 [medium, win]. `mru_touch_current` зовётся не только после open/save**:
после смены языка (`win_main.c:843-852`) и на старте с CLI-путём (`:1673`).
Любая канонизация внутри `win_mru_touch` тронула бы файл, открытый давно;
ключ обязан приходить из сессии (`meta.canon`), а не выводиться в MRU.

**A10 [low, доки]. Версия и правило ключа описаны неверно.** Код пишет
`version=2` (`brd_mru.c:290`), `PLAN.md:219` говорит `version=1` и
«нормализуется лексически»; правило ключа не зафиксировано ни там, ни в
`ARCHITECTURE.md`.

**A11 [info, mac-проба]. `realpath` на macOS нормализует всё**: симлинки,
`/tmp`→`/private/tmp` и регистр каждого компонента (`readme` →
`.../README`, `subdir/file.txt` → `.../SubDir/File.txt`). Значит POSIX-ключ
из `realpath` — валидный канон и на mac, и на Linux (там регистр значим по
определению ФС).

## 3. Контракт ключа (целевой)

**Ключ MRU = абсолютный путь в каноническом написании ОС на момент последнего
открытия или сохранения этого файла приложением.** Ядро сравнивает ключи
побайтно; никакой свёртки регистра и нормализации. Список сам не трогает
пользовательские файлы никогда.

- **Win.** Ключ — `WinDocMeta.canon` (`GetFinalPathNameByHandleW`), снятый в
  сессии при open/save; fallback — лексический путь, если файл недоступен
  (recovery, удалённый при открытии). `win_mru` не канонизирует ничего.
- **tty.** Ключ — `realpath`, снятый в FS-owner (`tty_file_io`) при
  open/save. Load — только `mru.ini`; записи без ведущего `/` отбрасываются
  (чистая строка, не ФС).
- **mac GUI.** Ключ — `URL(fileURLWithPath:).resolvingSymlinksInPath().path`
  в `MacSession` при open/save.

**Наследие (записи, написанные до перехода).** Приводятся к ключу только при
очередном открытии этого файла, чистыми строковыми сравнениями, без ФС:
- win: записи, совпавшие с ключом или с лексическим написанием вызывающего
  по `CompareStringOrdinal(..., TRUE)`, удаляются перед `touch`;
- mac: то же через `String.compare(options: .caseInsensitive)` (каноническая
  эквивалентность Unicode — по умолчанию) и в `view(for:)`;
- tty: точное совпадение; относительные записи отброшены на load.

Формат `mru.ini` не меняется (v2, поле пути непрозрачно). Меню показывает
ключ как есть (каноническое написание); отсутствующие файлы не сереют.

## 4. Отвергнутые варианты

1. **W4 (канонизация на save)** — нарушает политику и требование; 16
   открытий под мьютексом в UI-потоке.
2. **Фоновый поток-канонизатор** — в коде нет межпоточной модели UI; и он
   всё равно трогает незакрытые файлы.
3. **Формат v3 с отдельным полем display** — не убирает ни одного
   обращения к ФС, зато бампает формат на трёх платформах. Можно добавить
   позже, если каноническая подпись в меню помешает.
4. **Оставить свёртку регистра в ядре** — ложные склейки на case-sensitive
   ФС и неполная свёртка не-ASCII на NTFS/APFS.
5. **Компаратор в ядре** (callback от платформы) — при канонических ключах
   побайтное сравнение и есть идентичность; хук добавит API-шум. Вернуться,
   только если case-sensitive каталоги Windows станут реальной проблемой.

### 4.1. Ответы на возражения резюме win-аудита

`audit_mru_api_summary_2026-11-25.md` §4.3–§4.5 защищает W4; разбор:

- «`dwDesiredAccess = 0` не гидрирует OneDrive-плейсхолдеры» — верно, но
  правило запрещает сам факт обращения, а не чтение: `CreateFileW` идёт
  через mount manager и фильтр-драйверы и встаёт на мёртвой точке
  монтирования fixed-тома.
- «путь не UI-шный» — неверно: `save_internal` вызывается синхронно из
  UI-потока (`win_main_save.c:192` → `mru_touch_current` → `win_mru_save`),
  под `Local\Bred4Mru`.
- «передача `meta.canon` не покрывает recovery» — recovery не вызывает
  `touch`; при сохранении восстановленного документа `save_committed`
  пересчитывает канон до `mru_touch_current` (`win_session.c:413-419`).
- «размазывает media-гейт по двум модулям» — гейт остаётся в `win_mru`
  (по ключу); сессия только поставляет строку, которую уже получила.
- «дубль висит в меню, пока запись не откроют» — да, это цена; дубль
  самоизлечивается при открытии этого файла, а не массовым проходом.

## 5. План

### M0. Ядро (mac/win, S)

- `path_eq` → побайтное сравнение (удалить `is_fold`), `stamp` — максимум по
  списку. Файлы: `src/core/brd_mru.c:9-23,49-53`.
- `brd_mru.h`: зафиксировать контракт §3 (ключи канонические, сравнение
  точное, list-операции без ФС, `dedupe` сортирует).
- Тесты (`tests/test_brd_mru.c`): переписать `UpdateViewDoesNotInsert`
  (`:88-105`), `SetLanguage` (`:107-149`), `RemoveAndClear` (`:151-167`) на
  одинаковое написание; добавить `CaseVariantsAreDistinct` (два написания —
  две записи), `StampUsesListMax` (будущий штамп не ломает порядок).

### M1. Win (M)

- `win_mru.{c,h}`: `win_mru_touch(m, lex, key, enc, lang, view)`,
  `win_mru_capture_entry(m, key, ...)`. Внутри: media-гейт по `key`
  (`GetDriveTypeW` — разрешено), лексическая нормализация `key` (чистая,
  `win_path_lexical`), адаптация наследия (удаление совпавших по
  `CompareStringOrdinal(TRUE)` записей с `key` и `lex`), затем
  `brd_mru_touch(key)`. Никакой канонизации.
- `win_main_mru.c`: передавать `g_session.meta.path` и
  `g_session.meta.canon` (fallback — path); `mru_capture_view` — по `canon`.
- `win_mru_load`: только лексический проход (`win_path_lexical`, это
  `GetFullPathNameW` — строковая операция) + `dedupe`. Никаких
  `CreateFileW`.
- `save_internal`/`forget`/`clear` не меняются (свой файл); `mru_canonicalize`
  из W4 не появляется.
- Тесты (`tests/test_mru_win32.c`):
  `TouchUsesTheCachedKey` (открыть, удалить файл, сменить язык — ключ цел,
  MRU не пытается открыть путь; страж A9),
  `TouchAdoptsLegacyCase` (в `mru.ini` запись в верхнем регистре, открытие
  реального файла — одна запись с каноном),
  `LoadKeepsRemoteEntriesQuickly` (UNC и несуществующие пути: load <100 мс,
  список цел; страж A2),
  `SaveDoesNotProbeListedPaths` (те же записи: save <100 мс; регресс на W4),
  `CaptureUsesKey` (`:403-427` переписать под ключ).

### M2. tty (S/M)

- `tty_file_io.{h,c}`: `bool tty_file_canonical(const char *path, char *out,
  size_t cap)` (`realpath`); `tty_session.c` зовёт только его.
- `tty_session_load_mru`: убрать проход `mru_canon`/`rekey`; после parse —
  отбросить записи без ведущего `/`, затем `brd_mru_dedupe`.
- `tty_session_open_file`/`save`: одна канонизация на операцию (сейчас две —
  `session_abs_path` и `mru_touch_path`); при open — адаптация точных
  совпадений с путём вызывающего до `touch`.
- Политика: `realpath(` в fs_tokens `check_fs_policy_tty.cmake` (владелец
  `tty_file_io.c`).
- Тесты (`tests/test_tty_app.c`): `MruLoadKeepsMissingEntries` (несуществующие
  пути переживают load, <100 мс), `MruLoadDropsRelativeEntries`,
  `OpenAdoptsLegacyExactSpelling` (запись `./x`, открытие абсолютным — одна
  запись).

### M3. mac GUI (M)

- `MacSession`: канонизация при open (`:54-57`) и save (`path = target` →
  канон после записи, `:265`).
- `MruStore`: `touch` сначала удаляет записи, совпавшие с путём
  `caseInsensitive`, затем `brd_mru_touch`; `view(for:)` ищет тем же
  правилом. `remove/clear/save/load` без изменений.
- Политика: `resolvingSymlinksInPath` — read-токен с владельцами
  `DocLoader.swift`/`MacSession.swift` (`check_fs_policy_mac.cmake:27-29`).
- Тесты (`tests/test_session_mac.swift:295-338`): симлинк и цель — одна
  запись с каноном; `view(for:)` находит вид по старому написанию;
  `touch` с другим регистром не плодит запись.

### M4. Доки и handoff (S)

`PLAN.md:219` (v2, канонический ключ, лексический fallback), `ARCHITECTURE.md`
(правило ключа в описании записи), handoff этапа, запись в `memo/log-*.md`.

## 6. Целевая матрица ФС

| Операция | win | tty | mac |
|---|---|---|---|
| load списка | `mru.ini` | `mru.ini` | `mru.ini` |
| построение меню | память | память | память |
| touch по open/save | `GetDriveTypeW` + `mru.ini` | `mru.ini` | `mru.ini` |
| touch по смене языка | `GetDriveTypeW` + `mru.ini` | `mru.ini` | — |
| save/clear/forget | `mru.ini` + lock | `mru.ini` | `mru.ini` |
| канонизация | в `win_session` на open/save | в `tty_file_io` на open/save | в `MacSession` на open/save |

Ни одна строка таблицы не открывает файл из списка.

## 7. Риски и компромиссы

- **Подпись в меню** — каноническое написание (симлинк открывается как цель,
  регистр с диска). Так уже решено в исходном плане (§3); возврат к
  написанию пользователя — только с форматом v3.
- **Наследие 8.3/junction** — схлопывается лишь при открытии этого файла
  (или по его лексическому написанию); массового прохода на save нет.
- **Case-sensitive каталоги Windows и case-sensitive APFS** — адаптация по
  регистру может схлопнуть две записи разных файлов, отличающихся только
  регистром. Редкость; потеря записи не разрушительна (файл откроется
  снова), и это плата за отсутствие ФС. Зафиксировать в контракте.
- **Формат не меняется**, откат — revert; старые сборки читают ключи как
  обычные абсолютные пути.

## 8. Гейты и порядок

1. M0 + M2 + M3 (mac): `cmake --build build`, `ctest -LE perf`,
   `test_tty_app`, `test_session_mac`, `test_brd_mru`.
2. M1 (Windows): `git pull --rebase`, `build.bat Debug`, `test.bat fast`,
   `gate.bat`; Release — по указанию в конце этапа.
3. M4: доки, handoff, коммиты (ядро — отдельным коммитом от платформ).

## 9. Вне рамок

Длинные пути, политика съёмных/сетевых носителей, серые пункты меню,
различение одноимённых leaf'ов, зондирование коротких 8.3-имён
(`GetShortPathNameW` допустим только по открытому файлу и не обязателен),
формат v3 с display-путём. Отдельно проверить (не MRU): `Data.write(.atomic)`
на mac может заменять симлинк обычным файлом при сохранении.
