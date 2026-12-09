# Handoff: история путей в минибуфере tty (Open / Save As)

Дата: 2026-12-09. Статус: UX обсуждён, аудит плана выполнен 09.12;
**S1–S4 сделаны 09.12, срез закрыт**. Этот файл — вход в срез и
единственный источник плана.

## 0. Как пользоваться

- **Читать перед стартом:** этот файл; код — `src/platform/tty/tty_prompt.c`
  (`mb_history`, `mb_completion`, `mb_splice`, `mb_execute`, `mb_insert`/
  `mb_delete`, `tty_minibuf_begin`), `tty_keys.c` (`event_text`/`event_key` →
  `handle_mode`, `k_binds`), `tty_session.c` (владелец state-файлов,
  `session_abs_path`), `tty_file_io.{h,c}` (`tty_file_expand_path`,
  `tty_file_names_fold_case`, `tty_file_canonical`), `tests/test_tty_app.c`.
- **Персист-политика:** совместимость форматов не поддерживается — новый
  файл можно вводить без миграций.
- **Начинать с S1** (§4). Каждый срез: `./build.sh Debug` + `ctest -LE perf`;
  закрытие среза — полный Debug-гейт + Asan.
- **Живая приёмка** — Terminal.app (pty-обвязка, как в `memo/log-macos.md`
  09.12); запуск интерактивного `br4` — только по разрешению автора.

## 1. Контекст

Сейчас Up/Down в минибуфере: при открытой панели кандидатов — навигация по
кандидатам (заворот); без панели — история, но `mb_history` ранним выходом
ограничена FIND/REPLACE (`tty_prompt.c:827`), поэтому в Open/Save As стрелки
**инертны**. Ctrl+P/Ctrl+N в промпте вообще не обрабатываются (Ctrl-ветка
`tty_prompt.c:930` знает только Ctrl+V). Панель появляется только после
`Tab`; MRU-пути подмешиваются в кандидаты. Интенсивное поведение
readline-мира — стрелки всегда что-то делают — здесь потеряно.

## 2. Решения UX (обсуждение 09.12, два раунда)

| # | Вопрос | Решение |
|---|---|---|
| D1 | Модель | Одна path-история для Open **и** Save As (не per-kind) + prefix-search (fish/zsh `history-search-backward`) + префилл последнего каталога (mc/Far) |
| D2 | Область | Только `TTY_MB_OPEN`, `TTY_MB_SAVE_AS`. `TTY_MB_PRINT_FILE`, `TTY_MB_PRINT`, `TTY_MB_PRINT_PAGES`, `TTY_MB_GOTO` не меняются (стрелки инертны) |
| D3 | Панель vs история | Панель приоритетнее (zsh menu-select): открыта — стрелки двигают кандидатов (как сейчас, заворот); закрыта — история |
| D4 | Up/Down без панели | Up — старше, Down — новее. Down ниже нижней записи **возвращает черновик** — поле, каким оно было до первого Up (readline/vim/fish); пустой черновик = очистка поля. Не «очистить всегда» |
| D5 | Пустое поле + Up | Сначала вставляется **последний каталог** с завершающим `/` (виртуальная запись перед историей); следующий Up — самая свежая запись; Down идёт обратно через неё к черновику. Действует для Open и для Save As с пустым префиллом; при непустом поле не предлагается |
| D6 | Prefix-search | Если поле **отредактировано пользователем** (флаг `edited`, не префилл), первый Up фиксирует префикс (после `tty_file_expand_path`) и фильтрует список; Up/Down листают этот снимок, не пересчитывая его по вставленному тексту. Правка поля сбрасывает снимок |
| D7 | Префилл не префикс | Префилл Save As (путь документа) не считается набранным префиксом: первый Up идёт по всей истории (снимок с пустым префиксом) |
| D8 | Что хранить | Ровно введённую строку (raw, до execute, без раскрытия `~`); ключ сравнения — `tty_file_expand_path` обеих сторон, при неудаче раскрытия — raw; относительные сравниваются буквально |
| D9 | Дедуп/cap | Move-to-front по ключу, без повторов, cap 32 |
| D10 | last_dir | Каталог последней **успешной** файловой операции: open, save (включая Save As) и успешный Print to PDF; отправка в принтер — нет. Персистится (D11) |
| D11 | Персист | `${config}/bred4/paths.ini`: `version=1`, `[paths]`, `last_dir=<escaped>` (опционально) и строки `p=<percent-escaped raw>`, свежие впереди; владелец — `tty_session`, commit — union local-first с дедупом и cap 32 |
| D12 | Регистр | Свёртка как у MRU: простая Unicode-свёртка (`brd_uni_fold` + `brd_sesc_cp_at`/`brd_sesc_seq_len`, рецепт `path_eq_fold` в `brd_mru.c:11`) при `tty_file_names_fold_case()`, иначе байтовое сравнение |
| D13 | Запись истории | Любой непустой путь, исполненный по Enter (включая неудачный open и путь к каталогу); Esc/отмена не пишут |
| D14 | Ctrl+P/Ctrl+N | Алиасы Up/Down внутри минибуфера (mode-local). В редакторе они остаются Find Prev/Next — конфликта нет, т.к. в `TTY_MODE_PROMPT` глобальная таблица не применяется (`event_text`/`event_key` → `handle_mode`) |
| D15 | Печать | Путь Print to PDF в историю **не** попадает (N1), но успешная запись PDF обновляет last_dir (D10) |

