# План: тосты при отклонённых правках (07.12)

## 1. Цель и границы

Показать пользователю неблокирующее сообщение, когда правка отклонена
из-за нехватки памяти или достижения лимита документа. Сейчас в таких
случаях `brd_doc_*`/`brd_edit_*` возвращают `false`, но большинство
платформенных обработчиков его игнорируют: текст просто не появляется,
без объяснения.

В границах: набор/вставка/удаление, Enter/Tab, undo/redo, indent,
replace-one/all, cut/paste. Вне границ: open/save/new/reload — у них уже
есть свои сообщения (`tty_session`, `win_file_io`, `FileErrors.swift`);
поиск без правки; фатальные инварианты (`api`), которые завершаются
`abort`.

## 2. Текущее состояние

- `brd_oom_report(source, site, bytes, detail)` — единственная точка
  отчётов; платформы ставят hook и пишут в лог. Хук глобальный,
  сигнатуры/контекста документа у него нет.
- Причины: `flo` — пул отказал; `malloc` — куча; `limit` — лимит
  размера документа или свободного пола пула; `api` — нарушение
  контракта (после отчёта abort).
- `doc_budget_pool` уже отрезает историю до `pool_floor + need`; при
  trim+retry неудачная попытка тоже пишет отчёт, хотя правка затем
  проходит. Поэтому тост «из hook» даст ложные срабатывания.
- Поверхности для неблокирующего сообщения уже есть: Win32 —
  `win_toast_show` (7 с, очередь, не активирует окно); TTY — строка
  `a->msg` с `TTY_MSG_HOLD_US`; macOS — `StatusBarView` с полем
  `pending` (сейчас занято расхождением с диском).
- Часть путей уже тостит: Win «Cannot paste.», «Clipboard unavailable…»,
  find «No matches found.»; TTY — open/save/new. Их нельзя дублировать.
- Отдельные «ничего не делать» (`false` без отчёта): backspace в начале
  документа, delete в конце, пустой undo/redo, пустой диапазон. Тост
  здесь был бы шумом.

## 3. Решение

### 3.1 Журнал отчётов

`brd_oom_report` дополнительно пишет запись в маленькое кольцо
(8 записей: `seq`, `kind`, `recovered`) и вызывает hook как раньше.
Кольцо нужно потому, что в одной команде возможны несколько отчётов:
финальный отказ A и более поздний B, восстановленный retry; один
«последний» слот потерял бы A (аудит A3). API в `brd_oom.h`:

```c
typedef enum {
    BRD_OOM_KIND_NONE = 0,
    BRD_OOM_KIND_MEMORY,     /* flo / malloc / pressure */
    BRD_OOM_KIND_DOC_LIMIT,  /* лимит размера документа */
    BRD_OOM_KIND_INTERNAL    /* api: только лог, без тоста */
} BrdOomKind;

uint64_t   brd_oom_mark(void);
BrdOomKind brd_oom_unrecovered_since(uint64_t mark);
void       brd_oom_recover_since(uint64_t mark);
```

`mark` — текущий seq. `unrecovered_since` — самый ранний отчёт после
mark, который не был восстановлен (`NONE`, если такого нет).
`recover_since` помечает восстановленными отчёты после mark; его
вызывает каждый успешный trim+retry. `INTERNAL` в unrecovered не
попадает. Кольцо и seq защищены `atomic_flag`/`_Atomic uint64_t`
(в приложении отчёты идут из UI-потока, но тесты и будущие потоки не
должны ломать инвариант). Строки source/site остаются только в hook и
логе, в журнал не копируются.

### 3.2 Классификация

Источник `pressure` добавляется для `brd_doc.budget.pool_floor`
(сейчас `limit`): это память, а не размер документа. Таблица:

| source | kind |
|---|---|
| `flo`, `malloc`, `calloc`, `pressure` | `MEMORY` |
| `limit` (`budget.pool_size`, `budget.exact`) | `DOC_LIMIT` |
| `api`, неизвестный | `INTERNAL` |

`INTERNAL` не показывается: такие пути либо abort, либо баг.

### 3.3 Проверка на границе команды

Платформа снимает `mark` непосредственно перед правкой и после неё
спрашивает `unrecovered_since(mark)`; результат команды при этом не
важен. Это автоматически:

- молчит на no-op `false` (отчёта нет);
- молчит при успешном trim+retry (`recover_since` снял отчёт);
- молчит при чужих отчётах, случившихся до команды;
- показывает причину и когда команда вернула `true`, но часть работы
  не применилась (paste: `es_paste_ex` возвращает `true` после
  неудачной вставки — аудит A1);
