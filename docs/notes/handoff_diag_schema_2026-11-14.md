# Handoff: JSON Schema в диагностике (14.11.2026)

Завершающий этап остатков диагностики: schema-валидация JSON. Предыдущие
этапы дня — content model HTML, intra-row чекпоинты (blob v2), CSS/CSV
(см. memo 14.11). Все гейты зелёные: `test.bat fast` 50/50,
`gate.bat` 51/51 + perf 3/3, `test.bat full` 51/51.

## Привязка схемы (без проекта, 1 окно = 1 файл)

1. **Builtin по basename** — `package.json`, `tsconfig.json`, `jsconfig.json`;
   таблица в `src/core/diag/brd_schema_data.c` (генератор
   `tools/gen_schemas.py`, источник `tools/schemas/*.json` = SchemaStore
   `e2606e03284e60792672dc9e7e930f3c496c5c3d`, лицензии —
   `docs/third_party.md`).
2. **Локальный `$schema`** — значение верхнеуровневого ключа из head
   (16 строк, `session_head`); относительный путь резолвится от каталога
   документа, читается через `win_file_read_bytes` (cap 1 МБ), регистрируется
   под ключом `local:<путь>`; повторный attach читает из кэша реестра
   (`brd_schema_get(key)` — без перечитывания). http(s) игнорируется.
3. Приоритет: явный локальный `$schema` > builtin. Ключ в
   `WinSession.diag_schema_key`; `win_session_configure_diagnostics`
   переаттачит по нему (Settings off/on, смена политики). Неизвестный ключ
   в `brd_diag_attach_json_schema` — loud failure (false).

## Поднабор draft-07

Поддерживается: `type` (вкл. `integer`→number), `enum`, `const`,
`properties`, `required` (биты увиденных свойств, первые 64),
`additionalProperties` (false → `SCHEMA_UNKNOWN_PROP` на ключе; схема →
констрейнт значения), `items` (схема и tuple), `minItems/maxItems`,
`minLength/maxLength` (≈длина контента), `minimum/maximum`,
`allOf` (конъюнкция), `$ref` `#/...` (материализация при обходе,
защита от циклов глубиной 16).

`oneOf`/`anyOf` — pruning по типу значения: 0 type-совместимых веток →
`SCHEMA_COMBINED`; ровно 1 → её констрейнты; несколько → без ограничений.
Ветки собираются **только с самого узла** (top-level); комбинации,
захороненные под `allOf`/`$ref`-членами, остаются частью конъюнкции и
деградируют в «без ограничения» — их hoisting отвязывал весь корень
tsconfig (в его `allOf` 8-й член — инлайновый `anyOf`, 4 ветки, несколько
совместимы с object; поймано тестом `schema_tsconfig_smoke` 14.11).
`pattern/patternProperties/format/if-then-else/dependencies/not` —
«без ограничения» (ложных срабатываний нет по построению). JSONL без схем.

## Стриминг

- `DiagFrame.sch/seen/child_count/has_sch` + state-level `pend_sch` для
  скаляров (не создают кадров). Захват скаляров/ключей (`last[64]`) в
  lex-циклах DL_STRING/ESC/U/NUMBER/LITERAL; первый байт числа и литерала
  захватывается в `start_value` (в цикл он не попадает —Consumed by step).
- Позиции ошибок: объекты — opener (`SCHEMA_REQUIRED/RANGE`), ключи —
  ключ (`UNKNOWN_PROP`), скаляры — начало значения (`TYPE/ENUM/RANGE/
  COMBINED`).
- Blob v3 (`JSON_CKPT_HDR 34`): флаг схемы + секция констрейнтов целиком
  (all-or-nothing, иначе `state_save` вернёт 0 → чекпоинты отключаются);
  deep JSON (глубина > ~60 при схеме) платит отключением чекпоинтов —
  штатная деградация, скан бюджетный.
- `tsconfig.json`/`jsconfig.json` — JSONC-режим (уже в `jsonc_basename`;
  `allowTrailingCommas` схем согласован).

## Ключевые точки

- `src/core/diag/brd_json_dom.c/h` — read-only DOM (строки декодированы в
  пуле, NUL-терминированы; числа — сырой текст + `brd_json_num_text`).
- `src/core/diag/brd_schema.c/h` — реестр (register/get, ленивый парс,
  failed = без ограничений) + checks (`brd_schema_type_ok/enum_ok/
  range_ok/prop_known/prop_bit/child/child_at/resolve/required_ok`).
- `brd_diag_json.c` — хуки: `start_value` (bind/resolve/type), `close_string`
  (key → UNKNOWN_PROP/бит/pend), `value_complete` (scalar check),
  `close_container` (required/range), blob v3.
- `brd_diag.c` — `brd_diag_attach_json_schema` (ключ → `BrdDiag.schema`,
  re-init имплементации).
- `win_session.c` — `schema_key_for/head_schema_value/schema_local_path`,
  `diag_sync`/`configure_diagnostics`.
- Тесты: `json_dom_parse`, `schema_builtin_registry`, `schema_checks`,
  `schema_oneof_and_ref`, `schema_incremental_matches_fresh`,
  `schema_structural_errors_unaffected` (test_brd_diag);
  `DiagnosticsSchemaBuiltin`, `DiagnosticsSchemaLocal` (test_session_win32);
  acceptance `schema_violation.json` + README.

## Осторожно

- Реестр схем process-wide и никогда не выгружает DOM (максимум ~1 МБ на
  tsconfig) — сознательно.
- Локальный `$schema` читается на каждый attach только если ключ ещё не в
  реестре; изменённый в течение сеанса файл схемы не перечитывается.
- Схема tsconfig **не** флагует неизвестные ключи: ни на корне, ни внутри
  `compilerOptions` (`additionalProperties` отсутствует) — «случайный
  ключ» чист по дизайну схемы. Проверяются типы/enum известных опций
  (`strict`/`allowJs` = anyOf[boolean,null] → строка даёт COMBINED;
  `target` — несколько строковых веток → строковые значения не
  проверяются, числа дают COMBINED).

## Пост-релизный фикс 15.11: stale-спаны при построчном вводе

Ручная проверка tsconfig (`assets/tsconfig.json`, ввод `,`+Enter+`"bad": 0`
посимвольно) вскрыла дыру правила keep-prefix: спаны, эмитированные в
`row_end` («Unterminated string» при открытом ключе), переживали закрытие
кавычки — их валидность зависит от того, чем закончилась строка, а не
только от байтов до правки. Статус-бар показывал 5 err при ~0 ожидаемых.

Решение — переработка col-edit-рескана (проще прежнего): `resume_col`
теперь хранит **офсет восстановления** C = ближайший intra-чекпоинт
`<= col_min` (0, если чекпоинтов нет); сохраняются только спаны правленой
строки с `end <= C` (байт-точны и контекстно валидны по состоянию
чекпоинта), скан восстанавливается в C **с эмиссией** и перевыводит весь
хвост строки свежим. Колоночный флип `emit` и нарезка чанка по колонке
удалены как класс. Для коротких строк C=0 — полная перевыводка строки;
для мега-строк оптимизация сохраняется (реплей от чекпоинта).
Тест `typing_leaves_no_stale_spans` — посимвольный ввод с промежуточными
сканами, финал ≡ свежему скану.
- Позиции required-нарушений после intra-resume — точность opener'а
  зависит от сохранённых open_row/off (точны для первых 110 кадров
  стека; глубже — аппроксимация, как и в v2).
- Ручная GUI-приёмка (сквиглы/тултипы на schema-ошибках, F8, Settings
  off/on, тултип `$schema`) — за автором.
