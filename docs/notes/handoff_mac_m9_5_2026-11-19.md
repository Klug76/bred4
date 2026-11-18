# Handoff: macOS M9.5 — подсветка, диагностика, аудит, 19.11.2026

Снимок Mac-сессии после M9.5: attach языков, RowCache со стилями,
фоновые tier A/B-сканы, зигзаги/гуттер/статус, F8-навигация, tooltip’ы,
страница Settings. Аудит этапа выполнен и закрыт первым пунктом ниже,
повторная GUI-приёмка после фиксов пройдена. Windows-линия не
затронута: правки только в `src/platform/mac/`, `tests/*mac*`, своей
секции CMake и `memo/*macos*`/`docs/notes/*mac*`.

План — `docs/notes/plan_macos_m9_5_2026-11-18.md`; журнал —
`memo/log-macos.md`, факты — `memo/facts-macos.md`.
Предыдущий снимок — `handoff_mac_m9_4d_2026-11-18.md`.

## 0. Аудит M9.5 (закрыт 19.11)

Сверка с Windows (`win_prefs_highlight_for_path_ex`, `diag_policy_apply`,
`lex_visible_missing`, `lex_scan_budget`) и с планом этапа. Живая
приёмка до и после фиксов.

**Найдено и исправлено:**

1. **Per-type syntax не побеждал master.** `effectiveLanguage` сначала
   проверял master-выключатель. Теперь override `0`/язык решает раньше,
   master наследуется только для Auto — как в Windows.
2. **Диагностика снималась вместе с подсветкой.** При `Syntax → Off`
   исчезали зигзаги и `N err`. Введён `diagnosticLanguage`: валидатор
   следует detected/manual языку независимо от highlight switch, как
   `diag_policy_apply`. Теперь Off снимает цвета, но оставляет ошибки.
3. **Лишние переатачивания.** Смена настроек пересоздавала lex/diag при
   том же языке/mode и сбрасывала tier-A watermark/diag scan. Lex
   переатачивается только при смене `brd_lex_lang`, diag — при смене
   сигнатуры lang/mode/limit; `appliedDiagOn` выставляется по результату
   attach.
4. **Не ремонтировались вытесненные tier-A строки.** После завершения
   скана таймер останавливался, и прокрутка в вытесненные direct-mapped
   строки навсегда оставалась на tier B. Добавлены `lexVisibleMissing`,
   `brd_lex_republish_rows` вне `pending`, рестарт таймера на
   scroll/resize.
5. **Фиксированный квант скана.** 32 КиБ не адаптировались к тяжёлым
   грамматикам: chunk 4…64 КиБ по времени вызова (target 2 мс, цикл
   5 мс), как `lex_scan_budget`.
6. **Tooltip.** В wrap не учитывался `h_scroll`; точка ниже последней
   строки показывала ошибку последней строки (`wrapRow` клампит visual
   row). Добавлены `h_scroll`, guard `visual < totalRows`; `visibleLineRange`
   клампит first.
7. **Флаг diag при OOM.** `appliedDiagOn` выставлялся даже при неудачном
   attach. Теперь по результату, при выключении диагностики detach
   выполняется всегда.

**Верификация аудита.** Чистая пересборка (`--clean-first`) без
предупреждений; `ctest -LE perf` — **40/40**. Новые тесты: per-type On
побеждает master Off; диагностика переживает master/per-type Off; F8 под
wrap; стиль строки через wrap-break; палитры light/dark по 15 цветов.
Повторная GUI-приёмка 19.11: Off снимает цвета, но зигзаг/гуттер/`1 err`
остаются; Auto возвращает; Settings master и per-extension Apply/Remove
работают.

## 1. Что готово в M9.5

- **Языки.** `MacSession` владеет политикой: `brd_lang_detect` по пути и
  первым 16 строкам/4096 байтам (binary → NONE); master `syntax`,
  `diagnostics`, `diag_tips`; per-extension `syntax.<ext>` (0=Off,
  >0=BrdLang), `diag.<ext>` (0=default/1=on/2=off); `brd_lex_attach` +
  `brd_diag_attach_limit` (JSON strict/jsonc/jsonl, CSV-диалекты, лимит
  100). Per-type On/Off приоритетнее master; Auto наследует master.
  Диагностика следует detected/manual языку независимо от подсветки.
  Save As пересчитывает язык по новому пути и переприменяет политику.