- при нескольких отчётах за команду берётся самый ранний
  невосстановленный (корневая причина), а не последний.

Проверка делается на верхнем уровне команды (одна на жест/операцию).
Trim+retry обязан вызвать `recover_since`: обёртки `doc_activate_line`,
`doc_gap_reserve`, `doc_hist_prepare_plan` делают это внутри, инлайновые
повторы structural prepare — после успешного повтора.

### 3.4 Почему не другие варианты

- **Тост из hook** — ложные срабатывания на trim+retry и на фоновых
  операциях; отменять уже показанный тост нельзя.
- **Гейт «`false` + отчёт»** — пропускает частичную вставку (A1) и не
  отличает восстановленный retry от финального отказа; нужна явная
  отметка recovery, поэтому журнал, а не просто счётчик отчётов.
- **Enum ошибки в API правок** — ломает все публичные сигнатуры и
  платформы; выгоды над журналом нет.
- **Поле `last_fail` в `BrdDoc`/`BrdEditState`** — требует правок в
  каждом `return false` внутри ядра; журнал даёт то же без плумбинга.

## 4. UX-правила

- Тексты фиксированные, английские (как file-errors, без локали ОС):
  - `MEMORY`: «Not enough memory to complete the edit.»
  - `DOC_LIMIT`: «Document size limit reached; the edit was not applied.»
  - `INTERNAL`: не показывать.
- Не модально, не забирать фокус, не блокировать ввод; на экране 7 с
  (Win `BRED4_TOAST_MS`, TTY `TTY_MSG_HOLD_US`, mac — тот же таймер).
- Повтор того же вида в течение 7 с не плодит очередь: Win пропускает
  enqueue, TTY перезаписывает строку, mac перезапускает таймер.
- Существующие специфичные тосты сохраняются: если отчёта нет —
  «Cannot paste.»/«No matches found.» и т.п.; если отчёт есть — OOM-текст
  выигрывает, второй тост не показывается.
- Логирование через hook остаётся полным (site/bytes) — тост только
  пользовательская верхушка.

## 5. Платформы

### 5.1 Win32

- Новый helper (рядом с `edit_core_cmd` или в `win_edit_ctl.c`):
  `win_edit_note_failure(uint64_t mark)` — `unrecovered_since`,
  kind→WCHAR*,
  дедуп по `GetTickCount64`, `win_toast_show`.
- Обернуть: `edit_core_cmd` (все `brd_edit_cmd`: delete/undo/redo/
  indent/convert/trim), ввод в `win_edit_input.c` (Enter, Tab,
  codepoint ×2, Tab из `win_edit_ctl.c`), cut/paste в
  `win_edit_clipboard.c`, replace-one/all в `win_find.c` (прямые
  `brd_doc_replace_*`).
- В cut/paste сохранить приоритет: сначала проверить журнал, иначе
  прежний специфичный тост.
- Тесты (`tests/test_edit_win32.c`, `tests/test_find_win32.c`): debug-
  бюджет `brd_doc_debug_set_budget(doc, max, floor)`; проверить текст,
  count, молчание на no-op и на успешном trim+retry; дедуп через
  `win_edit_debug_advance_ms`.

### 5.2 TTY

- Добавить `tty_app_notice(BrdTtyApp*, const char*)` в `tty_app.c`
  (рядом с `msg`/`msg_hold_us`, тот же `TTY_MSG_HOLD_US`); `static`
  `session_message` не экспортировать, прямую запись `a->msg` в новых
  местах не размножать.
- Обернуть: `tty_keys.c` (cmd, text/Enter, tab, paste/paste_bytes, cut),
  `tty_prompt.c` (`mb_replace_spans`).
- Тесты (`tests/test_tty_app.c`): после `brd_doc_debug_set_budget` с
  высоким полом ввод символа даёт текст MEMORY, backspace в начале
  документа — не меняет сообщение, успешный trim+retry — не тостит.

### 5.3 macOS

- Новое поле `StatusInfo` не нужно: EditView хранит `noticeText` и
  подставляет его в слот `pending` с приоритетом на 7 с; после —
  снова disk-pending. Таймер с generation-счётчиком, чтобы старый
  `asyncAfter` не стёр новый notice. Текст короткий: «out of memory»,
  «size limit».
- Проверка — на уровне вызова ядра, не метода: `insertText` возвращает
  изменение `content_version` и скрывает частичный отказ (A4). В
  `EditState` helper `coreEdit(_ body: () -> Bool) -> Bool`: снимает
  `brd_oom_mark`, после вызова берёт `unrecovered_since` и зовёт
  `onEditFailure(kind)`. Обернуть все мутирующие `brd_edit_*`/
  `brd_doc_*` в `EditState+Editing/Composition/Clipboard/History`.
  `EditView` ставит closure и обновляет notice; NSAlert для правок не
  использовать (заблокирует ввод).
