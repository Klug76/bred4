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

`brd_oom_report` дополнительно записывает последний отчёт в маленький
журнал (source, site, bytes, монотонный seq) и вызывает hook как
раньше. API в `brd_oom.h`:

```c
typedef enum {
    BRD_OOM_KIND_NONE = 0,
    BRD_OOM_KIND_MEMORY,     /* flo / malloc */
    BRD_OOM_KIND_DOC_LIMIT,  /* лимит размера документа */
    BRD_OOM_KIND_INTERNAL    /* api: только лог, без тоста */
} BrdOomKind;

uint64_t   brd_oom_mark(void);
BrdOomKind brd_oom_kind_since(uint64_t mark);
```

`mark` — текущий seq; `kind_since` — вид последнего отчёта после mark
или `NONE`. Журнал пишется под `atomic_flag`, seq — `_Atomic uint64_t`
(в приложении отчёты идут из UI-потока, но тесты и будущие потоки не
должны ломать инвариант). Строки source/site — литералы; хранить
указатели допустимо, но в API они не выходят.

### 3.2 Классификация

Источник `pressure` добавляется для `brd_doc.budget.pool_floor`
(сейчас `limit`): это память, а не размер документа. Таблица:

| source | kind |
|---|---|
| `flo`, `malloc`, `pressure` | `MEMORY` |
| `limit` (`budget.pool_size`, `budget.exact`) | `DOC_LIMIT` |
| `api`, неизвестный | `INTERNAL` |

`INTERNAL` не показывается: такие пути либо abort, либо баг.

### 3.3 Проверка на границе команды

Платформа снимает `mark` непосредственно перед правкой и после `false`
спрашивает `kind_since(mark)`. Тост показывается только если команда
вернула `false` **и** отчёт был. Это автоматически:

- молчит на no-op `false` (отчёта нет);
- молчит при успешном trim+retry (команда вернула `true`);
- молчит при чужих отчётах, случившихся до команды;
- показывает причину при настоящем отказе.

Проверка делается на верхнем уровне команды (одна на жест/операцию), а
не в каждом внутреннем шаге: при нескольких отчётах за команду
показывается последний.

### 3.4 Почему не другие варианты

- **Тост из hook** — ложные срабатывания на trim+retry и на фоновых
  операциях; отменять уже показанный тост нельзя.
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
  `win_edit_note_failure(uint64_t mark)` — `kind_since`, kind→WCHAR*,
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

- Экспортировать `tty_session_notice(BrdTtyApp*, const char*)` из
  `tty_session.c` (обёртка над `session_message` + hold); прямую запись
  `a->msg` в новых местах не размножать.
- Обернуть: `tty_keys.c` (cmd, text/Enter, tab, paste/paste_bytes, cut),
  `tty_prompt.c` (`mb_replace_spans`).
- Тесты (`tests/test_tty_app.c`): после `brd_doc_debug_set_budget` с
  высоким полом ввод символа даёт текст MEMORY, backspace в начале
  документа — не меняет сообщение, успешный trim+retry — не тостит.

### 5.3 macOS

- В `StatusInfo` добавить `notice`; рисовать в слоте `pending` с
  приоритетом на 7 с (после — снова disk-pending). Текст короткий:
  «Not enough memory», «Document size limit reached».
- В `EditState` — helper `checked(_ body: () -> Bool) -> Bool`: снимает
  `brd_oom_mark`, при `false` зовёт `onEditFailure(mark)`. Обернуть
  публичные мутаторы в `EditState+Editing/Composition/Clipboard/History`
  и прямые `brd_doc_replace_*`; `AppController` ставит closure и
  обновляет notice. NSAlert для правок не использовать (заблокирует
  ввод).
- Тест: маппинг kind→текст и что notice выставляется/снимается; UI-
  автотеста нет, проверка через debug-доступ к notice.

## 6. Тесты

- Новый `tests/test_brd_oom.c` (или кейсы в `test_brd_doc`): отчёт без
  hook всё равно пишется; `mark`/`kind_since` изолируют старые отчёты;
  классификация `flo`/`malloc`/`pressure`/`limit`/`api`/неизвестный;
  hook продолжает получать отчёт.
- `test_brd_doc`: no-op `false` → `NONE`; давление пула → `MEMORY`;
  лимит `max_bytes` → `DOC_LIMIT`; `DocPoolPressure.TrimRetryCompletesEdit`
  → правка `true`, но `kind_since != NONE` (фиксирует правило гейта).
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
- **mac status bar**: текст может не влезть в слот; держать короткие
  фразы и обрезать по ширине, как остальные части.
- **Многошаговые команды** (paste/undo-группа) могут примениться
  частично; текст «the edit was not completed» честен, частичность —
  уже принятое поведение беты.
- **Дубли с существующими тостами**: закрывается приоритетом журнала
  и аудитом cut/paste/replace.

## 10. Этапы и статус

| Этап | Содержание | Статус |
|---|---|---|
| 0 | Журнал, `pressure`, классификация, core-тесты | не начат |
| 1 | Win32: helper, обёртки, тесты | не начат |
| 2 | TTY: notice, обёртки, тесты | не начат |
| 3 | macOS: notice в status bar, `checked`, тесты маппинга | не начат |
| 4 | Доки, факты, полные гейты | не начат |
