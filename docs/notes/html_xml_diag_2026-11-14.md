# HTML/XML-диагностика (14.11)

Статус: Debug-гейт зелёный; `test_brd_diag` 54/54, `test_session_win32` 28/28,
`test.bat fast` 50/50; Release и DebugAsan — по 51/51. Аудит 14.11 (`audit_2026-11-14.md`) добавил регрессии
resume/watermark, JSONC-комментария, convergence markup, XML text-run и
property/randomized-тест правок между шагами скана; ручная GUI-приёмка — за
автором.

## Зачем и что сделано

JSON-диагностика (13.11) проверяла только структуру JSON. Добавлены
`BRD_DIAG_HTML` и `BRD_DIAG_XML` в `core/diag`; paint-path, статус-бар,
F8/Shift+F8, tooltip, gutter и per-type `[diagnostics]` не менялись.

Файлы:

- `src/core/diag/brd_diag_markup.c` — общий byte-level автомат для HTML и XML;
  профиль выбирается по `d->lang`. Один `BrdDiagImpl`, два accessor'а
  (`brd_diag_html_impl`, `brd_diag_xml_impl`).
- `src/core/diag/brd_diag.h` — языки, коды 14–30.
- `src/core/diag/brd_diag.c` — `impl_for`, сообщения, драйверные фиксы.
- `src/platform/win32/win_session.c` — `BRD_LANG_HTML → BRD_DIAG_HTML`,
  `BRD_LANG_XML → BRD_DIAG_XML`, mode 0.
- `src/platform/win32/win_edit_internal.h` — `DIAG_SCAN_CHUNK_BYTES` 16 КиБ,
  `DIAG_PRIME_BUDGET_MS` 16 мс.

## Драйвер: два исправленных дефекта

1. **Чекпоинт в конце boundary-строки.** Условие сохранения проверяло только
   `scan_row % 64 == 0`; после разбора строки цикл повторялся с тем же
   `scan_row`, но `scan_off > 0`, и перезаписывал row-start чекпоинт состоянием
   после строки. Resume переигрывал строку поверх уже применённого состояния
   (на JSON: два одинаковых `UNCLOSED` вместо нуля). Исправление:
   `&& d->scan_off == 0`.
2. **EOF-зависимые спаны ниже правки.** `note_content_change_range` сохранял
   спаны с `row < resume`, но `UNCLOSED`/unclosed-тег/unterminated-* зависят от
   конечного состояния документа. Введён `BRD_DIAG_SPAN_EOF` (байт `flags` в
   `BrdDiagSpan`, `brd_diag_add_ex`); `eof_extract()` вынимает такие спаны при
   любой правке; `converge()` возвращает их, если состояние на границе
   совпало; при неудаче они выбрасываются и `impl->eof` публикует заново.
   JSON помечает так `json_eof` (`UNCLOSED`, unterminated string/comment,
   неполный literal).

Регрессии: `eof_error_cleared_on_later_line`,
`eof_error_not_duplicated_on_edit`, `checkpoint_state_is_row_start`,
`eof_error_survives_convergence` (convergence сохраняет точную позицию
EOF-спана).

## Автомат

`MarkupState`: фаза, стек кадров `{open_row, open_off, len, kind, name[64]}`,
текущее имя тега, атрибутное состояние (`quote`, `attr_eq`, буфер имени
атрибута), флаги XML root (`root_seen/root_closed/text_out`), CDATA/PI/DOCTYPE,
entity. Глубина 512 (дальше `NESTING_TOO_DEEP`, без push). Имена капнуты
64 байтами; в HTML нормализуются в lower-case, в XML регистрозависимы.

Фазы: текст; `<`/`</`/`<!`; имя/закрывающее имя; `>`/`/>`; атрибуты
(name/after/eq/value/quoted/unquoted); комментарий (`--`/`--!>`-упрощение);
CDATA (`]]>`); PI (`?>`); declaration (DOCTYPE с internal subset `[...]`,
кавычками и `>` внутри); HTML raw text (`</name`); XML entity
(`&name;`, `&#123;`, `&#x1F;`). EOL не подаётся сканеру: `row_end()` трактует
его как whitespace (завершает имена/unquoted-значения/entity, сбрасывает
незавершённые `--`, `]]`, `?`, `<`-кандидаты), но сохраняет quoted value,
комментарии, CDATA, PI, DOCTYPE и многострочные теги.

