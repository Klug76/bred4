# План M8.5: CLI-печать (`--print <файл>`, `--print-exit`)

Дата: 2026-12-02. Контекст: решение автора 02.12 — трёхвариантную опцию
палитры НЕ делаем (dark слишком опасна), тумблеры остаются как есть;
нужен запуск печати из командной строки + опциональный выход после
печати. Срез 3 СДЕЛАНО (frontend B, тумблеры Black and white / Page
numbers). Решение по обсуждению: тумблер управляет только подсветкой;
emoji в печати v1 всегда монохромные (color-глифы не рисуются) — без
изменений.

## 1. Поверхность CLI

```
bred4.exe <файл>                        # как сейчас: открыть файл
bred4.exe --print <файл>                # открыть файл + открыть print flyout; приложение живёт
bred4.exe --print <файл> --print-exit   # + выйти после завершения сеанса печати
```

- `--print` без значения (последний аргумент) или с `--print-exit` как
  значением → лог + печать не запускается (обычный старт).
- `--print` перекрывает обычное открытие argv[1]: файл печатаемого
  документа берётся из значения `--print`.
- Порядок флагов любой; парсинг — до создания окон.
- Коды выхода (только при `--print-exit`): 0 — задача Submitted,
  1 — иначе (Canceled/Failed/Abandoned, срыв старта сеанса, «нечего
  печатать»). Без `--print-exit` возврат как сейчас.

## 2. Разбор аргументов (win_main.c, wWinMain)

Сейчас: argv[1] = файл (CommandLineToArgvW уже вызывается, win_main.c
~1676). Новое: скан всех аргументов на `--print` (значение = следующий
аргумент) и `--print-exit`; хранится в static `CliPrint { path[MAX_PATH],
exit_after }`. `--print` путь «выигрывает» у argv[1] (перезаписывает
cli_path ДО activate_existing). Прочие `--*` — лог warn + игнор
(GUI-приложение не валидирует незнакомые флаги жёстко).

## 3. Активационная переадресация — обойти при `--print`

`activate_existing(cli_path)` (win_main.c ~1696): если файл уже открыт в
другом экземпляре, этот экземпляр закрывается → печать не случится, а
IPC-print между экземплярами не существует. Решение: при `cli_print.path`
НЕ вызывать activate_existing (лог «print mode: no instance
forwarding»), печать всегда в новом экземпляре. Восстановление/recovery-
флоу не трогаются (печать после восстановления — та же точка запуска).

## 4. Запуск печати после показа окна

- Новый мейн-виндовый `BRED4WM_CLI_PRINT (WM_APP + 16)` — слот свободен
  (pane-сообщения до +15, kPrintDispatch = +20 на своём скрытом окне).
- После ShowWindow/UpdateWindow (точка перед циклом сообщений,
  win_main.c ~1789) при `cli_print.path[0]` → `PostMessageW(g_main,
  BRED4WM_CLI_PRINT, 0, 0)`. Обработчик в wndproc → `print_flow()` — тот
  же путь, что File → Print (gate/grey-логика/тосты работают как в меню).
- Сообщение, а не прямой вызов: цикл сообщений уже крутится, таймеры и
  message-окно сеанса печати живут в обычном цикле.

## 5. `win_print_show` — ABI-расширение

```c
/* Returns false when the session did not start (gate off, no machine,
   nothing to print, another session active). */
bool win_print_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                    const BrdPrintColors *colors, float font_px,
                    const BrdPrintStyle *style,
                    void (*style_changed)(void *ud, const BrdPrintStyle *s),
                    void (*session_done)(void *ud, int submitted),
                    void *ud);
```

- `session_done` (может быть NULL) — «сеанс окончен»: task_done &&
  ui_done (проверка в 1 Гц session-tick — задержка ≤ 1 с, как watchdog
  пробы B), show-cap teardown (10 с после task_done), mismatch teardown.
  `submitted` = PrintTaskCompletion_Submitted (0 при остальных дверях).
  Дверь (b) (закрытие окна) — не зовёт: процесс и так умирает.
- Один `ud` на оба колбэка (style_changed + session_done).
- bool-возврат: false, если сеанс не начался (для CLI-выхода с кодом 1).
  Внутри — все существующие ранние выходы show (gate/machine/шрифт/
  пустой layout/CreateWindow/source/GetForWindow/ShowPrintUI failure)
  возвращают false; успешный старт — true.
- Меню-вызов: session_done = NULL, возврат игнорируется.

## 6. CLI-выход (win_main.c)

