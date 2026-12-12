# Handoff — аудит 2026-12-11: этапы 2–4 закрыты (mac), следующий — win32 + policy

Состояние на конец 12.12 (mac-машина). Дополняет и заменяет как «текущий» документ
`handoff_audit_fixes_2026-12-12.md` (его писали на Windows после этапа 1; в конец того файла добавлен
статус этапа 4 по mac). Читать вместе с отчётом аудита `docs/notes/audit_2026-12-11.md` и планами
этапов 3–4 с их аудитами. Memo: `memo/log-macos.md` (этапы 2, 3, 4, живая приёмка 4).

## Что закрыто

- **Этап 1 (Windows, 12.12):** P1 ×2 — heap overflow в `brd_doc_replace_block` и tty-детект
  кодировок без BOM; bat `^`-продолжения (P2) + коррекция аудита. Коммиты `2d96f38`, `2d1a094`,
  `9bca4f3`, `b4e8fb2`.
- **Этап 2 (mac):** сходимость лексера — вторая правка ниже головы скана при активном replay и jump
  на незаписанный `pad[old]`. `4644b37` (+`0a1d1b7` — tty-тесты после pull'а P1, `f63f284` — memo).
- **Этап 3 (mac):** checkpoint-гигиена производных кэшей — insert_range не сбрасывал checkpoint;
  junction-guard ловил только continuation; смена tab не чистила landmarks. `5b34ffc` (план+аудит),
  `b411133`, `f55daef`.
- **Этап 4 (mac-пакеты):** 17 P2 из tty/diag/mac/генераторов. `f226fa2` (план+аудит), затем
  `ccd167f` symlink, `cf397ad` очередь декодера, `b577eed` diag-бэкенды, `71e5ad4` schema,
  `cab2557` seq_len/клик минибуфера, `d240bc0` SIGTSTP, `3d48988` PDF, `ee29a0e` mac,
  `8b5ffba` генераторы, `4dda049` memo/статус, `a56c358` живая приёмка.

Гейты: полный Debug 75/75, DebugAsan 64/64, fast 72/72 после пакетов, `gen_lex_vm --all --check`
31/31, `test_brd_lex_a` 69/69. Живая приёмка pty: suspend/resume (SIGTSTP→T/cooked→SIGCONT→raw),
1024 `\r` одним write (очередь не теряет), сохранение через висячий symlink, Print to PDF (xref
валиден); `bred4_mac_smoke` — ok. GUI-приёмки (IME-окно, recovery NSAlert) не запускались.

## Ключевые контракты, которые теперь действуют

- **Лексер:** `a_old_valid_to` клампится до `min_row` правки, если она ниже головы при активном
  `a_converge`; `a_spans_cache_commit_above` не поднимает STALE/OLD выше watermark; jump
  возобновляется с `old - 1` по `pad[old - 1]` (pad самого watermark не писан).
- **Производные:** checkpoint и landmarks — заявка «граница кластера»; `brd_deriv_boundary_at(lb,
  byte)` (не continuation, не Extend/ZWJ/RI) проверяется в `known_cell`, в ck-seed `rebuild_map` и у
  обоих потребителей marks (`brd_deriv_seed`, `mark_seed`) с откатом к предыдущей метке.
  `insert_range_prepare` забывает checkpoint при `ck_byte >= col`; `set_tab_size` немедленно чистит
  checkpoints и marks (defense — `version`+`tab_size`).
- **tty:** atomic save разрешает висячие symlink до цели (цепочки ≤40, ELOOP/EACCES → false);
  очередь декодера growable (реверс кольца, close чистит очередь и owned, cap 1M); suspend —
  флаг-хендлер, `tty_app_suspend/resume` (leave/enter, сброс partial input/paste, полный кадр),
  отказ raw на resume → `failed`+`quit`; `BrdTtyCell.seq_len` 32-битный; клик минибуфера идёт
  через suffix-сдвиг рендера; PDF валит документ при ошибке ToUnicode (шов
  `tty_print_pdf_debug_fail_alloc_at` — только тесты).
- **diag:** apache не знает self-closing (`<Directory />` — обычный тег, name_end режет trailing
  `/`); entity-спан клампится по row_len; make сканирует переменные на continuation-строках
  (comment-cont — отдельное состояние); CSS `/` — делимитер, комментарий только `/*` (фаза
  `PH_SLASH`, restore-bound); `prop_bit` — глобальный ordinal по effective-членам; JSON-захват
  >64 байт — префикс: content/name-проверки пропускаются, required — только имена длиннее лимита,
  флаг переживает intra-row checkpoint (бит 7 `last_len`).
- **mac:** диапазоны IME клампятся без переполнения Int; `firstRect` конвертирует painter-y-up в
  flipped-local через `EditGeometry.viewRect`; «Not now» переименовывает контейнер в `.notnow`
  (scan-неймспейс `.brd` его больше не видит).
- **генераторы:** hex-эскейпы валидируются (4 цифры `\u`, закрытый `\x{...}`, ≤0x10FFFF, не
  суррогат; noncharacters разрешены; `\U` — литерал U; серия `\xHH` — UTF-8-последовательность);
  `begin_cache` различает in-progress/failed-permanent/failed-depth, ретрай только с меньшей
  глубины. Перегенерированы `brd_lex_vm_blob_{css,html,latex,md,php}.c`.

## Дальше (в порядке)

1. **Win32-пакет этапа 4** (Windows-машине; здесь не собирается): `win_prefs_flush` без
   `PREF_PRINT` в маске (`win_prefs.c:1039-1075`); NULL-попапы/утечка `SetMenu`
   (`win_main_menu.c:243-267,341-349`); float-геометрия выделения (`win_edit_renderer_d2d.c:
   1610-1611,1707-1709` — перевести в double); `fill_draw_cl` без проверки на write-пути
   (`:2010`); reentrant Replace All (`win_find.c:634-648`); утечка HANDLE/HDC orphan-воркера
   (`win_print_gdi_window.c:325-356`). Regression-тест на каждый, гейт — как в том handoff'е.
2. **Core-P2, не входившие в этап 4 handoff'а (долг):** `BrdEditInfo.series` — сырой указатель в
   перемещаемый пул (`brd_edit_block.c:1395-1481`, `brd_edit_clip.c:345-406`, mac
   `EditState+History.noteEdit`); Backspace внутри TAB (`brd_edit_core.c:1386-1408`); битый UTF-8 →
   Latin-1/C1 и `C0 80` → NUL (`brd_edit_core.c:1914-1924`); `es_replace_tab_edit` оставляет
   удалённый TAB при отказе вставки (`:486-529`); пустой paste-as-plain поверх BLOCK/оси
   (`brd_edit_clip.c:445-468`); `col_of_cell` OOM → колонка 0 (`brd_edit_clip.c:346,388` +
   `brd_doc.c:1550`); `wrap_sync` считает «каретка видна» после сброса раскладки
   (`brd_edit_wrap.c:298-330`); квадратичный TAB-rewrap (`brd_wrap.c:380-383`); линейный поиск
   оценочной строки за тик (`brd_wrap.c:1598-1612`).
3. **Этап 5 — policy-харденинг:** `check_core_pure` deny-by-default (сейчас только
   windows.h/winbase.h/intrin.h; pthread в `brd_lex_vm_blob.c:5-29` — исключение, но policy слепа);
   `check_test_hermetic` + токены (QPC/Sleep/буфер обмена; жёсткие 100 мс assert'ы
   `test_mru_win32.c:227`, `test_recovery_win32.c:376` → TIMING_ASSERT); fs-токены
   (CopyFileW/MoveFileW/_wfopen/…) и владельцы по путям, не по basename; skip-политика Debug-гейта
   (код 77 сейчас толерируется только в Release).
4. **GUI-приёмка mac** (нужен рабочий стол): окно кандидатов IME после `firstRect`, NSAlert
   «Not now» + следующий запуск без stale-offer. Живая pty-приёмка уже зелёная.

## Координация и грабли

- Две машины: перед push — `git pull --rebase`, force-push только при необходимости.
- **Serena:** `.serena/project.yml` пишет CRLF; LF-файлы (большинство `src/platform/tty`,
  `src/core/diag`, `tests/*.c`, `tools/gen_lex_vm.py`) править НЕ через Serena либо нормализовать
  (`perl -pi -e 's/\r$//'`, затем вернуть CRLF для CRLF-файлов) и сверять `git diff --numstat`.
  CRLF-файлы (большинство `src/core/*.c`, `tests/test_brd_lex_a_doc.c`, `tools/tmparse.py`) Serena
  сохраняет.
- Генераторы: после правок `tools/*.py` — `python3 -I tools/gen_lex_vm.py --all` (пишет блобы) и
  `--all --check`; таргет `gen_lex_vm` в CMake ручной, блобы в репо. Oracle-golden для CSS BOM не
  добавлять (`\xEF` в oracle = U+00EF; файл с BOM `brd_file` срезает) — CSS BOM проверен
  парсер-пробой и `test_brd_lex_a`.
- Известные хвосты: контейнеры `.notnow` не убираются (нет UI/свипа); multi-instance recovery не
  координируется (retire без проверки владельца); окно двойной остановки между `SIG_DFL`/raise и
  переустановкой хендлера (микросекунды, задокументировано кодом); PDF-OOM шов process-global —
  только тесты, снимать после каждого прогона.

## Где что лежит

- Аудит: `docs/notes/audit_2026-12-11.md` (P1 ×2, P2 ×23, ~130 P3; полный P3-список — в scratch
  Windows-машины `C:\Users\admin\AppData\Local\Temp\bred4_audit\note.md`, вне репо).
- Планы/аудиты: этап 1 — `plan_p1_fixes_2026-12-12.md`; этап 3 — `plan_stage3_checkpoint_2026-12-12.md`
  + `audit_plan_stage3_2026-12-12.md`; этап 4 — `plan_stage4_platform_2026-12-12.md` +
  `audit_plan_stage4_2026-12-12.md`.
- Memo: `memo/log-macos.md` — этапы 2, 3, 4 и живая приёмка 4; `memo/facts-common.md` A15 обновлён
  (growable-очередь декодера).
- Приёмка 4: сценарии — suspend/resume, плотный ввод, висячий symlink, Print to PDF; харнесс жил вне
  репо (`/tmp`), в репозиторий не входит.
