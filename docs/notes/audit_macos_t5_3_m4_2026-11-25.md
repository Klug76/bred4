# Аудит M4: clipboard на BrdEditState (macOS) — 25.11.2026

Аудит реализации после `plan_macos_t5_3_m4_2026-11-25.md`. Метод:
ревью кода против ядра, сверка плана с деревом, целевые
regression-тесты, полный `ctest -LE perf`, strict perf. Найден один
**blocker** (split-панель без буфера) и несколько major-замечаний по
контрактам и герметичности; всё исправлено или явно задокументировано.

## 1. Итог

M4 соответствует плану: copy/cut/paste идут через core-движок,
платформа держит бэкенд буфера (NSPasteboard) и P3-декодер,
Swift-движки удалены. Блокер: вторая панель split создавала `EditState`
без бэкенда — copy/cut/paste в ней молча не работали. Исправлено
параметром `clipboard` у `EditState` и передачей бэкенда из первой
панели.

## 2. Находки

### M4-A (blocker, исправлено) — split-панель без clipboard-бэкенда

**Было.** `SystemClipboard` ставился только в `MacSession`;
`AppController.showSplit` создавал второй `EditState(doc:)` без
бэкенда. `copy()`/`cut()` в этой панели возвращали `false`,
`paste()` — `false`. Тесты не ловили: их панели тоже без бэкенда.

**Исправление.** `EditState.init(doc:dirtyState:clipboard:)`; `MacSession`
передаёт `SystemClipboard()`, `AppController.showSplit` — бэкенд первой
панели (stateless, можно делить). Тест-швы по-прежнему подменяют его
fake-бэкендом.

### M4-B (major, исправлено) — меню Paste читало NSPasteboard напрямую

`EditView.validateMenuItem` включал пункт по
`NSPasteboard.general.string`, в обход бэкенда: split-панель, fake и
plain-режим не учитывались, тест меню стал бы негерметичным.
Добавлен `MacClipboardBackend.hasClipboard()`, `EditState.canPaste`;
меню спрашивает состояние.

### M4-C (major, исправлено) — герметичность view/monkey-тестов

**Было.** Бэкенд ставится в `MacSession` до любого теста; fake
создавался только внутри `debugCopyText`/`debugPaste`/`debugCut`.
Комбинация клавиш Cmd+C/V/X через `debugKey` или валидация меню могла
дойти до системного буфера; каждый шов создавал новый fake, поэтому
copy→paste не делили буфер.

**Исправление.** `debugInstallClipboard()` ставит один fake на панель;
фикстуры `test_view_mac` и `test_monkey_mac` вызывают его при создании.
Швы переиспользуют установленный fake. Добавлен `testClipboardCut`
(cut через память, без системного буфера). `test_hermetic` требует
отсутствия слова NSPasteboard в тестах — комментарии переформулированы.

### M4-D (major, исправлено) — `selectedText()` писал системный буфер

`brd_edit_copy` всегда зовёт `clip_set`, поэтому `selectedText()` на
состоянии с бэкендом перезаписывал NSPasteboard. Теперь вызов
временно снимает `env.clip_set` (байты запрашиваются через
`out_bytes`) и восстанавливает хук после.

### M4-E (major, исправлено) — разные контракты пустого клипа

**Было.** `pasteText` возвращал `false` для пустого клипа без
выделения (адаптер), а `paste(plain:)` (env-путь) — `true` (no-op
success), поэтому Cmd+V с пустой строкой давал «изменение» и лишний
`afterCommand`.

**Исправление.** Общий `emptyPasteNoop()`: пустой клип — no-op без
выделения и на zero-width оси; применяется в обеих точках входа.
Пустой клип с прямоугольным BLOCK по-прежнему удаляет его.

### M4-F (major, исправлено) — zero-width axis + пустой клип

Core для оси возвращал `true` без изменений; старый mac — `false`
(`blockDelete` требовал `blk_c1 > blk_c0`). Теперь `emptyPasteNoop`
покрывает ось; тест в `testAxis`.

### M4-G (minor, исправлено) — OOM и >4 ГиБ в `clip_get`

`malloc(...)!` падал на OOM, `UInt32(count)` — при размере >4 ГиБ.
Теперь `guard count <= UInt32.max, let raw = malloc(...)` → `false`
(«нечего вставлять»).

