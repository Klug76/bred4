# План этапа 4 — платформенные P2, пакеты mac-машины (2026-12-12, ред. 2)

Источник: `docs/notes/handoff_audit_fixes_2026-12-12.md` (этап 4), `docs/notes/audit_2026-12-11.md`
(P2), аудит плана — `docs/notes/audit_plan_stage4_2026-12-12.md` (обязательные поправки учтены).
Пакет **win32 — Windows-машине** (здесь не собирается). Core-P2, не входящие в этап 4 handoff'а
(`BrdEditInfo.series`, Backspace в TAB, UTF-8→Latin-1, `es_replace_tab_edit`, пустой paste-as-plain,
`col_of_cell` OOM→0, `wrap_sync`, TAB-rewrap, линейный поиск оценочной строки) — долг следующего
этапа.

Порядок: tty-файлы → tty-ввод → diag → schema → tty-lifecycle/render/prompt/pdf → mac → генераторы.
Гейт после коммита: `./build.sh Debug` + `ctest --test-dir build -L fast`; конец этапа — `-LE perf` +
DebugAsan. Живые приёмки (suspend/`fg`, recovery prompt, IME-окно) — только с разрешения пользователя.

## 1. tty_file_io — висячий symlink

`tty_file_io.c:126-127`: `realpath` ENOENT → `target = path` → `rename` заменяет ссылку файлом.

Фикс: `realpath` успех → target; `realpath` ошибка: `ELOOP`/`EACCES`/`ENOTDIR`/`ENAMETOOLONG` →
false с errno (никакого readlink); иначе цикл разрешения ссылок с лимитом 40: `lstat(path)`; если
симлинк — `readlink` (буфер с ретраем, NUL), относительный target склеить с каталогом ссылки
(`"."` при отсутствии `/`), путь = target, повторять; если ENOENT — `strdup(path)`; прочие ошибки
→ false. Каталог target'а отсутствует → `mkstemp`/`rename` ENOENT, ссылка цела.

Тесты `tests/test_tty_file_io.c`: висячий абсолютный target; висячий относительный target в
существующем подкаталоге; висячий target в отсутствующем каталоге (false, `S_ISLNK` цел); цепочка
`a→b→missing` → создаётся `missing`, обе ссылки целы. Все — под temp-деревом.

## 2. tty_decode — очередь не теряет ввод

`ev[512]`, `ev_push` молча дропает (`tty_decode.c:43-51`); 4 КиБ `\r` = 4096 событий.

Фикс: growable (`BrdTtyEvent *ev; uint32_t ev_cap;`), при нехватке — **развернуть кольцо**
(head→0 memmove) и realloc-удвоить; OOM — текущий drop (owning payload освобождается);
`tty_decode_close` освобождает очередь и owned-события, идемпотентен; предельный sanity cap
(1<<20 событий) — только защита от внешнего вызывающего. Шапка: feed ≤N событий, flush ≤1.

Тесты `tests/test_tty_decode.c` прямыми pop'ами (harness `v[64]` не годится): 4096 `\r` → 4096
ENTER; 512 C0 + `ESC[200~data ESC[201~` → BEGIN/PASTE/END; close с pending OSC52 не течёт.
App: 1024 `\r` одним чанком → `doc->line_count == 1025`.

## 3. diag backend-local

- **apache** `brd_diag_apache.c:131-132`: убрать self-close; `name_end` (`:113-115`) останавливать
  на trailing `/` перед `>`. Тесты: `<Directory />` и `<Directory/>` → 0 (сейчас STRAY_CLOSE /
  MISMATCHED_TAG).
- **markup** `:1354-1358,560-567`: `invalid_entity` получает `row_len` (все вызовы) и клампит
  `end`; тест `<a>&\n</a>` → 1 XML_INVALID_ENTITY, `end == len(row 0)` (4).
- **make** `:130-134`: `make_var_scan` сообщает «остановился на #»; cont-строка сканируется;
  comment-only early return (`:139`) ставит `cont=2`; restore clamp ≤2; `\#` — документированный
  pre-existing false negative. Тесты: `SRC = $(wildcard \\\n\tsrc/*.c)` → 0; `A = 1 # c \\\n$(x` →
  0; `X = a \\\n\t$(b` → 1.
- **css** `:85-90`: новая фаза `PH_SLASH` в конец enum; `/`+`*` → comment, `/` на границе чанка →
  отложенно; переход SLASH→NORMAL **переразбирает** текущий байт; row_end → NORMAL; restore-bound
  `:191` → `<= PH_SLASH`. Тесты: `calc(100% / 2)`, `url(//example.com/x.png)`, slash в EOL,
  `a{color:red/}` → 0; бюджетный скан по 1 байту; checkpoint-restore кейс (`/` на границе
  `BRD_DIAG_CKPT_BYTES`).

## 4. diag schema

- **prop_bit** `brd_schema.c:250-271`: глобальный порядковый номер первого точного совпадения имени
  среди effective-членов (`eff_collect` порядок); 0..63, дальше 64; комментарии `brd_schema.h:63-64,
  86-87`. Тесты: `{"a":1}` и `{"b":2}` → по 1 REQUIRED (сейчас 0), оба → 0; усилить
  `schema_oneof_and_ref` (`{"extra":"x"}` → REQUIRED == 1).
