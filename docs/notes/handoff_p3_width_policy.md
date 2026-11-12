# Handoff: P3 — политика ширины валидных узких кластеров (overwide)

Дата: 2026-10-28. Предыдущий этап: P1/P2 закрыты, см. `docs/notes/audit_2026-10-28.md`.
Цель этой задачи: заменить удалённую font-dependent overwide-подмену нормальной политикой
ширины скриптов, не возвращая смешение `×` (битый байт) и «валидный символ не влез в
моно-сетку».

## 0. Решение (2026-10-28): консервативная core-таблица

Реализован общий принцип вместо Malayalam-only таблицы: 1 клетка — только точное
покрытие основного шрифта, всё остальное — 2 клетки. Переоценка в большую сторону
намеренная.

- `src/core/brd_width.c/h`: `brd_width_cells(cp)` — 1 для кодпоинтов, которые основной
  шрифт (Consolas) реально покрывает с одноместным advance. Таблица генерируется
  `tools/gen_width_table.py` (cmap + hmtx, `round(advance/cell) == 1`) в
  `src/core/brd_width_table.c/h` (114 диапазонов, 2482 кодпоинта). Исключения:
  baseless combining marks и halfwidth-формы — 1; baseless invisibles
  (ZWNJ/ZWJ/BOM/VS) — 2, потому что рисуются как широкий U+FFFD; emoji-модификаторы — 2.
  `EAW W/F` всегда 2; всё остальное, включая Malayalam/Indic/Arabic, отсутствующие
  в шрифте символы, private-use и незанятые кодпоинты, — 2 клетки.
- `brd_cluster_next` берёт `cells` из `brd_width_cells`; половинная катакана
  + дакутэн получает 2 клетки в core; `TAB`/`ESCAPE`/RI/ZWJ/VS16 не менялись.
- Рендерер больше не измеряет ширину: `coerce_segment` и `GetClusterMetrics` для
  ширины удалены, spans заполняются из карты (`left = first_cell*cell_w`,
  `width = cells*cell_w`). DirectWrite остаётся только для шейпинга/отрисовки.
- `×` — только недекодируемый байт; второго marker'а нет.
- Известное ограничение: baseline/fallback-роутинг неподдерживаемых скриптов не менялся.
  Malayalam остаётся в `FONT_BASE`; автоматический fallback DirectWrite внутри
  Consolas-сегмента может, как и раньше, приподнять базовую линию сегмента.
- Проверка: Debug `/W4` чисто, ctest **27/27**. PNG: `temp/malayalam_pre.png` →
  `temp/malayalam_post.png`; `temp/foo3_invis.png` — ромбики 2 клетки, `b`/`c` не
  наезжают; `temp/foo4_numbers.png` — `①–⑩` 1 клетка, `⑴⑵⑶`/`Ⅰ–Ⅴ` 2. Тесты:
  `test_brd_width`, `test_brd_cluster.malayalam_letter_two_cells`,
  `test_brd_cluster.number_forms_and_enclosed`,
  `test_brd_grid.malayalam_letter_and_escape`,
  `test_render_win32.malayalam_letter_two_cells`,
  `test_render_win32.width_regressions`.

## 0a. Фикс регрессий foo3/foo4 (2026-10-28)

Блочный 1-клеточный whitelist заменён точной таблицей покрытия Consolas: Consolas
покрывает блоки неравномерно. `U+2460–2473` (`①–⑩`) есть, `U+2474+` (`⑴`…) нет;
`U+2153–215E` (дроби) есть, `U+2160+` (римские) нет; `U+200C/200D/FEFF/FE0F` в шрифте
есть, но при `show_invisibles` заменяются на `U+FFFD`, которого в Consolas нет
(fallback ≈1.7 клетки). Поэтому ромбики и `⑴⑵⑶`/`Ⅰ–Ⅴ` наезжали на соседей.

- `src/core/brd_invis.c/h`: общий `brd_invis_base(cp)` для `brd_grid.c` (подстановка)
  и `brd_width.c` (ширина 2).
- `tools/gen_width_table.py` + `src/core/brd_width_table.c/h`: статическая таблица,
  runtime без вызовов шрифта. Per-font таблицы для Cascadia/Courier и проверка
  покрытия Consolas на Win7 — backlog/M8.
- `test_render_win32.width_regressions` читает реальные `foo3.txt`/`foo4.txt`,
  находит строки по содержимому (смешанные EOL), проверяет line cells 16/57,
  step widths и слоты; `BRED4_PNG_ROW` добавлен для PNG-диагностики нужного ряда.