## 3. Поведенческая спецификация

Состояние прогулки в `TtyMinibuf`:

- `edited` — поле правил пользователь (сбрасывается в `tty_minibuf_begin`);
- `hist_active` — идём по снимку истории; `hist_sel` — индекс в снимке;
- `hist_dir` — стоим на виртуальной записи last_dir;
- `hist_items[32]` — снимок указателей (история за время промпта не меняется);
- `hist_prefix[4096]` — раскрытый префикс снимка;
- `hist_saved[4096]` + `hist_saved_len` — черновик (поле до первого Up).

Правила:

- **Первый Up** (`!hist_active && !hist_dir`): если `!edited`, поле пустое,
  kind ∈ {OPEN, SAVE_AS} и `path_last_dir` непуст — включить `hist_dir`,
  поле = `last_dir` + `/` (для корня `/` второй слэш не добавлять). Иначе:
  вычислить снимок (`edited ? expand(buf) : ""`, сравнение по D8/D12);
  если совпадений нет — ничего не менять, состояние остаётся неактивным;
  иначе сохранить черновик, `hist_active = true`, `hist_sel = 0`,
  поле = `hist_items[0]`.
- **Up в снимке:** `hist_sel + 1`, если есть; на самой старой не заворачивать.
- **Up с last_dir:** построить снимок всей истории (пустой префикс), если он
  ещё не построен; `hist_active = true`, `hist_sel = 0`. Нет истории — остаться.
- **Down в снимке:** `hist_sel - 1`; с `0`: если `hist_dir` — вернуться на
  `last_dir/`; иначе восстановить черновик и сбросить снимок.
- **Down с last_dir / Down на черновике:** с last_dir — восстановить черновик;
  на черновике — no-op.
- **Любая правка** (`mb_insert` с реально вставленными байтами, `mb_delete`
  с реально удалённым, `mb_splice` из Tab, LCP-ветка `mb_load_candidates`)
  сбрасывает снимок и `hist_dir`, ставит `edited = true`; поле не трогает.
- **Save As с префиллом:** первый Up — вся история (снимок с пустым
  префиксом); Down ниже нижней записи возвращает префилл (D4/D7).
- **Панель:** `Tab`/`Shift+Tab` — как сейчас; при открытой панели Up/Down —
  кандидаты; любой редактирующий ввод очищает панель (существующий
  `mb_clear_candidates`) и сбрасывает историю.
- **Esc:** двухступенчатый, как сейчас; на историю не влияет.
- **Printer/Pages/Print to PDF/GOTO:** без изменений (стрелки и Ctrl+P/N
  инертны).
- **Ctrl+P/Ctrl+N:** тот же путь, что Up/Down, во всех промптах, где стрелки
  что-то делают (D14).
- **FIND/REPLACE:** семантика истории не меняется; Down по-прежнему очищает
  поле (черновик-восстановление — отдельный срез, если понадобится).

## 4. Этапы

### S1 — модуль истории (headless C + unit-тесты) — СДЕЛАНО 09.12

`src/platform/tty/tty_path_hist.{h,c}`:

```c
#define TTY_PATH_HIST_CAP      32
#define TTY_PATH_HIST_TEXT_MAX 4096

typedef struct {
    char   **items;      /* newest first, raw strings */
    uint32_t count, cap;
    bool     fold_case;
} TtyPathHist;

void tty_path_hist_init(TtyPathHist *, bool fold_case);
void tty_path_hist_add(TtyPathHist *, const char *raw);     /* move-to-front, dedupe */
void tty_path_hist_append(TtyPathHist *, const char *raw);  /* load/merge: no MTF */
const char *tty_path_hist_at(const TtyPathHist *, uint32_t idx);
uint32_t tty_path_hist_match(const TtyPathHist *, const char *prefix,
                             const char *out[TTY_PATH_HIST_CAP]);
void tty_path_hist_free(TtyPathHist *);
```

- Зависимости: `tty_file_expand_path` (ключ и префикс) и Unicode-fold из
  `brd_fold_table.h`/`brd_sesc.h`; FS-вызовов нет. Это не «pure без
  зависимостей», а headless: линкуется с `bred4_tty_test_objs`.
