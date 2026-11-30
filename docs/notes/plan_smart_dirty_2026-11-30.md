# План: «умный» dirty (core) + diskPending — 30.11.2026

Статус: core + macOS + tty реализованы 30.11 (Debug 58/58, DebugAsan 48/48);
живая приёмка mac пройдена (P1, save/undo/redo, pending changed и removed,
`flo exit: 0`); win32 (снимок stat, removed-диалог, индикатор, `mark_loaded`) —
следующий шаг, нужен `gate.bat` на Windows-машине.
Аудит 30.11 и решения автора учтены: baseline загрузки, win-снимок stat +
removed-диалог, mac `.inaccessible` как конфликт, видимый индикатор pending;
auto-reload с redo-хвостом принят как есть.

## 1. Проблема

`brd_edit_dirty` сейчас сравнивает монотонный `content_version` с
`saved_version` (brd_edit_state.c). `content_version` растёт на каждой
правке, включая undo/redo (это ключ кэшей строк/лекс/wrap), поэтому после
первого сохранения undo никогда не возвращает документ в clean. Живая
приёмка P1 это подтвердила: `Delete Line` → `⌘Z` вернул текст к диску, но
Save/quit-prompt остались.

UX-последствия ложного dirty: лишний prompt при выходе, Save идентичных
байтов (меняется mtime, возможен конфликт с внешним изменением), блокировка
auto-reload на активации, лишние recovery-снимки (win).

Живая приёмка P1 шла без промежуточного Save (open → Delete Line → `⌘Z`),
поэтому план обязан чинить и pre-first-save случай для открытого с диска
файла, а не только «после первого сохранения».

## 2. Что показало исследование открытых редакторов

Общий принцип: dirty — это **идентичность сохранённого состояния**, которую
undo/redo умеет восстановить, а не сравнение содержимого с диском. Хэши и
снимки байтов не используются.

- **VS Code** (`TextModel`, `TextFileEditorModel`): `_versionId` монотонен,
  `_alternativeVersionId` — id состояния; обычная правка присваивает новый,
  undo/redo восстанавливают исторический через
  `_overwriteAlternativeVersionId(resultingAlternativeVersionId)`. Модель
  хранит `bufferSavedVersionId` и на каждом изменении сравнивает
  `getAlternativeVersionId() === bufferSavedVersionId`. Save запоминает
  `versionId` до записи и снимает dirty только если за время записи ничего
  не изменилось.
- **Vim/Neovim** (`undo.c`): каждый undo-header несёт `uh_flags` с
  `UH_CHANGED`; undo/redo переставляют флаги, поэтому возврат к состоянию
  «до первой правки после записи» вызывает `unchanged()` и снимает
  `b_changed`. При записи `u_unchanged()`/`u_unch_branch()` помечает старую
  ветку изменённой, чтобы undo ниже точки сохранения оставался dirty.
- **Scintilla** (`UndoHistory.cxx`, Notepad++/Geany): `savePoint` — индекс в
  списке undo-действий; `IsSavePoint()` = `savePoint == currentAction`;
  undo/redo двигают `currentAction`. Если новая правка обрезает redo-хвост
  с сохранённым состоянием, `AppendAction` ставит `savePoint = -1`, и
  документ остаётся modified до следующего save.
- **Emacs** (`undo.c`, `primitive-undo` в `lisp/simple.el`): при первой
  правке после save в undo-list кладётся маркер `(t . TIME)` с
  `visited-file-modtime`; undo, дойдя до маркера, сравнивает время и при
  совпадении делает `set-buffer-modified-p nil`. Сам
  `buffer-modified-p` — `BUF_SAVE_MODIFF < BUF_MODIFF`.

Вывод: нужен дешёвый id состояния (VS Code) или save anchor в истории
(Vim/Scintilla). У нас undo-группа применяется по шагам и может оборваться
посередине, поэтому id на каждой записи истории точнее save point.

## 3. Решения

- **Модель**: id состояния после каждой записи истории (VS Code-подобная),
  O(1), без хэшей, снимков и изменения форматов.
- **Загрузка файла — это saved-baseline**: pathful-документ при
  open/install получает `has_saved = true` и `saved_state_id = 0`
  (`brd_doc_mark_loaded`), поэтому open → edit → undo даёт clean — именно
  P1-repro. Untitled и recovery остаются sticky: до первого save действует
  `saved_once || content_version > 0` (T5.3-паритет). VS Code-вариант для
  untitled (undo к пустому новому документу снимает dirty) остаётся
  отдельным продуктовым решением.
