# Handoff: ярус A (подсветка) — состояние 2026-11-07

> **Актуальный сводный handoff — `handoff_tier_a.md`.** Этот файл —
> подробная хронология и приложение.

Дата: 2026-11-07. Статус: **A1–A5, A5-tail, A6.1–A6.6 (Debug/Release), A7.1–A7.5,
A7.7 сделаны; аудит A1–A5 закрыт (O1/O2/O3/O4/O5/O9/O10); ручная GUI-приёмка
A7.1–A7.5 пройдена; Debug- и Release-гейты 47/47 + perf 3/3.**
Позже 07.11: аудит подсветки и фикс php-корня (`text.html.php`, баг
`3_in_1.php`) — §6; A7.7 (A-таблицы TS/C#/PS, ленивые квантификаторы) —
`plan_a7_7_2026-11-07.md`; находки аудита внесены в A8 плана.
Следующий — **A8** (perf/память MD), затем A9 (финальные docs, ручная приёмка
Release — по указанию автора).

Читать первым этот файл. Документы:
- `docs/notes/handoff_tier_a.md` — сводный актуальный handoff;
- `docs/notes/plan_a7_2026-11-07.md` — A7: реестр, персистенция, UI, тема, T7.1;
- `docs/notes/plan_a7_5_2026-11-07.md` — A7.5: скобки по спанам и
  language-configuration;
- `docs/notes/plan_a6_audit_2026-11-07.md` — закрытие аудита и A6;
- `docs/notes/lex_a_scheduler.md` — контракт планировщика/капов (A6.2–A6.4);
- `docs/notes/lex_perf.md` — замеры 10 МБ Debug/Release (`bench_lex`);
- `docs/notes/plan_tier_a_2026-11-07.md` — весь ярус A (A1–A9);
- `docs/notes/audit_a1_a5_2026-11-07.md` — аудит и статусы находок;
- `docs/notes/lex_a_nested.md`, `lex_a_golden.md`, `lex_a_captures.md` —
  отчёты и golden-цифры;
- `docs/ARCHITECTURE.md` §12 — слои, pad/watermark, планировщик, тема.

SVN и `bred4.exe` не трогались. Запуск exe — только с разрешения автора.

## 1. Где мы сейчас

- **A-таблицы есть для 13 языков:** JSON, INI, BAT, CSV, HTML, JS, TS, C#, PS,
  CSS, XML, MD, PHP.
- **Вложенные грамматики инлайнятся** в таблицу корневого языка:
  HTML↔JS/CSS, PHP↔HTML, MD fences; `$self`/`$base` разрешаются генератором,
  grammar id в кадре нет.
- **A/B:** `brd_lex_line` отдаёт A при `row < lex_valid_to` и `len ≤ 32 КБ`,
  иначе B. B не пишет `pad`; A пишет `pad` только при полном сканировании
  строки.
- **Фон работает:** prime при `win_edit_set_doc` + `TIMER_SCAN`; две панели
  делят doc-level прогресс, репейнт — только при пересечении видимых
  approx-строк (≤1/тик).
- **Скобки:** пары и autoClosingPairs в реестре языка (VS Code
  `language-configuration`, многосимвольные литералы); T7.1 — A-спаны, иначе
  B-спаны (длинная строка/отказ A), без лекса — побайтовый поиск.
- **Реестр языка:** расширения/точные имена/first-line префиксы генерируются
  из `tools/langdefs.py`; sniff включается, когда имя файла не дало язык.
- **Персистенция:** per-file `lang` в MRU (v2) и recovery (v4); per-type
  карта `[highlight]` + мастер `syntax_highlight` в settings.ini.
- **UI:** View → Syntax, тулбар-кнопка Syntax ▼, Tools → Settings
  (Application + Current type). **Тема:** Light/Dark (`BrdTheme`), PNG-дамп
  использует ту же палитру.
- **Golden:** 13 A-языков на вендоренных ассетах. Agreement 99–100% кроме
  MD 98.99 (17 FN), PHP 98.34 (9 FP, 1 FN), C# 95.49 (112 FN, 54 правила с
  неограниченным lookbehind) и TS 99.69 (2 FN); class: JSON 99.4,
  INI/CSV/CSS 100, HTML 94.8, JS 99.7, XML 82.7, MD 91.5, PHP 96.3, BAT 99.3,
  TS 100.0, C# 96.9, PS 99.1.