Чекпоинт: 8-байтовый header (phase, flags, quote, decl_quote, subset_depth,
name_len, depth), текущее имя и имена стека; детерминирован, ≤1024 Б; при
переполнении `state_save` возвращает 0 — driver отключает чекпоинты,
корректность сохраняется (правки дороже). `state_restore` ставит позиции
открытых кадров в точку чекпоинта — та же аппроксимация, что у JSON; при
удачном convergence старые EOF-спаны не перевыпускаются и позиции точные.

## HTML

- Void: `area base basefont bgsound br col embed frame hr img input keygen
  link meta param source track wbr`.
- Optional end tags: `html head body p li dt dd rt rp optgroup option colgroup
  thead tbody tfoot tr td th`; на EOF не репортятся.
- Implicit close при старте: `li`; `dt/dd`; `p` блочными стартами; `rt/rp`;
  `option/optgroup`; `thead/tbody/tfoot/tr/td/th`; `head` — любым body-content
  стартом, кроме head-допустимых (`base/basefont/bgsound/link/meta/title/style/
  script/noscript/template/head`).
- Закрывающий тег: поиск в стеке; элементы выше — если все optional, тихо;
  иначе `MISMATCHED_CLOSE` и восстановление до найденной рамки. Не найден —
  `STRAY_CLOSE` (void и optional-элементы игнорируются: `</p>`, `</br>`,
  `</head>` после неявного закрытия и т.п.).
- Raw text: `script style textarea title xmp iframe noembed noframes plaintext`;
  содержимое не парсится, ищется `</name` (регистронезависимо, whitespace/`>`/`/`
  после имени; attributes у закрывающего тега игнорируются до `>`).
- Custom elements, boolean/unquoted атрибуты, `<!DOCTYPE>`, `<?...>` (bogus
  comment до `>`) — без ошибок.
- `/>` на не-void считается самозакрытием (HTML5 игнорирует slash — известное
  расхождение).

## XML (well-formedness)

- QName: не более одного `:`, непустые prefix/local (строже XML 1.0 Name,
  соответствует Namespaces in XML).
- Стек: mismatched close (ошибка + восстановление), stray close, все незакрытые
  на EOF.
- Атрибуты: `name = "value"`/`'value'`; unquoted → `UNQUOTED_ATTR`; нет `=`/
  пустое значение → `INVALID_ATTR`; `<` в quoted value → `INVALID_LT`.
- Entity в тексте и значениях атрибутов: `&name;`, `&#digits;`, `&#xhex;`;
  bare `&`/битый синтаксис/перенос строки → `INVALID_ENTITY`.
- `--` внутри комментария → `XML_INVALID_COMMENT` (один раз на комментарий).
- CDATA, PI, DOCTYPE с internal subset; незакрытые на EOF — `UNTERMINATED_*`.
- `<`, не начинающий разметку (в тексте) → `INVALID_LT`.
- Корень: второй корневой элемент → `MULTIPLE_ROOTS`; непустой текст/CDATA на
  depth 0 → `TEXT_OUTSIDE_ROOT`. Отсутствие корня не репортится (пустой
  новый `.xml` остаётся чистым).

## Коды

14 `MARKUP_UNCLOSED_TAG`, 15 `MARKUP_MISMATCHED_CLOSE`, 16 `MARKUP_STRAY_CLOSE`,
17 `MARKUP_UNTERMINATED_COMMENT`, 18 `MARKUP_UNTERMINATED_CDATA`,
19 `MARKUP_UNTERMINATED_TAG`, 20 `MARKUP_UNTERMINATED_DECL`,
21 `MARKUP_UNTERMINATED_PI`, 22 `MARKUP_INVALID_LT`,
23 `MARKUP_INVALID_ATTR`, 24 `MARKUP_NESTING_TOO_DEEP`,
25 `XML_INVALID_ENTITY`, 26 `XML_INVALID_COMMENT`, 27 `XML_UNQUOTED_ATTR`,
28 `XML_INVALID_NAME`, 29 `XML_MULTIPLE_ROOTS`, 30 `XML_TEXT_OUTSIDE_ROOT`.