- **Save seal'ит историю**, чтобы набранное сразу после сохранения не
  коалесцировалось в предсохранённую запись и сохранённое состояние
  оставалось достижимым одним undo.
- **Внешнее расхождение с диском — отдельная ось `diskPending`**, не часть
  dirty. Подробно в §5.
- `saved_once` и сигнатура `brd_edit_dirty(doc, saved_once)` сохраняются.
- Никакой сериализации id: история, saved-маркер и `content_version` не
  попадают в snapshot/recovery/MRU. Recovery остаётся dirty через
  `saved_once` (has_saved == false).

## 4. Core: id состояния

### 4.1 Поля

- `BrdUndoOp` (brd_history.h): `uint64_t state_id` — id состояния контента
  **после** применения этой записи.
- `BrdHistory` (brd_history.h): `uint64_t state_seq` — монотонный генератор.
  Идентификаторы никогда не переиспользуются: после undo новая правка
  получает свежий id, поэтому старый сохранённый id не может случайно
  совпасть с другим состоянием.
- `BrdDoc` (brd_doc.h): `uint32_t saved_version` заменяется на
  `uint64_t saved_state_id`; `has_saved` остаётся.
- Новая функция `uint64_t brd_doc_state_id(const BrdDoc *doc)` рядом с
  `brd_doc_history_pos` (brd_doc.h / brd_doc_undo.c):
  `pos ? ops[pos-1].state_id : 0`.
- Новая функция `void brd_doc_mark_loaded(BrdDoc *doc)` (brd_doc.h /
  brd_edit_state.c, рядом с `mark_saved`): `saved_state_id =
  brd_doc_state_id(doc)`, `has_saved = true`, без seal (история загрузки
  пуста). Ставит baseline pathful-документам в
  `win_session_install_file`, `MacSession(loaded:path:)` при `path != nil`
  и tty-load. Untitled и `win_session_install_recovery` её не зовут.

### 4.2 Присвоение

`brd_history_push` — единственная точка, через которую проходят все правки
(insert/delete/enter/merge/range/series/block/prefix), включая коалесинг:

- новая запись: `op->state_id = ++h->state_seq`;
- коалесинг (insert forward, delete-fwd, delete-back prepend): обновить
  `prev->state_id = ++h->state_seq` и `caret_after` (уже делается);
- redo-хвост отбрасывается как сейчас; `state_seq` не уменьшается.

Push идёт после мутации документа; reserve выполняется до неё, поэтому
присвоение не может «потеряться» после успешной правки. Все текстовые
публичные API завершаются push; неконтентные изменения (tab_size, indent
mode, paste_eol) историю и dirty не трогают.

### 4.3 Undo/redo

Менять `brd_doc_undo/redo` не нужно: они уже двигают `hist.pos`. Текущий id
выводится из `ops[pos-1].state_id` (или 0 при pos == 0), поэтому:

- группа, применённая целиком, даёт id до/после группы;
- частично применённая группа (OOM) даёт id последнего успешного шага —
  ровно то состояние, в котором физически находится документ;
- неудачный `apply_op` возвращает op и не меняет pos; id остаётся прежним;
- `brd_history_discard_redo` позицию не меняет, id остаётся корректным.

### 4.4 Dirty и save

`brd_edit_dirty(doc, saved_once)`:

```c
if (doc->has_saved)
    return brd_doc_state_id(doc) != doc->saved_state_id;
return saved_once || doc->content_version > 0;
```

`brd_doc_mark_saved(doc)`:

1. `saved_state_id = brd_doc_state_id(doc)`;
2. `has_saved = true`;
3. `brd_doc_undo_seal(doc)` — seal, чтобы последующая печать была отдельной
   записью и сохранённое состояние оставалось достижимым одним undo.

`brd_doc_mark_loaded(doc)`: `saved_state_id = brd_doc_state_id(doc)`,
`has_saved = true`; seal не нужен — история пуста. Ставится на pathful-load;
untitled и recovery её не зовут.

Штамп снимается после успешной записи; при синхронном write это
эквивалентно VS Code-схеме «id до записи + проверка после». Если запись
станет асинхронной, id надо снимать до сериализации.

Гарантии:
- load → edit → undo = clean (pathful-документ; baseline ставит
  `brd_doc_mark_loaded`); untitled/recovery до первого save остаются dirty;