- **Ассеты герметичны:** `tests/assets/lex_a/{src,oracle}` вендорены
  (highlighting-tests MIT + малые семплы + oracle-дампы); ctest читает только
  checked-in `.gold`; Node/oracle в тестах не участвуют.

## 2. Структура кода

```
src/core/lex/
  brd_lex.{h,c}                 фасад A/B: attach, watermark, scan_to/step,
                                tier-B сканер, on-demand доскан
  brd_lex_vm.{h,c}              Pike-VM (A): программы, fast/caps пути,
                                lookaround, \G, XML-специализации
  brd_lex_vm_tables.{h,c}       ABI + реестр A-грамматик
  brd_lex_tables.h              ABI B-таблиц
  brd_lex_tables_registry.c     реестр B-таблиц
  brd_lang.{h,c}                path/sniff/detect/name/display
  brd_lang_table.{h,c}          GENERATED: расширения, имена, префиксы
  types/                        GENERATED: brd_lex_vm_tables_<lang>.c (10),
                                brd_lex_tables_<lang>.c (13)
```

- `brd_lang`, `brd_lang_table` — часть core; `brd_bracket` (T7) остался в
  `src/core/`, это не подсветка.
- Платформа: `win_session` (язык + метаданные), `win_prefs` (настройки),
  `win_ui` (window-wide флаги/тема), `win_main*` (команды/меню/MRU/recovery),
  `win_toolbar`, `win_dlg_settings`, `win_edit_*` (pane, prime, TIMER_SCAN),
  `render/win_edit_renderer_d2d.c` + `render/win_theme.{h,c}`.
- Генераторы (только они правят таблицы): `tools/gen_lex_vm.py` (A),
  `tools/gen_lex_tables.py` (B), `tools/gen_lang_table.py` (реестр языка),
  `tools/tmparse.py`, `tools/langdefs.py`; golden — `tools/make_lex_a_golden.py`.

## 3. Что сделано по этапам

### A1–A5 (закрыты)
- Генератор TextMate → C-таблицы: states/rules/progs/ins, trie, lookbehind,
  captures, ext_mask; детерминированный вывод, `--check`.
- Pike-VM: fast/caps пути, `CHAR/SPLIT/JMP/ASSERT/LOOK/MATCH/SAVE/BACKREF/
  LOOK_SIMPLE/LOOK_SET/XML_EMPTY_TAG`.
- Контекст-стеки интернированы в `BrdLine.pad` (u16), watermark
  `lex_valid_to`, A/B-фасад, captures/group 0/contentName-фон, backrefs,
  ext-атомы begin-захватов; волна 2 — HTML/JS/CSS/XML/MD/PHP.
- Аудит: исправлены нумерация вложенных групп, BOL-префильтр, границы
  XML-позиций, span-правила vs captures.

### A6.1–A6.5 (ядро и тесты закрыты; Release-цифры — A6.6)
- `brd_lex_scan_to(doc, target, budget)`, `scan_next_row`, `scan_active`,
  `scan_pending`; `scan_step` — обёртка.
- Кап строки 32 КБ: A пропускает строку, `pad[row]=pad[row+1]=стек`, B-срез;
  кап документа 16 МБ: `brd_lex_attach_ex` → `TOO_LARGE`, `pad=0`, `lex_off`,
  тост один раз на `doc_id`; адаптивная проверка роста (`brd_doc_text_bytes`,
  `brd_lex_doc_cap_check`, шов `brd_lex_debug_set_doc_max`).
- Фон: prime 40 мс при set_doc, 5 мс/64 КБ за тик 15 мс, target gap-first;
  репейнт только при пересечении видимых approx-строк; `a_version_guard` —
  страховка от мутаций в обход `touch_content`.
- Тесты `test_brd_lex_a_doc` 19/19: long row, cap attach/insert, version guard,
  прыжок в середину, approx→A без изменения `pad`/геометрии;
  `test_edit_win32::LexPrimeAndBackgroundScan`.

### A7.1 (закрыт)
- `tools/langdefs.py` → `tools/gen_lang_table.py` → `brd_lang_table.{h,c}`:
  расширения, точные имена (`package.json`, `pom.xml`, `.editorconfig`, …),
  first-line префиксы; `--check`, CMake-цель `gen_lang_table`.
