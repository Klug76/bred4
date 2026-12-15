# Аудит E1 tty-плана: MRU encoding и open/reload

Дата: 2026-12-15. План: `plan_tty_parity_2026-12-15.md`, этап E1.
Независимый статический аудит по коду, без сборки и правок. Вердикт:
**approve-with-changes**.

## Подтверждено

- `BrdMruEntry.encoding` уже парсится, сериализуется, мержится и покрыт
  тестами; `brd_mru_touch(path, NULL)` сохраняет encoding/lang/view, а
  `view_copy` с NULL ничего не сбрасывает.
- Для Open Recent нужен `brd_file_from_mem_force` (BOM matching consumed,
  foreign BOM — данные): сохранённый view-якорь снят под эту
  кодировку/BOM. Обычный Open — detect + `from_mem_enc`, BOM побеждает.
- `BRD_ENC_AUTO`/невалидное значение нельзя передавать в force-декодер;
  нужен fallback в auto.
- После open надо писать фактическую (BOM-resolved) кодировку; после
  save — `s->encoding`, а не `file->encoding`.
- Reload должен идти через общий worker с текущей кодировкой сессии;
  Reload As (E2) — тот же worker с AUTO/явной кодировкой.

## P1 — до реализации

**P1.1. `pending_mru` — индекс, который ломается после Save As.**
`TTY_ACT_OPEN_RECENT` запоминал индекс MRU, а грязный confirm для
untitled открывает Save As; успешный save делает `brd_mru_touch` и
сдвигает индексы. После `y` открывался не тот файл (и E1 взял бы не ту
кодировку). Решение: на действии снять стабильную копию `path` +
нормализованную кодировку, использовать её в `confirm_resume`; индекс не
хранить. Регрессионный тест: MRU `[b, a]`, грязный untitled, Open Recent
на `a`, `y`, Save As `c` — должен открыться `a`, не `b`.

**P1.2. Не зафиксирован контракт encoded/actual.**
План называл семантику win/mac-паритетом, но win после обычного auto
open хранит AUTO, mac — фактическую кодировку. Решение: **mac-like
actual** — после auto open в MRU пишется фактическая BOM-resolved
кодировка; plain Open её игнорирует и перезаписывает фактической;
Open Recent с валидной сохранённой кодировкой форсит её; AUTO/невалидное
— auto. Save пишет `s->encoding`. Доки и тесты должны говорить это
явно, без «win parity».

## P2 — в план

1. **Один worker**: `tty_session_open_file_enc(a, path, enc)`; обычный
   `tty_session_open_file` = AUTO; `tty_session_reload` =
   `reload_as(s->encoding)`; `tty_session_reload_as` — публичный для E2.
   Грязные confirm'ы (`OVERWRITE` n, `RELOAD` y) наследуют поведение.
2. **Запись encoding в MRU**: после `brd_mru_touch(path, NULL)` скопировать
   entry в стек, выставить `.encoding`, вызвать `brd_mru_touch`/`update_view`
   с копией; не передавать zeroed-entry (сбросит view/lang) и не
   алиасить указатель из `m->items`. `used_ft` получает `top+1` повторно —
   безвредно.
3. **MRU commit при недоступном локе**: tty писал диск без lock, что
   позволяло двум инстансам терять записи. Win в таком случае не пишет;
   tty тоже должен пропускать commit (memory остаётся).
4. **Тесты**: ASCII+CP866 (stored ≠ detected), plain Open игнорирует
   stored и перезаписывает entry, Reload держит forced encoding,
   save/save-as обновляют MRU из `s->encoding`, dirty Open Recent +
   Save As (P1.1), UTF-16 BOM, commit без lock. Использовать per-test
   `XDG_CONFIG_HOME` и канонические пути; core-тесты MRU уже есть.

## P3 — желательно

- До E2 у пользователя нет in-app спасения от устаревшей stored
  кодировки, кроме plain Open/правки `mru.ini`; зафиксировать в рисках.
- E2/E3: `reload_as` уже будет; Save As должен менять
  `s->encoding`/`s->bom` до `tty_session_save` и откатывать при
  cancel/failure.
- Обновить устаревший комментарий `tty_session.h` («without MRU») и
  согласовать `docs/PLAN.md` с actual-семантикой.
- Не редактировать `tests/test_edit_replay_data.c` (генерируется из
  истории).