- `match`: раскрывает префикс один раз (при неудаче — raw), каждую запись —
  при сравнении; «запись начинается с префикса»; порядок — свежие впереди.
- Санитайз при add/append: без `\n`/`\r`/NUL, длина ≤ 4095 (обрезать);
  при загрузке строку длиннее лимита пропускать.
- Тесты: dedupe/move-to-front, cap, `~`-ключ (`~/x` ↔ `$HOME/x`), неудача
  раскрытия (raw-ключ), относительные буквально, fold в обе стороны
  (Unicode: `Ä`/`ä`), префикс длиннее записи, пустой список, санитайз.
- **Сделано 09.12:** `tty_path_hist.{h,c}` + `tests/test_tty_path_hist.c`;
  CMake — `BRED4_TTY_SOURCES` и `bred4_add_tty_test(test_tty_path_hist)`;
  Debug `ctest -LE perf` 70/70, `fs_policy_tty` зелёный.

### S2 — проводка в минибуфер (tty_prompt.c + tty_app.h) — СДЕЛАНО 09.12

- `TtyMinibuf`: поля из §3 (около `name_sel`); `tty_minibuf_begin` обнуляет
  их через существующий `memset` (`edited = false`).
- Разделить историю: существующую `mb_history` оставить FIND/REPLACE
  (`mb_find_history`), добавить `mb_path_history`; общий диспетчер
  `mb_arrow(a, dir)` (панель → кандидаты, path-kind → path-история,
  иначе find-история). Up/Down и Ctrl+P/N вызывают его.
- Сброс снимка — в точках реальной правки: `mb_insert` (после фильтра
  control-байтов, при `n > 0`), `mb_delete` (после изменения), `mb_splice`,
  `mb_completion` (LCP-ветка мутирует буфер напрямую). `mb_splice` **не**
  трогает кандидатов — Tab-цикл обязан держать панель.
- Запись истории — в `mb_execute` для OPEN/SAVE_AS **до**
  `tty_minibuf_close` (close делает `memset`), включая неудачный save
  (D13). `tty_keys_confirm_resume` → Save As тоже проходит через `mb_execute`.
- `BrdTtyApp`: `TtyPathHist path_hist; char path_last_dir[4096];`
  (`tty_app_init` — инициализация/нули; `tty_app_close` — free).
- Тесты `test_tty_app`: сценарии §3, включая черновик, last_dir, панель↔
  история, Esc, инертность Printer/Pages/Print to PDF/GOTO, Ctrl+P/N.
  Тесты, проверяющие историю, **не должны** зависеть от пользовательского
  `paths.ini`: либо сидировать `a.path_hist` после init, либо ставить
  `XDG_CONFIG_HOME` в temp-каталог до init (как `test_tty_app.c:1713`).
- **Сделано 09.12:** поля в `TtyMinibuf` (`edited`, `hist_active`,
  `hist_dir`, `hist_sel/count/items/prefix/saved`), `mb_arrow` +
  `mb_find_history`/`mb_path_history`, сброс в точках правки, запись в
  `mb_execute` до close, Ctrl+P/N; `test_tty_app` 158/158 (+8 кейсов:
  last_dir, черновик, префикс-снимок, Ctrl-алиасы, инертность печати,
  запись по Enter, Save As, панель).

### S3 — персист paths.ini (tty_session) — СДЕЛАНО 09.12

- `tty_session_load_paths(a)` / `tty_session_commit_paths(a)`; формат D11,
  запись/чтение через `brd_ini_w_*`/`brd_ini_unescape`, FS — только через
  `tty_file_read_bytes`/`tty_file_write_atomic`/`tty_file_make_dir`
  (fs-политика: в `tty_session.c` нет прямых вызовов, см. §5).
- `last_dir` — первая строка `[paths]`; merge: локальный непустой побеждает,
  иначе с диска. Commit не создаёт файл, если история и last_dir пусты.
  Битые строки и невалидные escape пропускаются; cap 32.
- `tty_session_note_path(a, file_path)` — обновить last_dir: канонизировать
  (`tty_file_canonical`, при неудаче — как есть), взять родителя (корень `/`
  — без двойного слэша). Вызовы: успешные `tty_session_open_file`/
  `tty_session_save` (после `session_abs_path`) и успешный
  `TTY_PRINT_OK` в `mb_execute` (PRINT_FILE).
- `tty_app_init`: `tty_session_load_paths(a)` рядом с `load_mru`
  (`tty_app.c:120`); `tty_app_close`: `tty_path_hist_free`.
- `tty_main`: `tty_session_commit_paths(&app)` рядом с `commit_mru`
  (`tty_main.c:61`).