- API: `brd_lang_from_path`, `brd_lang_sniff`, `brd_lang_detect`,
  `brd_lang_name/from_name/display_name`; `win_session` снифает первую строку,
  если имя файла ничего не дало.

### A7.2 (закрыт)
- `WinDocMeta.lang[16]` (`""` auto, `"none"` off, иначе имя);
  `win_session_install_file(..., lang, ...)`, recovery берёт `info->lang`;
  `win_session_set_language`/`_auto`/`_refresh_language`.
- MRU v2 (13-е поле `lang`), recovery v4 (+16 байт); старые версии
  отвергаются (правило проекта допускает сброс).
- `[highlight]`: `type.<ext>=auto|off|on:<lang>`, мастер `syntax_highlight`,
  `win_prefs_highlight_for_path` (0 auto / 1 язык / 2 off), карта до 16 типов.
- Приоритет: **per-file > per-type On/Off > auto (путь/sniff) > мастер**;
  политика применяется в `panes_set_doc`, после смены настроек —
  `win_session_refresh_language` + `highlight_policy_apply`.

### A7.3 (закрыт)
- View → Syntax: Auto, Off, 13 языков (`brd_lang_display_name`), галочка
  текущего выбора; обновление в `view_menu_update_state`/`doc_ui_refresh`.
- Toolbar `IDM_VIEW_SYNTAX` — иконка 12 (`tools24.bmp`, радуга),
  `TBSTYLE_DROPDOWN`, тултип «Syntax: <язык|Auto|Off>»; меню открывается
  кликом и стрелкой (`syntax_show_dropdown`).
- `syntax_apply`: Auto → auto + политика; Off → `NONE`; язык → per-file;
  затем `win_edit_lex_refresh` (prime + фон) в обеих панелях и
  `mru_touch_current`.
- Settings: Application — мастер `syntax_highlight`; Current type — Auto/On/Off
  + combo языков для расширения (`.txt` для NoName), `win_prefs_set_type`.

### A7.4 (закрыт)
- `render/win_theme.{h,c}`: `BrdTheme` (bg/text/caret/dim/gutter/sel/bracket/
  xhair/caret_block + `syntax[32]`, занято 14), Light/Dark.
- `EditRenderer.theme` — единственный источник цвета; обе точки создания
  кистей (device + PNG) читают тему; `set_theme` пересоздаёт только кисти,
  `RowCache` не инвалидируется (тест `theme_change_keeps_row_cache`).
- `WinSettings.dark_theme` + чекбокс Dark theme, `WinUiState.theme`,
  `win_ui_apply_all`; `win_edit_set_theme` дедуплицирует палитру.

## 4. Инварианты (не сломать)

1. **`pad` — u16 id контекст-стека**, 0 = root, `0xFFFF` = unknown.
   Идентичность: `(parent, state, ext_idx, anchor, caps[128])`;
   `BrdLexVmFrame = {state, ext_idx, anchor, caps}`.
2. **`\G`-якорь живёт в кадре**: push ставит `anchor = конец begin`, pop
   восстанавливает; `\G` сравнивает `pos == anchor`.
3. **Нулевой end только снимает кадр и не двигает позицию**; защита от
   зацикливания — `zero_pos` на пути правил.
4. **BOL-префильтр:** `pos == c->line_start`, не `pos == 0`.
5. **Фон контекста** — последний ненулевой `base_kind` по стеку; span правила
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

## 5. Цифры

Golden (порог agreement/class):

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

Остатки: BAT 2 FN, JS 9 FN, MD 17 FN (italic/bold/strikethrough,
named-backref), PHP 9 FP 1 FN, TS 2 FN; C# 112 FN — 54 правила с
неограниченным lookbehind не компилируются (порог по факту).

Perf (`bench_lex`, 10 МБ, Release-перемер 2026-11-09): JSON — Debug открытие
1002 мс (doc 111 + cells 890 + attach 0.5), скан 38.0 мс (263 МБ/с); Release
открытие 420 мс (16.5 + 409 + 0.2), скан 13.9 мс (722 МБ/с); память +2.7 МБ.
MD (1.35 млн строк) — Debug скан 27.3 с, Release 6.15 с (~2 МБ/с), память
+71 МБ (doc ~66 + lex ~5; до A8 — 126 МБ / 61); это верхняя оценка для
частых fence'ов. Мега-строки: поиск скобок 0.3 мс Release, сид среза
4.1 / 16.5 мс (1 / 2.35 МБ префикса). A8: scratch по длине программы +
нормализация кадров по `ext_mask` (MD lex 61 → 5 МБ), `line_flat` reuse,
тост при `a_oom`, кэш B-окна и `kind_map` для мега-строк.
Повторная строка JSON — 2.97 мкс (ранее, Debug). Release-гейт 2026-11-09:
47/47 + perf 3/3.

