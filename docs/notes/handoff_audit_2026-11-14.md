# Handoff: аудит и фиксы диагностики (2026-11-14)

Статус: **Debug-гейт зелёный** (51/51 + perf 3/3), **Release** — полный
блокирующий набор 51/51 + perf 3/3, **DebugAsan** — 51/51 (флейк
`sample_minified_h_scroll_frames` не проявился). `test_brd_diag` 54/54,
`test_session_win32` 28/28, `test_edit_win32` 173/173, `test.bat fast` 50/50.
**Ручная GUI-приёмка выполнена 14.11** (все ассеты `assets/acceptance`,
Settings off/on + Apply/OK/Cancel, смена языка, A4 на 12.8MB JSON —
итоги ниже). Найден и исправлен один баг: при Syntax: Off оставался висеть
устаревший счётчик «N err»; фикс в `win_main_apply_language_policy`
(диагностика и статус-бар обновляются безусловно — функция вызывается только
при переключении языка), `test.bat fast` 50/50, `gate.bat` 51/51 + perf 3/3,
GUI перепроверена.

Аудит и его реестр — `audit_2026-11-14.md`; предыдущий этап —
`handoff_html_xml_diag_2026-11-14.md`, семантика — `html_xml_diag_2026-11-14.md`.
Код фиксов и тесты — в **r338**; в рабочей копии на момент записи оставались
обновления этого handoff/audit/design/memo (Release/ASan-статусы).

## Что закрыто аудитом

1. **A1 — resume/watermark драйвера.** `brd_diag_note_content_change_range`
   берёт `resume = min(min_row, scan_row, resume_row)`; строки между головой
   скана и правкой больше не перепрыгиваются. `old_valid_to` не понижается,
   пока `eof_done == false`, поэтому вторая правка во время rescan сохраняет
   watermark и не теряет/не дублирует хвост. Регрессии:
   `edit_ahead_of_scan_head_keeps_prefix`,
   `second_edit_during_rescan_keeps_spans`.
2. **A2 — JSONC-чекпоинт.** `json_state_restore` восстанавливает `lex` из
   `comment` (`1 -> BLOCK_COMMENT`, `2 -> BLOCK_STAR`); `/* ... */` длиннее
   64 строк после resume не парсится как JSON. Тест
   `jsonc_block_comment_checkpoint_resume`.
3. **A5 — convergence markup.** Restore сохраняет `quote`/`decl_quote` как
   0/`'`/`"`; 0 больше не превращается в `"`, поэтому blob после restore
   совпадает с чекпоинтом и convergence срабатывает. Тест
   `html_convergence_reuses_state`.
4. **A3 — per-type политика при смене языка.** `syntax_apply` вызывает
   `win_main_apply_language_policy`, поэтому View → Syntax (ручной/авто)
   применяет `[diagnostics]` и `[tooltip]` нового syntax. Сессионная часть:
   `DiagnosticsLanguageSwitchWhileDisabled`.
5. **A4 — scan-таймер.** `win_edit_diag_refresh` вызывает `scan_timer_sync`;
   включение диагностики из Settings на большом файле продолжает фоновый
   скан. Тест `EditDiag.RefreshArmsScanTimer`.
6. **A6 — OOM attach.** Новый пасс собирается до замены; при неудаче старый
   остаётся. `brd_diag_attach_limit` больше не detach'ит заранее.
7. **A8 — XML text-run.** `TEXT_OUTSIDE_ROOT` даёт один спан на текстовый
   ран (`hello world` = один), а не на каждое слово. Тест
   `xml_text_outside_root_is_one_run`.
8. **A7 — bulk EOF merge.** `span_merge` вливает EOF-спаны в `converge`
   одним O(count+n) слиянием; одиночные вставки остаются в порядке скана.
   Unlimited — только API/тесты, UI-cap 100. Тест
   `unlimited_cap_keeps_all_errors`.
9. **A9 — гигиена.** Удалены мёртвые `tag_close`/`entity_kind`/`string_bad`;
   добавлен тест `markup_tag_table_sorted`; 63-байтовый префиксный cap имён
   задокументирован.
10. **Property/randomized.** `randomized_edits_match_fresh_scan` (16 JSON +
    10 HTML seed): случайные insert/backspace/delete/enter перемежаются с
    `brd_diag_scan_step`; финальный текст сериализуется и сравнивается с
    чистым сканом по `(row,start,end,code)`.

## Инварианты

1. `scan_row` не перепрыгивает строку, которая не опубликована и не покрыта
   `valid_to`; `resume` учитывает голову скана; watermark не понижается до
   завершения rescan.
2. Чекпоинт диагностики — только в начале строки (`scan_off == 0`).
3. EOF-зависимые спаны несут `BRD_DIAG_SPAN_EOF`; при правке вынимаются;
   convergence возвращает их при совпадении состояния, иначе `impl->eof`
   публикует заново.
4. JSONC: блочный комментарий — часть состояния чекпоинта (`comment`/`lex`).
5. Markup: `quote`/`decl_quote == 0` означают «вне quoted value» и не
   канонизируются в `"` при restore.
6. Смена языка (ручная или Auto) проходит через
   `win_main_apply_language_policy`; диагностика и tooltip следуют per-type
   политике.
7. Включение/выключение диагностики через Settings обновляет пасс и
   scan-таймер; `Show error tooltips` не вызывает rescan.
8. Attach успешен — старый пасс заменяется; ошибка/OOM — старый остаётся.
9. Cap 100 и `100+ err`; unlimited (`brd_diag_attach_limit(...,0)`) — только
   API/тесты.
