# Handoff: хвосты P3 после P3.3/P3.4

Дата: 2026-10-28. Статус: **реализовано 2026-10-28** (P3.6a/P3.7; см. §7).
Предыдущие этапы: P1/P2 и P3.3/P3.4 закрыты, см. `docs/notes/audit_2026-10-28.md`,
`docs/notes/handoff_p3_width_policy.md`. Последняя проверка кода: Debug `/W4`,
ctest **28/28**.

## 1. Решения по хвостам

- **P3.2 (общие многоюнитовые кластеры) — backlog.** Для целевых языков
  (латиница/кириллица/греческий, японский, китайский), emoji и CJK в обычном тексте
  не нужны:
  - латиница/кириллица/греческий: одна combining-марка укладывается в 1 клетку;
    несколько стековых марок — Zalgo/экзотика, не орфография целевых языков;
  - японский: полноширинные кана/кандзи — 2 клетки, combining dakuten/handakuten
    поглощаются с 0, половинная катакана + дакутэн уже получает 2 клетки отдельным
    правилом;
  - китайский: combining-марок нет, variation selectors поглощаются, база 2 клетки;
  - emoji: ZWJ-компоненты по 2 клетки, skin tone/VS16 поглощаются, RI-пара 2; карта
    суммирует компоненты, wrap раскладывает по слотам.
  Реальный остаток риска — непланируемые сложные письменности (Indic/Arabic) и
  патологические стековые марки. **Триггер возврата:** реальный наезд в PNG/слотах
  на целевом тексте (не «любой multi-unit кластер»). Кандидаты: `glyph_count`,
  потолок ширины, clip/scale; полный GB9a/GB9c — только при решении поддерживать
  Indic/Arabic.
- **Per-font таблицы (Cascadia/Courier) и Win7-проверка — backlog/M8.**
  `brd_width_table.c` сгенерирован из Consolas (`tools/gen_width_table.py`); до
  регенерации 1 клетка гарантирована только для Consolas.
- **P3.5 (поиск/замена, видимый `×`) — отложено до M7.** Там решить, ищется ли
  видимый `×`, нужен ли режим «битый байт»; F3 оставить под Find.
- **P3.4 Stage 2 (configurable glyph policy, D3D/GDI hooks) — backlog.**
  Пояснение — §5.
- **P3.6b (render-кейсы в CI) — закрыт на numeric-уровне:** `test_render_win32`
  (29 кейсов) и `test_render_glyphs` (5) уже в ctest; PNG-эталоны остаются
  env-gated/manual.
- **P3.6c (fuzz/soak) — backlog.** Кодек покрыт random-корпусом, save/snapshot/edit —
  отдельными тестами; комбинированный soak — отдельная задача.
- **Активные работы:** P3.6a (toast-шов) и P3.7 (доки/backlog).

## 2. P3.6a — тестовый шов тостов

### Код

В `src/platform/win32/win_toast.h/.c` добавить под `#ifdef WIN_TOAST_TEST`:

```c
void          win_toast_test_reset(void);
unsigned      win_toast_test_count(void);
const WCHAR  *win_toast_test_last_text(void);   /* NULL/"" если не было */
int           win_toast_test_last_path_off(void); /* 0 = plain message */
unsigned      win_toast_test_duration_ms(void); /* BRED4_TOAST_MS */
```

- Запись делать в `toast_push` **после** проверки пустого текста, но **до**
  `if (!g_wnd)` (`win_toast.c:177`): тесты не вызывают `win_toast_init`, иначе тост
  не наблюдается.
- `win_toast_show_path` уже идёт через `toast_push`, `path_off` сохраняется.
- Severity не вводить: сейчас все тосты info-цвета; API возвращает текст,
  `path_off`, константную длительность. Не добавлять production-поля и не
  рефакторить `win_main.c`.
- `WIN_TOAST_TEST` определить только на тестовых целях, компилирующих
  `win_toast.c`: `test_edit_win32`, `test_edit_matrix_win32`, `test_monkey_win32`,
  `test_monkey_split_win32`. Для `bred4` не определять.

