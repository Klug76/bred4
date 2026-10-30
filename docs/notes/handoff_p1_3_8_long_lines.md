# Handoff: следующая задача — P1 3.8 (длинные строки: whole-map и raw_len)

> Статус: **закрыто 2026-10-31** — 3.8 и 3.6 сделаны (длинные строки:
> `ensure_map_whole`/`raw_len`; recovery: карантин вместо удаления, liveness
> claim'ов, чтение из одного handle), ctest 30/30; см. запись в `memo.md`.
> Ниже — снимок до работы; следующая очередь — тестовые P1-пункты
> (block-boundary wrap, wrap в monkey, таймауты, `/WX`, ASan).

Дата: 2026-10-31. Все задачи P0 (1.1–1.6) и малая пачка P1 (3.1, 3.2, 3.3, 3.4,
3.5, 3.7, 3.9, 3.10) закрыты. Код приложения менялся; см. `memo.md`.

## 1. Текущее состояние

- **Закрыто:** P0 1.1 (wrap double free), 1.2 (D2D device-loss), 1.3 (recovery
  fan-out), 1.4 (атомарное сохранение), 1.5 (пустая вставка), 1.6 (pool guard);
  P1 3.1/3.2 (контракт ошибок core, `brd_alloc`-шов + OOM-инъекции), 3.3 (cut
  после clipboard), 3.4 (`doc_new` swap), 3.5 (renderer), 3.7 (ENTER-redo EOL),
  3.9 (landmarks), 3.10 (MRU lock).
- **Проверки:** Debug-сборка чистая (новых `/W4` предупреждений нет; известные
  прежние — C4996/C4100 в `test_brd_doc.c`, C4457 в `win_edit_renderer_d2d.c`),
  полный `ctest --output-on-failure -j1` — 30/30, ~48 s.
- **Счётчики тестов:** `test_brd_doc` 87, `test_brd_history` 36, `test_brd_grid`
  23, `test_brd_wrap` 26, `test_brd_gap` 19, `test_edit_win32` 113,
  `test_edit_matrix_win32` 9, `test_mru_win32` 11, `test_recovery_win32` 11,
  `test_render_win32` 40.
- **Правила:** SVN не трогать (коммитит только автор); `bred4.exe` не запускать
  без явного разрешения (тестовые exe — можно); полный ctest — ручной гейт,
  лучше `-j1`. Сборка — `build.bat Debug` из корня рабочей области.

## 2. Очередь (следующая — 3.6)

1. **3.8 — длинные строки** (сделано 2026-10-31; S–M, локально в
   `brd_grid`/`win_edit`): неверная character-column в статус-баре и
   `ensure_map_whole`. Самая компактная из оставшихся.
2. **3.6 — recovery** (S–M): удаление «битых» снимков, liveness claim'ов, TOCTOU.
   Требует решения по политике (карантин вместо удаления), ближе к модели
   состояния.
3. Тестовые P1-пункты: block-boundary wrap, wrap monkey, таймауты, `/WX`, ASan.
4. Дальше — на решение автора: `DocMeta`/`BrdFile`/`BrdDoc` merge, затем разрез
   god objects (`win_edit.c` первым), см. `memo.md` (запись 2026-10-30 о порядке).

## 3. 3.8 — установленные факты (не перепроверять с нуля)

- `BRD_GRID_LINE_LIMIT = 8000` байт (`src/core/brd_grid.h:26`); строки длиннее
  получают оконную карту кластеров, а не полную.
- `rebuild_map` ставит `d->whole = lb.len <= BRD_GRID_LINE_LIMIT && ...`
  (`src/core/brd_grid.c:158`), т.е. у длинной строки `whole == false`.
- `map_covers` (`brd_grid.c:185-193`) при `span == 0` тривиально истинна:
  `hi_end >= first + 0`. Поэтому `ensure_map_common` (`:215`) считает оконную
  карту покрывающей запрос.
- `brd_grid_ensure_map_whole` (`brd_grid.c:235-238`) — просто
  `brd_grid_ensure_map(doc, row, 0, 0)`, то есть для длинной строки возвращает
  **окно**, а не whole-map.
- `brd_grid_char_col` (`brd_grid.c:474-484`) возвращает индекс в `d->clusters`,
  то есть номер кластера **в окне**, а не character column. Для длинной строки с
  окном, начинающимся, например, на клетке 1356, статус-бар показывает ~1356
  вместо ~20000.
- `win_edit_get_caret` (`src/platform/win32/win_edit.c:3430-3447`) пускает в этот
  путь по `line->raw_len <= BRD_GRID_LINE_LIMIT`. `raw_len` — длина **чистой**
  строки (`BrdLine.raw_len`), она не обновляется при активации: строка, выросшая
  вставкой до мегабайт, проходит проверку и получает обрезанную карту/неверную
  колонку.

## 4. 3.8 — шаги

1. **`ensure_map_whole` должен требовать whole.** Вариант: в
   `brd_grid_ensure_map_whole` вернуть `d` только при `d->whole`, иначе NULL
   (обновить контракт в `brd_grid.h:91`). Альтернатива — `span = UINT32_MAX`
   либо принудительный rebuild; NULL проще и не строит лишнюю карту.
2. **`win_edit_get_caret`:** заменить `line->raw_len` на `brd_doc_line_len(doc,
   row)` (active-aware) — это и есть корректная длина строки. Если
   `ensure_map_whole` вернул NULL (длинная строка), оставить `col` байтовой
   колонкой; это принятый fallback из аудита (статус-бар показывает байтовую
   колонку вместо неверной клеточной).
3. **Тесты:**
   - `tests/test_brd_grid.c`: длинная строка (например, 20000 ASCII + CJK-кластер
     или таб) — `ensure_map_whole` возвращает NULL (или `!d->whole`), короткая —
     whole-map; проверить, что `brd_grid_char_col` на полной карте даёт именно
     character column.
   - `tests/test_edit_win32.c`: открыть строку >8000 байт, поставить каретку за
     пределом окна, `win_edit_get_caret` возвращает байтовую колонку (не номер
     кластера в окне). Отдельный кейс: чистая строка, выросшая вставкой (paste)
     за 8000 байт, тоже трактуется как длинная (`raw_len` не должен обмануть).
4. **Доки:** `audit_2026-10-30.md` §3.8 — «Fix (сделан в …)»; §9 строка
   `ENTER redo EOL + landmark shift (сделано); ensure_map_whole/raw_len` сузить
   до сделанного; запись в `memo.md`.

## 5. 3.6 — установленные факты (задача закрыта 2026-10-31)

- `win_recovery_cleanup` (`src/platform/win32/win_recovery.c:811-850`):
  - любой `.brd`, чей заголовок не читается, **удаляется** (`:819-826`), включая
    снимок будущей версии после повышения `REC_VERSION` и слегка повреждённый
    файл. Fix: переименовывать в `<name>.brd.bad` (или `trash/`) с логом, а не
    удалять; версии — миграция по `REC_VERSION`.
  - `.claim` старше `REC_STALE_SECS = 86400` (`:37`) возвращается в `.brd`
    (`:840-847`) без проверки, жив ли процесс-владелец. Имя claim —
    `<base>.<pid>.claim` (создаётся в `claim_next`, `:649+`). Fix: распарсить pid
    из имени и перед reclaim проверить `OpenProcess(SYNCHRONIZE |
    PROCESS_QUERY_LIMITED_INFORMATION)` + `GetExitCodeProcess != STILL_ACTIVE`
    (мёртв/не открывается → reclaim; жив → не трогать).
- `win_recovery_load` (`:512-543`): заголовок читается одним открытием
  (`recovery_read_header`), тело — вторым (`CreateFileW` заново), между ними
  TOCTOU. Fix: одно открытие на header+body.
- Тесты: `test_recovery_win32` (11 кейсов) с temp-dir и `BRED4_RECOVERY_DIR_ENV`;
  снимок «будущей версии» можно собрать вручную (заголовок с другим
  `REC_VERSION`); liveness — либо pid текущего процесса (жив), либо заведомо
  мёртвый pid.
- Учесть: неудачный `recovery_install` в `win_main.c` удаляет claim
  (`win_recovery_delete`), и при pool guard'е (1.6) слишком большой снимок тоже
  удаляется — политика «не терять работу» для этого случая остаётся открытой
  (отмечено в `audit_2026-10-30.md` §2.6).

## 6. Проверка

```
cd E:/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
```

Полный ctest из `build/`:

```
"C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --output-on-failure -j1
```

Ожидание: 30/30, без новых `/W4` предупреждений. Целевые для 3.8:
`test_brd_grid`, `test_edit_win32`, `test_edit_matrix_win32`; для 3.6:
`test_recovery_win32`, `test_brd_snapshot`.

## 7. Полезные ссылки

- Аудит: `docs/notes/audit_2026-10-30.md` (§3.6, §3.8; §9 — очередь).
- Предыдущий handoff: `docs/notes/handoff_p0_1_2_d2d.md` (закрыт, статус в шапке).
- Лог: `memo.md` (последние записи — P1-1/P1-2/P1-3 и очередь рефакторингов).
- OOM-шов для core: `src/core/brd_alloc.h` (`brd_alloc_fail_at`), пример тестов —
  `tests/test_brd_doc.c`, секция «OOM: a failed edit leaves the document
  untouched».