## Производительность (Debug, 8 МБ)

Временный стенд, реальный `brd_diag`-драйвер, HTML/XML сгенерированы из
повторяющихся блоков:

| Сценарий | MB/s | max чанк 16 КиБ |
|---|---:|---:|
| HTML minified (inline script) | 147–154 | 0.32–0.66 мс |
| HTML multiline (76k строк) | 132–139 | 0.28–0.32 мс |
| XML minified | 123–155 | 0.38 мс (один выброс 6.5 мс — прогрев/шум) |
| XML multiline (320k строк) | 111–118 | 0.38–0.42 мс |

8 МБ — 52–72 мс CPU. Для сравнения: tier-B лексер Debug ≥10 МБ/с; диагностика
существенно дешевле подсветки. 64-КиБ чанки дают max 0.87–0.95 мс, 16-КиБ —
запас к бюджету 2 мс. Prime 16 мс синхронно читает ~2–2.5 МБ.

## Тесты и ассеты

- `tests/test_brd_diag.c`: `html_valid`, `html_unclosed_and_mismatch`,
  `html_optional_tags_and_raw_text`, `html_multiline_tag_and_comment`,
  `html_incremental_close`, `html_budget_deterministic`,
  `html_implicit_head_close`, `html_checkpoint_state_is_row_start`; `xml_valid`, `xml_structure_errors`,
  `xml_attrs_entities_comments`, `xml_names_and_roots`, `xml_incremental_close`,
  `xml_budget_deterministic`; `acceptance_assets` (JSON + markup). Аудит 14.11
  добавил `edit_ahead_of_scan_head_keeps_prefix`,
  `second_edit_during_rescan_keeps_spans`,
  `jsonc_block_comment_checkpoint_resume`, `html_convergence_reuses_state`,
  `xml_text_outside_root_is_one_run`, `randomized_edits_match_fresh_scan`,
  `unlimited_cap_keeps_all_errors`, `markup_tag_table_sorted`.
- `tests/test_session_win32.c`: `DiagnosticsHtml`, `DiagnosticsXml`,
  `DiagnosticsLanguageSwitchWhileDisabled`; таймер — `EditDiag.RefreshArmsScanTimer`
  в `test_edit_win32`.
- `assets/acceptance/`: `valid.html`, `invalid_unclosed.html`,
  `invalid_tags.html`, `invalid_stray.html`, `valid.xml`,
  `invalid_unclosed.xml`, `invalid_tags.xml`, `invalid_attrs.xml`,
  `invalid_entity.xml`, `invalid_roots.xml`. `invalid_tokens.html|xml` теперь
  дают структурные ошибки.

## Ограничения

- HTML — практический stack-валидатор, не HTML5 tree builder: misnested
  formatting (`<b><i></b></i>`), foster parenting таблиц, adoption agency
  (`<a>`, `<nobr>`), foreign content (SVG/MathML: регистр и CDATA) могут
  расходиться с браузером. Упрощения: `/>` на не-void, CDATA вне foreign
  content, `plaintext`.
- XML: duplicate attributes, `]]>` в тексте, объявления entity в DTD,
  schema-валидация и проверка position DOCTYPE не делаются; QName строже
  XML 1.0 Name.
- После restore позиции открытых кадров — заглушка чекпоинта (как у JSON);
  при неудачном convergence перевыпущенные EOF-ошибки могут указывать на строку
  чекпоинта, а не на истинный opener.
- Intra-row чекпоинтов для мега-строк нет: правка в однострочном файле
  пересканирует с начала, но остаётся бюджетной.
- Имена тегов/атрибутов длиннее 63 байт хранятся и сравниваются по префиксу
  (фиксированный стек `MarkupState`); для практических документов это ниже
  предела, но два разных имени с общим 63-байтовым префиксом не различаются.
