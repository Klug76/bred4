# Аудит плана шага 9 (CLI `--encoding` + idle-cap) — 2026-12-02

Проверка `plan_print_fix_cli_encoding_idle_2026-12-02.md` против кода до
реализации.

## 1. Подтверждено

- **Явная кодировка в CLI реальна**: `doc_load_enc(path, enc)` →
  `win_doc_build_from_mem`: при `enc != BRD_ENC_AUTO` используется
  `brd_file_from_mem_force` (ручной выбор, чужой BOM — данные,
  совпадающий съедается); `AUTO` — BOM/детектор. Это ровно семантика
  GUI «Reload As».
- **Имена кодировок**: `brd_enc_name` (`brd_file.c:259-269`) даёт
  `UTF-8`, `UTF-16 LE`, `UTF-16 BE`, `windows-1251`, `OEM-866`, `KOI8-R`;
  `BRD_ENC_AUTO = -1`. Алиасы/нормализация (`cp1251`, `cp866`, `utf8`,
  `utf16le`, регистр/`-`/`_`) — в парсере CLI.
- **MRU в CLI не читается**: headless-ветка идёт до `brd_mru`/recovery;
  требование «recovery и MRU в CLI не используются» сохраняется.
- **`WinCliOptions` инициализируется `memset`**, поэтому новый `int
  encoding` надо явно ставить в `BRD_ENC_AUTO` рядом с `bw/nums = -1`.
- **Печать-опции без `--print` — fatal** (`OPTION_WITHOUT_PRINT`);
  `--encoding` добавляется в `print_ctx` и в `first_print_opt`.
- **Idle-cap**: `start_tick` используется только в `print_session_tick`
  и при старте (`win_print.cpp:195,1131,1304`); `kSessionCapMs = 5 min`.
  Замена на `last_activity` + `kSessionIdleMs` локальна.
- **Активность реальна**: `Paginate`/`MakePage` (навигация/превью),
  `OptionChanged` (тумблеры/опции), `PrintTaskRequested` (старт задачи),
  `MakeDocument` (вход) — все могут обновлять `last_activity`.
  `std::atomic<ULONGLONG>` уже доступен (в TU есть `<atomic>`),
  `GetTickCount64` монотонен.
- **Probe B**: Cancel диалога → `Completed(Canceled)`; cap — страховка на
  потерянное событие, а не штатный путь отмены.

## 2. Правки плана (внесены до реализации)

1. **`--encoding` — только с `--print`**, значение обязательно;
   неизвестное имя — новый `WIN_CLI_ISSUE_BAD_ENCODING` (fatal), лог в
   `cli_log_issue`; без `--print` — `OPTION_WITHOUT_PRINT`.
2. **Дефолт `opts.encoding = BRD_ENC_AUTO`** явно в `win_cli_parse`
   (memset даёт 0 = UTF-8).
3. **Парсер в `win_cli.c`**: нормализация ASCII (lower, выкинуть
   `-`/`_`/пробел), таблица имён/алиасов; значения длиннее/не-ASCII —
   bad encoding.
4. **`win_cli.h` не тянет core**: поле — `int encoding` с комментарием
   «BRD_ENC_AUTO или BrdEncoding»; константы — в `.c`/тесте через
   `core/brd_file.h`.
5. **`cli_print_direct`** передаёт `cli->encoding` в `doc_load_enc`;
   лог headless-печати дополняется кодировкой (для приёмки).
6. **Idle-cap**:
   - `kSessionIdleMs = 15 * 60 * 1000` (15 мин простоя; константа
     настраиваемая);
   - `PrintJobContext::last_activity` — `std::atomic<ULONGLONG>`,
     старт сеанса = активность;
   - обновления: `on_print_task_requested`, `GetPreviewPageCollection`,
     `OptionChanged`, `Paginate`, `MakePage`, `MakeDocument` (вход);
   - `print_session_tick`: `now - last_activity >= kSessionIdleMs` →
     teardown «session idle timeout»;
   - `start_tick` удаляется.
7. **Тест idle-cap** без UI невозможен (нужен живой сеанс); проверка —
   логи + ручной сценарий; константа/поведение фиксируются в аудите.
8. **A19-статус**: пункты «MRU-кодировка CLI» и «5-мин cap» переходят в
   «исправлено»; остаются принятыми `-`-значения CLI и relayout-версия.

## 3. Вердикт

План согласован; реализация — CLI-флаг + idle-cap, без изменения
остальных путей. Проверки: Debug, `test_cli_win32`, `test_print_win32`,
fast, gate; ручная CLI-приёмка с cp1251-файлом и idle-сценарий.

## 4. Реализовано (02.12)

Все правки §2 внесены; `test_cli_win32` 18/18, `test_print_win32` 16/16,
fast 58/58. Гейт и ручная приёмка — в конце шага.
