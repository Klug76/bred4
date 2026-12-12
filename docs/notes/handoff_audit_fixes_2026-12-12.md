# Handoff — правки по аудиту 2026-12-11, этап 1 закрыт (12.12)

Состояние на 12.12. Читай вместе с `docs/notes/audit_2026-12-11.md` (отчёт аудита, скорректирован
12.12) и `docs/notes/plan_p1_fixes_2026-12-12.md` (утверждённый план этапа 1). Memo-запись этапа —
`memo/log-windows.md` (запись «Исправления P1 из аудита»).

## Состояние

Аудит 2026-12-11 завершён полностью (28 срезов: ядро, win32, tty, mac, сборка, генераторы, тесты;
старые аудиты не открывались). Итог после коррекции 12.12: **P1 ×2, P2 ×23, ~130 P3**. Этап 1
(P1-правки) закрыт, всё запушено:

- `9bca4f37` — heap overflow в `brd_doc_replace_block`: проход расчёта размера считал LF только в
  тексте замены, сборка режет `out` на каждом LF. Фикс — точный учёт `lf_out = lf_line − lf_removed +
  nm·lf_rep` в `need` и в `new_count` раннов. Тесты: replace поверх LF-строки / матч поверх LF-байта
  (test_brd_search.c), снимок с LF-телом → replace (test_brd_snapshot.c). **Читатель снимков оставлен
  принимающим** — строки с сырым LF внутри легальны (`insert_bytes` не режет, diag-фаззи создаёт их
  намеренно, test_brd_diag.c:423/443/567).
- `2d96f38d` — tty-сессия открывала файлы жёстким UTF-8: ветка детекта из `tty_cli.c:197-204`
  (`brd_detect_no_bom` + `brd_file_hint_for_path`, hint — только тай-брейк) перенесена в
  `tty_session_open_file` (reload/prompt/keys наследуют). Тест `TtyApp.OpenDetectsEncodingsWithoutBom`.
- `2d1a094d` — bat-диагностика: `^`-продолжения аккумулируются (хвостовой `^` **отбрасывается** —
  он экранирует перевод строки, не следующий символ; иначе токенайзер съедает `)` из `) else (`),
  логическая строка парсится целиком, спаны клампятся по длине последней физической строки (образец
  `docker_add`), `bat_eof` разбирает ожидающий буфер. 4 теста в test_brd_diag.c.
- `b4e8fb27` — коррекция отчёта аудита + план + memo.

Гейты: fast 70/70 после каждого коммита; `gate.bat` 73/73 + 4/4 perf; DebugAsan full 73/73, санитайзер
молчит.

**Коррекция аудита (важно):** находка «bat: усечение логической строки до последней физической» была
ошибочной (`s->len` сбрасывается в каждом `row_end`, «усечение» — мёртвый код) — реальный дефект иной:
cont-строка пропускалась целиком, следующая разбира отдельно → ложные STRAY_CLOSE/ELSE_WITHOUT_IF/
UNCLOSED_BLOCK. Переведена в P2 и исправлена. Итог: P1 ×2 (снимки→replace_block, tty-детект).
Урок: перед трейсом мультистрочных аккумуляторов grep-ить все записи поля, а не только путь чтения.

## Координация машин

Mac-машина активна параллельно (12.12 в процесс пуша зафиксировала `5e5fc5fa`, `755c0bac` — та починила eol
моего коммита). Перед push: `git pull --rebase`; force-push не использовать без необходимости.
Eol-инцидент: Serena (`line_ending: crlf` в .serena/project.yml) перезаписала LF-файлы
(`brd_doc_block.c`, `test_brd_search.c`) — правило из `memo/facts-common.md` п.48 («LF-файлы сереной
не править; сверять git diff --numstat») применилось в полную; карта LF-исключений дополнена
(`test_brd_search.c` — LF).

## Этап 2 (следующий) — сходимость лексера

Самый деликатный код этапа; два дефекта одного механизма, оба подтверждены трейсом:

1. **Вторая правка ниже головы скана при pending-рескане.** `brd_lex.c:58`: блок возобновления
   срабатывает только при `(uint32_t)min_row < old` (`old` = текущий `lex_valid_to`); правка на строке
   ниже головы даёт `min_row >= lex_valid_to` → `a_converge`/`a_old_valid_to` не трогаются, строка
   помечается STALE в спан-кэше. Дальше реплей сходится по пре-редакционным pad'ам,
   `a_spans_cache_commit_above` (`brd_lex_a.c:296-299`, **без верхней границы**) помечает STALE-запись
   этой строки актуальной, jump (:444-467) ставит `lex_valid_to = a_old_valid_to` → устаревшие спаны
   считаются авторитетными, строка никогда не пересканируется.
