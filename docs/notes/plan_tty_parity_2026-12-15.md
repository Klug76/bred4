# TTY: паритетные хвосты (encoding, settings, print, find, recovery)

Дата: 2026-12-15. База: `main` после полей печати mac. Статус:
**E0–E7 сделаны 15.12; E9 закрыт 16.12; E8 (recovery) вынесен отдельным
этапом по решению автора 16.12** — дизайн-решения в handoff
2026-12-16, план/аудит перед реализацией. DnD в tty не входит
(решение автора).

## Контекст

Исходное состояние до E1–E7 (для истории): TTY-линия (`br4`) закрыла
T1–T6 и печать T17; ядро правки, поиск, блоки, wrap, диагностика и
печать общие с win/mac. Паритетные хвосты на 15.12:

- **Кодировка**: не было `Reload As`, выбора кодировки/BOM/EOL при Save
  As, MRU не помнил кодировку.
- **Поля печати**: значения, ключи `[print]` и CLI были, строк полей в
  Tools → Settings не было.
- **Per-type настройки**: не было per-extension syntax/diagnostics/tab/
  indent/vspace; диагностика всегда включена.
- **Find/Replace**: не было Find in Selection и шаблона `\n`, Replace All
  без подтверждения.
- **Recovery**: у win/mac есть контейнеры и session restore; у tty нет.
  Решение 16.12 — отдельный полный этап после E9/handoff.

Что уже есть в ядре и не требует переделки: `BrdMruEntry.encoding`
(парсится/сериализуется), `BrdSaveOpts` с encoding/BOM/EOL,
`brd_find_collect` с `BrdFindRange`, `brd_doc_set_tab_size`/
`brd_doc_set_indent_mode`, `brd_indent_defaults`.

## Решения

- **Порядок**: сначала encoding (самый заметный разрыв), затем быстрый
  print-margins UI, затем per-type настройки, find/replace; recovery —
  отдельным решением после них. Каждый этап заканчивается гейтом.
- **mac settings.ini merge** — отдельный короткий фикс **до E1** (E0):
  он не зависит от tty, защищает уже добавленные ключи полей печати и
  убирает известную потерю настроек между окнами. Если делать после,
  известный баг живёт ещё один этап.
- **Encoding-семантика (actual, mac-like; не win-AUTO):**
  - обычный Open — auto-detect (`from_mem_enc`, BOM побеждает);
  - Open Recent с валидной сохранённой кодировкой — `from_mem_force`
    (BOM matching consumed, foreign BOM — данные); AUTO/невалидное —
    auto;
  - после auto open в MRU пишется фактическая BOM-resolved кодировка;
  - Reload — текущая кодировка сессии (не auto); Reload As — Auto/forced
    через тот же worker;
  - Save/Save As — `s->encoding`/BOM/EOL сессии; Save As позволяет их
    выбрать; после open/save/Save As в MRU пишется фактическая
    кодировка.
- **Open Recent + dirty confirm**: снимать стабильную копию `path` +
  нормализованную кодировку до Save As (индекс MRU после save сдвигается
  — аудит P1.1).
- **MRU commit**: при недоступном `state.lock` диск не писать (win-
  поведение), память оставить; иначе два инстанса могут потерять записи.
- **Ключи**: `[print]` — те же имена, что win/mac, булевы как `0|1`.
  Per-type — mac-совместимый блок `[syntax]`: `syntax=1|0`,
  `diagnostics=1|0`, `syntax.<ext>=0|<lang>`, `diag.<ext>=0|1|2`;
  `[diagnostics]` win (`type.*`) не трогается. Чужие секции/ключи не
  трогаются; запись — read-merge-write под существующим `state.lock`.
  E6 добавит `[indent] tab.<ext>=1..16`, `indent.<ext>=auto|spaces|tabs`,
  `vspace.<ext>=on|off`.
- **Find/Replace**: Find in Selection — только STREAM (BLOCK
  отказывается, как win/mac); шаблоны `\n`/`\\` в find и replace;
  многолетний матч (end_row != row) в Replace All не заменяется, как
  win/mac; подтверждение при `count >= 16` (порог win
  `REPLACE_ALL_CONFIRM_MIN`).
- **Recovery**: не смешивать с encoding/settings. Отдельный план/аудит;
  без решения автора — зафиксировать как accepted limitation, а не
  молча оставлять.
- **Никаких изменений win/mac GUI**; core — только если без этого не
  обойтись (предпочтительно local helpers).

