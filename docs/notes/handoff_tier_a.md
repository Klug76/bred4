# Handoff: ярус A (подсветка) — состояние на 2026-11-07 (история)

Дата: 2026-11-07. Это исторический сводный handoff; подробная хронология —
`docs/notes/handoff_tier_a_2026-11-07.md`. **Текущий вход в продолжение —
`handoff_lex_md_2026-11-12.md`** (Python M7.7, md/V8, V1–V8; этап закрыт).

Статус на 07.11: **A1–A5, A5-tail, A6.1–A6.6 (Debug/Release), A7.1–A7.5, A7.7
сделаны; аудит A1–A5 закрыт (O1/O2/O3/O4/O5/O9/O10); ручная GUI-приёмка
A7.1–A7.5 пройдена; Debug- и Release-гейты 47/47 + perf 3/3.** Дополнительно
07.11: php-корень `text.html.php` (баг `3_in_1.php`), рендер вложенных спанов
(A8 п.10), wheel-zoom не выдёргивает вид к каретке, ленивые квантификаторы
(`+?`) в генераторе и VM, A8: память VM (MD lex 61 → 5 МБ), мега-строки
(кэш B-окна + `kind_map`: поиск скобок 1.1 с → 1 мс; рендер среза по
абсолютным спанам; сид среза повтором B-сканера — строки/комментарии/regex),
находки аудита 1–9.

Следующий шаг на 07.11 был: **A8** (perf/память MD, остальные находки аудита),
затем A9. Оба закрыты: A8 — 07.11, A9 — 12.11 (финальные docs; ручная
GUI/Release-приёмка — по указанию автора).

Документы:
- `plan_tier_a_2026-11-07.md` — весь ярус A (A1–A9);
- `plan_a7_2026-11-07.md`, `plan_a7_5_2026-11-07.md` — A7 и A7.5;
- `plan_a6_audit_2026-11-07.md`, `audit_a1_a5_2026-11-07.md` — аудит;
- `audit_highlight_2026-11-09.md` — ревью `slice_seed` + аудит правок A7–A8;
- `lex_a_scheduler.md`, `lex_perf.md` — планировщик/капы и замеры;
- `lex_a_nested.md`, `lex_a_golden.md`, `lex_a_captures.md` — отчёты;
- `ARCHITECTURE.md` §12, `PLAN.md` M7.5–M7.6, `third_party.md`.

## 0. Быстрый старт