### Тесты (`tests/test_edit_win32.c`)

Сброс счётчика в `env_ensure`/начале теста:

1. `BlockCopyShowsToast` — собрать block selection (как в
   `BlockViaKeyboardCommandsAndTypingDropsIt`), `BRED4CMD_COPY`, проверить текст
   `Block selection: copy/cut arrive in M7.` и что fake clipboard не тронут.
2. `FindEscapeNoEscapeShowsToast` — текст без escape,
   `BRED4CMD_NEXT_UNDECODABLE`, текст `No undecodable byte found.`
3. `FindEscapeWithEscapeIsSilent` — текст с internal escape, next/previous,
   `count == 0`, каретка сдвинулась.
4. Опционально в `test_edit_matrix_win32.Clipboard` — обычный stream-copy не
   порождает тост.

Тосты `win_main.c` (load/save/recovery) остаются manual: нет тестовой цели,
компилирующей `win_main.c`; `test_recovery_win32` не линкует `win_toast.c`.
Рефакторинг `win_main.c` в этом этапе не делать.

### Приёмка

Production-поведение не меняется; `WIN_TOAST_TEST` есть только у тестов;
ctest 28/28, `/W4` чисто.

## 3. P3.7 — доки и backlog

1. `docs/ARCHITECTURE.md` D1: заменить «количество + первая строка» на
   «количество + имя целевой кодировки»; `unrepr_row0` — диагностический,
   UI его не использует.
2. `docs/ARCHITECTURE.md` §11 Tests: отразить фактический набор (28 ctest-целей);
   full ctest — ручной гейт (`build.bat` запускает только `test_core`);
   PNG/visual — env-gated/manual.
3. `docs/PLAN.md` risk table:
   - строка 393: «Coerced widths» → точная таблица `brd_width_cells` + numeric
     slot tests;
   - строка 395: Win7 → deferred M8, per-font/Win7 coverage — backlog;
   - добавить строки: toast-автоматизация (шов + manual), visual/PNG (numeric в
     ctest, пиксели manual), fuzz/soak отсутствует, multi-unit ink overflow
     (P3.2 backlog).
4. `docs/PLAN.md` test strategy: 28 целей, full ctest вручную, PNG manual,
   soak backlog.
5. Backlog entries после текущего escape/fallback пункта:
   - **P3.2**: `comp_count`/`BRD_CLUSTER_MAX_COMP`, риск наезда при шейпинге шире
     `cells`; триггер — реальный наезд на целевом тексте; кандидаты
     `glyph_count`/потолок/clip.
   - **Per-font/Win7**: таблица из Consolas 7.00; Cascadia/Courier/Win7 —
     регенерация/проверка в M8.
   - **Stage 2**: configurable glyph policy/backends (см. §5).
   - **P3.5**: поиск/замена и видимый `×` — M7; F3 под Find.
   - **P3.6c**: deterministic soak `test_brd_soak` (50–200 корпусов, env
     `BRED4_SOAK_ITERS`/`SEED`, decode→edit→save→reload+snapshot) — backlog.
6. `docs/notes/audit_2026-10-28.md`: добавить датированный блок «P3.7
   corrections»: D1/D6/PLAN-утверждения устарели, `test_brd_wtf8` →
   `test_brd_sesc`, `BRED4_PNG_CASE` не существует (актуальны `BRED4_PNG`,
   `_ASSET`, `_PT`, `_ROW`).
7. Historical handoffs: `handoff_escape_save.md` и
   `handoff_acceptance_m5_continue.md` — баннер `SUPERSEDED (2026-10-28)`
   (старый `⊗`/overwide/ctest 21/21/`BRED4_PNG_CASE`);
   `handoff_p3_width_policy.md` — поправить stale `BRED4_PNG_CASE` и отметить
   P3.6/P3.7.
8. `memo.md`: запись в конец через temp + `cat >>`: toast-шов, доки, backlog,
   ctest.

## 4. Что не делаем

- Не трогаем P3.2, per-font/Win7, Stage 2, P3.5, P3.6c.
- Не меняем `build.bat`: full ctest остаётся ручным гейтом; ритм сборки автора
  не меняем.
