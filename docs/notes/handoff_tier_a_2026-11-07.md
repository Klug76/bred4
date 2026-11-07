# Handoff: ярус A (A1–A5 + A5-tail, A6.1–A6.4, A7.1–A7.4) — состояние 2026-11-07

Дата: 2026-11-07. Статус: **A1–A5, A5-tail, A6.1–A6.4 и A7.1–A7.4 сделаны;
находки аудита O1/O2/O3/O4/O5/O9/O10 закрыты; `gate.bat` 47/47 + perf 3/3.**
Следующий — A7.5 (T7.1: скобки по lex-спанам), затем A7.6/A9.

Читать первым этот файл. Планы:
- `docs/notes/plan_a7_2026-11-07.md` — A7 (реестр/персистенция/UI/тема/T7.1);
- `docs/notes/plan_a6_audit_2026-11-07.md` — закрытие аудита и A6;
- `docs/notes/lex_a_scheduler.md` — контракт планировщика/капов (A6.2–A6.4);
- `docs/notes/lex_perf.md` — замеры 10 МБ Debug;
- `docs/notes/plan_tier_a_2026-11-07.md` — весь ярус A;
- `docs/notes/audit_a1_a5_2026-11-07.md` — аудит, находки/статусы;
- `docs/notes/lex_a_nested.md`, `lex_a_golden.md`, `lex_a_captures.md` —
  отчёты и цифры;
- `docs/ARCHITECTURE.md` §12 — pad/watermark/рендер.

SVN и `bred4.exe` не трогались; запуск exe — только с разрешения автора.

## 1. Где мы сейчас

- **A-таблицы есть для 10 языков:** JSON, INI, BAT, CSV, HTML, JS, CSS, XML,
  Markdown, PHP. TS/C#/PowerShell остаются B (C#/PS oracle-дампы уже есть,
  TS — нет; таблицы и golden — A7/H4).
- **Вложенные грамматики инлайнятся** в таблицу корневого языка
  (`$self` — грамматика определения, `$base` — корень верхнего уровня);
  grammar id в кадре нет.
- **A/B:** `brd_lex_line` отдаёт A для `row < lex_valid_to` и `len ≤32 КБ`;
  иначе B. B не пишет `pad`; A пишет `pad` только при полном сканировании
  строки.
- **Сканирование:** `brd_lex_scan_step`/`brd_lex_scan_to` двигают watermark
  по байтовому бюджету; `brd_lex_line` при отсутствии состояния делает
  on-demand доскан до 1024 строк. Платформенного фонового таймера A пока
  **нет** — это A6.3.
- **Golden:** все 10 A-языков на вендоренных ассетах, agreement 99–100%
  кроме MD 98.99 (17 FN на рекурсивных backrefs) и PHP 98.51 (9 FP).
  class: JSON 99.4, INI/CSV/CSS 100, HTML 94.8, JS 99.7, XML 82.7, MD 91.5,
  PHP 96.5, BAT 99.3.
- **Ассеты герметичны:** `tests/assets/lex_a/{src,oracle}` вендорены
  (highlighting-tests MIT + малые семплы + 16 oracle-дампов), тесты читают
  только checked-in `.gold`; `make_lex_a_golden.py --check` сходится без
  `lex_probe1`/`%TEMP%`.
- **A6.1:** `brd_lex_scan_to(doc, target_row, byte_budget)`,
  `brd_lex_scan_next_row`, `brd_lex_scan_active`; `scan_step` — обёртка
  `scan_to(-1)`.
- **A6.2:** long-row политика (строка >32 КБ не сканируется A, стек
  переносится, B-срез) и кап документа 16 МБ (`brd_lex_attach_ex` →
  `TOO_LARGE`, `pad` = 0, `lex_off`; адаптивная проверка роста через
  `brd_doc_text_bytes`); тестовый шов `brd_lex_debug_set_doc_max`.
