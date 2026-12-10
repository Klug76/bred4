# План: документация и провенанс (этап 5)

Дата: 2026-12-10. Источник: `docs/notes/handoff_stages5_6_2026-12-10.md`
§4, `docs/notes/handoff_audit_fixes_2026-12-09.md` §5 (этап 5).
Ритм: план → независимый read-only аудит → реализация → гейты.

Редакция 2: закрыты блокеры аудита — имена UCD-файлов остаются
плоскими без версий, `emoji-data.txt` требует парсера `# Version:`,
manifest-проверка переносится с `string(JSON)` на Python (CMake 3.28
не умеет перебирать ключи объекта), внешние записи манифеста
проверяются по `<dir>/<name>` и требуют правки bytes у шести файлов.
Уточнены: make-грамматика — локальная с conversion, Win7 VM не сданы,
`win_file_type`-ссылки по докам, тесты mac/tty-обёрток, EOL по файлам,
Python-зависимость счётчиков ctest, `-Werror` и miniz.

## 1. Цель и границы

Синхронизировать документацию с фактическим состоянием (три фронтенда,
лимиты, Win7-печать, CI, `-Werror`, числа ctest), убрать рассинхрон
таблиц подсказок кодировок и манифеста грамматик, зафиксировать
провенанс генерируемых данных (UCD, lex/lang/font-таблицы) и поставить
его актуальность под ctest.

Подсказка для `.ps1/.psm1/.psd1/.reg/.cmake` появляется на mac/tty
(паритет с Windows); на текущем детекторе `BRD_HINT_UTF8` и
`BRD_HINT_NONE` ведут себя одинаково, поэтому это паритет таблицы, а
не смена распознавания. Обновление UCD до 18.0 добавляет кодпоинты
17–18 (ширины/кластеры); существующие не двигаются, кроме исправлений
UCD.

Не входит: этап 6 (гигиена), живые приёмки, Release-прогоны, включение
CI-триггеров. `brd_width_table.c` (Consolas, `gen_width_table.py`)
остаётся вне ctest: генератор требует Windows-шрифт и fontTools —
только ручная регенерация, это записать в docs/third_party.md.

## 2. Решения

1. **README/README_RU — три фронтенда и честные лимиты.**
   - Позиционирование: ядро C17 + Windows GUI (основной), macOS GUI
     (Swift + AppKit) и консольный `br4`; убрать «Windows text editor»
     и «GUI is Win32-only».
   - C++: убрать «единственный C++ TU». В Windows-приложении 5 своих
     C++ TU (`win_d2d_wrap.cpp`, `win_d2d_print.cpp`, `win_print.cpp`,
     `win_dlg_system.cpp`, `win_dark.cpp`) + 10 вендоренных
     Darkmodelib; ядро/tty — C17, mac GUI — Swift.
   - Лимиты: пул/арена 512 МБ, документ — до 256 МБ
     (`BRD_MAX_DOC_BYTES`/`BRD_MAX_FILE_SIZE`), undo — бюджет 32 МиБ на
     документ (`BRD_HIST_BYTES_MAX`), не «unlimited».
   - Печать: EN-текст верен (Win10 1803+ — WinRT, Win7 — GDI-окно);
     RU-строку «на Windows 7 пункты Print неактивны» заменить GDI.
   - macOS: `./build.sh [Debug|Release|DebugAsan|UBSan|TSan]`, Ninja;
     default — Release → `build/Release/bred4.app`, Debug →
     `build/bred4.app`. Убрать «verified on macOS by CI»: core-workflow
     ручной (push/PR выключены), release — tag/manual.
   - Linux/tty: CMake + `br4`, `install.sh`; Win32-цели не входят.
   - Downloads: Windows `.exe`; mac zip — artifact workflow (не
     подписан); tty — установка из дерева.
   - Документация: `docs/*.md`, `docs/notes/`, `memo/facts-*.md`,
     `memo/log-*.md`; `memo.md` — корневой индекс, ссылку на него
     сохранить/уточнить.

