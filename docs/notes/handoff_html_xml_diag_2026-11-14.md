# Handoff: HTML/XML-диагностика (2026-11-14)

Статус: **Debug-гейт зелёный** (51/51 + perf 3/3). `test_brd_diag` 54/54,
`test_session_win32` 28/28, `test_edit_win32` 173/173, `test.bat fast` 50/50.
Release и DebugAsan прогнаны 14.11: по 51/51; ручная GUI-приёмка не делалась.
Код этапа, ассеты и `html_xml_diag_2026-11-14.md` закоммичены в **r335**;
аудит и фиксы 14.11 — `audit_2026-11-14.md`.

Точка входа предыдущего состояния — `handoff_2026-11-14.md`; детали
архитектуры и семантики — `html_xml_diag_2026-11-14.md`.

## Что закрыто

1. **Драйвер (общие фиксы).**
   - Чекпоинт сохранялся повторно в конце boundary-строки (`scan_row % 64 == 0`,
     но `scan_off > 0`) и перезаписывал row-start состояние. Resume переигрывал
     строку поверх уже применённого состояния: на JSON воспроизведено два
     одинаковых `UNCLOSED` вместо нуля. Условие дополнено `scan_off == 0`.
   - EOF-зависимые спаны ниже правки оставались навсегда. Введён
     `BRD_DIAG_SPAN_EOF` (`BrdDiagSpan.flags`, `brd_diag_add_ex`). При правке
     `eof_extract()` вынимает их из опубликованного массива; `converge()`
     возвращает при совпадении состояния (позиции точные), иначе `impl->eof`
     публикует заново. JSON помечает так `json_eof`.
   - Регрессии: `eof_error_cleared_on_later_line`,
     `eof_error_not_duplicated_on_edit`, `checkpoint_state_is_row_start`,
     `eof_error_survives_convergence`.

2. **Markup.** `src/core/diag/brd_diag_markup.c` — общий byte-level автомат
   `BRD_DIAG_HTML`/`BRD_DIAG_XML` (профиль по `d->lang`): теги/атрибуты,
   многострочные теги, комментарии, CDATA, PI, DOCTYPE с internal subset,
   entity (XML), raw text (HTML), чекпоинты раз в 64 строки (≤1024 Б;
   переполнение отключает чекпоинты, корректность сохраняется).
   - HTML: стек тегов, void/optional end tags, implicit close (`li`, `dt/dd`,
     `p`, `rt/rp`, `option/optgroup`, `thead/tbody/tfoot/tr/td/th`, `head` —
     любым body-content стартом кроме head-допустимых), raw text (`script`,
     `style`, `textarea`, `title`, `xmp`, `iframe`, `noembed`, `noframes`,
     `plaintext`), custom elements, unquoted/boolean attrs; optional-теги не
     дают `UNCLOSED` на EOF, stray-закрытия void/optional игнорируются.
   - XML: mismatched/unclosed, QName, entities, unquoted/missing attrs,
     CDATA/PI/DOCTYPE, multiple roots/text outside root; `<` в тексте/атрибуте —
     `INVALID_LT`.
   - Коды 14–30 и сообщения в `brd_diag_message`; registry `impl_for`;
     mapping `BRD_LANG_HTML/XML → BRD_DIAG_*` в `win_session`; CMake.

3. **Платформа.** `DIAG_SCAN_CHUNK_BYTES` 64→16 КиБ,
   `DIAG_PRIME_BUDGET_MS` 40→16 мс.

4. **Тесты/ассеты.** 18 новых кейсов в `tests/test_brd_diag.c` (46/46 на
   момент этапа, 54/54 после аудита), `DiagnosticsHtml/Xml` в
   `test_session_win32.c` (27/27 на момент этапа, 28/28 после аудита). Ассеты
   `assets/acceptance/{valid,invalid_unclosed,invalid_tags,invalid_stray}.html`,
   `{valid,invalid_unclosed,invalid_tags,invalid_attrs,invalid_entity,invalid_roots}.xml`;
   `invalid_tokens.html|xml` теперь дают структурные ошибки (HTML 1 mismatch;
   XML 2 entity + 1 mismatch).

5. **Уборка ассетов.** Удалена versioned-пара `test_core_orig.exe` /
   `test_core_edit.exe` (ручная приёмка M5, r325; `cmp -l` показывал 2 байта
   `is`→`at`). Тестовые exe собираются в `build/` (Debug), `build\Release`,
   `build\DebugAsan` и в `assets/acceptance` не кладутся. Пункт из
   `assets/acceptance/README.md` убран; исторические `acceptance_m5.md` и
   `handoff_acceptance_m5_continue.md` не тронуты.

6. **Доки.** `html_xml_diag_2026-11-14.md`, `docs/PLAN.md`,
   `docs/ARCHITECTURE.md` §12.3/12.5, `assets/acceptance/README.md`,
   `json_diag_2026-11-13.md` (ссылка), `memo.md` (+ ротация в
   `archive/memo-full-2026-11-14d.md`).

## Инварианты

1. Чекпоинт диагностики — только в начале строки (`scan_off == 0`).
2. EOF-зависимые спаны несут `BRD_DIAG_SPAN_EOF`; после правки либо
   возвращаются convergence (точные позиции), либо перевыпускаются `impl->eof`.
3. HTML: optional end tags не дают `UNCLOSED` на EOF; void не кладутся в стек;
   raw text не парсится; custom elements/unquoted/boolean attrs легальны.