- Тест: маппинг kind→текст и что notice выставляется/снимается; UI-
  автотеста нет, проверка через debug-доступ к notice.

## 6. Тесты

- Новый `tests/test_brd_oom.c` (или кейсы в `test_brd_doc`): отчёт без
  hook всё равно пишется; `mark`/`unrecovered_since` изолируют старые
  отчёты; классификация `flo`/`malloc`/`pressure`/`limit`/`api`/
  неизвестный; `recover_since` снимает только отчёты после своего mark
  (более ранний unrecovered остаётся); два отчёта в одной команде не
  теряют первый (кольцо); hook продолжает получать отчёт.
- `test_brd_doc`: no-op `false` → `NONE`; давление пула → `MEMORY`;
  лимит `max_bytes` → `DOC_LIMIT` (нужна вставка ≥ 4096 байт, иначе
  `doc_budget_exact` не вызывается); `DocPoolPressure.TrimRetryCompletesEdit`
  → правка `true` и `unrecovered_since == NONE` (recovery).
- Платформенные тесты из §5; существующие тесты тостов не должны
  измениться там, где отчёта нет.
- `test_hermetic` не затрагивается: окон/фокуса новые тесты не трогают.

## 7. Документация и дежурные факты

- `brd_oom.h`: контракт журнала, источник `pressure`, правило «тост
  только на false + отчёт».
- `docs/ARCHITECTURE.md`: короткий абзац о пользовательской обратной
  связи при отказе правки.
- `memo/facts-common.md`: убрать UI-тосты из открытого списка, записать
  журнал/классификацию.
- `memo/log-macos.md`/`memo/log-windows.md`: хронология по факту.

## 8. Гейты

- Итерации: `./build.sh Debug` / `build.bat Debug`, быстрый набор.
- Конец этапа: полный Debug (`ctest -LE perf` / `test.bat full`),
  DebugAsan, UBSan; Windows `gate.bat`; Release — только по указанию.
- `bred4.exe`/GUI-приёмка — только с разрешения пользователя.

## 9. Риски и альтернативы

- **Глобальный журнал**: возможное ложное отнесение отчёта из другого
  потока. В приложении потоков нет (только тесты); при появлении —
  хранить thread id и сравнивать.
- **Смена source `limit`→`pressure`** меняет словарь логов; обновить
  `brd_oom.h` и все разборы (сейчас их нет).
- **Recovery-вызовы**: пропущенный `recover_since` даст ложный тост,
  лишний — скроет настоящий отказ. Покрывается core-тестом с двумя
  отчётами и `DocPoolPressure.TrimRetryCompletesEdit`.
- **mac status bar**: текст может не влезть в слот; держать короткие
  фразы и обрезать по ширине, как остальные части.
- **Многошаговые команды** (paste/undo-группа) могут примениться
  частично; текст «the edit was not completed» честен, частичность —
  уже принятое поведение беты.
- **Дубли с существующими тостами**: закрывается приоритетом журнала
  и аудитом cut/paste/replace.

## 10. Этапы и статус

**Сделано (07.12).** Кольцевой журнал в `brd_oom` (8 записей,
`recover_since`), источник `pressure`, recovery во всех trim+retry
(обёртки и инлайновые повторы). Win32: `win_edit_note_failure` с
дедупом на виртуальных часах, обёрнуты `edit_core_cmd`, ввод,
cut/paste, replace-one/all; тесты через `win_toast_test_*`. TTY:
`tty_app_notice`/`tty_app_note_edit_failure`, обёрнуты действия,
вставки и replace-all; тест в `test_tty_app`. macOS: `coreEdit` на
вызовах ядра, notice в слоте `pending` на 7 с; тест
`testEditFailureNotice` (память + лимит после частичной вставки).
Гейты: Debug `ctest -LE perf` 65/65, DebugAsan 53/53, UBSan 53/53;
`test_brd_doc` 143, `test_tty_app` 145, `test_brd_oom` 4, `test_edit_mac`
все кейсы. Win32-прогон `gate.bat` — за Windows-машиной.

| Этап | Содержание | Статус |
|---|---|---|
| 0 | Кольцевой журнал, `pressure`, recovery, core-тесты | готово |
| 1 | Win32: helper, обёртки, тесты | готово (нужен win-гейт) |
| 2 | TTY: notice, обёртки, тесты | готово |
| 3 | macOS: notice в status bar, `coreEdit`, тесты | готово |
| 4 | Доки, факты, полные гейты | готово (win-гейт отдельно) |