2. **REQUIREMENTS/ARCHITECTURE/PLAN — статусы и числа.**
   - REQUIREMENTS: О2 (C++ — швы Win32 + Darkmodelib), О3 (CI-конфиги
     есть, push/PR выключены; `/WX` MSVC + `-Werror` clang/gcc для
     проектных целей; исключения — bench/probe и vendored Darkmodelib,
     miniz собирается под `-Werror`), О4/О7 (TTY реализован, T1–T6 +
     T17; mac GUI M9), О9 (D3D реализован, M8, 19.11,
     `renderer=auto|d2d|d3d`), Т1 (undo 32 МиБ), Т16 (реализовано
     02–09.12; открыты физическая приёмка, GDI `--out` live, Q10),
     Т17 (даты + актуальные числа после гейта), Ф5 (`.cmake` + ссылка
     на core-таблицу).
   - ARCHITECTURE: карта каталогов — не «единственный C++ файл», а
     список TU; §11 — `-Werror` на clang/gcc, CI manual-only, числа
     ctest (Debug, sanitizer, Win32-цели), метка `fast`; §13 — убрать
     «план M8.5»; §10 ext-таблица — `brd_file_types` (не
     `win_file_type`); ссылка `memo.md` на пул (строка 354) —
     `memo/facts-common.md`.
   - PLAN: статус-блок «на 2026-12-10» (этапы 1–4 аудита закрыты; M8,
     M8.5, Win7 GDI, mac/tty — реализовано; Win7 VM ×2, физические
     принтеры, GDI `--out` live — открыты), M8.5 — «реализовано vs
     принято», «Win7-VM отложен до M8» — снять/заменить (M8 закрыт,
     GDI реализован 04.12, VM-прогоны остаются), числа ctest, C++
     формулировка (строка 30), `memo.md` (565) →
     `memo/facts-windows.md`, 13/35/110 — `memo/`/`brd_file_types`.
   - `docs/BUILD_LINUX.md` (LF): 46/46 → актуальный Linux-набор.
   - `AGENTS.md:7`: `ARCHITECTURE.md`, `PLAN.md`, `REQUIREMENTS.md` →
     `docs/...`.
   - Числа фиксировать после гейта, с датой и платформой; Python-
     зависимые проверки меняют счётчики — записать оба варианта.

3. **Encoding-hint — одна генерируемая таблица.**
   - Источник: `tools/file_types.py` (11 типов: ext, `BrdEncoding`,
     BOM-политика; `.md/.json/.yml/.yaml` — UTF-8 BOM_UNUSUAL,
     `.ps1/.psm1/.psd1/.reg/.cmake` — UTF-8 BOM_ANY,
     `.bat/.cmd` — CP866 BOM_ANY).
   - Генератор `tools/gen_file_types.py` (`--check`) →
     `src/core/brd_file_types.{c,h}`: `BrdFileType`, `BrdBomPolicy`,
     `brd_file_type_for_ext()` (ASCII case-insensitive) и
     `brd_file_type_for_path()` (последняя точка, без FS).
   - Windows `win_file_type.c` — тонкая обёртка: wide-расширение →
     ASCII → core; `encoding_name` из `BrdEncoding`, BOM-политика из
     core; `WinTypeBomPolicy` сохраняет имена `WIN_TYPE_BOM_*`;
     неизвестный путь → `BRD_ENC_AUTO`/`NULL`; `ext` из структуры
     убрать (внешних читателей нет).
   - mac `DocLoader.hint(for:)` и tty `hint_for_path()` вызывают core;
     локальные таблицы удалить. `DocLoader`-комментарий про
     `win_file_type`, комментарий `brd_detect.h` и шапку
     `win_file_type.h` — переписать на `brd_file_types`.
   - Тесты: `tests/test_brd_file_types.c` — все 11 типов, регистр,
     нет расширения, «точка в каталоге», `trailing.`, неизвестное;
     tie-break `brd_detect_no_bom` с подсказкой из таблицы. TTY-шов:
     `hint_for_path` → `tty_cli_hint_for_path` в `tty_cli.h`, кейс в
     `test_print_tty` (`.ps1/.reg/.cmake`). Mac-обёртка — один вызов
     core; автоматического кейса нет (Swift `hint` приватный),
     проверка — code review, отметка в приёмке.

