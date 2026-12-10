# Аудит плана: документация и провенанс (этап 5)

Дата: 2026-12-10. Аудит — независимый read-only проход по
`docs/notes/plan_docs_provenance_2026-12-10.md` (ред. 1) и репозиторию.
Вердикт: **блокеры найдены**; план переписан в ред. 2.

## Блокеры

1. **Имена UCD-файлов.** План предлагал скачивать файлы с версиями в
   имени (`EastAsianWidth-18.0.0.txt` и т.д.), а генераторы и
   `tools/data/README.md` ждут плоские имена (`EastAsianWidth.txt`,
   `CaseFolding.txt`, …). Литеральное исполнение ломает
   `gen_tables.py`/`gen_fold_table.py`. Исправлено: качать 18.0, но
   сохранять под плоскими именами, URL/версии — в
   `tools/data/README.md`.
2. **Версия emoji-data.** `read_version()` в `gen_tables.py` ищет
   `-x.y.z.txt` в первой строке; у `emoji-data.txt` шапка
   `# emoji-data.txt` + `# Version: 18.0.0`, поэтому баннер «все
   четыре источника» без нового парсера невозможен. Исправлено:
   добавить парсер `# Version:` и записывать версии всех источников.
3. **`string(JSON)` на CMake 3.28.** Перебрать ключи объекта
   `extensions` нельзя (`MEMBER`/`ARRAY_SPLIT` — CMake 4.x).
   Исправлено: чекер манифеста — Python-скрипт под
   `Python3_Interpreter_FOUND`, как остальные gen-проверки.
4. **Внешние записи манифеста.** Локальные файлы лежат как
   `<dir>/<name>`, а `path` — upstream-относительный; у 6 записей
   `bytes` (upstream) не совпадает с локальным файлом при локальном
   `sha256`. Проверка «bytes+sha» по `path` дала бы ложные падения.
   Исправлено: семантика путей в шапке, проверка external по
   `<dir>/<name>`, `bytes` = локальный размер, upstream — в
   `source_bytes`.

## Существенное

- **make-грамматика.** Локальный файл — upstream-версия
  (`90ca413d`, `source_sha256 09c59cad…`), переформатированная
  (табы → 4 пробела) с двумя правками `end` (`[^\\]$` →
  `(?!\\\\)$`). Нельзя перезаписывать upstream: записать локальные
  bytes/sha, `source_sha256`, `conversion`.
- **Win7 VM.** Реализация GDI — 04.12, но прогоны Win7 VM ×2 и
  физические принтеры остаются открытыми; формулировка «выполненные
  прогоны» из плана убрана.
- **Владелец ext-таблицы.** После переноса в core ссылки на
  `win_file_type` как источник истины в ARCHITECTURE, REQUIREMENTS
  (Ф5), PLAN, `brd_detect.h`, `DocLoader.swift`, `win_file_type.h`
  станут ложными — все перечислены в плане, Ф5 получает `.cmake`.
- **Тесты mac/tty-обёрток.** Core-тест не доказывает, что call site
  использует таблицу. Добавлен tty-шов `tty_cli_hint_for_path` и
  кейс в `test_print_tty`; mac-обёртка — code review (Swift `hint`
  приватный).
- **`memo.md`.** Замена на `log-windows` неверна: пул-норматив —
  `memo/facts-common.md`, D3D A/B — `memo/facts-windows.md`,
  `memo.md` — живой корневой индекс. Маппинг расписан по ссылкам.
- **«Единственный C++ TU»** есть ещё в `docs/PLAN.md:30` и
  `memo/facts-common.md:8` — добавлены.
- **`build.sh` default Release**, поэтому `./build.sh` даёт
  `build/Release/bred4.app`, а не `build/bred4.app`; пути разведены.
- **EOL.** `docs/BUILD_LINUX.md` — LF, `manifest.json` и
  `third_party.md` — CRLF; правило в плане сделано per-file.
- **+43 с gate.** `slow` не исключается из `ctest -LE perf`, поэтому
  `generated_lex_vm` добавляет время каждому блокирующему прогону —
  зафиксировано явно.

## Мелочи

- `-Werror` действует и на vendored miniz; исключение — Darkmodelib,
  bench/probe.
- Откат UCD на 16.0 требует повторной загрузки CaseFolding 16.0 (в
  git её нет) — риск переформулирован.
- Python-команды — `-I -B` + `PYTHONDONTWRITEBYTECODE=1` (не плодить
  `__pycache__`).
- Windows-обёртка обязана сохранить имена `WIN_TYPE_BOM_*` и
  sentinel `BRD_ENC_AUTO`/`NULL`.
- `brd_width_table.c` — документированное исключение (Consolas +
  fontTools, Windows-only).

## Что план делает верно

Лимиты 256 МиБ/32 МиБ и пул 512 МБ; список 5 C++ TU + 10
Darkmodelib; `BrdEncHint`/`BrdEncoding` без цикла включений; все 8
битых путей манифеста; `--check`-режимы генераторов (lex B/lang/font
быстрые, lex A ~43 с); регистрация policy-тестов и сдвиг счётчиков
ctest; UCD 18 не ломает существующие width/EAW/fold-тесты.