Размеры таблиц: MD 13.3 МБ C / 161 611 ins; PHP 6.5 МБ / 79 073;
HTML 5.2 МБ / 58 742; JS 2.8 МБ / 37 925; CSS 1.5 МБ / 6 877;
TS 2.8 / 40 261; C# 2.3 / 33 321; PS 0.4 / 5 198;
XML 37 КБ / 278. VM на MD резервирует ~8 МБ scratch на документ.

## 6. Открытые вопросы / грабли

- **T7.1 (A7.5, A7.7, сделано):** пары из реестра языка (VS Code
  language-configuration), многосимвольные литералы; фильтр по A-спанам у всех
  13 языков, fallback на B-спаны (длинная строка/отказ A), без лекса —
  побайтовый поиск. Отдельный нюанс: у JSON ключ по color-классу — TYPE, не
  STRING, поэтому `{`/`[` внутри ключа-строки не фильтруется; редкий случай,
  решение — scope-флаг в A-спанах (A8). GUI-приёмка 07.11 пройдена; попутно
  исправлены пустые тултипы (`iItem` → `TB_GETBUTTON`) и обновление пары
  после смены подсветки (`win_edit_lex_refresh` → `bracket_refresh`).
- **JS regex внутри PHP-ветки (исправлено 07.11, A8):** причина — php-таблица
  строилась от `source.php`, html/js/css были достижимы только из heredoc,
  html вне `<?php ?>` красился php-фолбэком; oracle/golden тоже снимались от
  `source.php`. Фикс: корень php → `text.html.php` (injection `#php-tag`);
  `state-depth` skips 440 → 0, ins 74 728 → 79 073 (+5.8%), golden 98.34% /
  class 96.3% (FP=9, FN=1) против переснятого oracle. Диагностика:
  `bench_lex --dump <file> <row> [count]`.
- **Две панели:** lex-бюджет делится (до ~10 мс на 15 мс при активном фоне),
  строки не дублируются, но doc-level метки «в этом тике уже сканировали» нет.
- **XML multi-line:** guard не даёт OOB, корректной раскраски нет; вариант —
  ext-атомы для end-специализации.
- **O6:** захваты внутри lookaround не видны наружу (в текущих грамматиках
  не требуются).
- **O7:** MD italic/bold/strikethrough и неизвестные fence-языки — осознанные
  ограничения.
- **O8:** размеры таблиц/память; per-language объекты — A8.
- **O11:** golden-драйверы `line[1<<20]` и `strlen` в asset-doc; принято для
  текущих фикстур.
- **O12:** Group 0 дублирует span-правило; рендер не страдает.
- **Персистенция:** MRU v2/recovery v4 несовместимы со старыми файлами
  (сброс допустим); settings.ini v1 совместим, новые ключи опциональны.
- **Per-type карта** ограничена 16 записями; «Auto»-запись явная, удаления
  оверрайда в UI пока нет.
- **Sniff** — литеральные префиксы, не полные `firstLineMatch`-регексы.
- **Ручная GUI-приёмка** A7.1–A7.5 выполнена 2026-11-07 с разрешения автора
  (меню/тулбар/Settings/темы/T7.1); найдены и исправлены пустые тултипы и
  refresh пары скобок. Остаток — ручная приёмка Release (A9).

## 7. Что дальше

1. **A8:** trie/AC, статические lookbehind-наборы, размер таблиц, стоимость
   MD (Release 5.8 с на 10 МБ, ~61 МБ лекса), находки аудита 07.11
   (`plan_tier_a_2026-11-07.md`, A8), `lex_perf.md`. Открытый дефект A7.7:
   C# — 54 правила с неограниченным lookbehind; вариант — ограниченная
   переменная ширина (решение в A8).
2. **A9:** финальные ARCHITECTURE/PLAN/REQUIREMENTS/handoff/third_party,
   ручная приёмка Release (по указанию автора).

## 8. Файлы