4. **manifest.json и ctest-проверки.**
   - Исправить 8 путей: `sh/` вместо `shellscript/`, плоские `diff/`,
     `git-base/`, `docker/`, `make/`.
   - Семантика путей: extensions `files[].path` — относительно
     `tools/grammars/`; external `files[]` — upstream-относительный
     `path`, локальный файл — `<dir>/<name>`. Записать в шапку
     манифеста.
   - `make`: локальная грамматика — та же upstream (VS Code
     `90ca413d`, `source_sha256 = 09c59cad…`), но переформатирована
     (табы → 4 пробела) и имеет две правки `end` (`[^\\]$` →
     `(?!\\\\)$`); записать локальные `bytes = 22762`,
     `sha256 = 47bb0e20…`, `source_sha256` и `conversion`; файл не
     перезаписывать upstream-версией.
   - Внешние записи: `bytes` = размер локального файла (исправить 6
     расхождений: systemverilog 40316, `LICENSE.eirikpre` 1077,
     `LICENSE.mshr-h` 1082, tcl 40503, `LICENSE.digital-ide` 1061);
     upstream-размер, если нужен, — `source_bytes`.
   - `tools/check_grammars_manifest.py` (`-I -B`): обходит все
     `extensions.*.files` и `external[].files`, проверяет
     существование/bytes/sha256; отдельно — `external[].dir`. Тест
     `grammars_manifest` (fast;policy) под `Python3_Interpreter_FOUND`
     (CMake 3.28 `string(JSON)` не перебирает ключи объекта).
   - `tests/check_generated_tables.cmake`: `gen_lex_tables.py --check`,
     `gen_lang_table.py --check`, `gen_font_blob.py --check`,
     `gen_tables.py --check`, `gen_fold_table.py --check`,
     `gen_file_types.py --check`; тест `generated_tables`
     (fast;policy). Для трёх последних `--check` добавить
     (write-or-compare).
   - `gen_lex_vm.py --all --check` ~43 с — отдельный
     `generated_lex_vm` (slow;policy); `fast` не трогаем, но каждый
     `ctest -LE perf` (gate Debug/Release/sanitizer) получает +43 с —
     это записать в план/факты.
   - Python-проверки: `${Python3_EXECUTABLE} -I -B`, окружение
     `PYTHONDONTWRITEBYTECODE=1`, чтобы не плодить `__pycache__`.

5. **UCD — одна версия, 18.0.**
   - Скачать и сохранить под плоскими именами (генераторы и
     `tools/data/README.md` ждут именно их):
     `EastAsianWidth.txt`, `DerivedCoreProperties.txt`,
     `DerivedGeneralCategory.txt` (`ucd/extracted/`),
     `emoji-data.txt` (`ucd/emoji/`), `CaseFolding.txt` — все 18.0.0;
     в `tools/data/README.md` записать URL/версии.
   - `gen_tables.py`: парсер версии для `emoji-data.txt` (`# Version:
     18.0.0`), сбор версий всех четырёх источников и баннер
     `brd_unicode_tables.c` с ними; `gen_fold_table.py` — версия
     CaseFolding 18.0.0.
   - Регенерировать таблицы; `test_brd_eaw`/`test_brd_width` — сверить
     контрольные кодпоинты и комментарий (тест ссылается на 16.0).
   - `docs/third_party.md` (CRLF): секция «Unicode Character Database
     (UCD)» — файлы, версии/даты, лицензия Unicode, генераторы,
     «таблицы чек-инятся»; там же — почему `brd_width_table.c` не
     проверяется автоматически.
   - `--check` для `gen_tables.py`/`gen_fold_table.py` (п. 4).