## Этапы

### E0. mac: merge settings.ini (отдельно, до E1) — СДЕЛАНО 15.12

`SettingsStore.update` фиксирует field-level `SettingsPatch` (скаляры +
set/remove словарей), `save` делает read-merge-write под
`settings.ini.lock` (`flock`, 250 мс) и atomic replace; чужие поля
другого инстанса сохраняются, последняя правка поля побеждает,
lock/write failure держит патч в `pending`. No-op update не пишет файл.
Тесты — `testSettingsMerge` (`test_session_mac`): два stale-инстанса,
theme/font/margins, словари, удаление, no-op, lock-unavailable + flush.
Незнакомые секции/ключи по-прежнему не сохраняются (writer пишет только
известные mac-секции) — отдельный вопрос, если понадобится downgrade-safe
формат.

### E1. MRU encoding + открытие/переоткрытие — СДЕЛАНО 15.12

Аудит: `audit_plan_tty_e1_2026-12-15.md` (approve-with-changes).

- `BrdMruEntry.encoding` уже есть; tty его не заполнял
  (`brd_mru_touch(..., NULL)`).
- `tty_session_open_file_enc(a, path, enc)`: AUTO/невалидное —
  detect + `from_mem_enc`; валидное — `from_mem_force`. Обычный
  `tty_session_open_file` — обёртка AUTO. `tty_session_reload` =
  `reload_as(s->encoding)`; `tty_session_reload_as` публичный для E2.
- Запись фактической кодировки в MRU после open/save и после Save As:
  копия entry в стек, `.encoding`, `brd_mru_touch` с копией (view/lang
  целы). Save пишет `s->encoding`, не `file->encoding`.
- Open Recent при грязном буфере сохраняет `pending_open_path` +
  `pending_open_enc` (не индекс) и использует их в confirm-resume.
- `tty_session_commit_mru` при недоступном `state.lock` диск не пишет.
- Тесты (`test_tty_app`): forced CP866 через Open Recent при auto-
  детекте UTF-8; plain Open игнорирует stored и перезаписывает entry;
  Reload держит CP866, `reload_as(AUTO)` даёт UTF-8; save пишет
  `s->encoding` (CP1251), а не load-time; dirty Open Recent +
  Save As открывает исходный `a.txt`, не сдвинутый `b.txt`; UTF-16 BOM
  через Open Recent; commit без lock не создаёт `mru.ini` и пишет
  после снятия блокировки. Гейт: `./build.sh Debug`, `test_tty_app`,
  `ctest -L tty` 11/11; полный **76/76**, strict perf **2/2**;
  `./build.sh DebugAsan` + `ctest --test-dir build/DebugAsan -L tty`
  11/11; `fs_policy_tty`/`test_hermetic` зелёные.

### E2. File → Reload As — СДЕЛАНО 15.12

- Динамическое подменю, как Open Recent/Syntax: `Auto-detect` +
  `brd_enc_list`; `TTY_ACT_RELOAD_AS` + arg.
- Dirty-подтверждение хранит выбранную кодировку в `pending_reload_enc`;
  после `y` вызывает `tty_session_reload_as`. Обычный Reload тоже
  записывает в `pending_reload_enc` текущую кодировку и использует тот
  же confirm-путь.
- После reload обновляются encoding/BOM/EOL сессии, MRU, статус.
- Тесты (`test_tty_app`): `ReloadAsMenuForcesEncoding` (меню: Reload As →
  CP866, затем Auto → UTF-8), `ReloadAsConfirmUsesSelectedEncoding`
  (dirty, CP1251, `y`, текст/кодировка). Попутно обновлены старые тесты
  под сдвиг пунктов File и общий хоткей R: Save/Save As теперь строки
  6/7, Reload — `r` + Enter, Exit в mouse-тесте — строка 10.
- Гейт: `ctest -L tty` 11/11; полный **76/76**, strict perf **2/2**;
  DebugAsan tty 11/11.

### E3. Save As: encoding/BOM/EOL — СДЕЛАНО 15.12

- Поток: путь → overwrite-confirm (если цель существует) → оверлей
  `Save As options` → запись. Так `n` в overwrite-confirm возвращает
  прежний path-промпт без потери введённого пути; same-path Save As
  (`same_as_session`) остаётся обычным Save и оверлей не показывает.