### M4-H (minor, исправлено) — `cut` частичного wide-блока

`brd_edit_cut` возвращает `true`, даже если `es_block_delete` ничего не
изменил. Теперь `cut()` возвращает `content_version != before`, как
старый `deleteSelection` (частичный wide → `false`).

### M4-I (minor, исправлено) — версия `vscode-editor-data`

Читался любой JSON с `isBlock == true`; win требует `version == 1`.
Добавлена проверка версии.

### M4-J (minor, исправлено) — контракт `clip_get` в заголовке

`brd_edit_state.h` обещал internal-байты; mac отдаёт external UTF-8
(работает, потому что `brd_edit_paste_bytes` санитайзит). Комментарий
исправлен: get — external bytes, sanitize в paste_bytes.

### M4-K (major, проверено тестом) — индент-конверсия без покрытия

Core конвертирует ведущий отступ вставленных строк (win-паритет) —
единственный намеренный поведенческий diff. Добавлен фикстур:
приёмник `"\ta"` с `BRD_INDENT_TABS`, клип `"    x"` в col 0 →
`"\tx\ta"`, две записи undo (конверсия, затем вставка).

### M4-L (major, проверено тестом) — CRLF/CR-копия

Декодер обязан публиковать LF. Добавлен фикстур `"a\r\nb\rc"` →
`selectedText() == "a\nb\nc"`.

### M4-M (принято, документировано) — вставка внутрь таба

Core при вставке в таб под кареткой расщепляет таб на пробелы (E4/win),
старый mac вставлял по байтовой каретке перед табом. Это осознанный
core-паритет; отдельных тестов нет.

### M4-N (принято) — краевые отличия copy

Zero-width BLOCK copy → `false`/`nil` (старый `""`); сбой окна
кластеров обрывает копию (старый фолбэк по байтам); короткие строки
добиваются только под vspace (старый — и при известной карте); при
сбое вставки после удаления core возвращает `true` (старый `false`).
Крайние/OOM-пути, влияния на тесты и UI нет.

### M4-O (принято) — `forceFull` = core `plain`

Core `plain` также гасит column-маркер; GUI никогда не комбинирует
`forcePlain` и column (Cmd+Shift+V идёт без маркера). Документировано.

### M4-P (принято) — `clip_set` при `len == 0`

Пустая копия не затирает буфер (win-паритет; старый mac очищал).
План исправлен; достижимо только для пустого прямоугольника/выделения.

### M4-Q (принято) — `canCopy` — совещательный

Меню может быть доступно, а core-копия не удастся (map failure) или
ничего не опубликует (zero-byte block). Оставлено как advisory.

### M4-R (принято) — время жизни бэкенда и `clip_set == NULL`

`env.ud` не удерживается, бэкенд stateless; `cut` без `clip_set`
удалил бы без копии, но mac всегда ставит оба хука. Держать бэкенды
stateless и не снимать хуки, кроме `selectedText`.

## 3. Проверено без замечаний

- Copy/cut/paste через env: malloc/free-контракт, порядок «сначала
  упаковать, потом удалять», `out_bytes` + pack failure.
- Колоночная вставка, BLOCK N==M/N==1/full, overwrite-кластеры,
  vspace-паддинг, EOF-расширение, `paste_eol`.
- P3: stream EOL, block `clip_eol`, escape→U+FFFD, full-tab/partial
  rules.
- Sibling-ноты (M2-tail) и BLOCK-чанк (M3-tail) не затронуты.

## 4. Гейт аудита

`./build.sh Debug` без предупреждений; `ctest -LE perf` 55/55
(включая `test_hermetic`); `test_edit_state` 164/164; `test_edit_mac`
(39 кейсов) и `test_view_mac` (+`testClipboardCut`) all ok;
`test_monkey_mac` all ok; `test_perf_mac_strict` passed.

## 5. Рекомендации

- **M5:** split → `brd_edit_copy_view_from`; `brd_edit_wrap_note` для
  composition/replace; `wrapLayout`-дублирование убрать в M6.
- **M8:** `canCopy`/`canPaste` пересмотреть после переноса меню,
  OOM-hook, Release/ASan/приёмка.
