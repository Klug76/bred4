# План шага 9: `--encoding` в CLI и idle-cap сеанса

Дата: 2026-12-02. Основание: замечания автора к аудиту
`audit_print_win32_2026-12-02.md` (принятые пункты A19). Шаги 1–8
закрыты.

## 1. CLI: `--encoding` вместо MRU

**Решение: явный аргумент, MRU в CLI не читаем.** Причины:

- CLI — headless-batch: требование/дизайн уже фиксируют, что recovery и
  MRU не используются; зависеть от GUI-состояния (может быть с другой
  машины/устаревшим) хуже предсказуемости;
- MRU-кодировка — это ручной выбор пользователя для конкретного пути;
  явный `--encoding` повторяет именно этот выбор и пригоден для
  скриптов; отсутствие аргумента = `AUTO` (текущее поведение);
- явный аргумент позволяет напечатать «как в редакторе» без открытия
  GUI и не меняет MRU.

Синтаксис: `--encoding <name>`, только вместе с `--print` (как прочие
print-опции). Имена — как в редакторе, регистр/`-`/`_`/пробелы не важны:

- `auto` → `BRD_ENC_AUTO` (дефолт);
- `utf-8`/`utf8` → `BRD_ENC_UTF8`;
- `utf-16le`/`utf16le` → `BRD_ENC_UTF16_LE`;
- `utf-16be`/`utf16be` → `BRD_ENC_UTF16_BE`;
- `windows-1251`/`cp1251` → `BRD_ENC_CP1251`;
- `oem-866`/`cp866` → `BRD_ENC_CP866`;
- `koi8-r`/`koi8r` → `BRD_ENC_KOI8_R`.

Явная кодировка идёт в `doc_load_enc` → `brd_file_from_mem_force`
(как ручной выбор в GUI: BOM чужой кодировки — данные; совпадающий BOM
съедается). Ошибка имени — fatal (`WIN_CLI_ISSUE_BAD_ENCODING`), как
`--pages`; отсутствие значения — `MISSING_VALUE`; `--encoding` без
`--print` — `OPTION_WITHOUT_PRINT`.

Правки: `WinCliOptions.encoding` (int, дефолт `BRD_ENC_AUTO`),
парсер в `win_cli.c`, новый issue + лог в `win_main.c`,
`cli_print_direct` передаёт `cli->encoding`, тесты в
`test_cli_win32.c`, REQUIREMENTS T16/PLAN CLI.

## 2. Session-cap: фиксированные 5 минут → idle-timeout

Проблема: 5 минут считаются от старта; активно используемый flyout
(просмотр, смена настроек, размышление) обрывается, подписки снимаются,
последующий Print может не сработать. Нормальный Cancel диалога даёт
`Completed(Canceled)` (probe B) и уже закрывает сеанс шагом 2; cap нужен
как страховка на потерянное/не доставленное событие (`ShowPrintUI`
completion для unpackaged, по probe B, может не прийти). Полный отказ от
cap в этом случае оставляет machine + клоны до закрытия окна/выхода.

Решение: **idle-timeout 15 минут** — таймер сбрасывается любой
активностью системы:

- `PrintTaskRequested`, `GetPreviewPageCollection`, `OptionChanged` —
  UI;
- `Paginate`, `MakePage`, `MakeDocument` (вход) — пул;
- старт сеанса.

`last_activity` — `std::atomic<ULONGLONG>` (пишут UI и пул, читает
1 Гц таймер). `1 Гц tick`: `now - last_activity >= 15 min` → teardown
«session idle timeout». Завершение по `Completed`/закрытию окна/замене
документа остаётся как есть. 15 минут — компромисс: активный диалог не
рвётся, заброшенный освобождает machine/клоны; константа
`kSessionIdleMs` легко меняется.

Правки: `win_print.cpp` (поле, обновления, tick, константа), docs.

## 3. Проверки

- `build.bat Debug`, `test_cli_win32` (новые кейсы encoding),
  `test_print_win32` 16/16, `test.bat fast` 58/58, `gate.bat`.
- CLI-приёмка: `--encoding windows-1251` на cp1251-файле печатает тот же
  текст, что GUI с ручной кодировкой; `auto` — как раньше.
- Idle: открыть flyout, подождать/полистать превью — сеанс жив;
  заброшенный диалог закрывается через 15 мин (по логу); Completed/
  Cancel/owner close работают немедленно.

## 4. Не входит

A14 (preview+ranges — автор проверяет сам), A15 (автотесты frontend),
`-`-значения CLI, relayout-версия. Release/Asan — по указанию.

## 5. Риски

- `--encoding` с неверным именем теперь fatal (раньше неизвестный флаг
  и так fatal) — ожидаемо для print-команды.
- Idle-timeout всё ещё может сработать, если пользователь >15 мин не
  трогает диалог; это осознанный компромисс (без cap заброшенный Cancel
  держит ресурсы до выхода).
- `last_activity` обновляется с пула: atomic relaxed достаточно
  (монотонный TickCount64, точность — секунды).

## 6. Статус — СДЕЛАНО 2026-12-02

`--encoding` (парсер/issue/лог/тесты) и idle-cap (15 мин, обновления в
шести колбэках, `last_activity`) реализованы. `test_cli_win32` 18/18
(`EncodingFlag`), `test_print_win32` 16/16, fast 58/58; гейт — после
коммита. CLI-приёмка cp1251 и idle-сценарий — за автором.