- **A6.3:** prime при `win_edit_set_doc` (40 мс QPC) и фон в `TIMER_SCAN`
  (бюджет 5 мс, квант 64 КБ, target gap-first из вьюпорта).
- **A6.4:** репейнт панели только при пересечении видимых approx-строк,
  ≤1 инвалидации на тик; `win_edit_debug_lex_stats`.
- **A7.1:** реестр языка — `tools/langdefs.py` → `tools/gen_lang_table.py`
  → `src/core/lex/brd_lang_table.{h,c}` (расширения, точные имена,
  first-line префиксы); `brd_lang_sniff`/`brd_lang_detect` и
  `brd_lang_from_name`; `win_session` снифает первую строку, когда имя
  файла ничего не дало.
- **A7.2:** per-file `lang` в `WinDocMeta` (MRU v2, recovery v4),
  `win_session_set_language`/`_auto`/`_refresh_language`; настройки
  `syntax_highlight` + карта `win_prefs_type` в `[highlight]`
  (`type.<ext>=auto|off|on:<lang>`), политика per-file > per-type > auto
  применяется в `panes_set_doc`.
- **A7.3:** View → Syntax (Auto/Off/13 языков), toolbar-кнопка `IDM_VIEW_SYNTAX`
  (иконка 12, dropdown), `syntax_apply` + `win_edit_lex_refresh`;
  Tools → Settings: мастер `syntax_highlight`, страница Current type
  (Auto/On/Off + combo языка для расширения файла).
- **A7.4:** `render/win_theme.{h,c}` (`BrdTheme`, Light/Dark, 32 слота классов);
  палитра в `EditRenderer.theme`, обе точки создания кистей и PNG читают её;
  `set_theme` пересоздаёт кисти без инвалидации `RowCache`; `dark_theme` в
  `[settings]`, чекбокс в Settings, `WinUiState.theme`.
- **Аудит:** O4 — `a_version_guard` в `scan_to`/`a_line_spans`; O5 — `\0`
  в external end/while маппится в ext-слот 0; O9 — `html_small` заменён
  самостоятельным семплом; O10 — `make_lex_a_golden.py --check` ловит
  лишний `.gold` и отсутствующий oracle.

## 2. Ключевые инварианты (не сломать)

1. **`pad` — u16 id контекст-стека**, 0 = root, `0xFFFF` = unknown.
   Идентичность стека: `(parent, state, ext_idx, anchor, caps[128])`.
   `BrdLexVmFrame` = `{state, ext_idx, anchor, caps}`.
2. **`\G`-якорь живёт в кадре.** При push `anchor = конец begin`, при pop
   восстанавливается сохранённый anchor. `\G` сравнивает `pos == anchor`,
   а не позицию последнего матча.
3. **Нулевой end только снимает кадр и не двигает позицию** — вложенные
   контексты могут закрываться на одном байте. Защита от зацикливания —
   на пути правил (`zero_pos`).
4. **BOL-префильтр правил:** `pos == c->line_start`, не `pos == 0`
   (иначе `text_flat` ломается после первой строки).
5. **Фон контекста:** последний ненулевой `base_kind` по стеку кадров;
   правило с `kind == 0` наследует фон. Span правила красится только
   `name`/`contentName`; captures — отдельные суб-спаны.
6. **Backref-программы идут caps-путём** (`has_caps=1`). Внутренний ref —
   из cap-цепочки, внешний — из ext-атома; слот 0 внешне пока не
   поддержан (см. §6).
7. **Lookaround-подпрограммы** получают внешнюю cap-цепочку
   (`Mctx.init`, `caps_resolve`); генератор ставит им `has_caps=1`.
   Захваты lookaround наружу не пробрасываются.
8. **XML-специализации** (`simple_kind` 5/6/7) используют позиции
   begin-захвата; они обязаны лежать в `[line_start, line_limit]`.
   Многострочные XML-теги — approximation.