4. XML: QName (не более одного `:`), entities, CDATA/PI/DOCTYPE, multiple
   roots/text outside root; duplicate attrs/`]]>`/schema не проверяются.
5. Paint-path (`brd_diag_line_view`), статус-бар, F8, tooltip и per-type
   `[diagnostics]` не менялись; новые языки только через registry + mapping.
6. Чанк скана 16 КиБ; `diag_prime` 16 мс.

## Текущие числа

- `test_brd_diag` 54/54; `test_session_win32` 28/28; `test_prefs_win32` 20/20;
  `test_render_win32` 62/62; `test_edit_win32` 173/173.
- `test_brd_lex` 36/36; `test_brd_lex_a` 58/58; `test_brd_lex_a_tables` 27/27;
  `test_brd_lex_a_doc` 70/70.
- `test.bat fast` 50/50; `gate.bat` 51/51 + perf 3/3.
- Perf Debug (8 МБ, временный стенд): HTML minified 147–154 МБ/с, HTML multiline
  132–139, XML 111–155; 8 МБ ≈ 52–72 мс CPU; max чанк 16 КиБ 0.32–0.66 мс.

## Известные ограничения

- HTML — практический stack-валидатор, не HTML5 tree builder: misnested
  formatting, foster parenting таблиц, adoption agency (`<a>`, `<nobr>`) и
  foreign content (SVG/MathML) могут расходиться с браузером; `/>` на не-void
  считается самозакрытием.
- XML: duplicate attributes, `]]>` в тексте, объявления entity в DTD и schema
  не проверяются; QName строже XML 1.0 Name.
- После restore позиции открытых кадров — заглушка чекпоинта (как у JSON); при
  неудачном convergence перевыпущенные EOF-ошибки могут указывать на строку
  чекпоинта. Intra-row чекпоинтов для мега-строк нет.
- JSON schema, content model HTML, диагностика прочих языков — backlog; второй
  язык = enum + impl + registry + mapping, миграции prefs/UI не требует.
- Ручная GUI-приёмка HTML/XML и Settings — за автором.

## Следующий шаг

- **Ручная GUI-приёмка** (запуск `bred4.exe` — только с разрешения автора):
  - `valid.html` / `valid.xml` — 0 ошибок;
  - `invalid_unclosed.html` / `.xml` — два `UNCLOSED_TAG`;
  - `invalid_tags.html` / `.xml` — `MISMATCHED_CLOSE`;
  - `invalid_stray.html` — `STRAY_CLOSE`;
  - `invalid_attrs.xml` — `UNQUOTED_ATTR` + `INVALID_ATTR`;
  - `invalid_entity.xml` — `INVALID_ENTITY`;
  - `invalid_roots.xml` — `MULTIPLE_ROOTS`;
  - `invalid_tokens.html` — 1 mismatch (плюс `lex:`-строки красные от
    грамматики); `invalid_tokens.xml` — 2 entity + 1 mismatch;
  - JSON: `invalid_unclosed.json`, `invalid_wrap.json`, `invalid_tokens.jsonc`,
    `invalid_tokens.jsonl`;
  - Settings → Current type: `Highlight errors` / `Show error tooltips`,
    Apply/OK/Cancel.
- **SVN:** r335 уже содержит код, ассеты, `html_xml_diag_2026-11-14.md` и
  `archive/memo-full-2026-11-14d.md`. В рабочей копии осталось: добавить этот
  handoff, закоммитить правки README/memo и удаление `test_core_orig.exe` /
  `test_core_edit.exe` (уже `D`).
- Release и DebugAsan прогнаны 14.11: `test.bat full Release` 51/51,
  `test.bat full Asan` 51/51; Release perf 3/3 (числа не выписывались).
- **Backlog:** JSON schema, content model HTML, intra-row чекпоинты для
  мега-строк, тёмная тема UI, диагностика остальных языков.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
build\test_brd_diag.exe
build\test_session_win32.exe
```

Лог приложения — `bred4_dbg.log` рядом с exe. F8 / Shift+F8 — Search → Next /
Previous Error.

## Файлы (рабочая копия)

- Core: `src/core/diag/brd_diag.{h,c}`, `brd_diag_json.c`,
  `brd_diag_markup.c`, `brd_diag_internal.h`.
- Платформа: `win_session.c`, `win_edit_internal.h`.
- Тесты: `tests/test_brd_diag.c`, `tests/test_session_win32.c`.
- Ассеты: `assets/acceptance/` (HTML/XML probes + JSON), README.
- Доки: `handoff_2026-11-14.md`, `handoff_html_xml_diag_2026-11-14.md`,
  `html_xml_diag_2026-11-14.md`, `docs/PLAN.md`,
  `docs/ARCHITECTURE.md` §12.3/12.5, `memo.md`.

## После аудита 2026-11-14

Актуальный handoff — `handoff_audit_2026-11-14.md`.
`docs/notes/audit_2026-11-14.md`: исправлены resume/watermark при правке во
время скана, JSONC-чекпоинт внутри блочного комментария, per-type политика
при ручном выборе языка, scan-таймер после Settings, convergence markup
(`quote`/`decl_quote`), XML text-run, OOM-замена пасса, bulk EOF merge и
property/randomized-тест правок между шагами скана. Тесты:
`test_brd_diag` 54/54, `test_session_win32` 28/28, `test_edit_win32` 173/173;
`gate.bat` 51/51 + perf 3/3; `test.bat full Release` и `full Asan` — по 51/51.
Ручная GUI-приёмка по-прежнему не запускалась.