- `invisible_clusters_hold_cells` и `stress_noncanonical_sequences` обновлены:
  baseless invisibles — 2 клетки.

Старые разделы ниже (варианты A–D, Malayalam-only) — история проектирования.

## 0b. P3.3/P3.4 закрыты (2026-10-28)

- **P3.3.** `brd_sesc_decode` (бывший `brd_wtf8_decode`) делает счётный и записывающий
  проходы одним кодом, аллоцирует ровно `need + 2`, padding нулевой; `BRD_WTF8_DEC_MAX`
  удалён. Бенчмарк `bench_decode_mem_win32`: 256 MiB ASCII — private +256 MiB (было
  +768), peak 515 MiB (было ~1027); 3×-выход (invalid/CP box) остаётся ~1 GiB
  неизбежно. `tests/test_brd_sesc.c` проверяет точные размеры и аллокацию.
- **P3.4.1.** `brd_sesc_audit` + `brd_doc_validate/verify`: канонический UTF-8, только
  `ED B0..B3 80..BF` как escape'ы, сверка `escape_count`. `count_escapes_in` сужен до
  `ED B0..B3`; snapshot всегда пересчитывает счётчик из тела и отвергает невалидное
  тело; `brd_doc_insert_external_bytes` санитизирует внешний UTF-8 (суррогаты/escape'ы/
  битые байты → U+FFFD). Debug-проверки: загрузка (round-trip decode→encode), save,
  snapshot, вставки; `ASSERT_ESCAPES` дополнен validate.
- **P3.4.2.** `brd_grid_slice_to_utf16` и `BrdSliceCluster` удалены из core; выбор
  глифов/dim — `src/render/win_edit_glyphs.c` (`BrdDisplayCluster`), core отдаёт
  cells/kind/byte offsets. Новый `test_render_glyphs`; PNG `malayalam`/`foo3`/`foo4`
  до/после выноса совпали байт-в-байт.
- **P3.4.3.** `brd_wtf8` переименован в `brd_sesc` (`brd_sesc.c/h`, `test_brd_sesc`,
  suite `sesc`); `BRD_ESC_*` сохранены; текущие доки говорят «UTF-8 + surrogateescape
  (PEP 383)», endpoint исправлен на `ED B3 BF`.
- **Проверка:** Debug `/W4` чисто, ctest **28/28** (добавлен `test_render_glyphs`),
  monkey зелёные; PNG рендера не менялись.

## 0c. P3.6a/P3.7 закрыты (2026-10-28)