6. **Числа ctest после этапа (ориентир, уточнить прогоном).**
   - mac Debug: 77 записей / 75 блокирующих (72 fast + 3 slow), policy
     10, core 64; sanitizer-деревья: 65/64.
   - Linux: 63/64 (без Swift-тестов и `fs_policy_mac`).
   - Windows: +1 без Python (тест core, 70 блокирующих), +4 с Python
     (73 блокирующих); perf-записи не входят.

## 3. Файлы

| Файл | Изменение |
|---|---|
| `README.md`, `README_RU.md` | три фронтенда, лимиты, C++ TU, mac build/.app и default Release, Win7 GDI, downloads, docs/memo |
| `docs/REQUIREMENTS.md` | О2/О3/О4/О7/О9, Т1, Т16/Т17, Ф5 (+`.cmake`), числа |
| `docs/ARCHITECTURE.md` | карта каталогов, ext-таблица, §11 флаги/CI/числа, §13 статус печати, `memo.md` → facts |
| `docs/PLAN.md` | статус-блок 10.12, M8.5 implemented/accepted, Win7-VM, C++, `memo.md`, числа ctest |
| `docs/BUILD_LINUX.md` (LF) | актуальное число Linux-набора |
| `docs/third_party.md` (CRLF) | секция UCD + лицензия, провенанс манифеста, `brd_width_table` |
| `AGENTS.md` | пути `docs/...` |
| `memo/facts-common.md` (CRLF) | «единственный C++ TU» → список; числа после гейта |
| `tools/data/README.md` | URL/версии UCD, плоские имена |
| `tools/file_types.py`, `tools/gen_file_types.py` | единый источник + генератор `--check` |
| `src/core/brd_file_types.{c,h}` | сгенерированная таблица и API |
| `src/platform/win32/win_file_type.{c,h}` | обёртка над core, `ext` убрать, имена BOM сохранить |
| `src/platform/mac/io/DocLoader.swift`, `bridging/bred4core.h` | core-подсказка, комментарий |
| `src/platform/tty/tty_cli.{c,h}` | core-подсказка + тестовый шов `tty_cli_hint_for_path` |
| `tests/test_print_tty.c` | кейсы подсказок `.ps1/.reg/.cmake` |
| `CMakeLists.txt` | `brd_file_types.c` в core; `test_brd_file_types`; 3 ctest-проверки |
| `tests/test_brd_file_types.c` | новый unit-тест (+tie-break) |
| `tools/check_grammars_manifest.py` | новый чекер манифеста |
| `tests/check_generated_tables.cmake` | новый policy-тест |
| `tools/grammars/manifest.json` (CRLF) | 8 путей, make/local bytes+sha+conversion, внешние bytes, шапка |
| `tools/data/ucd/*.txt` | 5 файлов 18.0 под плоскими именами |
| `tools/gen_tables.py`, `tools/gen_fold_table.py` | версии всех источников, `--check` |
| `src/core/brd_unicode_tables.{c,h}`, `brd_fold_table.{c,h}` | регенерация |
| `tests/test_brd_eaw.c` | контрольные кодпоинты/комментарий под 18.0 |
| `memo/log-macos.md`, `memo/facts-macos.md` | итоги и числа |

## 4. Проверка

- `./build.sh Debug`; `ctest -LE perf` — новые тесты зелёные, числа
  зафиксировать; `generated_lex_vm` добавляет ~43 с к каждому
  блокирующему прогону.
- Чувствительность: правка байта в `brd_lex_tables_*.c`,
  `brd_lang_table.c`, `tty_print_font_blob.c`, `brd_unicode_tables.c`,
  `brd_fold_table.c`, `brd_file_types.c` → соответствующий `--check`
  красный; переименование/порча файла грамматики или `sha256` в
  манифесте → `grammars_manifest` красный; вернуть.