10. Paint-path (`brd_diag_line_view`, gutter, статус-бар, F8, tooltip) не
    сканирует.

## Известные ограничения

- HTML — практический stack-валидатор, не HTML5 tree builder: misnested
  formatting, foster parenting таблиц, adoption agency (`<a>`, `<nobr>`),
  foreign content (SVG/MathML), `/>` на не-void и `plaintext` могут
  расходиться с браузером.
- XML: duplicate attributes, `]]>` в тексте, объявления entity в DTD,
  schema и position DOCTYPE не проверяются; отсутствие корня сознательно не
  репортится, чтобы пустой новый `.xml` оставался чистым. QName строже
  XML 1.0 Name.
- После restore позиции открытых кадров — заглушка чекпоинта; при неудачном
  convergence перевыпущенные EOF-ошибки могут указывать на строку
  чекпоинта. `state_save` не хранит `open_row/open_off`; после исправления
  A5 convergence снова работает для обычных чекпоинтов, но замена opener'а
  на такой же тип остаётся приблизительной.
- Имена тегов/атрибутов длиннее 63 байт сравниваются по префиксу
  (фиксированный `MarkupState`).
- При Syntax: Off диагностика закономерно отсутствует (валидатора для
  «без языка» нет), счётчик ошибок скрывается — поведение после фикса
  stale-счётчика.
- Intra-row чекпоинтов для мега-строк нет: правка в однострочном файле
  пересканирует с начала в пределах бюджета.
- A7: одиночный `span_insert` остаётся O(n) на out-of-order вставку;
  реальные источники ограничены глубиной стека (512) и UI-cap 100,
  unlimited — тестовый.
- JSON schema, content model HTML, intra-row чекпоинты и диагностика
  остальных языков — backlog.

## Ручная GUI-приёмка (14.11, выполнена)

- Все ассеты `assets/acceptance` открыты вручную: счётчики статус-бара,
  метки гуттера и сквиглы совпали с README по каждому файлу
  (`valid.*` — 0; `invalid_unclosed.json` — 1 на `[`; `invalid_tokens.json` — 8;
  `.jsonc` — 1 (комментарии/trailing comma чистые); `.jsonl` — 1 на последней
  строке; `invalid_wrap.json` — 2, сквиглы на переносах при Word Wrap,
  F8/Shift+F8 между ошибками; HTML/XML-набор — 2/1/1/2/1/1/3 как ожидалось;
  lex-подсветка `==` и голого `<` в HTML — красным без диагностик).
- Settings (Alt+Enter): Highlight errors off/on пересобирает пасс, счётчик,
  гуттер; Show error tooltips off/on — без rescan (инвариант 7); Apply/OK/Cancel
  работают, настройки переживают перезапуск.
- A3: кнопка Syntax — Auto/Off/языки; XML под HTML — 1 err вместо 3, возврат
  Auto — 3 err; кнопка и счётчик консистентны на всех переходах.
- A4: `big.json` 12.8MB/250k строк, ошибки в хвосте — «2 err» досчитывается,
  F8 прыгает на Ln 250002 и заворачивает; цикл Highlight off/on в Settings —
  скан продолжается, сталла нет.
- Найден и исправлен баг (см. статус выше): Syntax: Off оставлял устаревший
  счётчик «N err»; после фикса Off скрывает счётчик, все переходы
  Auto/Off/HTML/XML консистентны. F8 при Off ничего не находит.
- Не проверено визуально: hover-тултип (любой синтетический клик завершается
  button-down, `WM_LBUTTONDOWN` скрывает тултип; механизм покрыт headless
  тестами) — ограничение инструментария, не приложения.

## Следующий шаг

- **Release/ASan:** уже прогнаны 14.11; повторять после крупных изменений
  (правка `win_main_apply_language_policy` — мелкая, достаточно очередного
  планового прогона).
- **Backlog:** JSON schema, content model HTML, intra-row чекпоинты, тёмная
  тема UI, диагностика остальных языков.
- SVN-коммит текущих доков — за автором.

## Команды

```bat
build.bat Debug
test.bat fast
gate.bat
build\test_brd_diag.exe
build\test_session_win32.exe
build\test_edit_win32.exe

build.bat Release
test.bat full Release
build.bat DebugAsan
test.bat full Asan
```

Release perf отдельно:
`ctest --test-dir build\Release -L perf --repeat until-pass:3 --output-on-failure -j1`.

Лог приложения — `bred4_dbg.log` рядом с exe. F8 / Shift+F8 — Search →
Next / Previous Error.

## Файлы

- Core: `src/core/diag/brd_diag.{h,c}`, `brd_diag_internal.h`,
  `brd_diag_json.c`, `brd_diag_markup.c`.
- Платформа: `win_session.c`, `win_main.c`, `win_edit_ctl.c`,
  `win_edit_input.c`, `win_prefs.c`, `win_statusbar.c`,
  `render/win_edit_renderer_d2d.c` (diagnostics-часть).
- Тесты: `tests/test_brd_diag.c`, `test_session_win32.c`,
  `test_edit_win32.c`, `test_prefs_win32.c`, `test_render_win32.c`.
- Ассеты: `assets/acceptance/{valid,invalid_*}.{json,jsonc,jsonl,html,xml}`,
  `assets/acceptance/README.md`.
- Доки: `audit_2026-11-14.md`, `handoff_html_xml_diag_2026-11-14.md`,
  `html_xml_diag_2026-11-14.md`, `docs/PLAN.md`,
  `docs/ARCHITECTURE.md` §12.3/12.5, `memo.md`
  (+ `archive/memo-full-2026-11-14e.md`).
