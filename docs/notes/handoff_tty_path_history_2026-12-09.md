# Handoff: история путей в минибуфере tty (Up/Down в Open / Save As / Print to PDF)

Дата: 2026-12-09. Статус: UX обсуждён с автором, решения зафиксированы;
**реализация не начата**. Этот файл — вход в срез и единственный источник
плана.

## 0. Как пользоваться

- **Читать перед стартом:** этот файл; код — `src/platform/tty/tty_prompt.c`
  (`mb_history`, `mb_completion`, `mb_execute`, `mb_insert/mb_delete`),
  `tty_minibuf_begin`, `tty_session.c` (state-владельцы), `tty_file_io.h`
  (`tty_file_expand_path`); тесты prompt-flow — `tests/test_tty_app.c`;
  правила — `AGENTS.md`, `memo/facts-common.md` (TTY-печать, state-файлы).
- **Персист-политика:** совместимость форматов не поддерживается — новый
  файл можно вводить без миграций.
- **Начинать с S1** (§4). Каждый срез: `./build.sh Debug` + `ctest -LE perf`;
  закрытие среза — полный Debug-гейт + Asan.
- **Живая приёмка** — Terminal.app (pty-обвязка, как в
  `memo/log-macos.md` 09.12); запуск интерактивного `br4` — только по
  разрешению автора.

## 1. Контекст

Сейчас Up/Down в минибуфере: при открытой панели кандидатов — навигация по
кандидатам (заворот); без панели — история, но `mb_history` ранним выходом
ограничена FIND/REPLACE (tty_prompt.c), поэтому в Open/Save As/Print to PDF
стрелки **инертны**. Панель появляется только после `Tab`; MRU-пути
подмешиваются в кандидаты. Интенсивное поведение readline-мира — стрелки
всегда что-то делают — здесь потеряно.

## 2. Решения UX (обсуждение 09.12)

| # | Вопрос | Решение |
|---|---|---|
| D1 | Модель | Гибрид: per-field input history (readline/Emacs/vim/mc) + prefix-search (fish/zsh `history-search-backward`) + префилл последнего каталога (mc/Far) |
| D2 | Область | `TTY_MB_OPEN`, `TTY_MB_SAVE_AS`, `TTY_MB_PRINT_FILE`; `TTY_MB_PRINT`/`TTY_MB_PRINT_PAGES` не меняются (стрелки инертны) |
| D3 | Панель vs история | Панель приоритетнее (zsh menu-select): открыта — стрелки двигают кандидатов (как сейчас, заворот); закрыта — история |
| D4 | Up/Down без панели | Up — старше, Down — новее; Down из самой свежей записи **очищает поле** и сбрасывает историю (readline) |
| D5 | Пустое поле + Up | Первым вставляется **последний каталог** с завершающим `/` (mc/Far-prefill, `cd -`); следующий Up — самая свежая запись истории |
| D6 | Prefix-search | Если поле **отредактировано пользователем** (не префилл), первый Up фиксирует префикс (после `tty_file_expand_path`, т.е. `~` раскрыт) и фильтрует список; дальнейшие Up/Down листают этот снимок, не пересчитывая его по вставленному тексту (fish-семантика). Правка поля сбрасывает снимок |
| D7 | Префилл не префикс | Префилл Save As (путь документа) / Print to PDF не считается набранным префиксом: первый Up идёт по всей истории |
| D8 | Что хранить | Ровно введённую строку (raw, до execute, без раскрытия `~`); ключ сравнения — `tty_file_expand_path` обеих сторон (раскрывается только `~`; относительные сравниваются буквально) |
| D9 | Дедуп/cap | Move-to-front по ключу, без повторов, cap 32 |
| D10 | last_dir | Каталог последнего **успешного** open/save (Save As и Print to PDF тоже обновляют; отправка в принтер — нет) |
| D11 | Персист | `${config}/bred4/paths.ini`: `version=1`, `[paths]`, строки `p=<percent-escaped raw>`, свежие впереди; владелец — `tty_session`, commit — union local-first с дедупом и cap 32 |
| D12 | Регистр префикса | Сворачивать при `tty_file_names_fold_case()` (APFS/HFS+), иначе байтовое сравнение — как у MRU |
| D13 | Запись истории | Любой непустой путь, исполненный по Enter (включая неудачный open и путь к каталогу); Esc/отмена не пишут |

## 3. Поведенческая спецификация

- **Open (prefill пустой).** Up: `last_dir + '/'` (если пусто — сразу история);
  следующий Up — `history[0]`, дальше старше; Down — назад; Down с самой
  свежей — пустое поле. Набор символов + Up: префикс-фильтр (снимок);
  вернулись к пустому полю — снимок сброшен.
- **Save As / Print to PDF.** Открываются с префиллом; первый Up — вся
  история (D7); после правки — prefix-search.
- **Панель.** `Tab`/`Shift+Tab` — как сейчас (LCP → цикл, панель); при
  открытой панели Up/Down — кандидаты; любой редактирующий ввод очищает
  панель и сбрасывает снимок истории (существующий `mb_clear_candidates`).
- **Esc.** Двухступенчатый, как сейчас: первый прячет панель, второй
  закрывает промпт; на историю не влияет.