- save → edit → undo = clean; redo = dirty;
- undo ниже сохранения = dirty; redo назад = clean;
- save → undo ниже → новая правка (redo-хвост с сохранённым состоянием
  отброшен) = dirty; сохранённый id больше не встречается;
- сохранение посреди набора: seal делает следующий ввод новой записью;
- повторный набор тех же байтов после undo остаётся dirty (идентичность
  состояния, как в VS Code) — осознанно;
- recovery: `has_saved == false`, `saved_once == true` → dirty; после save —
  обычная логика;
- история сейчас без front-truncation; id переживут и будущее усечение
  (сохранённое состояние станет недостижимым → dirty, без ложного clean).

## 5. diskPending: внешнее изменение, о котором уже сообщили

### 5.1 Сценарий

Файл на диске изменён, тост/alert показан, пользователь выбрал Keep Changes
(или отклонил reload), файл не перечитывался. Затем пользователь делает undo
до сохранённого состояния — smart dirty даёт `false`.

Без отдельной оси получается «чистый, но устаревший» буфер:
- `lastDiskNotice` (mac) / `notified_changed` (win) подавляет повторный
  вопрос и auto-reload;
- заголовок без точки, quit без промпта, Save выключен;
- для удалённого файла alert говорит «Use Save to recreate it», но Save
  недоступен.

Несохранённых правок при этом нет (undo их убрал), поэтому тихий выход не
теряет работу; но интерфейс врёт, а для missing-файла нет прямого способа
воссоздать его через Save.

### 5.2 Решение

`dirty` остаётся строго про контент. Добавляется платформенный
`diskPending` — «про расхождение уже сообщили, но не разрешили».

- **macOS**: `diskPending = session.disk.state == .ok && lastDiskNotice != nil
  && lastDiskNotice != session.disk`. `lastDiskNotice` уже хранит снимок
  stat, о котором сообщили; baseline `session.disk` — последний load/save.
  Сбрасывается успешным save (`MacSession.saveChecked` уже чистит
  `lastDiskNotice`) и новым reload/install. Self-heal: на активации при
  `current == session.disk` `lastDiskNotice` обнуляется — диск вернулся к
  baseline, pending больше не нужен.
- **macOS `.inaccessible`**: «не смогли проверить» — тот же конфликт, что
  changed: `saveChecked` не должен попадать в `default: break` и писать
  молча (Cancel / Save Over).
- **Win32**: вместо bool `notified_changed` — снимок `WinFileStat notified`
  + `bool has_notified`; `diskPending = has_notified`.
  `win_session_activate_action` сравнивает `current` с `notified`, поэтому
  новое изменение после Keep снова спрашивает, а возврат к baseline гасит
  notice. Notice ставится до UI и сбрасывается на save/install. Helper —
  `win_session_disk_pending`.
- **TTY**: не требуется — Save всегда доступен, activation-уведомлений нет;
  save-flow сам проверяет диск.

Применение — **доступность Save + видимый индикатор**:
- mac `validateMenuItem` для Save: `documentDirty || diskPending`;
- win меню/тулбар/команда Save (`win_main_menu.c`, `win_toolbar.c`,
  `win_main.c`): `win_session_dirty(...) || diskPending`; гейт команды
  обязателен, иначе включённый пункт — no-op;
- статус-бар win/mac: «changed on disk» / «file deleted», пока pending;
  точка в заголовке остаётся dirty-only.

Поведение:
- изменённый файл: Save на чистом буфере идёт по обычному save-конфликту
  (Reload from Disk / Save Over / Cancel);
- удалённый файл: Save доступен, конфликт `removed` → Save Over пересоздаёт
  файл; на mac текст alert'а «Use Save» становится правдой, на win
  `doc_save` получает отдельную removed-ветвь («The file was deleted on
  disk. Save over to recreate it?») — generic changed для этого случая
  оставляет «Reload from Disk» мёртвой кнопкой;
- notice не сбрасывается при dirty→clean; активация по-прежнему подавлена
  (не перечитываем молча то, что пользователь уже решил сохранить);
- `diskPending` не влияет на точку в заголовке, quit-промпт и recovery:
  quit без промпта (несохранённых правок нет), но сохранить/перечитать
  можно до выхода;