- **UI.** View → Syntax (Auto/Off/языки), Edit → Next/Previous Problem
  (F8/⇧F8), Tools → Settings… (⌘,) — master-чекбоксы и редактор
  политики для расширения (Apply/Remove), изменения применяются сразу.
- **Рендер.** `RowSource` хранит абсолютные byte-offset кластеров
  (исправлены wrap-продолжения и h-scroll) и использует
  `brd_grid_ensure_map_seeded` для wrap. `RowCache` (doc_id/content_version/
  slice/invis/font/tab/lex_state_id/span_gen) хранит `RowDisplayData` +
  стиль на кластер; lex-спаны читаются через `brd_lex_line_view`, paint
  не запускает VM. `RowPainter.Theme` — палитра 15 видов спанов
  light/dark и цвет ошибки; `drawRow` переключает цвет по стилю.
- **Сканы.** Таймер 15 мс: `brd_lex_pin_rows` по видимому диапазону,
  `brd_lex_scan_to` с адаптивным квантом 4…64 КиБ (target 2 мс,
  цикл 5 мс), `brd_lex_republish_rows`; `lexVisibleMissing` держит
  таймер для ремонта вытесненных строк; `brd_diag_scan_step` 32 КиБ/2 мс.
  Любая правка (`noteEdit` → `paneEdited`/`afterCommand`) зовёт
  `EditView.documentDidChange` (очистка кэша, перезапуск сканов).
- **Диагностика.** Зигзаги под спанами (4 px), квадрат в гуттере,
  `N err`/`N+ err` в статусе, `EditState.goToDiagnostic` через
  `brd_diag_next`, tooltip с `brd_diag_message` (гуттер — первая ошибка
  строки); point-ошибки расширяются до клетки, wrap/h-scroll
  учитываются.
- **Настройки.** `settings.ini` v1, секция `[syntax]`: `syntax`,
  `diagnostics`, `diag_tips`, `syntax.<ext>`, `diag.<ext>`. Страница
  Settings пишет через `SettingsStore` и сразу переприменяет политику.

## 2. Инварианты

- **Границы слоёв:** весь mac-код — только `src/platform/mac/`; ядро не
  знает об AppKit/CoreText; Windows-файлы не трогать.
- **Политика языков:** per-type On/Off приоритетнее master, Auto
  наследует master; диагностика независима от highlight switch
  (`diag_policy_apply`). Повторный attach без смены языка/mode не
  делается — tier-A watermark и diag scan сохраняются.
- **RowCache:** ключ doc_id/content_version/slice/invis/font/tab/
  lex_state_id/span_gen; стили считаются по абсолютным byte-offset
  кластеров; paint никогда не запускает VM.
- **Сканы:** видимые строки пиннятся и перепубликуются, вытесненные
  ремонтируются фоновым тиком; квант адаптивный; правка перезапускает
  таймер.
- **Диагностика:** байтовые спаны → клетки через `cellOf`, клип по wrap
  окну и h-scroll; одна клетка минимум для point-ошибки; F8 ставит
  stream-выделение и каретку на конец спана.
- **Герметичность тестов:** без NSApplication и системного clipboard;
  GUI-приёмка — только по разрешению автора.
- **Сборка:** Swift-таргеты только при `APPLE && Ninja`; CMP0157 NEW;
  Debug — incremental, Release — wholemodule. `-Werror` для своего кода.
- **Memo:** `memo/log-macos.md` / `memo/facts-macos.md`; коммит → push,
  сообщения на английском.

## 3. Точки в дереве

- `src/platform/mac/app/MacSession.swift` — язык/политика, attach lex
  и diag, Save As re-detect, кэш сигнатуры diag.
- `src/platform/mac/app/SettingsStore.swift` — `syntax`/`diagnostics`/
  `diag_tips`, per-extension overrides, INI.