2. **Jump читает не записанный pad.** `brd_lex_a.c:448-466`: после прерванного прохода (строки m..h')
   `a_old_valid_to = h'+2`, но pad'ы писаны только до `h'+1` → `pad[a_old_valid_to]` — до-правочный или
   `0xFFFF` слот; resume со стеком не из этого прохода. Ветка `old == line_count` (:455-459) та же
   семья.

Фикс: (а) в `brd_lex_note_content_change_range` при активном replay (`a_converge`) клампить
`a_old_valid_to = min(a_old_valid_to, min_row)`; (б) ограничить `a_spans_cache_commit_above`
`e->row < a_old_valid_to`; (в) jump — resume на `old - 1` с `pad[old - 1]` (обе ветки).
Тесты: скан с бюджетом (прерванный) + вторая правка на строке ниже головы → сравнение спанов с
свежим сканом; jump после прерванного прохода → равенство полному рескану; CR-only; undo-идемпотентность.
Шаблоны тестов — test_brd_lex_a_doc.c (`convergence_small_edit`, `scan_version_guard_resumes`;
последний сейчас проверяет только watermark — усилить равенством спанов).

## Этап 3 — checkpoint-гигиена производных кэшей (3 места)

- `insert_range_prepare/commit` (`brd_doc.c:2250-2390`) не трогают per-line checkpoint (сестринские
  пути зовут `brd_deriv_forget_cell`, ср. :2112-2113) → после `brd_doc_insert_block`/undo range-операций
  сетка публикует неверные `cells` на длинных строках.
- Junction-вставка: `brd_deriv.c:241-274` — guard ловит только байты продолжения; лид-байт
  комбинируемого знака/VS16/ZWJ в точке `ck_byte` проходит → checkpoint выживает с неверной клеткой
  (off-by-one в caret/goal до следующей мутации строки).
- Смена tab: `brd_doc_set_tab_size` (`brd_doc.c:641-656`) забывает checkpoint, но НЕ чистит landmarks
  и не двигает `content_version` → `rebuild_map` (`brd_grid.c:139-189`) сеется от метки со старыми
  cell-координатами; комментарий :179-183 заявляет нарушаемый инвариант.
Тесты: длинные строки (>64K), вставка комбинируемого знака ровно в ck_byte, смена tab + thumb-jump.

## Этап 4 — платформенные P2 (23; полный список с file:line в отчёте аудита)

Пачками по подсистемам, regression-тест на каждую: win32 (prefs_flush print-маска `win_prefs.c:1048-1075`;
orphan-воркер течёт HANDLE/HDC `win_print_gdi_window.c:325-356`; reentrant Replace All `win_find.c:634-648`
— EnableWindow вокруг диалога; NULL-попапы меню `win_main_menu.c:243-349`; `fill_draw_cl` без проверки
`win_edit_renderer_d2d.c:2010`; float-геометрия выделения :1610-1709; и др.), tty (нет SIGTSTP/SIGCONT
`tty_term.c`; `seq_len` u8 `tty_render.c:58`; PDF ToUnicode OOM `tty_print_pdf.c:534-557`; битый symlink
заменяется файлом `tty_file_io.c:126-159`; очередь декодера 512 `tty_decode.c:45-49`; клик minibuffer без
`mb_field_shift` `tty_prompt.c:1160-1170`), mac (stale recovery-контейнер `AppController.swift:373-376,
541-543,1101-1102` + `MacSession.swift:404-407`; зеркальный `firstRect` `EditView.swift:1673-1688`;
Int-overflow trap `EditState+Composition.swift:103,362`), генераторы (`tmparse.py:462-474,548-560` —
битые `\u`/`\x` молча в неверные матчеры; `gen_lex_vm.py:2135-2146,2282-2292` — отравленный
begin_cache), diag-бэкенды (apache `<Directory />`; css `/`; make-продолжения; markup entity span +1).
Плюс два P1 уже закрыты в этапе 1 (снимки→replace_block, tty-детект) — в этот этап не входят.

## Этап 5 — policy-харденинг

`check_core_pure` deny-by-default (сейчас ловит только windows.h/winbase.h/intrin.h; `<pthread.h>` в
`brd_lex_vm_blob.c:5-29` — осознанное исключение, но policy слепа); `check_test_hermetic` + токены
(QPC/Sleep/буфер обмена; жёсткие 100 мс assert'ы в fast-гейте: test_mru_win32.c:227, test_recovery_win32.c:376
— перевести на TIMING_ASSERT); fs-токены (CopyFileW/MoveFileW/_wfopen/…) и владельцы по путям, не
по basename; skip-политика Debug-гейта (код 77 сейчас толерируется только в Release).

## Где что лежит

- Полные детали находок (все P2/P3 с file:line, coverage gaps по срезам, «проверено и OK»):
  `docs/notes/audit_2026-12-11.md` — сводка; детальные списки по срезам — scratch этой windows-машины
  `C:\Users\admin\AppData\Local\Temp\bred4_audit\notes.md` (вне репо; для mac-сессии недоступно — при
  необходимости перенести в docs/notes).
- ASan-репро исходного overflow: `C:\Users\admin\AppData\Local\Temp\bred4_audit\repro\`
  (`repro_snap.c` + `repro.bat`, сборка против `build\DebugAsan\bred4_core_test.lib`). После фикса
  репро проходит чисто (replace возвращает 1, ASan молчит) — сам по себе smoke-чек фикса.
- План этапа 1: `docs/notes/plan_p1_fixes_2026-12-12.md`.

## Гейты

После каждого коммита: `build.bat Debug` + `test.bat fast` из корня (`MSYS_NO_PATHCONV=1`). Конец
этапа: `gate.bat`, затем `build.bat DebugAsan` + `test.bat full Asan` (флейк
`sample_minified_h_scroll_frames` известен, не блокер). Release — только по явному указанию.

## Обновление 2026-12-12 (Windows): win32-пакет этапа 4 закрыт, VM-приёмка зелёная

Закрыты все 6 win32 P2 из аудита: `win_prefs_flush` с `PREF_PRINT` (`1331c4f`), reentry-guard
Replace All + disable виджета на время диалога (`8b07796`), геометрия блока/оси каретки в double с
клампом к вьюпорту (`b399041`), проверка `fill_draw_cl` на record-пути (`4c6ef45`), освобождение
HANDLE/HDC осиротевшего воркера печати (`37e6cc1`), NULL-попапы/SetMenu/владение в меню (`2ab7e79`).
План и аудит — `plan_stage4_win32_2026-12-12.md`, `audit_plan_stage4_win32_2026-12-12.md`.
Гейты: Debug 73/73 + perf 4/4, DebugAsan 73/73, `fast` 70/70 после каждого пакета.

**GUI-приёмка в Hyper-V VM (первый прогон).** `tools/accept_vm/`: host-оркестратор + guest-драйвер,
постоянная headless-VM на день (`-CleanupVm` в конце дня), L0-пробы на той же VM PASS×2, затем smoke:
старт → все 6 меню (структура 60 пунктов, NULL-попапов нет) → открытие каждого меню скриншотом →
WAD-attach к нативному окну (`appTopLevelWindow`, `/source` 21.7 КБ) → WM_CLOSE → `flo exit: 0`,
`LEAK` нет. Артефакты: `C:\HyperV\WinRT\projects\bred4win32\results\<vm>\<tag>\`.

**Эксплуатация.** `admin` добавлен в Hyper-V Administrators (после перелогина UAC не нужен; скрипты
скилла больше не требуют `#Requires -RunAsAdministrator`). Hyper-V не имеет WSB-лимита «одна
песочница»; ограничение — RAM/диск. Клон без VMConnect не отбирает фокус/мышь. Параллельные прогоны:
golden readonly + golden-VM Off (жёсткая проверка), свободной RAM ≥ `MemoryGB+2`, machine-wide lock
`projects\<slug>\accept.lock` (PID/TTL, `-CleanupVm` под тем же lock); разные slug независимы.
Грабли: `FindWindowW` с `$null`-заголовком в PowerShell = пустая строка (искать через `EnumWindows`
по PID); живой процесс держит `bred4_dbg.log` (закрывать в `finally`, результат забирать раньше лога).

## Обновление 2026-12-12 (mac): этап 4, mac-пакеты закрыты

Закрыты tty (висячие symlink, growable очередь декодера, SIGTSTP/suspend, `seq_len`, PDF OOM,
клик минибуфера), diag (apache, markup, make, css, `prop_bit`, JSON long capture), mac (Int
overflow, `firstRect`, recovery retire), генераторы (валидация эскейпов, CSS BOM, begin_cache).
Коммиты `ccd167f`…`8b5ffba`; полный Debug 75/75, DebugAsan 64/64, `gen_lex_vm --all --check` 31/31.
Пакет win32 на момент записи не был тронут — закрыт Windows-машиной 12.12 (раздел выше). Живые
приёмки (suspend/`fg`, recovery prompt, IME-окно) — pending до разрешения пользователя. Core-P2 вне
этапа 4 остаются долгом.