- Оверлей (`TTY_MODE_SAVE_OPTS`): строки Encoding / BOM / Line endings /
  `[ Save ]`; Up/Down, Left/Right/Enter/Space, Esc; мышь. Encoding —
  `brd_enc_list` (Auto нет: сохраняем конкретную), BOM — только
  UTF-8/UTF-16 (иначе `n/a` и не переключается), EOL — As-is/LF/CRLF/CR.
- `save_as_commit` применяет encoding/BOM/EOL к сессии перед записью,
  `tty_session_save` использует `s->eol_policy`; при ошибке старые
  path/encoding/BOM/EOL восстанавливаются. После успеха — MRU encoding,
  re-detect языка, resume dirty-цели (quit/open recent).
- Тесты (`test_tty_app`): `SaveAsOptionsEncodingBomEol` (UTF-8 → UTF-16LE,
  BOM on, LF; побайтовая проверка PDF-нет — файла: `FF FE a 0 b 0 c 0
  LF 0`), `SaveAsOptionsCancelAndBomPolicy` (CP1251, BOM `n/a`, Esc не
  создаёт файл и не меняет сессию), `SaveAsExistingTargetConfirms`
  (overwrite `y` → options → CP1251). Существующие Save As-тесты
  обновлены на оверлей (`save_opts_accept` — 3 Down + Enter).
- Гейт: `./build.sh Debug`, `ctest -L tty` 11/11; полный **76/76**,
  strict perf **2/2**; DebugAsan tty 11/11.

### E4. Поля печати в Settings (быстрый выигрыш) — СДЕЛАНО 15.12

- Две строки `Margin X`, `Margin Y` (`SETTINGS_MARGIN_X_ROW/Y_ROW`, 0..50,
  шаг 1) после Orientation; значения `N mm`; Right/Space/Enter/клик — +1,
  Left — −1, кламп по `TTY_PRINT_MARGIN_MAX_MM` (без цикла, в отличие от
  Print Size). `SETTINGS_ITEMS` 12, close-row сдвинут.
- Persist `print_margin_x_mm/y_mm` уже был в load/commit (E0-предшественник);
  print забирает значения при вызове (`tty_prompt.c`), отдельных правок
  печати не понадобилось.
- Тест `PrintMarginsSettingsAdjust`: load 49/1, right ×2 → 50 (кламп),
  left ×2 → 0, Space → 1, commit пишет 50/1, `theme`/`print_font_pt`
  сохраняются. `SettingsCloseRowAndOutside` обновлён под close-row 12
  (строка 15, мышь — 16).
- Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**,
  DebugAsan tty 11/11, `fs_policy_tty`/`test_hermetic` зелёные.

### E5. Settings pages: diagnostics + per-type syntax/diag — СДЕЛАНО 15.12

- Settings разбит на страницы `Global` / `Current type` / `Print` (Tab и
  Shift+Tab; `settings_page`, `settings_sel` — строка в странице; рамка
  фиксированной высоты 10, close-row считается по текущей странице).
  Global: wrap/invisibles/gutter/color/ambiwidth + `Syntax` и
  `Diagnostics` (мастера); Current type: `File type` (extension или
  `untitled`), `Syntax` (Auto → Off → языки → Auto), `Diagnostics`
  (Default/On/Off); Print: прежние строки + margins.
- Модель: `settings_syntax`/`settings_diag` (default on) и
  `TtyTypePref type_prefs[32]` (`ext`, `syntax` −1/0/lang, `diag`
  0/1/2). Ключ — нижний регистр расширения, `=`/control → `_`,
  без расширения — `untitled` (mac parity). Политика в
  `tty_session_apply_policy`: per-file MRU > per-type syntax > master
  syntax/auto; diagnostics: per-type diag > master, язык — per-file
  manual, иначе per-type, иначе auto (даже при syntax Off — mac
  parity). View → Syntax checkmarks читают `tty_session_syntax_choice`
  (per-file, затем per-type).
- Persist — mac-совместимый `[syntax]` (`syntax=0|1`,
  `diagnostics=0|1`, `syntax.<ext>=0|lang`, `diag.<ext>=0|1|2`):
  read-merge-write вставляет ключи после заголовка, удаляет только
  свои строки, чужие (`diag_tips`, комментарии) и `[diagnostics]`-ключи
  win (`type.*`) сохраняет; устаревший `[diagnostics] diagnostics=`
  вычищается, новый блок не дублируется. `[print]`-булевы теперь
  пишутся как `0|1` (win/mac формат), on/off по-прежнему читается.