- `print_flow()` получает режим: static-флаги `g_print_cli_exit` +
  указатель на static `g_cli_print_done_ud` (int-код). session_done-
  замыкание: `g_cli_exit_code = submitted ? 0 : 1;` +
  `app_close_request()` (= PostMessage WM_CLOSE — штатная дверь: doc не
  изменялся, промпт не покажется; recovery/mru-хуки отработают).
- wWinMain хвост: после цикла — `if (cli_print.exit_after) return
  g_cli_exit_code;` (иначе прежний `(int)msg.wParam`).
- Если `win_print_show` вернул false при `--print-exit` → сразу
  `g_cli_exit_code = 1` + `app_close_request()` (не виснем).
- Синхронный вызов session_done из тика/teardown (UI-поток) → только
  PostMessage-закрытие, никаких DestroyWindow внутри.

## 7. Не в срезе

IPC-печать в уже запущенном экземпляре, тихая печать без flyout
(печать мимо системного UI = frontend A — отдельное решение), `--help`,
открытие нескольких файлов, `--print` без загрузки файла в видимую
сессию (печать всегда из открытого документа — snapshot-модель).

## 8. Документы/тесты

- PLAN M8.5 — дописать CLI в срез 3; REQUIREMENTS Т16 — фраза про
  `--print`/`--print-exit`; ARCHITECTURE §13 — строка; memo log.
- Автотестов на флаги нет (win_main — exe-only TU, цикл требует окно и
  системный flyout): приёмка вручную автором (`--print foo4.txt
  --print-exit` → flyout → Print → PDF → процесс вышел, код 0; Cancel →
  код 1; `--print` без exit → процесс живёт; файл уже открыт в другом
  экземпляре → печатает новый экземпляр). Регрессия существующих
  наборов — fast + gate.

## 9. Аудит-чеклист

1. Все ранние выходы win_print_show возвращают false (не забыть guard
   занятой сессии и «нехватку текста»).
2. `--print` со значением-флагом и без значения — не падает, лог.
3. activate_existing пропущен только при print-режиме (обычное открытие
   файла по argv[1] не меняется).
4. BRED4WM_CLI_PRINT = WM_APP+16 не пересекается (+15 панели, +20 print
   ctl на своём окне).
5. session_done не зовётся из-под локов дважды (тик может поймать
   condition на двух тиках подряд → флаг «already fired»).
6. WM_CLOSE-путь при незакрытом flyout: закрытие приложения при живом
   сеансе печати — дверь (b) отрабатывает revoke; CLI-exit после
   Submitted ждёт task_done ( flyout к этому моменту закрыт системой).
7. Код выхода читается после GetMessage-выхода (PostQuitMessage от
   WM_DESTROY возвращает 0 — не путать с CLI-кодом).
8. /W4 /WX в изменённых TU.

## 10. Порядок работ

1. Этот план → аудит против кода (правки).
2. win_print.h/.cpp: bool-возврат + session_done (+ флаг already-fired).
3. win_main.c: парсинг, BRED4WM_CLI_PRINT, print_flow-режим, код выхода.
4. build.bat Debug + test.bat fast + gate.bat.
5. Документы (PLAN/REQUIREMENTS/ARCHITECTURE) + memo; коммит + push.
6. Приёмка флагов — автором (запуск exe — только по разрешению).

## 11. Результат реализации (02.12, fast 57/57, gate 58/58 + perf 3/3)

- `win_print_show` — `bool` + `session_done(ud, submitted)` с общим
  `ud`; ~14 ранних выходов возвращают false. В ctx: `completion`,
  `done_fired`; `fire_session_done` — тик (`task_done && ui_done`,
  submitted = completion==Submitted) и teardown-двери show cap /
  document changed / session timeout; дверь (b) — нет (аудит п.5/п.7
  закрыты).
- `win_main.c`: парсинг (`--print` со значением/без, `--print-exit`,
  неизвестные `--*` → warn), argv[1] с `-` больше не считается файлом;
  при `--print` activate_existing пропущен; `BRED4WM_CLI_PRINT`
  (WM_APP+16) постится перед циклом; `print_flow` — CLI-режим с
  session_done → exit-код + `app_close_request()`; нестартовавший сеанс
  при `--print-exit` → exit(1) сразу; возврат кода после цикла.
- Приёмка флагов — автором (exe не запускался).

## 12. CLI-опции печати (02.12, добавка по просьбе автора)

