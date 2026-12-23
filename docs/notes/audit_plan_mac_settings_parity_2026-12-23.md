# Аудит плана: mac — хвост Settings-паритета (indent, reload, display)

Дата: 2026-12-23.
**Вход:** `docs/notes/plan_mac_settings_parity_2026-12-23.md` (ред. 1).
**Метод:** независимый проход по коду mac-слоя, store/DiskPolicy/UI и
Win32/TTY-эталонам.
**Вердикт:** **changes-required** — направление верное, но найдены блокирующие
расхождения (маппинг reload, notify для missing, detached-панели в `install`)
и несколько пробелов в валидации/жизненном цикле.

## P1 — блокирующее

1. **Маппинг `reload_on_activate` перевёрнут.** Win32:
   `WIN_RELOAD_TOAST=0`, `WIN_RELOAD_ASK=1`, `WIN_RELOAD_AUTO=2`
   (`win_prefs.h:16-20`), дефолт `WIN_RELOAD_AUTO`. В плане ред. 1 было
   `0=auto,1=ask,2=notify` и дефолт 0. Нужно: default `MacSettings.reloadMode=2`;
   `MacReloadMode(setting:)`: 0→`.notify`, 1→`.ask`, 2→`.auto`; теги popup
   те же; fallback при `settings == nil` — `.auto`, не `.notify`; тесты на
   дефолт 2 и все три значения; документировать маппинг в keys/архитектуре.
2. **Notify всё ещё показывает модальный alert для missing.** Сейчас
   `checkDiskOnActivate` обрабатывает `.missing`/`.inaccessible` до mode
   (`AppController.swift:320-337`); Win toast-режим уведомляет о любом
   изменении, включая удаление. Решение: в `MacDiskPolicy.activation` при
   `mode == .notify` и любом расхождении (ok/missing/inaccessible) возвращать
   `.notify` (после проверок baseline/unchanged/lastNotice); AppController
   для `.notify` только `setDiskNotice` + `MacLog.event`, без alert/reload;
   статус-бар уже различает `changed on disk`/`file deleted`/`disk unreadable`.
   Тесты политики на clean/dirty/missing/inaccessible/lastNotice.
3. **`install`/detached-панели.** В `install` панели отсоединяются
   (`detachSession` обнуляет `state`/`session`, `EditView.swift:107-115`)
   до `applyLanguagePolicies`, поэтому цикл по панелям — no-op; `fresh.state`
   и второе состояние панели создаются позже и не получат vspace, если убрать
   ручную установку. Нужно: после обновления политики явно применить
   `indent.vspace` (и display-флаги: invis/crosshair/brackets) к `fresh.state`
   и второму состоянию до attach; `showSplit` тоже брать vspace из общего
   резолвера `indent(forPath:)`, а не `false`/старого `settings?.vspace`.
   Fallback без settings должен воспроизводить `brd_indent_defaults`
   (например `.c` → vspace on), а не `false`.

## P2 — существенное

4. **Store: валидация чтения vs clamp сеттеров.** Ключи разбирать до значения;
   для `indent.<ext>` точные строки `auto|spaces|tabs` (`auto` обязан
   `removeValue(forKey:)`, а не просто пропускаться); для `tab.`/`indent.`
   значения из файла вне диапазонов (`1...16`, `1...2`) игнорировать, не
   клампить (как Win/TTY); `reload_on_activate` принимать только 0..2.
   Сеттеры могут клампить и снимать default-override. Для записи строкового
   `indent.<ext>` использовать `brd_ini_w_key_escaped`, `auto` не писать;
   `[indent]` писать при непустости любого из трёх словарей; `vspace.` читать
   и `1|0`, и `on|off` (Win-совместимость), писать `1|0` (как TTY/mac).
   Новые поля должны быть во всех методах `SettingsPatch`
   (`init/isEmpty/merge/apply`) и в `SettingsStore.save/read/clamp`; тесты
   merge/remove/pending flush и sectionless-фикстур сохранить.