- `diskPending` снимается только save или reload; если диск изменится ещё
  раз, новый снимок снова разрешит вопрос (mac: `lastNotice != current`;
  win: `notified != current`);
- если диск вернулся к baseline, self-heal гасит notice на активации;
  до неё pending может быть true — безвредно (Save запишет идентичные
  байты);
- toast на чистом документе (win `WIN_RELOAD_TOAST`) тоже даёт pending и
  включает Save — осознанно (пользователь может перезаписать внешнюю
  версию через конфликт-диалог);
- auto-reload clean-буфера с redo-хвостом может молча потерять redo:
  контент не теряется (он равен saved), решение — принять как есть и
  документировать; гейт по `can_redo` не вводится;
- альтернатива «считать diskPending частью dirty» отклонена: она делает
  чистый документ визуально изменённым, добавляет quit-prompt без правок и
  шумит в recovery.

## 6. Изменения по файлам

### Core
- `src/core/brd_history.h`: `state_id`, `state_seq`, комментарии об
  инвариантах (id после записи, монотонность, no front truncation).
- `src/core/brd_history.c`: присвоение/обновление id в
  `brd_history_push` (новая запись и все ветки коалесинга).
- `src/core/brd_doc.h`: `saved_state_id` вместо `saved_version`;
  декларации `brd_doc_state_id`/`brd_doc_mark_loaded`; обновить
  комментарии.
- `src/core/brd_doc_undo.c`: реализация `brd_doc_state_id`.
- `src/core/brd_edit_state.c/.h`: новый dirty-предикат, `mark_saved`
  (штамп + seal), `mark_loaded` (штамп без seal), контрактные комментарии.

### macOS
- `AppController.swift`: вычисление `diskPending`; Save в
  `validateMenuItem` доступен при `dirty || diskPending`; self-heal
  `lastDiskNotice` на активации; статус-бар «changed on disk» / «file
  deleted»; save-flow уже умеет конфликт changed/removed.
- `DiskPolicy.swift` (опционально): чистый предикат
  `saveEnabled(dirty:diskPending:)`/`diskPending(baseline:lastNotice:)` для
  headless-теста, без UI.
- `MacSession.swift`: `brd_doc_mark_loaded` при pathful-load в init;
  `.inaccessible` в `saveChecked` — конфликт, не `default: break`;
  `lastDiskNotice` уже чистится на save/reload.
- `StatusBarView.swift`: сегмент pending.

### Win32
- `win_session.h/.c`: `WinFileStat notified` + `has_notified` вместо bool;
  helper `win_session_disk_pending`; `win_session_activate_action` сравнивает
  снимки; `brd_doc_mark_loaded` в `win_session_install_file`.
- `win_main_menu.c`, `win_toolbar.c`, `win_main.c`: Save enable/command gate
  учитывает pending (три места: меню, тулбар, `IDM_FILE_SAVE`).
- `win_main_save.c`: removed-ветвь в `doc_save`.
- `win_main_mru.c`: notice хранит снимок, повторный вопрос для нового stat.
- `win_statusbar.c`: индикатор pending.

### TTY
- Кода нет: Save всегда доступен, activation notice отсутствует. Поведение
  меняется через core: `M` в статусе, quit/open/reload-промпты и
  гранулярность undo после save; pathful-load даёт clean после
  open→edit→undo.

### Документы
- `docs/ARCHITECTURE.md`: dirty = id истории; загруженный файл получает
  baseline при load (`mark_loaded`), untitled/recovery до первого save —
  прежнее правило; content_version остаётся кэш-ключом; diskPending —
  отдельная ось, влияет на Save и статус-индикатор.
- `src/platform/win32/win_session.h`: убрать «undo does not clean it»;
  описать pending.
- `src/core/brd_edit_state.h`, `brd_doc.h`.
- `memo/facts-common.md`, `facts-windows.md`, `facts-macos.md`; запись в
  `memo/log-macos.md`. Старые логи/заметки не переписывать.
- Помнить: `BrdDoc` меняет layout → Swift-объекты пересобираются штампом
  `build.sh`; прямой `cmake --build` может оставить stale.

## 7. Тесты

Core:
- `test_brd_history`/`test_brd_doc`: id растёт на push и коалесинге; undo
  возвращает id предыдущей записи; redo — id записи; группа возвращает id
  до группы; повторный push после undo даёт новый id; частичный OOM-undo
  даёт id последнего успешного шага.