`--bw` / `--no-bw` («Black and white») и `--page-numbers` / 
`--no-page-numbers` («Page numbers») задают НАЧАЛЬНОЕ состояние 
тумблеров flyout для CLI-сеанса (три-state в `g_cli_print`: -1 = 
не задано, действует `[print]`-pref). Дальше обычная логика: 
переключение в flyout персистится как в GUI (значения CLI без 
переключения тоже уедут в prefs при завершении сеанса — merge-механика, 
«последняя печать выигрывает», как в GUI). Применяются только 
совместно с печатью; порядок флагов любой.

## 13. Прямая печать на принтер: `--printer` + `--out` (02.12, go автора)

Flyout (frontend B) имя принтера задать не умеет; прямой путь пробы A:
`IPrintDocumentPackageTargetFactory::CreateDocumentPackageTargetForPrint
Job(printer, job, jobOutputStream, NULL-ticket, &target)` (оба потока
optional по SAL; CLSID-литерал 348ef17d…, CoCreateInstance in-proc —
импорт-аудит не меняется). `brd_print_job_begin_named(machine, printer,
job_name, output, dpi)` в machine; `win_print_direct(doc, …, printer,
out_path)` в win_print.{h,cpp}: та же машина/A4-геометрия/спаны/футер,
без flyout и session-инфраструктуры. `--out` ловит байты джобы
(MS Print to PDF → настоящий PDF в файл; без Save As — факт пробы A
про jobOutputStream). Ограничения v1: page ranges недоступны
(flyout-only), тикет дефолтный драйвера, imageable = полный лист A4
(клип hard margins — на драйвере). Exit 0 = Close OK + (при --out)
непустой файл.

## 14. Результат: 4 приёмочных PDF через настоящий MS Print to PDF

Три краша по пути — все пойманы и исправлены:
1. **NULL-тикет**: `CreateDocumentPackageTargetForPrintJob` падает без
   тикета (AV у драйвера-конфига) — в probe всегда был тикет.
2. **prntvpt ABI**: `PTConvertDevModeToPrintTicket` принимает ПЯТЬ
   аргументов (`cbDevmode` между провайдером и DEVMODE) — 4-арговый
   вызов клал мусор в DEVMODE → `IsValidDevmodeW(NULL+0x48)` (AV в
   winspool). Мой XML-psk тикет тоже не спас (краш уже в
   `CreatePrintControl` — конфиг драйвера).
3. **CO_E_NOTINITIALIZED**: прямой путь не проходит гейт
   (`win_print_available` с RoInitialize) — COM STA не был поднят;
   ensure `CoInitializeEx(STA)` в `win_print_direct` (S_FALSE/RPC_E_
   CHANGED_MODE совместимы, не uninit).

Итог: `brd_print_job_begin_named` (фабрика + `CreateDocumentPackage-
TargetForPrintJob` + дефолт-тикет через winspool DEVMODE → prntvpt
5-арг, резолв в рантайме) + `win_print_direct` (без flyout; COM-ensure;
out-файл из jobOutputStream; exit-контракт). Матрица на
`assets/lex/programming/sample.cpp` (C++) — все exit=0:
`bw_nums.pdf` (футер `1 / 1` есть, всё чёрное), `bw_nonums.pdf` (футера
нет), `color_nums.pdf` (синт-цвета + футер), `color_nonums.pdf`
(цвета, без футера) — файлы в `temp/print_check/`; футер проверен
pdftotext, цвета — рендер-кропы. В `bred4_dbg.log` — DBG-следы
(job target / created / CreatePrintControl) для триажа.

## 15. `--pages A-B` (02.12, добавка) + приёмка мультистраничного wrap

`--pages 2-3` / `2` / `2-` — диапазон ПРЯМОГО пути (флайаут берёт
диапазоны из системного UI; без `--printer` — warn+ignore). Парсинг в
wWinMain ("A-B"/"A"/"A-"), в `win_print_direct` — параметр
`BrdPrintPageRange*` (NULL = все; кламп к документу; пустой диапазон →
тост + false). Футер — абсолютный N / M (как флайаут: `2 / 6`).

Приёмка мультистраничного wrap (`assets/acceptance/print_wrap_pages.txt` — 3 «абзаца»-
строки по ~5.2 КБ слов, 15 766 Б): полный PDF — **6 страниц**, футеры
`1 / 6`…`6 / 6` (pdftotext постранично), маркеры A/B на стр. 2 и 4,
стык стр.1→2 бесшовный (`lima297` → `mike298`, без потерь/дублей при
word wrap через границу). `--pages 2-2` → 1 страница, футер `2 / 6`
(абсолютный), контент стр.2. Файлы: `temp/print_check/wrap_full.pdf`,
`wrap_range2.pdf`.