```bat
:: из корня рабочей области
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

`gate.bat release` и запуск `bred4.exe` — только по явному указанию автора.
SVN не модифицировать; таблицы `src/core/lex/types/*` и `brd_lang_table.*`
руками не править.

## 1. Состояние

- **A-таблицы — 13 языков:** JSON, INI, BAT, CSV, HTML, JS, TS, C#, PS, CSS,
  XML, MD, PHP.
  TS/C#/PowerShell остаются B (approx); C#/PS oracle-дампы есть, TS — нет.
- **B-таблицы — 13 языков.** B не пишет `pad` и не запускает A.
- **A/B:** `brd_lex_line` отдаёт A при `row < lex_valid_to` и `len ≤ 32 КБ`,
  иначе B. A пишет `pad` только при полном сканировании строки.
- **Фон:** prime при `win_edit_set_doc` + `TIMER_SCAN`; две панели делят
  doc-level прогресс; репейнт — только при пересечении видимых approx-строк
  (≤1/тик).
- **Скобки (A7.5):** пары и autoClosingPairs — из VS Code
  `language-configuration` в реестре языка; многосимвольные литералы
  (`<!--`/`-->`, `${`/`}`, `<`/`>`). T7.1: A-спаны у всех 13 языков, иначе
  B-спаны (длинная строка/отказ A), без лекса — побайтовый поиск.
- **Реестр языка:** расширения/точные имена/first-line префиксы/пары скобок
  генерируются из `tools/langdefs.py`; sniff — когда имя файла не дало язык.
- **Персистенция:** per-file `lang` в MRU (v2) и recovery (v4); per-type
  карта `[highlight]` + мастер `syntax_highlight` в settings.ini.
- **UI:** View → Syntax, тулбар Syntax ▼ (тултип «Syntax: …»), Tools →
  Settings (Application + Current type). **Тема:** Light/Dark (`BrdTheme`),
  PNG-дамп использует ту же палитру.
- **Golden:** 13 A-языков на вендоренных ассетах; ctest читает только
  checked-in `.gold`, Node/oracle в тестах не участвуют.
- **Диагностика:** `bench_lex` (Windows-only, не в ctest) — 10-МБ замеры и
  `--dump <file> <row> [count]` для спанов строки.

## 2. Последние изменения (A6.6, A7.5, приёмка)

- **A7.5 / T7.1.** `brd_bracket` больше не содержит зашитых пар: берёт их из
  `brd_lang_brackets`; поддерживает многосимвольные литералы, при пересечении
  побеждает длинный. `BrdBracketMatch.len0/len1`, рендер красит все байты
  литерала.
- **Спаны для скобок.** `brd_lex_span_kind_at` — только A, вне watermark
  `false`, скан не запускает; `brd_lex_span_kind_best` — A, иначе B (B-путь
  вынесен из `brd_lex_line`, без A-доскана). Кэш `bracket_refresh` учитывает
  `lex_gen`.
- **GUI-приёмка 07.11** (exe запускался с разрешения автора): меню/тулбар/
  Settings/темы/T7.1. Попутно исправлено:
  - тултипы тулбара были пустыми — `TBN_GETINFOTIP` отдаёт индекс кнопки,
    а не команду; теперь маппинг через `TB_GETBUTTON` (`win_main.c`);
  - после off/on подсветки или смены языка пара скобок не возвращалась без
    движения каретки; `win_edit_lex_refresh` теперь вызывает
    `bracket_refresh`, регресс — `Edit.BracketRefreshAfterLexChange`.
- **A6.6 / Release.** `gate.bat release` — Release 47/47 + perf 3/3.
  `bench_lex` добавлен; цифры — §6.
- **PHP-корень (закрыт 07.11):** html/js/css в php-файлах идут от
  `text.html.php`; баг `string.regexp` в `3_in_1.php` — §5.1.

## 3. Карта кода

```
src/core/lex/
  brd_lex.{h,c}                 фасад A/B: attach, watermark, scan_to/step,
                                tier-B сканер, on-demand доскан,
                                span_kind_at/best
  brd_lex_vm.{h,c}              Pike-VM (A): программы, fast/caps,
                                lookaround, \G, XML-специализации
  brd_lex_vm_tables.{h,c}       ABI + реестр A-грамматик
  brd_lex_tables.h              ABI B-таблиц
  brd_lex_tables_registry.c     реестр B-таблиц
  brd_lang.{h,c}                path/sniff/detect/name/display,
                                brackets/auto_pairs
  brd_lang_table.{h,c}          GENERATED: расширения, имена, префиксы,
                                пары скобок и autoClosingPairs
  types/                        GENERATED: brd_lex_vm_tables_<lang>.c (10),
                                brd_lex_tables_<lang>.c (13)
src/core/brd_bracket.{h,c}      T7/T7.1: пары из реестра, провайдер
                                BrdBracketLex, многосимвольные литералы
```

- Платформа: `win_session` (язык/метаданные), `win_prefs` (настройки),
  `win_ui` (theme/window-wide), `win_main*` (команды/меню/MRU/recovery),
  `win_toolbar`, `win_dlg_settings`, `win_edit_*` (pane, prime, TIMER_SCAN),
  `render/win_edit_renderer_d2d.c`, `render/win_theme.{h,c}`.
- Генераторы: `tools/gen_lex_vm.py` + `tmparse.py` (A),
  `tools/gen_lex_tables.py` + `lexdefs.py` (B),
  `tools/gen_lang_table.py` + `langdefs.py` (реестр языка),
  `tools/make_lex_a_golden.py` (golden).
- Диагностика: `tests/bench_lex.c` → `bench_lex.exe` (Windows-only, CMake
  `if (WIN32)`, не в ctest).

## 4. Инварианты (не сломать)

1. **`pad` — u16 id контекст-стека**, 0 = root, `0xFFFF` = unknown.
   Идентичность: `(parent, state, ext_idx, anchor, caps[128])`;
   `BrdLexVmFrame = {state, ext_idx, anchor, caps}`.
2. **`\G`-якорь живёт в кадре:** push ставит `anchor = конец begin`, pop
   восстанавливает; `\G` сравнивает `pos == anchor`.
3. **Нулевой end только снимает кадр и не двигает позицию**; защита от
   зацикливания — `zero_pos` на пути правил.
4. **BOL-префильтр:** `pos == c->line_start`, не `pos == 0`.
5. **Фон контекста** — последний ненулевой `base_kind` по стеку; span-правило
   красится только `name`/`contentName`, captures — отдельные суб-спаны.
6. **Backref-программы идут caps-путём** (`has_caps=1`); внутренний ref — из
   cap-цепочки, внешний — из ext-атома; `\0` внешне маппится в ext-слот 0.
7. **Lookaround-подпрограммы** получают внешнюю cap-цепочку; захваты наружу
   не пробрасываются.
8. **XML-специализации** (`simple_kind` 5/6/7) используют позиции
   begin-захвата, обязаны лежать в `[line_start, line_limit]`; многострочные
   XML-теги — approximation.
9. **`OP_XML_EMPTY_TAG`** читает продолжение из `in->a`.
10. **Таблицы только через генераторы**; `--check` обязателен; вложенные
    группы нумеруются по открывающей скобке (`_new_cap`/`_finish_cap`).
11. **B никогда не пишет `pad`**; `pad` читается только `< lex_valid_to`;
    при выключенной подсветке `pad` не читается.
12. **`lex_gen++`** — ключ инвалидации рендер-кэшей; тема и настройки языка
    не должны сбрасывать `RowCache` без необходимости.
13. **Core без `windows.h`**; платформа — только Win32-слой; тесты
    герметичны (без фокуса/клавиатуры/окон).
14. **Скобки:** пара ищется по литералам из реестра; скобка под кареткой в
    STRING/COMMENT пары не даёт, литералы внутри них не меняют глубину.
    Провайдер `BrdBracketLex` не должен запускать A-доскан; кап 256 КБ /
    4096 строк.
15. **Кэш скобок** — `(doc_id, content_version, lex_gen, row, col)`;
    `win_edit_lex_refresh` пересчитывает пару.

## 5. Известные баги и ограничения

### 5.1 JS regex в PHP-ветке (исправлено 2026-11-07)

Симптом: в `assets/3_in_1.php` строка 309

```js
.replace(/"/g, '&quot;')
```

воспринималась как открывающая `"`-строку: string-контекст тёк дальше, и
`async` на строке 313 (и весь хвост) красился как строка.

Причина: php-таблица строилась от корня `source.php`, у которого html/js/css
достижимы только из heredoc/nowdoc; html вне `<?php … ?>` красился
php-фолбэком (`<style>` → constant, `#0f172a` → comment). Oracle и golden
для php тоже снимались от `source.php` (`"scope":"source.php"`), поэтому
согласие 98.51% не видело html-части.

Фикс: `LANGS` php → `text.html.php` (`tools/grammars/php/html.tmLanguage.json`,
php-острова — injection `#php-tag`). Результат: `state-depth` skips 440 → 0,
ins 74 728 → 79 073 (+5.8%), golden 98.34% / class 96.3% против корректного
oracle (FP=9, FN=1). Oracle-раннер: `lex_probe1/r3_oracle/dump_oracle.js`
(php → `text.html.php` + алиас `text.html.derivative` → `basic`).

Остаток (осознанно): injection применяется только к корню — `<?php` внутри
JS-строки/атрибута не подсветится; `text.html.php.blade` не вендорена.

Диагностика:

```bat
build\bench_lex.exe --dump assets\3_in_1.php 305 12
```

### 5.2 Прочее

- **T7.1 у всех 13 языков на A** (A7.7); B-спаны остаются фолбэком для длинных
  строк/отказа A. C# 112 FN/54 правила — исправлено 2026-11-10
  (`lex_cs_lookbehind.md`), сейчас 100.00/100.0.
- **JSON-ключи:** color-класс ключа — TYPE, не STRING, поэтому `{`/`[`
  внутри ключа-строки не фильтруется (редкий случай; решение — scope-флаг
  в A-спанах, A7.7/A8).
- **MD:** Release-скан 10 МБ — 5.8 с (~2 МБ/с), память ~71 МБ
  (doc ~66 + lex ~5; до A8 было ~126 МБ / lex ~61). A8.
- **XML multi-line:** guard не даёт OOB, корректной раскраски нет; вариант —
  ext-атомы для end-специализации.
- **O6:** захваты внутри lookaround не видны наружу (в текущих грамматиках
  не требуются).
- **O7:** MD italic/bold/strikethrough и неизвестные fence-языки — осознанные
  ограничения.
- **O8:** размеры таблиц/память; per-language объекты — A8.
- **O11:** golden-драйверы `line[1<<20]` и `strlen` в asset-doc; принято.
- **O12:** Group 0 дублирует span-правило; рендер не страдает.
- **Две панели:** lex-бюджет делится, строки не дублируются, но doc-level
  метки «в этом тике уже сканировали» нет.
- **Персистенция:** MRU v2/recovery v4 несовместимы со старыми файлами
  (сброс допустим); settings.ini v1 совместим.
- **Per-type карта:** до 16 записей; явная «Auto»-запись; удаления оверрайда
  в UI пока нет.
- **Sniff:** литеральные префиксы, не полные `firstLineMatch`-регексы.
- **Ручная приёмка Release** ещё не выполнялась (A9, по указанию автора).

## 6. Цифры

### Golden (порог agreement/class)

| Язык | Agreement | Class | Порог |
|---|---:|---:|---|
| JSON | 100.00% | 99.4% | ≥99.5 / ≥99.0 |
| INI | 100.00% | 100.0% | ≥99.0 / ≥99.0 |
| BAT | 99.72% | 99.3% | ≥99.0 / ≥98.5 |
| CSV | 100.00% | 100.0% | ≥99.0 / ≥99.0 |
| HTML | 100.00% | 94.8% | ≥99.5 / ≥94.0 |
| JS | 99.50% | 99.7% | ≥99.0 / ≥99.0 |
| CSS | 100.00% | 100.0% | ≥99.0 / ≥99.0 |
| XML | 100.00% | 82.7% | ≥99.5 / ≥80.0 |
| MD | 98.99% | 91.5% | ≥98.0 / ≥90.0 |
| PHP | 98.34% | 96.3% | ≥97.5 / ≥95.0 |
| TS | 99.69% | 100.0% | ≥99.0 / ≥99.0 |
| C# | 95.49% | 96.9% | ≥94.5 / ≥96.0 |
| PS | 100.00% | 99.1% | ≥99.0 / ≥98.0 |
| `html_small` | 100.00% | 98.1% | ≥99.5 / ≥94.0 |

Остатки (актуально на 2026-11-10): BAT 2 FN; PHP 9 FP. C#/JS/TS/MD
доведены до 100.00 agree (C# class 100.0, MD 95.8) — см.
`lex_cs_lookbehind.md`.

### Perf (`bench_lex`, 10 МБ, Release-перемер 2026-11-09)

JSON (10 485 479 Б, 10 478 строк):

| | Debug | Release |
|---|---:|---:|
| открытие всего | 1002 мс | 420 мс |
| — doc / cells / attach | 111 / 890 / 0.5 | 16.5 / 409 / 0.2 |
| полный A-скан | 38.0 мс (263 МБ/с) | 13.9 мс (722 МБ/с) |
| память doc/grid/lex | 0.8 / 0.0 / 1.9 МБ | 0.8 / 0.0 / 1.9 МБ |

MD (10 485 750 Б, 1 353 001 строка): Debug-скан 27.3 с, Release 6.15 с
(~2 МБ/с), память +71 МБ (doc ~66 + lex ~5; до A8 — 126 / 61). Подробности —
`docs/notes/lex_perf.md`.

Мега-строки (`assets/sample_mega.json`, 1 МБ в строке; `sample_minified.js`, 2.35 МБ):
поиск скобок 0.3 мс Release (до фикса 1.1 с), первое окно у EOF — сид среза
4.1 / 16.5 мс Release.

Размеры таблиц: MD 13.3 МБ C / 161 611 ins; PHP 6.5 МБ / 79 073;
TS 2.8 / 40 261; C# 2.3 / 33 321; PS 0.4 / 5 198;
HTML 5.2 МБ / 58 742; JS 2.8 МБ / 37 925; CSS 1.5 МБ / 6 877;
XML 37 КБ / 278. Scratch VM — лениво, по длине программы (≤ ~0.9 МБ на
уровень); на MD lex 4.9 МБ.

## 7. Тесты

- `test_brd_lex_a` — 43, `test_brd_lex_a_doc` — 27,
  `test_brd_lex_a_tables` — 15, `test_brd_bracket` — 19.
- `test_brd_lex` — мэппинг/sniff/B, данные реестра скобок;
  `test_brd_mru` (11), `test_session_win32` (15), `test_recovery_win32` (15),
  `test_prefs_win32` (9).
- `test_edit_win32` — `LexPrimeAndBackgroundScan`,
  `BracketHighlightFollowsCaret`, `BracketRefreshAfterLexChange`;
  `test_render_win32` — `theme_change_keeps_row_cache`.
- `test_monkey_*`, `test_hermetic`, `core_pure`, `fs_policy`.
- Debug: fast 46/46, gate 47/47 + perf 3/3.
- Release: `gate.bat release` — 47/47 + perf 3/3.

Тесты не показывают окон; фокус/клавиатура/настройки — только через швы
`win_edit_debug_focus`, `win_edit_debug_modifiers`, `win_find_set_headless`,
виртуальные часы. `bred4.exe` — только с разрешения автора.

## 8. Команды

```bat
:: из корня рабочей области
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c build.bat Release
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c test.bat core
MSYS_NO_PATHCONV=1 cmd /c gate.bat
MSYS_NO_PATHCONV=1 cmd /c gate.bat release   :: только по указанию автора
```

```bat
python -I tools/gen_lex_vm.py --all
python -I tools/gen_lex_vm.py --all --check
python -I tools/gen_lex_tables.py
python -I tools/gen_lang_table.py --check
python -I tools/make_lex_a_golden.py --check
build\test_brd_lex_a.exe --filter=lex_a_golden.markdown
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe --filter=lex_a_golden.*
```

```bat
:: диагностика/замеры (не ctest)
build\bench_lex.exe
build\Release\bench_lex.exe
build\bench_lex.exe --dump assets\3_in_1.php 312 1
```

Debug-лог приложения — `bred4_dbg.log` рядом с exe, не в cwd; после прогона
проверять `flo exit: 0`. Закрывать экземпляры только по PID:
`taskkill //PID <pid>` (без `/F`).

## 9. Что дальше

1. **A8:** остаток — сжатие `AStackNode` (caps[128] в пул), `line_flat` churn,
   тост при `a_oom`, Release-перемер памяти/времени (по указанию автора).
   Закрыто 07.11: память VM (MD lex 61 → 5 МБ, процесс 126 → 71 МБ),
   `line_flat` churn, тост при `a_oom`, находки аудита 1–9. Остаток — скорость
   full-scan MD (first-byte dispatch требует повторного замера), Release-перемер.
2. **A9:** финальные ARCHITECTURE/PLAN/REQUIREMENTS/handoff/third_party,
   ручная приёмка Release (по указанию автора).

## 10. Чек-лист принимающего

- [x] `gate.bat` зелёный; `gen_lex_vm.py --all --check`,
      `gen_lang_table.py --check`, `make_lex_a_golden.py --check` сходятся.
- [x] Release: `gate.bat release` — 47/47 + perf 3/3; `bench_lex` — §6.
- [x] Ручная GUI-приёмка A7.1–A7.5: меню/тулбар/Settings/темы/T7.1;
      исправлены пустые тултипы и refresh пары скобок.
- [ ] Не редактировать `src/core/lex/types/*`, `brd_lang_table.*` вручную.
- [ ] При правке парсера/классов — перегенерировать таблицы, прогнать
      golden, пороги в `test_brd_lex_a.c` обновлять по факту.
- [ ] При правке VM — проверить `\G`/нулевые end/фон и
      `test_brd_lex_a_doc` (инкремент≡полный).
- [ ] При правке scheduler — `lex_a_scheduler.md` и
      `test_edit_win32::LexPrimeAndBackgroundScan`.
- [ ] При правке темы — `theme_change_keeps_row_cache`.
- [ ] При правке языка — `WinSession` precedence per-file > per-type > auto,
      MRU/recovery `lang`, `test_session_win32`/`test_prefs_win32`.
- [ ] При правке скобок — `test_brd_bracket`, T7.1 (A/B-спаны) и
      `Edit.BracketRefreshAfterLexChange`.
- [ ] SVN/`bred4.exe` не трогать; перемещения файлов — файловой системой,
      при коммите подтвердить delete/add.