- **json long capture** `brd_diag_json.c:159-167`: при `last_over` пропускать enum/range и
  prop_known/child; required — пропускать только имена длиннее лимита захвата (флаг «overlong key
  seen» пробросить в required-check), НЕ глушить всё; `last_over` сериализовать битом 7 байта
  `last_len` в `json_state_save/restore` (restore маскирует длину и бит, границы `p+5+ll`
  пересчитать) + обязательный intra-row чекпойнт-тест. Тесты: 70-байтные enum/minLength/key
  (`required`, `additionalProperties:false`) → 0; короткий required рядом с длинным ключом →
  REQUIRED сохранён.

## 5. tty lifecycle/render/pdf/prompt

- **SIGTSTP/SIGCONT** `tty_app.c:44-49`: флаг-хендлеры; `tty_app_suspend(a)` — только state
  (leave_screen, сброс `in_paste`/`paste_hold`/`seq_*`/`utf8_hold`/`osc_skip`/`x10_left`,
  `paste_on/paste_len/paste_pending`, `suspended=true`); в `tty_app_iterate` — self-stop
  (`SIG_DFL` + `raise` + reinstall) и затем `tty_app_resume(a)` (закрыть/переинициализировать
  `prev`, enter_screen, `needs_paint`, `suspended=false`); отказ raw-enter → `failed` + `quit`;
  stray SIGCONT при `!suspended` игнорируется. Тесты FakeOps: enter→suspend→leave/transients,
  resume→enter+full frame (`out_reset` перед `app_step`), повторный resume без изменений,
  raw_ok=false → failed/quit.
- **seq_len** `tty_paint.h:36`, `tty_render.c:58`: `uint32_t`; тест `a.gutter=false`, paint,
  `tty_screen_at(1,0)->seq_len == 257`, полные байты в выводе (2 кейса: 1-байтная и 3-байтная база).
- **PDF** `tty_print_pdf.c:532-537`: `tounicode.err → out.err`; модульный ordinal-hook роста
  `TtyBuf` + `..._debug_alloc_count()`; sweep с валидацией xref (offset != 0, `<n> 0 obj`) и
  снятием hook'а.
- **prompt** `tty_prompt.c:1163-1168`: точная suffix-схема (`from = tty_render_utf8_suffix`,
  `start_cell = total - cells(buf+from)`, `byte_at_cell(start_cell + k)`), `cell<0 → 0`; тесты:
  6→27, 79→100, метка→0, wide-кейс 40 CJK.

## 6. mac

- **Int overflow** `EditState+Composition.swift:103,362`: `clampedByteRange` (start=min(loc,total);
  end=start+min(len,total-start)); cap 4096 после. Тесты: `(1, Int.max)`, `(Int.max-1, Int.max)`,
  `substring(1, Int.max)`, `(Int.max-1, 2)` — без трэпа.
- **Recovery «Not now»** `AppController.swift:379-381`: после успешного `openDisk` — retire
  контейнера из scan-неймспейса (`RecoveryStore.retire`: rename `rec-*.brd` → `rec-*.brd.notnow`,
  атомарно, вне `.brd`-фильтра); неудача `openDisk` → контейнер остаётся. No-arg ветка — без
  изменений. Тест `test_recovery_mac.swift`: retire скрывает кандидата, файл остаётся; wiring
  AppController — живая приёмка (не в тест-таргете).
- **firstRect** `EditView.swift:1673-1688`: helper `EditGeometry.viewRect(fromPainter:viewPxH:
  scale:)` (y = (pxH - painterY)/scale), использовать в `firstRect`; тест `test_edit_mac.swift`
  top/bottom + width/height.

## 7. Генераторы

- **begin_cache** `gen_lex_vm.py:2135-2146,2282-2292`: три состояния (bare `None` — парсинг;
  tuple state=None — make_state; `_FAILED`/`_FAILED_DEPTH(n)` — отказ, depth-ретрай при меньшей
  глубине); удалять только свой `bkey`; инвариант в конце успешной сборки. Селфтест `--selftest`
  (вызов из `check_generated_tables.cmake`, `-I -B`): тот же bkey depth 128 → False, depth 0 →
  True+1 правило; ни одного bare/state-None.
- **tmparse** `tools/tmparse.py:462-474,548-560`: валидация в `_esc` и `_cls_atom` (невалид →
  `unsupported = "escape-…"`); `\uHHHH` ровно 4, `\x{...}` 1-8 hex закрыт, ≤0x10FFFF, не
  суррогат; noncharacters разрешены; `\U` = identity `U`; `\u{...}` = unsupported; `\X`
  сохранить как сейчас; `\xHH` (1-2 hex) серия → UTF-8-декод в codepoint(s) (`\xEF\xBB\xBF` →
  U+FEFF), невалидная серия → Unsupported. Селфтест всех форм. Перегенерировать только CSS-блоб;
  прямой lexer-тест CSS BOM (не через файл — `brd_file` срезает BOM; oracle-golden для BOM не
  добавлять); `gen_lex_vm.py --all --check`.
- Обновить `memo/facts-common.md` A15 (512-очередь не верна для C0/ENTER), статусы audit/handoff.

## Гейт

После пакета: Debug + `-L fast`, push (`git pull --rebase`). Конец этапа: `-LE perf`, DebugAsan,
memo-запись.