5. **Язык для дефолтов indent.** `indent(forExtension:)` через
   `"x."+ext` не совпадает с путём/эффективным языком (Makefile/.gitconfig →
   ключ `untitled`, syntax override/сниффинг контента). Решение:
   `indent(forPath:language:)`/`indent(forExtension:language:)` с
   необязательным эффективным языком; AppController передаёт
   `session.language != NONE ? session.language : session.autoLanguage`
   (как TTY `tty_session_indent`); SettingsWindow получает текущий язык для
   текущего расширения (`show(forPath:language:)`) и использует
   extension-derived язык только для другого ext; санитизировать ввод
   расширения (запрет `/`, `\`, control, `=`), нормализовать нижний регистр.
   Тесты: Makefile/.gitconfig, `.foo` с syntax override, `forExtension` vs
   `forPath`.
6. **Смена tab size не чинит caret cell/goal.** `brd_doc_set_tab_size`
   инвалидирует клетки/deriv и перепраймит max-cells, но `brd_edit_finish_caret`
   не пересчитывает `caret_cell`/`caret_voff`/goal. Нужно зеркалить
   `win_edit_set_tab_size` (`win_edit_ctl.c:511-540`): для BLOCK-каретки
   пересчитать `caret_col` из `caret_cell`; для vspace-каретки при известном
   числе клеток строки выставить `caret_voff = caret_cell - cells` или
   сбросить `brd_edit_set_caret(row,col,false)`; затем `brd_edit_goal_sync`
   при `caret_cell >= 0` или известном числе клеток; `applyIndent` должен
   звать `startScanTimer()` и захватывать `caretInViewport` до изменения
   (`reveal` как в Win), обновлять wrap/cache/scroll.
7. **Ранний `return` в `applyDisplay`.** Сейчас при неизменном
   `showInvisibles` функция выходит в `EditView.swift:912-921`; crosshair/
   brackets после этого guard'а потеряются. Перестроить на независимое
   применение всех пяти переключателей; `setCrosshair`/`setHighlightBrackets`
   требуют `needsDisplay`/`refreshStatus` при изменении; тест на все 5 полей
   по отдельности.
8. **SettingsWindow: Apply/валидация/layout/синхронизация.**
   - syntax/diag/tab/indent/vspace писать одним `update`;
   - невалидный tab (не число) — вернуть эффективное значение и ничего не
     писать; числовой вне 1..16 — клампить; вынести чистый парсер для теста;
   - при изменении File type (end editing/Apply) перезагружать контролы для
     нового ext, чтобы не записать значения старого ext (особенно vspace);
   - высота окна: не полагаться на фиксированные 460; задать/подогнать по
     `fittingSize` (ориентир ~600) и проверить отсутствие обрезки;
   - `show()` синхронизирует reloadPopup и все 5 display-боксов;
     `syncViewToggles` — все 5; `syncIndent` — tab/indent/vspace; при Save As
     с видимым Settings окном обновлять ext/контролы.
   - `toggleCrosshair`/`toggleHighlightBrackets`/`toggleVirtualSpace` зовут
     sync окна.
9. **Reload mode lifecycle.** Смена режима Notify→Auto при записанном
   `lastDiskNotice == current` даёт `.none` и откладывает реакцию до
   следующего изменения; при смене режима очищать `lastDiskNotice` (и
   обновлять статус) или документировать; желательно сразу перепроверить
   диск (в controller). `diskPending`/Save уже работают; Save на чистом
   pending-буфере идёт через обычный конфликт-промпт — отметить.
10. **Тесты.** Добавить: строковые `indent` (`auto` после `spaces` снимает),
    невалидные/вне диапазона значения, default-prune всех трёх сеттеров,
    `clearTypeOverrides` по всем пяти полям, merge/remove/pending flush новых
    карт и reload; политику `.notify` (clean/dirty/missing/inaccessible/
    lastNotice) и маппинг; `EditView.applyIndent` (tab size меняет `cellOf`/
    раскладку wrap, caret/goal/vspace, split, row cache), независимые
    crosshair/brackets; Save As-смена расширения (session/store).

## P3 — замечания

- `setIndentMode` сравнивать с `indentDefaults(...).mode`, не хардкодить AUTO.
- Mac writer по-прежнему перезаписывает файл только известными mac-секциями
  (чужие `[tty]`/`@syntax` не сохраняет) — не заявлять полную файловую
  совместимость с TTY/Win.
- Документация: `docs/ARCHITECTURE.md:180` (mac activation) должна описывать
  notify/mode; `docs/keys.md:155-171` — явный маппинг `0=notify,1=ask,2=auto`;
  `memo/facts-macos.md`; лог.
- `brd_doc_set_tab_size` не бампает `content_version`, но `RowCache` ключует
  tabSize и `PrintJob` снимает tab_size при создании — печать не трогаем.

## Подтверждено корректным

- Core API (`brd_doc_set_tab_size`/`brd_doc_set_indent_mode`,
  `brd_indent_defaults`, `BrdIndentMode` константы в Swift) доступны через
  bridging; `brd_doc_set_tab_size` сам клампит 1..16 и инвалидирует клетки.
- Ключи `[indent] tab.<ext>/indent.<ext>/vspace.<ext>` совместимы с TTY/mac
  записью; `auto` при чтении = снятие override; дефолт-прунинг соответствует
  Win `win_prefs_apply_indent_choice`.
- `RowCache` уже ключует `tabSize`; `brd_edit_wrap_sync` ловит `tab_changed`
  и переставляет якорь; `setVirtualSpace` refresh корректен.
- `MacDiskPolicy.diskPending`/`saveEnabled` и статусная строка уже дают
  индикатор `changed on disk`/`file deleted`/`disk unreadable`.

## Что исправлено в плане (ред. 2)

1. Маппинг reload исправлен на Win32 (`0 notify, 1 ask, 2 auto`, default 2),
   теги popup/fallback/тесты/доки.
2. `.notify` возвращается для любого расхождения (включая missing/
   inaccessible); controller не показывает alert.
3. `install`/`showSplit` явно применяют resolved `indent.vspace` к
   `fresh.state`/второму состоянию; fallback дефолтов языка.
4. Store: key-first чтение, exact string `auto|spaces|tabs` с удалением,
   отказ вне диапазонов при чтении, `brd_ini_w_key_escaped`, `on/off` для
   vspace, все поля patch.
5. Единый резолвер с эффективным языком; `show(forPath:language:)`,
   санитизация ext.
6. `EditState.repairAfterTabChange()` по Win-образцу + `startScanTimer`/
   `caretInViewport` до изменения.
7. `applyDisplay` без общего early return, независимые toggle.
8. UI: один update на Apply, pure-парсер tab, reload контролов при смене
   ext, `fittingSize`/высота, sync при Save As/View-тоглах.
9. Очистка `lastDiskNotice` при смене reload mode + повторная проверка.
10. Расширенный набор тестов (store/merge/policy/indent/caret/split/display).