- Тесты: `SettingsTypePageOverrides` (страницы, клики/клампы цикла,
  live attach/detach diagnostics, round-trip `syntax.txt`/`diag.txt`),
  `LanguageAndDiagPolicyPrecedence` (master/type/per-file/manual для
  syntax и diag), `SettingsPreserveForeignSyntaxKeys` (`diag_tips=0`,
  win `type.txt=off`, numeric `[print]`, нет дублей и мусорных ключей).
- Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**,
  DebugAsan tty 11/11, `fs_policy_tty`/`test_hermetic` зелёные.

### E6. Tab size / indent / vspace per type — СДЕЛАНО 15.12

- Current type получил строки `Tab size` (1..16), `Indent`
  (Auto/Spaces/Tabs), `Virtual space` (on/off); `SETTINGS_TYPE_ITEMS`
  = 6. `TtyTypePref` расширен `tab_size` (0 = default), `indent`
  (−1 default, else `BrdIndentMode`), `vspace` (−1 default, 0/1); запись
  `[indent] tab.<ext>`, `indent.<ext>=spaces|tabs` (auto = нет ключа),
  `vspace.<ext>=1|0` (mac-формат; on/off читается).
- `tty_session_indent` считает эффективные prefs: default от
  `brd_indent_defaults` по эффективному языку (fallback — auto_lang);
  overrides поверх. `apply_policy` вызывает `brd_doc_set_tab_size`/
  `brd_doc_set_indent_mode` и `brd_edit_set_vspace` для обеих панелей;
  при смене tab/indent — `tty_app_relayout`, `brd_edit_wrap_sync`
  замечает новый tab size, сбрасывает breaks и держит верхнюю строку и
  каретку.
- Commit `[indent]` — read-merge-write: свои `tab.`/`indent.`/`vspace.`
  строки заменяются, win-варианты с `@syntax` и прочие ключи
  сохраняются; пустой блок не дублируется.
- Тесты: `IndentOverridesApplyAndPersist` (дефолты, UI-циклы, clamp,
  обе панели при split, round-trip `tab.txt=5`/`vspace.txt=1`, отсутствие
  `indent.txt`), `TabSizeRewrapsAndKeepsCaret` (wrap-лейаут получает
  новый tab size, каретка на месте). Wrap-правило vspace — в core
  (`brd_edit_set_vspace`), tty только передаёт значение.
- Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**,
  DebugAsan tty 11/11, `fs_policy_tty`/`test_hermetic` зелёные.
- Граница: mac GUI при своём save не знает `tab.*`/`indent.*` (пишет
  только известные поля) и может их потерять; `vspace.*` в формате
  1/0 mac сохраняет.

### E7. Find/Replace parity — СДЕЛАНО 15.12

- `\n`/`\\` в find и replace: `find_query_build` декодирует поле через
  `brd_sesc_unescape_ui` (панельная конвенция win/mac) на каждом
  поиске/F3/live/replace-all; замена тоже декодируется, а при наличии
  LF идёт через `brd_doc_replace_block` (replace_matches LF не
  принимает). Многострочный поиск показывает хит по `end_row/end_col`
  (был баг: каретка оставалась в строке начала).
- Replace All: многострочные совпадения не заменяются (сообщение
  `multi-line matches: search only`, как win/mac); при count ≥ 16 —
  `TTY_CONFIRM_REPLACE_ALL` с числом, n/Esc возвращают в phase2 без
  правок, y пересобирает и применяет. При успехе range сбрасывается.
- Find in Selection: `BrdFindRange find_range` + версия контента на
  момент снимка; Alt+S в find/replace — capture STREAM-выделения или
  отказ (BLOCK/пусто), повторный Alt+S — off, маркер ` Sel` в
  статусной строке. Снимок валиден только при том же
  `content_version`; правка/смена документа/панели его сбрасывают.
- Тесты: `FindPatternNewlineAndReplacement` (multi-line find + LF в
  замене через replace_block), `FindInSelectionScopesAndToggles`
  (1 из 1 в диапазоне, off → 2 из 2), `FindRangeInvalidatedByEdit`
  (правка снимает снимок, F3 идёт по всему документу),
  `ReplaceAllConfirmsLargeRuns` (16: n → без правок, y → replaced 16),
  `ReplaceAllSmallRunAndMultiLineRefusal` (15 без подтверждения;
  multi-line отказ).
- Гейт: `./build.sh Debug`, полный **76/76**, strict perf **2/2**,
  DebugAsan tty 11/11, `fs_policy_tty`/`test_hermetic` зелёные.