- `src/platform/mac/app/SettingsWindow.swift` — страница Settings.
- `src/platform/mac/app/AppController.swift` — View → Syntax, F8-пункты,
  Tools → Settings, применение политики на open/install/split/Save As.
- `src/platform/mac/edit/EditView.swift` — RowCache, стили, зигзаги,
  гуттер-маркеры, статус `N err`, tooltip, scan scheduler,
  `documentDidChange`, F8.
- `src/platform/mac/edit/EditState+Editing.swift` —
  `goToDiagnostic`.
- `src/platform/mac/render/RowCache.swift` — кэш строк и стилей.
- `src/platform/mac/render/RowSource.swift` — абсолютные byte-offset,
  seeded map, `PaintRow.styles/diags/hasDiag`.
- `src/platform/mac/render/RowPainter.swift` — палитра спанов, цвета
  кластеров, зигзаги, гуттер-маркер.
- `src/platform/mac/bridging/bred4core.h` — `brd_lex`/`brd_lang`/
  `brd_diag`.
- `tests/test_edit_mac.swift`, `tests/test_session_mac.swift`,
  `tests/test_render_mac.swift`.

## 4. Зафиксированные решения

- **Диагностика независима от подсветки:** Syntax Off/master Off
  снимают только цвета, ошибки остаются (как Windows).
- **Per-type приоритет:** On/Off из `syntax.<ext>` важнее master.
- **Стили только из `brd_lex_line_view`:** paint не запускает VM;
  tier A/B и row span gen — в ключе кэша.
- **Один scan-таймер на панель:** wrap/max/lex/diag; ремонт вытесненных
  строк — через `lexVisibleMissing`.
- **Tooltip — глобальный `diag_tips`;** per-type tips не реализованы.
- **JSON schema lookup отложен:** сейчас только strict/jsonc/jsonl без
  локального реестра схем.
- **Settings:** master-переключатели + редактор одного расширения;
  полноценная таблица типов — backlog.

## 5. Что осталось

1. **M9.6** — `NSTextInputClient` (marked text), русская раскладка, dead
   keys, Option-альтернативы, `docs/keys_mac.md`.
2. **M9.7** — monkey-перенос, швы `mac_edit_debug_*`, численные
   рендер-тесты, CI build-job Swift-таргетов; `bred4_mac_smoke` в ctest.
3. **M9.8** — .app bundle, иконка, native-меню, перф-гейты, ручная
   приёмка.
4. **Мелочи/backlog:** JSON schema lookup; ручной interop с VS Code
   (обратный путь — за автором); per-type diag tips; split-панели имеют
   один range пиннинга tier-A строк (вторая панель может кратко видеть
   tier B); Settings-окно не закрывается Cmd+W (File → Close нацелен на
   главное окно); autoscroll при протяжке мышью; Save As не даёт выбрать
   кодировку, mtime/recovery.

## 6. Верификация

Из корня на Mac:

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
```

Полные пути: `/Users/gladiator/.local/bin/cmake`,
`/Users/gladiator/.local/bin/ninja`. GUI — только по явному разрешению
автора: временный `.app` (`com.bred4.accept...`), файл `.json` с ошибкой,
после прогона — `Cmd+Q` (Settings-окно мешает `Cmd+W`), `pgrep -fl
bred4_mac` пуст; `settings.ini`/`mru.ini` возвращать из бэкапа.

## 7. Git

Ветка `main`, дерево чистое. Коммиты этапа: `7179393` (M9.5),
`48406ae` (memo/plan/handoff), `2986f9f` (первая GUI-приёмка),
`fb19c78` (7 фиксов аудита), `0d0d9c7` (повторная GUI-приёмка).
Предшествующий этап — декомпозиция `EditState`, коммит `120b355`.
Ребейзы на Windows-коммиты выполнялись автоматически; Windows-линия
продолжается без конфликтов, mac-правки аддитивны. После снимка в
`main` пришёл `35a9ae4` (dark UI theme); mac-сборка и `ctest -LE perf`
после ребейза — 40/40.