**Генераторы/ассеты**
- `tools/gen_lex_vm.py`, `tools/tmparse.py` — A-таблицы.
- `tools/gen_lex_tables.py`, `tools/lexdefs.py` — B-таблицы.
- `tools/gen_lang_table.py`, `tools/langdefs.py` — реестр языка.
- `tools/make_lex_a_golden.py` — oracle → `.gold`, `--check`.
- `tests/assets/lex_a/` — `.gold`, `oracle/`, `src/highlighting-tests`,
  `src/corpus`, `README.md`, `src/LICENSE.vscode.txt`.

**Core**
- `src/core/lex/brd_lex*.{h,c}`, `src/core/lex/brd_lang*.{h,c}`,
  `src/core/lex/types/*` — см. §2.
- `src/core/brd_doc.{h,c}` — `touch_content`, `lex_valid_to`, `lex_scan_*`,
  `text_bytes`.
- `src/core/brd_mru.{h,c}` — `lang`, формат v2.
- `src/core/brd_bracket.{h,c}` — T7/T7.1: пары из реестра языка,
  провайдер `BrdBracketLex`, многосимвольные литералы.

**Платформа**
- `win_session.{h,c}` — per-file `lang`, установка документа.
- `win_prefs.{h,c}` — `syntax_highlight`, `dark_theme`, `[highlight]`.
- `win_ui.{h,c}` — `theme`, window-wide флаги.
- `win_main*.c`, `win_toolbar.c`, `win_dlg_settings.c`, `win_mru.{h,c}`,
  `win_recovery.{h,c}`, `win_edit_*.c`.
- `render/win_edit_renderer_d2d.c`, `render/win_theme.{h,c}`.

**Тесты**
- `test_brd_lex_a` (43), `test_brd_lex_a_doc` (27),
  `test_brd_lex_a_tables` (15), `test_brd_bracket` (19),
  `test_brd_lex` (мэппинг/sniff/B/реестр скобок),
  `test_brd_mru` (11), `test_session_win32` (15),
  `test_recovery_win32` (15), `test_prefs_win32` (9),
  `test_edit_win32` (+`LexPrimeAndBackgroundScan`,
  `BracketRefreshAfterLexChange`), `test_render_win32`
  (+`theme_change_keeps_row_cache`), `test_monkey_*`, `test_hermetic`.

## 9. Команды

```bat
:: из корня рабочей области
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c test.bat core
MSYS_NO_PATHCONV=1 cmd /c gate.bat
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

Тесты не показывают окон; `bred4.exe` — только с разрешения автора.
Debug-лог приложения — `bred4_dbg.log` рядом с exe, не в cwd.

## 10. Чек-лист принимающего

- [x] `gate.bat` зелёный; `gen_lex_vm.py --all --check`,
      `gen_lang_table.py --check`, `make_lex_a_golden.py --check` сходятся
      (проверено 2026-11-07: 47/47 + perf 3/3).
- [x] Ручная GUI-приёмка A7.1–A7.5 (2026-11-07): меню/тулбар/Settings/
      темы/T7.1; найдены и исправлены пустые тултипы и refresh пары скобок
      (`plan_a7_5_2026-11-07.md` §8). Остаток — Release (A9).
- [x] Release (2026-11-07, по указанию автора): `gate.bat release` —
      Release-сборка, 47/47 + perf 3/3; `bench_lex` 10 МБ — в `lex_perf.md`.
      Ручная приёмка Release — ещё впереди (A9).
- [ ] Не редактировать `src/core/lex/types/*`, `brd_lang_table.*` вручную.
- [ ] При правке парсера/классов — перегенерировать таблицы, прогнать golden,
      пороги в `test_brd_lex_a.c` обновлять по факту.
- [ ] При правке VM — проверить `\G`/нулевые end/фон и
      `test_brd_lex_a_doc` (инкремент≡полный).
- [ ] При правке scheduler — `lex_a_scheduler.md` и
      `test_edit_win32::LexPrimeAndBackgroundScan`.
- [ ] При правке темы — `theme_change_keeps_row_cache` (кэш не сбрасывать).
- [ ] При правке языка — `WinSession` precedence per-file > per-type > auto,
      MRU/recovery `lang`, `test_session_win32`/`test_prefs_win32`.
- [ ] SVN/`bred4.exe` не трогать; перемещения файлов сделаны файловой
      системой — при коммите подтвердить delete/add.