### E8. Recovery/session — РЕШЕНО 16.12: отдельный полный этап

Решение автора после гриля 16.12: recovery в tty делаем, но **не в этом
плане** — отдельным этапом после E9 и handoff. Дизайн-решения
(полный recovery, `TCR4` в `XDG_STATE_HOME`, periodic 3 с/15 с, claim
`flock`, restore/list UX, лимиты 16/64 MiB, cleanup) зафиксированы в
handoff 2026-12-16; формальный план/аудит создаётся перед реализацией.
Accepted limitation не фиксируем.

### E9. Доки, гейты, живая приёмка — СДЕЛАНО 16.12 (живая приёмка — за автором)

- REQUIREMENTS **T18**, ARCHITECTURE tty-раздел (tty-редактор и
  `[syntax]`/`[indent]`), `docs/keys.md` (Alt+S, `\n`/`\\`, Replace All
  confirm), `memo/facts-macos.md`, `memo/log-macos.md`.
- Финальный гейт: `./build.sh Debug`, полный **76/76**, strict perf
  **2/2**, DebugAsan tty **11/11**, `fs_policy_tty`/`test_hermetic`
  зелёные. Release не собирался (по правилу — только по указанию).
- Живая приёмка в Terminal.app/WSL (автор): encoding/Reload As/Save As,
  margins, per-type, find/replace; изолированный
  `XDG_CONFIG_HOME`/`XDG_STATE_HOME`. В handoff 2026-12-16 — чеклист.

## Тесты

- E1: MRU encoding round-trip, Open Recent, Reload forced, fallback.
- E2: меню/действие, dirty-confirm, invalid/Auto.
- E3: BOM/EOL policy, cancel, overwrite-confirm, same-path.
- E4: clamp/round-trip/чужие ключи.
- E5: per-type INI, precedence, live diagnostics, master off.
- E6: tab/indent/vspace apply, rewrap, persist.
- E7: escape parser, find range, replace-all confirm/threshold, block.
- E8 — отдельный этап recovery; его тесты (контейнер/claim/restore/
  signal/lock) входят в его план/аудит, не в этот.
- Политики: `fs_policy_tty`, `test_hermetic`, `policy_selftest`; tty-
  тесты не должны читать реальные настройки/файлы вне temp.

## Гейты

Каждый этап: `./build.sh Debug`, `ctest --test-dir build -LE perf`
(или `ctest -L tty` для узкого цикла), `fs_policy_tty`, `test_hermetic`.
Конец плана: полный Debug, strict perf, DebugAsan (C/tty), живая
Terminal.app-приёмка. Release — по указанию автора.

## Риски

- **Settings merge**: tty пишет только свои секции; чужие ключи и
  порядок не трогать. Новые per-type ключи не должны ломать загрузку
  старых файлов (форматы не стабильны, но мусор не должен ронять старт).
- **Encoding**: сохранённая кодировка устаревает при внешней
  перекодировке — всегда остаётся Auto-detect в Reload As.
- **Save As**: state machine path → options → overwrite; отмена на любом
  шаге не должна менять сессию/путь.
- **Settings pages**: терминал мал; нужен скролл/страницы, не ломать
  клики и hotkeys.
- **Tab size**: смена инвалидирует wrap/deriv/scan; пересборка и
  восстановление каретки — главный риск.
- **Find in Selection**: снимок диапазона должен сбрасываться на любой
  правке, иначе поиск уйдёт в stale-координаты.
- **Recovery**: сигналы и блокировки; не делать FS в обработчике
  сигнала; отдельный аудит.

## Не входит

DnD в tty, IME, column-маркеры, accessibility, print preview,
scrollback, light/dark-тема приложения (терминальные ограничения);
tty recovery (отдельный этап, решение 16.12); многострочная замена
многолетних матчей и cap Replace All в ядре (общий backlog); win/mac
GUI; Release без указания.

## Приёмка

Живой прогон `br4` в Terminal.app (и WSL, если доступен) с изолированным
`XDG_CONFIG_HOME`: открыть cp1251/UTF-16 файл через Reload As; Save As с
LF/CRLF и BOM; Open Recent сохраняет кодировку; поля печати меняются в
Settings и попадают в PDF; per-type syntax/diag/tab/vspace применяются и
переживают перезапуск; Find in Selection, `\n` и confirm Replace All;
`flo exit: 0` и отсутствие лишних файлов в конфиге.