- Не автоматизируем `win_main.c`-тосты и PNG-голдены; это отдельные задачи.
- `bred4.exe` не запускаем, SVN не трогаем.

## 5. Configurable glyph policy и backend hooks — для чего

Сейчас `src/render/win_edit_glyphs.c` — жёстко зашитая presentation policy:
escape → `×`, TAB → `→`, space → `·`, invisible → `U+FFFD`, флаг `dim`; core
отдаёт только `cells`/`kind`/смещения. Это правильный слой, но политика одна.

**Configurable glyph policy** = вынести таблицу маркеров, стиль
(dim/underline/color), порядок fallback-шрифтов и версию политики (для ключа
`RowCache`) в данные/настройки, чтобы один документ/карта клеток отображался
разными backend’ами и темами без правок core.

**Backend hooks** — методы конкретного backend:

- `glyph_for(kind, cp, show_invis)` — какой glyph/UTF-16 выдать; если в его
  шрифте нет `×`/`→`/`U+FFFD`, выбрать другой маркер/fallback;
- `font_slot(display_cp/cluster)` — базовый/CJK/symbol или цепочка семейств;
  сейчас `cluster_font_slot` смотрит на **оригинальный** codepoint и жёстко
  знает диапазоны;
- `validate_fit(display_cluster, cells)` — естественный advance/ink должен
  влезть в `cells*cell_w`; иначе выбрать другой glyph или сообщить, но **не
  менять клетки core**;
- стиль/цвет — dim, selection, тема, доступность.

**Для чего:** D3D (M8) разделяет DWrite-шейпинг, но может использовать цветные/
bitmap-глифы и другие маркеры; Win7/GDI не имеет автоматического DWrite-fallback
(нужен ручной выбор шрифта по диапазонам), и часть маркеров может отсутствовать/
иметь другую ширину. Display-aware font slot/fallback — место, где `U+FFFD`/
неподдерживаемые скрипты уходят из `FONT_BASE`, чтобы не поднимать baseline
(известное ограничение). Темы/доступность/несколько панелей: политика и её
версия в `RowCache` меняют вид, не затрагивая `BrdDeriv`/`max_cells`.

**Почему backlog:** второго backend’а пока нет; текущая жёсткая политика
корректна для D2D/Consolas и целевых языков, а core-клетки от неё не зависят.
Абстракция без второго потребителя только усложнит код; это M8/Stage 2.

## 6. Проверка следующего этапа

1. `cd E:/cpp/work/bred4`, затем
   `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`; `/W4` чисто (прежние
   C4996/C4100 в `test_brd_doc.c`).
2. Из `build`: full ctest, ожидается **28/28** (новых целей нет; toast-кейсы
   входят в `test_edit_win32`).
3. `bred4.exe` не запускать, SVN не трогать; новые/переименованные файлы — на
   `svn add`/`svn rm` автора.
4. `rg 'BRED4_PNG_CASE'` не находит текущих упоминаний; `rg 'brd_wtf8'` — только
   исторические/legacy, помеченные как исторические.

## 7. Результат (2026-10-28)

P3.6a и P3.7 реализованы. Шов `WIN_TOAST_TEST` (`win_toast.h/.c`) пишет pushes до
проверки `g_wnd`, поэтому тесты видят тосты без `win_toast_init`; `win_toast_show_path`
больше не выходит раньше `toast_push`, так что `path_off` тоже наблюдаем. Макрос включён
только у четырёх тестовых целей с `win_toast.c`. Добавлены тесты `test_edit_win32`
(block-copy, Search→Undecodable с escape'ами и без, `show_path`) и проверка «stream-copy
не порождает тост» в `test_edit_matrix_win32`; `win_main.c`-тосты остаются manual.
Доки P3.7 обновлены (D1/§11, риск-таблица/тест-стратегия/backlog, поправки аудита,
баннеры исторических handoff'ов). Debug `/W4` чисто, ctest **28/28**; `bred4.exe`
не запускался, SVN не трогался.