- **P3.6a.** Тестовый шов `WIN_TOAST_TEST` в `win_toast.h/.c`: счётчик pushes, последний
  текст и `path_off`, длительность `BRED4_TOAST_MS`; запись идёт до проверки `g_wnd`,
  поэтому тосты наблюдаются без `win_toast_init`. Макрос определён только у тестовых
  целей, компилирующих `win_toast.c` (`test_edit_win32`, `test_edit_matrix_win32`,
  `test_monkey_win32`, `test_monkey_split_win32`). Тесты: block-copy тост, Search→
  Undecodable (тост и тишина на escape'ах), `show_path`/`path_off`, stream-copy в матрице
  без тоста. Тосты `win_main.c` остаются manual.
- **P3.7.** D1/§11 `ARCHITECTURE.md`, риск-таблица/стратегия тестов/backlog `PLAN.md`,
  датированные поправки в `audit_2026-10-28.md`; исторические handoff помечены
  `SUPERSEDED`; `BRED4_PNG_CASE` заменён на фактические env.
- **Проверка.** Debug `/W4` чисто, ctest **28/28**; `bred4.exe` не запускался.

## 1. Где мы сейчас

- P1: `escape_count`/`odd_tail` в `BrdFile`, `is_binary` для UTF-16, snapshot v2,
  статус-бар `×N`/`bin`, удалена overwide-подмена, `odd_tail_shifted`, обрезка preview.
- P2: live-счётчик `BrdDoc.escape_count`, меню `Search` с «Next/Previous Undecodable
  Byte» (без hotkeys), clipboard-политика `U+FFFD` закреплена тестом, проба `is_binary`.
- Debug `/W4` чисто (прежние C4996/C4100 в `test_brd_doc.c`), ctest **28/28**
  (после P3.6a/P3.7 — §0c).
- `×` сейчас означает **только** недекодируемый байт. Валидные символы не подменяются.
- F3 не занята (зарезервирована под Find); навигация к битым байтам — только меню
  `Search`. `bred4.exe` без разрешения автора не запускать; SVN не трогать.

## 2. Проблема

В `coerce_segment` (`src/render/win_edit_renderer_d2d.c`) после P1:

- TAB — клетки карты;
- ESCAPE — 1 клетка;
- `map_cells >= 2` — клетки карты (CJK/emoji/флаги);
- иначе — `lround(w / cell_w)` с потолком 2 и минимумом 1.

Карта (`brd_eaw_cells` → `BrdCluster.cells` → `BrdDeriv`) для малаяламской буквы
`U+0D0A` говорит **1 клетку**: этот диапазон не входит в `brd_uni_eaw_wide`. Но
DirectWrite делает fallback и шейпит изолированный `U+0D0A` шире 1.5 клетки. В
результате:

- рендерер может отдать кластеру 2 клетки (spans/каретка/клики), а карта и `max_cells`
  считают 1 клетку — возможное расхождение;
- либо чернила выходят за свою клетку и наезжают на соседа/EOF-квадрат.

Раньше это лечилось подменой кластера на `×` в 1 клетке (font-dependent эвристика
«измеренная ширина ≥ 1.5 клетки»). Она удалена в P1: она смешивала валидный текст с
битым байтом и не покрывала многоюнитовые кластеры. Теперь политику нужно
спроектировать нормально.

## 3. Воспроизведение

- `assets/acceptance/odd_malayalam.bin` — 3 байта `0A 0D 41`; force **UTF-16 LE**:
  `0A 0D` → `U+0D0A` (MALAYALAM LETTER UU), `41` → нечётный хвост → `×`.
- Старый эталон с двумя `×` (смешение) — история:
  `archive/odd_malayalam_final_pre_p1_2026-10-28.png`.
- PNG-диагностика: `test_render_win32` (env `BRED4_PNG`, `BRED4_PNG_ASSET`,
  `BRED4_PNG_PT`, `BRED4_PNG_ROW`), после решения нужен новый кейс/эталон; старый
  `odd_malayalam` PNG-кейс удалён.
- Текущий `test_brd_grid` проверяет только escape → `×` + `marker=4`; overwide-тест
  `coerce_cells_policy` удалён вместе с подменой.

## 4. Варианты решения

### A. Таблица ширины скриптов в core (рекомендуется)

Дать кластеру 2 клетки в **карте**, а не только в рендерере. Тогда `BrdCluster.cells`,
`BrdDeriv`, `max_cells`, каретка, клики и рендерер согласованы; font-dependent порог не
нужен.

- Где: `brd_cluster_next` (`src/core/brd_cluster.c`) после сборки кластера: если база
  в таблице «комплексных» скриптов и `cells < 2`, выставить `cells = 2` и
  `comp_cells[0] = 2`. Таблица — рядом с `brd_eaw_cells` или в `brd_cluster.c`.
- Начальный объём: **только Malayalam (U+0D00–U+0D7F)** как репро; затем решить,
  расширять ли на другие Indic/Arabic. Не выдавать 2 клетки всем кодпоинтам диапазона
  слепо — только базовым буквам/кластерам, иначе знаки препинания/пробелы поедут.
- Плюсы: карта и рендер совпадают; `×` остаётся только битым байтом; нет шрифтовой
  эвристики; работает для длинных строк и скролла.
- Минусы: меняется модель ширины документа (карта, `max_cells`, тесты, приёмка);
  нужно определить политику для комбинированных кластеров и других скриптов.
- Обязательно проверить: кластер «база + marks» считается одним кластером; `comp_cells`
  суммируется в `cells`; RI/ZWJ/emoji не затронуты; TAB/escape по-прежнему 1/свои.

### B. Clip/scale в рендерере

Оставить карту 1 клеткой, а чернила обрезать/масштабировать в D2D-обёртке.

- Плюсы: модель документа не меняется.
- Минусы: сложная геометрия/клиппинг, возможна потеря части глифа, визуально хуже;
  политика всё равно font-dependent. Не рекомендуется как первый шаг.

### C. Вернуть явный маркер для overwide

Например, тусклый `?`/`○` в 1 клетке с отдельным marker.

- Плюсы: простая защита от наезда.
- Минусы: валидный текст снова выглядит «битым»; это то, что P1 убрал. Допустимо
  только как временная мера, не как целевая политика.

### D. 2 клетки только в рендерере

Не рекомендуется: карта/каретка/`max_cells` разойдутся — именно это и было причиной
удаления подмены.

## 5. Что менять (если выбран A)

- `src/core/brd_cluster.c/h`: таблица скриптов/базовых диапазонов; корректировка
  `cells`/`comp_cells` после сборки кластера.
- `src/core/brd_grid.c`: ничего специально, карта читает `BrdCluster.cells`; проверить
  `all_simple` (кластер с 2 клетками уже не simple), `max_cells`, landmark-окна.
- `src/render/win_edit_renderer_d2d.c`: `coerce_segment` для `map_cells >= 2` уже берёт
  карту — overwide-подмена не нужна; проверить, что измеренная ширина не переопределяет
  карту.
- `src/core/brd_eaw.c`: только если решите добавлять диапазоны в EAW; лучше отдельная
  таблица скриптов, чтобы не менять EAW-семантику.
- Тесты: `test_brd_cluster.c` (cells/comp_cells), `test_brd_grid.c` (карта/`cell_of_col`/
  `col_of_cell`), `test_render_win32.c` (реальный шейпинг: `?`/наезда нет), при
  необходимости новый PNG-кейс с `assets/acceptance/odd_malayalam.bin`.
- Доки: `docs/ARCHITECTURE.md` D6 (текущая политика), `docs/PLAN.md` backlog,
  этот handoff после решения; `memo.md` — запись.

## 6. Приёмка задачи

- Валидный малаяламский кластер отображается по выбранной политике и **не наезжает** на
  соседа/EOF-квадрат.
- `×` на экране — только недекодируемый байт; валидный текст не подменяется.
- Карта, `max_cells`, каретка, клики и h-скролл согласованы (тесты на `cell_of_col`/
  `col_of_cell` и реальный render-кейс).
- Нет font-dependent порога «1.5 клетки» и нет второго значения marker для overwide
  (если политика A).
- Debug `/W4` чисто; ctest 26/26 (или больше); PNG-эталон обновлён, если кейс добавлен.

## 7. Остальной P3 backlog (после overwide)

1. **Многоюнитовые кластеры** (база + marks): `glyph_count`/потолок ширины; сейчас такие
   кластеры не подменяются и при ширине > 2 клеток могут наезжать.
2. **Память декодера** — сделано в §0b: точный двухпроходный размер вместо 3× резерва,
   бенчмарк 256 МБ; growable/raw-adopt не понадобились.
3. **Архитектура** — сделано в §0b: выбор глифа вынесен в `win_edit_glyphs`, `brd_wtf8`
   переименован в `brd_sesc`, добавлены `brd_sesc_audit`/`brd_doc_validate/verify`.
4. **Поиск/замена (M7)**: должен ли видимый `×` находиться поиском; отдельный режим
   «битый байт». F3 оставить под Find.
5. **Тесты**: шов для тостов (`win_toast` peek/log), render-кейсы в регулярном CI,
   fuzz/soak decode→edit→save→reload.
6. **Доки**: D1/D6, риск-таблица, исторические handoff; при изменении ширины —
   `ARCHITECTURE.md` §4/§5.

## 8. Правила работы

- Сборка: `cd E:/cpp/work/bred4`, `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug`; ctest из
  `build`. `cmake` не в PATH — путь из AGENTS.md.
- `bred4.exe` — только по явному разрешению автора; тестовые exe/PNG можно.
- SVN не трогать, коммитов не делать.
- Комментарии в коде — только по-английски и только необходимые.
- `memo.md`: запись в конец через временный файл и `cat <tmp> >> memo.md`.

## 9. Первые шаги

1. Открыть `docs/notes/audit_2026-10-28.md` §7 и P3-таблицу; `src/core/brd_cluster.c`,
   `src/core/brd_eaw.c`, `coerce_segment` в `src/render/win_edit_renderer_d2d.c`.
2. Воспроизвести `assets/acceptance/odd_malayalam.bin` как UTF-16 LE через тестовый PNG/render-путь,
   зафиксировать текущее поведение (наезд/2 клетки).
3. Выбрать политику (рекомендуется A, Malayalam-only на первом шаге) и записать решение
   в этот handoff/PLAN до кода.
4. Реализовать таблицу/корректировку cells, добавить тесты карты и render-кейс.
5. Прогнать Debug `/W4` и ctest; обновить доки и memo.