9. **`OP_XML_EMPTY_TAG`**: продолжение в `in->a` (генератор патчит `a`).
10. **Таблицы не редактировать вручную.** Только
    `python -I tools/gen_lex_vm.py --all`, затем `--check`.
11. **Генераторный парсер:** вложенные группы нумеруются по **открывающей**
    скобке (`_new_cap` до разбора тела). Named refs регистрируются сразу.
    Это влияет на `captures` JSON, numbered backrefs и capmap.
12. **B никогда не пишет `pad`**; `pad` читается только `< lex_valid_to`.

## 3. Что сделано по этапам

### A1 — генератор
`tools/tmparse.py` (TextMate parser + NFA), `tools/gen_lex_vm.py`
(GrammarBuild, states/rules/progs/ins, trie, lookbehind, captures, ext_mask,
C-эмиттер). `--probe <lang>` собирает грамматику без записи таблиц;
`--all --check` сверяет checked-in `.c`.

### A2 — VM
`brd_lex_vm.{h,c}`: Pike-VM, fast/caps пути, `CHAR/SPLIT/JMP/ASSERT/LOOK/
MATCH/SAVE/BACKREF/LOOK_SIMPLE/LOOK_SET/XML_EMPTY_TAG`, trie, XML
специализации. `line_flat`/`text_flat` — тестовые драйверы.

### A3 — контексты
`BrdLexVmStacks` (интернирование, u16 id), `scan_row`, `pad`, watermark,
сходимость, `brd_lex_scan_step`.

### A4 — captures/backrefs
Group 0 (whole-match capmap), `contentName`/`name` фон, внутренние и внешние
backrefs, ext-атомы begin-захватов, `cap_limit`/`cap_oom`, отложенный
`mcaps`-memset.

### A5 — волна 2 и вложенность
HTML/JS/CSS/XML/MD/PHP; исправлены `\G`-якорь, нулевые end, lookaround
caps, наследование фона, `[^\x00-\x7F]` в `tmparse`, XML_EMPTY_TAG.
A5-tail: вендоринг ассетов, `--check`, coverage-матрица, asset-increment.

### Аудит A1–A5 (07.11)
Исправлены: нумерация вложенных групп (P1), BOL-префильтр (P1), границы
XML-позиций (P1), span-правила vs captures (P2). Метрики после аудита —
в §5.

## 4. Файлы

**Генератор/ассеты**
- `tools/tmparse.py` — parser; `_new_cap`/`_finish_cap` (нумерация групп),
  `_cls_atom` (escape-концы диапазонов).
- `tools/gen_lex_vm.py` — `LANGS` (10 языков), `PROBE_LANGS`, `best_scope_class`
  (span правила), `capture_scope_class`/`capture_classes`, `ext_mask`,
  C-эмиттер.
- `tools/make_lex_a_golden.py` — oracle → `.gold`; `--check`.
- `tests/assets/lex_a/` — `.gold`, `oracle/`, `src/highlighting-tests`,
  `src/corpus`, `README.md`, `src/LICENSE.vscode.txt`.

**Движок/интеграция**
- `src/core/lex/` — весь слой подсветки; `types/` — сгенерированные таблицы
  по языкам (A и B).
- `src/core/lex/brd_lex_vm.c/h` — VM, стеки, ext-атомы, `scan_row`.
- `src/core/lex/brd_lex_vm_tables.h` +
  `src/core/lex/types/brd_lex_vm_tables_*.c` (10 шт.).
- `src/core/lex/brd_lex_vm_tables.c` — реестр `brd_lex_vm_grammar`.
- `src/core/lex/brd_lex.c/h` — фасад A/B, watermark, `scan_step`/`scan_to`,
  on-demand доскан.
- `src/core/lex/brd_lex_tables.h` +
  `src/core/lex/types/brd_lex_tables_*.c` (13 B-таблиц) и
  `brd_lex_tables_registry.c`.
- `src/core/brd_doc.*` — `touch_content`, `lex_valid_to`, `lex_scan_*`.
- `src/core/lex/brd_lang.*` — язык по расширению.