- `test_edit_state.DirtyHelper`: до первого save — как сейчас; после save
  edit→undo = clean, redo = dirty; undo ниже save = dirty, redo назад =
  clean; seal-сценарий (type, save, type adjacent, undo → clean); новая
  ветка после undo; повторный набор идентичного текста после undo = dirty.
- `brd_doc_mark_loaded`: load → edit → undo = clean; untitled/recovery
  остаются sticky; id 0 при pos 0.
- OOM/partial: частичный undo группы не даёт false clean; полный возврат к
  сохранённому — clean.

Win32:
- `EditUndoBeforeFirstSaveStaysDirty` — без изменений (untitled).
- `SaveCommitsAndSticks` — undo_all до позиции 0 остаётся dirty; добавить
  `UndoOfPostSaveEditCleans` (note_doc_changed → true, dirty false; redo →
  true).
- Load-baseline: `install_file` → edit → undo = clean; recovery остаётся
  sticky (saved_once).
- Recovery-тесты — без изменений (saved_once).
- `win_session_disk_pending`: notice → pending; save/install → false; новый
  снимок после Keep снова даёт notice; возврат к baseline гасит.
- `doc_save` removed-ветвь: удалённый файл → Save Over пересоздаёт.

macOS:
- `test_edit_mac.testDirty`: pre-first-save на прямом doc (untitled-подобный)
  без изменений; post-save undo → clean, redo → dirty; undo ниже
  save/redo назад.
- `test_find_mac` (два undo до первого save) — без изменений.
- `test_session_mac`: pathful-load → edit → undo = clean; `MacSession.dirty`
  после undo к сохранённому — false; `DiskPolicy`/pending-предикат:
  lastNotice != baseline → Save enabled; save/reload → pending false;
  self-heal при current == baseline; `.inaccessible` → конфликт.
- Sibling: undo после save делает dirty false в обеих панелях.

TTY:
- `test_tty_app`: load → edit → undo → clean; save → edit → undo → clean;
  quit после undo без промпта.

Живая приёмка mac:
- открыть файл, править, `⌘Z` (без Save) → точка исчезла, Save серый,
  quit без промпта (P1-repro);
- открыть файл, править, Save, править, `⌘Z` → точка исчезла, Save серый,
  quit без промпта; `⇧⌘Z` → dirty; undo ниже save → dirty; redo назад →
  clean; правка сразу после Save и undo → clean;
- внешняя правка + Keep → undo к saved: clean, Save доступен (diskPending),
  Save → конфликт changed; Reload → pending снят;
- удаление файла + notice → undo к saved: Save доступен, Save Over
  пересоздаёт файл;
- закрыть по PID/`⌘Q`, `flo exit: 0`.

## 8. Гейты

```sh
./build.sh Debug
ctest --test-dir build -LE perf
./build.sh DebugAsan
ctest --test-dir build/DebugAsan -LE perf
```

Windows: `gate.bat` (Debug + полный ctest) обязателен — меняются core и
win32-тесты. Release — только по отдельному указанию (конец крупного
этапа). Живая приёмка — с разрешения автора; на mac закрывать по PID/`⌘Q`.

## 9. Оценка и риски

M: поля в core, одна точка присвоения id, dirty/mark_saved/mark_loaded,
win-снимок stat + removed-диалог, mac `.inaccessible`-конфликт и индикатор,
тесты на трёх платформах, документы.

Риски:
- +8 байт на запись истории (история неограничена, ~4 %); id 64-битные,
  переполнение практически недостижимо;
- соглашение «каждая контентная правка идёт через history push» сегодня
  выполняется; зафиксировать комментарием. Если появится bypass-мутация,
  dirty может дать false clean;
- seal на save меняет granularity undo после сохранения (осознанно, иначе
  сохранённое состояние может быть недостижимо);
- untitled и recovery до первого save остаются sticky (untitled
  undo-to-empty остаётся dirty); полный VS Code-вариант — отдельное решение;
- load-baseline меняет давнее поведение: undo к загруженному тексту теперь
  clean; это и есть P1-фикс, но затрагивает все три платформы;
- diskPending влияет только на Save и на статус-индикатор; чистый устаревший
  буфер не получает точку/quit-prompt. Более громкое предупреждение —
  отдельно, не смешивая с dirty;
- auto-reload clean-буфера с redo-хвостом теряет redo — принято и
  документируется, гейт не вводится;
- Swift-layout пересборка; Windows-гейт обязателен.
