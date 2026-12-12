# Аудит плана этапа 4 (2026-12-12)

Аудит `docs/notes/plan_stage4_platform_2026-12-12.md` против кода (read-only, с пробами CSS-блоба).
Вердикт: **approve-with-changes** — механизмы реальны, но часть фиксов неполна, а часть тестов не
различает состояние до/после. Ниже — блокирующие поправки и принятые решения.

## TTY

- **symlink.** `realpath` errno `ELOOP`/`EACCES`/`ENOTDIR`/`ENAMETOOLONG` — сразу false (иначе цикл
  ссылок заменяется файлом); висячие цепочки разрешать до конца с лимитом глубины (~40); относительный
  target без slash в пути ссылки склеивать с `"."`; тест 2 обязан быть висячим (иначе `realpath`
  проходит и pre-fix зелёный), проверять `S_ISLNK(link)` и содержимое target; тест 3 — путь под
  temp-деревом.
- **decoder.** Наивный `realloc` кольца теряет порядок при head != 0 — при росте разворачивать
  (нормализовать head в 0 memmove); `tty_decode_close` освобождает и очередь, и owned-payload'ы
  (quit-путь бросает очередь), идемпотентен; тестовый harness `RecEvent v[64]` не годится для 4096 —
  считать прямыми pop'ами; инвариант в шапке: feed ≤N событий, отдельный flush ≤1. Growable принят с
  этими условиями; app-slicing — резерв.
- **suspend.** Экспортируемый `tty_app_suspend` не может содержать `raise(SIGTSTP)` — тест
  остановится; разделить state-переход (`leave_screen`, сброс transients, `suspended=true`) и
  self-stop в цикле; добавить `suspended` (stray SIGCONT не должен репейнтить); при отказе raw-enter
  на resume ставить `quit` (иначе `tty_main.c` крутится в cooked); сбросить `in_paste`, `paste_hold`,
  `seq_*`, `utf8_hold`, `osc_skip`, `x10_left`, `paste_on/paste_len/paste_pending`; тест: сначала
  `enter_screen`, `out_reset` после resume, второй resume не меняет `enters`, кейс raw_ok=false →
  `failed` и `quit`.
- **seq_len.** Тест: `a.gutter=false`, сначала paint, затем `tty_screen_at(1,0)`; проверять полные
  байты вывода, не только поле.
- **pdf.** Нужен счётчик роста (`..._debug_alloc_count`) для sweep'а и снятие hook'а на выходе;
  валидность PDF — по xref-смещениям, а не только по non-NULL.
- **prompt.** Простая формула ломается на wide-cut: точная схема — `from =
  tty_render_utf8_suffix(buf,len,total-shift)`, `start_cell = total - cells(buf+from)`,
  `byte_at_cell(buf,start_cell+k)`; добавить wide-кейс (40 CJK); клик по метке — guard.

## Diag

- **apache.** Удалить self-close мало: `name_end` (`:113-115`) для `<Directory/>` без пробела даст
  имя `Directory/` → MISMATCHED_TAG; останавливать name на trailing `/`; тест `<Directory/>`.
- **markup.** `invalid_entity` не знает длину строки — добавить `row_len` во все вызовы; тест
  `<a>&\n</a>` → `end == 4`.
- **make.** Comment-only early return (`:139`) не ставит `cont=2` — иначе комментарий-продолжение
  ложно даёт UNCLOSED; `\#` остаётся pre-existing false negative (документировать); restore clamp ≤2.
- **css.** Переход PH_SLASH→NORMAL обязан переразобрать текущий байт (`a{color:red/}`), иначе теряется
  `}`; добавить тест checkpoint-restore (budget-скан сам restore не проверяет).
- **prop_bit.** Тесты «оба ключа → 0» не регрессия; нужны одиночные `{"a":1}`/`{"b":2}` → 1 REQUIRED
  (pre-fix 0). Кап: ordinal 0..63, 64 = нет бита.
- **json.** Глобальный `seen = UINT64_MAX` глушит истинные required для коротких имён — пропускать
  required-имена длиннее лимита захвата, а не всё; бит 7 `last_len` в чекпойнте обязателен с
  intra-row тестом (иначе сериализацию не вводить); добавить `row_len`-семантику.

## Mac

- **recovery.** Adoption не закрывает close/terminate-путь, crash-before-edit и multi-instance
  (второй инстанс усыновит живой контейнер первого); `openDisk` может упасть. Принятое решение:
  **retire** — при `.cancel` после успешного `openDisk` переименовать контейнер из scan-неймспейса
  (`rec-*.brd` → `rec-*.brd.notnow`), данные не уничтожаются, авто-оффер исчезает, twin не
  появляется; при неудаче `openDisk` контейнер остаётся. AppController не в тест-таргете — wiring
  остаётся живой приёмкой, `RecoveryStore.retire` покрыть юнит-тестом.
- **Int overflow.** `(Int.max, Int.max)` — это `NSNotFound` (проходит pre-fix); для append-кейса
  `(Int.max-1, Int.max)`.
- **firstRect** — подтверждён; helper в `EditGeometry` (в тест-таргете), тест top/bottom.

## Генераторы

- **begin_cache.** Три состояния: bare `None` = парсинг begin/end (рекурсия → True); tuple
  `state=None` = `make_state` в процессе (резолв через `state_cache`); failure = `_FAILED`
  (permanent) или `_FAILED_DEPTH(n)` (ретрай только при depth < n). Удалять только свой `bkey`;
  инвариант «нет bare None / state=None в конце успешной сборки».
- **tmparse.** Валидация и в `_esc`, и в `_cls_atom`; noncharacters (`\x{FDD0}` и т.п.) разрешены —
  отклонять только >0x10FFFF и D800-DFFF; `\xHH` — 1-2 hex, серия — UTF-8 байты; **декодировать
  серию в codepoint(s)** (валидный UTF-8 → `Lit`, без нового AST-узла); невалидная серия →
  Unsupported; `\U` — identity; `\u{...}` — unsupported; `\X` — определить. CSS BOM тест — прямой
  lexer (файл с BOM `brd_file` срезает); oracle-golden для BOM не добавлять (oracle трактует `\xEF`
  как U+00EF). Блоб меняется только `brd_lex_vm_blob_css.c`.

## Процесс

- Per-commit гейт — `-L fast` (не `-LE perf`); полный `-LE perf` — в конце этапа; push/rebase после
  коммита; memo + `memo/facts-common.md` A15 (утверждение про 512-очередь неверно для C0/ENTER);
  статусы audit/handoff обновить.
