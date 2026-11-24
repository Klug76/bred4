# Handoff: MRU-ключ для Windows — 25.11.2026

Снимок после реализации ядра, tty и mac по контракту
`audit_mru_keys_2026-11-25.md` (ревизия 2). Win32 на mac не собирался; код
ядра и тесты — общие, поэтому win-линии осталась одна правка и тесты.

## 1. Состояние

- **Ядро.** `BrdMru` получил `bool fold_case` и `brd_mru_set_fold_case`;
  сравнение путей — байтовое или простая Unicode-свёртка (`brd_uni_fold`,
  CaseFolding C+S) поверх вокеров `brd_sesc_*`. Совпадение по идентичности
  усыновляет написание вызывающего в `touch`/`update_view`/`set_lang`.
  `stamp` берёт максимум по списку. Контракт — в шапке `brd_mru.h`.
  `test_brd_mru` 16/16.
- **tty.** `realpath` вынесен в FS-owner (`tty_file_canonical`,
  `tty_file_io.c`) и вызывается только на open/save; `tty_session_load_mru`
  больше не резолвит записи, а отбрасывает не-абсолютные (компакцией списка,
  без `brd_mru_remove` по пути). Флаг свёртки — `tty_file_names_fold_case()`
  (mac true, Linux false) в `tty_app_init` и в локальном `disk` в
  `commit_mru`. `realpath(` добавлен в fs_tokens
  (`check_fs_policy_tty.cmake`). `test_tty_app` 139/139.
- **mac.** `MruStore` включает fold, `view(for:)` сравнивает
  `.caseInsensitive`. Пути не канонизируются; тест фиксирует, что симлинк и
  цель — две записи. `test_session_mac` зелёный.
- **Гейт.** `ctest -LE perf` 55/55 (включая `test_hermetic`,
  `core_pure`, `fs_policy`, `fs_policy_mac`, `fs_policy_tty`). Perf не
  гонялся.

## 2. Что осталось Windows (M1)

Единственная правка — включить правило регистра в каждом экземпляре MRU:

- `win_mru.c`: хелпер `win_mru_init(BrdMru *m)` = `brd_mru_init(m)` +
  `brd_mru_set_fold_case(m, true)`; использовать в `win_mru_load` (там сейчас
  `brd_mru_init(m)`, ~`:63`) и для локальных `BrdMru disk` в `save_internal`
  (~`:35`) и `win_mru_forget` (~`:121`). Флаг обязан стоять **до**
  `brd_mru_parse`/`brd_mru_merge`: `parse` нормализует список сравнением.
- Больше ничего. Ключ остаётся лексическим (`win_path_lexical`), media-гейт
  (`win_path_media_store_allowed`) остаётся, канонизации нет. W1/W2/W4
  старого плана не реализовывать: в `plan_win_mru_canon_2026-11-24.md` и
  `audit_mru_api_summary_2026-11-25.md` уже стоят шапки-указатели.
- `WinDocMeta.canon` — не ключ MRU; `win_session.c` не трогать.
  `win_path_canonical` остаётся под policy-ограничением четырёх файлов;
  `win_mru.c` его не зовёт.
- `win_mru_touch`/`capture` больше не выводят ключ из пути особым образом:
  как и раньше, лексический абсолют; при совпадении ядро само заменит
  сохранённое написание на переданное. `mru_fill_menu` читает `items[i].path`
  (подпись может смениться после touch — это ожидаемо).

### Тесты `tests/test_mru_win32.c`

- `LoadCollapsesLegacyCase` — `mru.ini` с `C:\FOO.TXT` и `C:\foo.txt` (файлы
  не создавать): load → одна запись, написание более новой.
- `TouchCollapsesCyrillicCase` — реальные `Привет.txt` и `привет.txt` на
  NTFS: одна запись, подпись — написание вызывающего.
- `LoadKeepsRemoteEntriesQuickly` — UNC и несуществующие пути: load <100 мс,
  список цел (страж «load не трогает пути»).