- Тесты: roundtrip, merge двух сессий (порядок и дедуп), cap, escape
  (`%`, `\n`, UTF-8), битая строка, отсутствующий файл, last_dir local-first,
  пустой commit не создаёт файл.
- **Сделано 09.12:** `tty_session_{load,commit}_paths` + `tty_session_note_path`
  (`tty_file_canonical` + родитель), формат `version=1/[paths]/last_dir=/p=`
  через `brd_ini_w_key_escaped`/`brd_ini_unescape`; load в `tty_app_init`,
  commit в `tty_main`; last_dir обновляют open/save/успешный PDF. Тесты
  `test_tty_app` 165/165 (+7: roundtrip, merge local-first, cap 32, битые
  строки, неверный version, open/save/PDF → last_dir, PDF не в истории).

### S4 — доки и приёмка — СДЕЛАНО 09.12

- `docs/keys.md`, блок «Файлы» (~строка 187): Up/Down и Ctrl+P/N — история
  путей Open/Save As; Down возвращает черновик; last_dir на пустом поле;
  prefix-search; панель приоритетнее; Print to PDF/Printer/Pages/GOTO без
  изменений. Блок «Печать» (~201): путь PDF в историю не входит; Ctrl+P
  в редакторе — Find Prev, в минибуфере — Up.
- `docs/keys.md`, блок «Состояние» (~319): добавить `paths.ini`.
  `docs/ARCHITECTURE.md` §13 — это печать, не tty-state: отдельного
  tty-абзаца про state-файлы там нет; при желании — §2.1 (FS-политика).
- `memo/facts-common.md` (tty-абзац, строка 12): `paths.ini` + владелец
  `tty_session`.
- Живая приёмка в Terminal.app: Open Up/Down, Save As (префилл и
  восстановление черновика), last_dir после рестарта, Print to PDF не в
  истории, Esc/панель, Ctrl+P/N; `flo exit: 0`.
- Гейты: Debug `ctest -LE perf`, Asan `ctest -LE perf`; Release — только
  по указанию автора.
- **Сделано 09.12:** `docs/keys.md` (Файлы/Печать/Состояние) и
  `memo/facts-common.md`; Debug 70/70, DebugAsan 58/58; живая приёмка
  pty + Terminal.app — 28/28 (last_dir, история, prefix, Ctrl+P/N,
  Save As prefill/черновик, PDF saved и не в истории, paths.ini,
  рестарт с persisted last_dir/history, `flo exit: 0`); артефакты —
  `/tmp/br4_pathhist/` (snapshots.txt, result.txt, export/out.pdf).

## 5. Риски и замечания аудита

| Риск | Мера |
|---|---|
| Снимок префикса и черновик — самая тонкая семантика | unit-тесты `tty_path_hist_match` + prompt-flow кейсы §3 |
| Состояние «панель/история/черновик» в одном TtyMinibuf | отдельные поля, сброс в begin и на любой реальной правке |
| `~`/относительные и неудача раскрытия | ключ и префикс через `tty_file_expand_path` с raw-фолбэком |
| Регистр | Unicode-fold как у MRU, а не ASCII `tolower` |
| Дубли/шум истории | move-to-front по ключу, cap 32, запись только по Enter |
| FS-политика | gate ищет **голые подстроки** `open(`, `stat(`, `realpath(`, `mkdir(` и т.п. по всем `tty/*.c`, включая комментарии: новых прямых вызовов не добавлять, только `tty_file_*` |
| Утечка приватных путей | локальный state-файл, как MRU/settings; не логируется |
| Тесты читают пользовательский state | сидировать историю или temp `XDG_CONFIG_HOME` |

Замечания аудита, учтённые выше:

1. N1: Print to PDF исключён из истории (D2/D15); last_dir при успехе — да.
2. N2: D4 исправлен на возврат черновика (очистка — лишь пустой черновик).
3. N3: last_dir персистится в `paths.ini`.
4. N4: strict-фильтр (basename-запрос абсолютную запись не поднимает).
5. N5: Ctrl+P/N в промпте свободны (глобальные Find Prev/Next не
   применяются в `TTY_MODE_PROMPT`), режимное различие документируется.
6. `name_sel` перегружен FIND-историей — path-история использует свои поля.
7. `mb_splice` используется Tab-циклом: сброс истории там есть, очистки
   кандидатов там быть не должно.
8. CMake: `tty_path_hist.c` — в `BRED4_TTY_SOURCES` (`CMakeLists.txt:324`),
   unit-тест — `bred4_add_tty_test(test_tty_path_hist)` (~797), prompt-flow —
   в `bred4_add_tty_app_test(test_tty_app)` (~820).
9. Документация: `ARCHITECTURE.md` §13 — печать; state-файлы tty описаны в
   `docs/keys.md` («Состояние») и `memo/facts-common.md`.