- **Printer/Pages.** Без изменений (стрелки инертны).

## 4. Этапы

### S1 — модуль истории (pure C + unit-тесты)

`src/platform/tty/tty_path_hist.{h,c}`:

```c
typedef struct { char **items; uint32_t count, cap; } TtyPathHist;

void tty_path_hist_add(TtyPathHist *, const char *raw);      /* move-to-front, dedupe */
void tty_path_hist_load_line(TtyPathHist *, const char *raw); /* без move-to-front */
const char *tty_path_hist_at(const TtyPathHist *, uint32_t idx);
uint32_t tty_path_hist_match(const TtyPathHist *, const char *prefix,
                             const char **out, uint32_t cap); /* D6/D8/D12 */
void tty_path_hist_free(TtyPathHist *);
```

- Персистентные записи — raw; ключ (`tty_file_expand_path`) считается на
  лету (список ≤32; HOME меняется редко).
- Санитайз при add: без `\n`/`\r`/NUL (страховка к промпту).
- Тесты: dedupe/move-to-front, cap, `~`-prefix (`~/x` ↔ `$HOME/x`),
  относительные буквально, fold на mac, пустой список.

### S2 — проводка в минибуфер (tty_prompt.c + tty_app.h)

- `TtyMinibuf`: подструктура истории (`hist_sel`, `hist_prefix[4096]`,
  `hist_active`), сброс в `tty_minibuf_begin`; редактирование
  (`mb_insert/mb_delete/mb_splice`) сбрасывает `hist_*`.
- `mb_history` расширить на path-kinds (FIND/REPLACE — не трогать):
  первая Up-ветка (D5), снимок префикса (D6/D7), Down-clear (D4),
  `kb_clear_candidates`+панель (D3).
- `BrdTtyApp`: `TtyPathHist path_hist; char path_last_dir[4096];`
  (`tty_app_init` — пустые; `tty_app_close` — free).
- Тесты `test_tty_app`: сценарии из §3 (пустое поле, префикс, сохранение
  снимка, Down-clear, префилл Save As, панель↔история, Esc, инертность
  Printer/Pages).

### S3 — персист paths.ini (tty_session)

- `tty_session_load_paths(a)` / `tty_session_commit_paths(a)`: формат §D11,
  percent-escape (как MRU), чтение `brd_ini_r_*`, merge union local-first,
  cap 32, битые строки пропускаются; владелец — `tty_session.c`
  (fs-политика: файл пишется только здесь; токен-гейт tty-*.c не нарушать).
- Обновление истории: в точках успешного `open_file`/`save` (и от
  Print-to-PDF успешная запись — hook в `tty_print_to_file` кладёт путь в
  историю? Решение: промпт уже пишет введённый путь по Enter (D13);
  `last_dir` обновляет `tty_session` по успешным open/save).
- `tty_main`: load при старте, commit на выходе (рядом с MRU/prefs).
- Тесты: roundtrip, merge двух сессий, cap, escape, corrupt line,
  отсутствующий файл.

### S4 — доки и приёмка

- `docs/keys.md` (блок «Файлы»): Up/Down — история путей Open/Save As/
  Print-to-PDF, Down-clear, last_dir на пустом поле, prefix-search; панель
  приоритетнее; Printer/Pages без изменений.
- `docs/ARCHITECTURE.md` §13 tty-абзац: `paths.ini` и семантика истории.
- `memo/facts-common.md`: state-файл `paths.ini` + owner.
- Живая приёмка в Terminal.app (pty-обвязка): Open Up/Down, Save As,
  Print to PDF, Esc/панель; `flo exit: 0`.
- Гейты: Debug `ctest -LE perf`, Asan `ctest -LE perf`; Release — только
  по указанию автора.

## 5. Риски

| Риск | Мера |
|---|---|
| Снимок префикса — самая тонкая семантика (fish) | unit-тесты `tty_path_hist_match` + prompt-flow кейсы «Up после вставки текста» |
| Состояние «панель/история» в одном TtyMinibuf | отдельная подструктура; сброс в begin и на любом edit |
| `~` и относительные пути | ключ через `tty_file_expand_path`; тесты `~/x` ↔ `$HOME/x`, относительные буквально |
| Регистр (APFS) | fold по `tty_file_names_fold_case`, тест на mac |
| Дубли/шум истории | move-to-front по ключу, cap 32, запись только по Enter |
| FS-политика | запись paths.ini только в `tty_session.c`; токены-гейт не расширять |
| Утечка приватных путей | локальный state-файл, как MRU/settings; не логируется |

## 6. Открытые вопросы (автору)

1. **Персист vs session-only.** Предлагаю persist (`paths.ini`, D11);
   Emacs по умолчанию session-only, mc/Far персистят. Подтвердить.
2. **Cap 32** — ок? (find-истории у br4 меньше, MRU — 16.)
3. **last_dir на пустом поле** (D5) — принимать? Это «префилл каталога»
   из mc/Far, а не отдельный список каталогов.
4. **Запись неудачных/каталожных путей** (D13) — принимать? Альтернатива:
   писать только успешные open/save.
5. **Save As / Print to PDF обновляют last_dir** (D10) — принимать?
6. **Fold регистра** (D12) — принимать?
7. **Printer/Pages не трогаем** — подтвердить.