- Encoding: core-тест на все типы и tie-break; `test_print_tty` —
  `.ps1/.reg/.cmake`; Windows `test_file_type_win32` и `test.bat fast`
  после pull; mac — code review обёртки (один вызов core).
- UCD: баннеры всех таблиц 18.0.0, `test_brd_eaw`/`test_brd_width`
  зелёные, full-plane sweep; выборочно сверить новые кодпоинты 17/18.
- Доки: пройтись по таблице претензий аудита (README, REQUIREMENTS,
  ARCHITECTURE, PLAN, BUILD_LINUX, facts-common) и сверить каждую с
  кодом; `grep -rn "win_file_type"` не должен остаться владельцем
  таблицы; числа ctest — из свежего прогона, с датой и платформой.
- `git ls-files --eol` перед коммитом: README/AGENTS/BUILD_LINUX —
  LF; docs/*.md, `third_party.md`, `manifest.json`, `facts-common.md`
  — CRLF; сгенерированные `.c/h` — LF; Serena не использовать.

## 5. Гейты

- Debug: `ctest -LE perf` + strict perf.
- DebugAsan, UBSan, TSan: `ctest -LE perf` (Swift-целей нет; +43 с на
  `generated_lex_vm`).
- Windows: после pull — `test.bat fast` и `gate.bat` (Debug blocking);
  числа Win32-набора записать в `memo/log-windows.md`; доки поправить,
  если разойдутся с mac.
- Release — только по явному указанию автора.

## 6. Риски

| Риск | Мера |
|---|---|
| UCD 18 меняет ширины/кластеры новых кодпоинтов | full-plane тесты + sanitizer-гейты; откат — повторная загрузка 16.0 (CaseFolding 16.0 в git отсутствует) |
| `gen_lex_vm --check` ~43 с в каждом gate | метка slow; время зафиксировать в facts; при необходимости — отдельный `tables`-прогон |
| Python отсутствует на Windows | Python-проверки не регистрируются (как gen-цели); `test_brd_file_types` остаётся |
| `make`-грамматика локально изменена | upstream не перезаписывать; `source_sha256` + `conversion`; сверить с lex-тестами |
| Внешние записи манифеста расходятся по bytes | привести к локальным размерам, upstream — `source_bytes` |
| `-Werror` на miniz | не трогать; в доках не называть весь vendored код исключением |
| `_Thread_local` в win-обёртке не примет MSVC | fallback — статическая структура UI-потока (как сейчас) |
| EOL/Serena | правки Edit/Write; `git diff --numstat`; список файлов выше |

## 7. Приёмка

- [ ] README/README_RU: mac GUI и `br4`, лимиты 256 МБ/32 МиБ,
      Win7 GDI, без «единственного C++ TU», default Release и пути
      `.app`, актуальные команды сборки.
- [ ] REQUIREMENTS/ARCHITECTURE/PLAN/BUILD_LINUX/AGENTS/facts-common:
      статусы CI/TTY/D3D, M8.5 «реализовано vs принято», Win7 VM —
      открыты, `-Werror`, пути doc/memo, числа ctest с датой/платформой.
- [ ] Подсказки кодировок: одна генерируемая таблица; core-тест и
      tty-шов зелёные, Windows-тест без изменений; `--check` ловит
      рассинхрон.
- [ ] Манифест: все локальные пути (extensions и external) существуют,
      bytes/sha совпадают; `grammars_manifest` ловит порчу; make
      сохраняет локальную грамматику с conversion.
- [ ] `generated_tables`/`generated_lex_vm` ловят рассинхрон
      lex/lang/font/UCD/file-type таблиц.
- [ ] UCD: все таблицы 18.0, лицензия и провенанс в third_party.md;
      `brd_width_table.c` — документированное исключение.
- [ ] Debug/Asan/UBSan/TSan зелёные; Windows — после pull.