**Тесты**
- `tests/test_brd_lex_a.c` — VM/синтетика/golden/coverage (39).
- `tests/test_brd_lex_a_doc.c` — инкремент≡полный, asset-increment,
  `scan_to`/target, long row, doc cap (attach/insert), version guard,
  approx→A без изменения `pad`/геометрии (19).
- `tests/test_brd_lex_a_tables.c` — ABI/структурная валидация (12).
- `tests/test_brd_lex.c` — B-слой; `pad_invariant` на TS, `json_kinds`/
  `js_kinds`/`md_fence` под A-точность.

## 5. Цифры (после аудита)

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
| PHP | 98.51% | 96.5% | ≥97.5 / ≥95.0 |

Остатки: BAT 2 FN, JS 9 FN, MD 17 FN (italic/bold/strikethrough,
named-backref), PHP 9 FP.

Размеры: MD 13.3 МБ C / 161 611 ins; PHP 6.3 МБ / 74 728; HTML 5.2 МБ /
58 742; JS 2.8 МБ / 37 925; CSS 1.5 МБ / 6 877; XML 37 КБ / 278.
VM на MD резервирует ~8 МБ scratch на документ.

## 6. Открытые вопросы / грабли

- **O6:** захваты внутри lookaround не видны наружу.
- **O7:** MD backrefs и неизвестные fence-языки — осознанные ограничения.
- **O8:** размер таблиц/память; MD 13.3 МБ C, VM ~8 МБ scratch на документ —
  кап 16 МБ; per-language объекты — A8.
- **O11:** golden-драйверы используют `line[1<<20]`; asset-doc —
  `strlen` (NUL усечёт). Принято для текущих фикстур.
- **O12:** Group 0 дублирует span правила — лишняя пара в списке, рендер не
  страдает.
- **Две панели:** делят lex-бюджет (до ~10 мс на 15 мс при активном фоне);
  строки не дублируются, но doc-level метка «в этом тике уже сканировали»
  не сделана.
- **XML multi-line:** guard не даёт OOB, корректной раскраски нет;
  вариант — ext-атомы для end-специализации.
- **A6.6:** Release-цифры и MD 10 МБ не сняты (Release — только по
  указанию автора).

## 7. Что дальше

1. **A7.5:** T7.1 — скобки по lex-спанам и `language-configuration`.
2. **A6.6:** Release-открытие/скан 10 МБ и MD-память — по указанию автора.
3. **A8:** trie/AC, perf, размер таблиц; **A9:** приёмка и доки.

## 8. Команды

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
python -I tools/gen_lex_vm.py --probe md
python -I tools/make_lex_a_golden.py --check
build\test_brd_lex_a.exe --filter=lex_a_golden.markdown
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe --filter=lex_a_golden.*
```

Тесты не показывают окон; `bred4.exe` запускать только по разрешению
автора. Debug-лог — `bred4_dbg.log` рядом с exe, не в cwd.

## 9. Чек-лист принимающего

- [ ] Прочитать `plan_a5_tail_a6` §II и `audit_a1_a5` §3 (открытые O1/O2/O3).
- [ ] `gate.bat` зелёный; `gen_lex_vm --all --check` сходится.
- [ ] Не редактировать `brd_lex_vm_tables_*.c` вручную.
- [ ] При правке парсера/классов — перегенерировать все таблицы и прогнать
      golden; пороги в `test_brd_lex_a.c` обновлять по факту.
- [ ] При правке VM — проверить `\G`-anchor/нулевые end/базовый фон и
      `test_brd_lex_a_doc` (инкремент≡полный).
- [ ] Проверить `lex_a_scheduler.md`: кап/длинные строки/фон; новые тесты —
      `test_brd_lex_a_doc` (long row, cap, version guard) и
      `test_edit_win32::LexPrimeAndBackgroundScan`.
- [ ] SVN/`bred4.exe` не трогать; exe — только с разрешения.