- `TouchWorksAfterTheFileIsGone` — открыть файл, удалить его, сменить язык
  (это touch): запись обновляется, файл не открывается.
- Опционально `SaveDoesNotProbeListedPaths` — UNC в списке, `win_mru_save`
  <100 мс (регресс против возврата канонизации на save).
- Кейсы W6 про канонический ключ и 8.3 не переносить — они противоречат
  контракту.

## 3. Инварианты и ловушки

- `BrdMru` вырос на `bool fold_case`: на Windows это просто пересборка; на
  mac после правки C-заголовков удалять stale `*.swift.o` (уже сделано).
- Ключ — абсолютный путь в написании вызывающего на момент open/save. Ни
  load, ни меню, ни save/forget/touch не открывают и не проверяют файлы
  списка; трогается только `mru.ini` (и `GetDriveTypeW` на touch).
- Свёртка — простой Unicode case fold (C+S, 1:1), не полная (без `ß`→`ss`) и
  не таблица `$UpCase` конкретной версии NTFS. Для идентичности MRU этого
  достаточно.
- Симлинки, жёсткие ссылки, 8.3 и NFC/NFD-варианты дают отдельные записи
  осознанно; не «чинить» их канонизацией.
- Case-sensitive каталоги Windows: свёртка может схлопнуть два разных файла,
  отличающихся только регистром. Редкость; принято. Кандидат на уточнение —
  `FileCaseSensitiveInfo` у каталога при open/save (замечание автора 25.11,
  разбор и ограничения — `audit_mru_keys_2026-11-25.md` §7).
- Ядро сменило семантику `path_eq` на точную по умолчанию: win-тесты, которые
  полагались на ASCII-свёртку (`c:\A.TXT` ↔ `C:\a.txt`), должны либо включить
  fold, либо использовать одинаковое написание. Ядровые тесты так и
  переписаны (см. `tests/test_brd_mru.c`: `CaseVariantsDifferWhenExact`,
  `FoldMergesCaseVariantsAndAdoptsSpelling`, `StampUsesListMax`).

## 4. Проверка

```
git pull --rebase
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

Release — по указанию в конце этапа. Ожидаемые счётчики: `test_brd_mru` 16,
`test_mru_win32` +4. Живая приёмка: меню мгновенно при вынутом USB и
UNC-записи; `Привет.txt`/`привет.txt` дают одну запись; легаси-запись в другом
регистре схлопывается на load; после открытия другим написанием подпись
обновляется.

## 5. Указатели

- `docs/notes/audit_mru_keys_2026-11-25.md` — контракт, находки, план
  (ревизия 2).
- `src/core/brd_mru.h` — контракт в шапке модуля.
- `docs/PLAN.md` M5.5, `docs/ARCHITECTURE.md` D5 — обновлены под v2 и правило
  ключа.
- `src/platform/tty/tty_file_io.{h,c}` — образец FS-owner с
  `tty_file_canonical`; `src/platform/mac/app/MruStore.swift` — образец
  платформенного флага и поиска вида.

## 6. Статус M1 (win, 25.11)

M1 закрыт: `win_mru_init` (`brd_mru_init` + `brd_mru_set_fold_case(true)`)
используется в `win_mru_load` и для локальных `BrdMru disk` в
`save_internal`/`win_mru_forget`; ключ остался лексическим, канонизации и
новых ФС-вызовов нет. Тесты `LoadCollapsesLegacyCase`,
`TouchCollapsesCyrillicCase`, `LoadKeepsRemoteEntriesQuickly`,
`TouchWorksAfterTheFileIsGone`, `SaveDoesNotProbeListedPaths` —
`test_mru_win32` 17/17. Гейты: `gate.bat` Debug 53/53 + perf 3/3;
`test.bat full Asan` 53/53; `gate.bat release` — Debug 53/53 + perf 3/3 и
Release 53/53 + perf 3/3 (`/WX` чисто, только vendored C4028 в `ubench.h`).
Живая приёмка отложена автором.
