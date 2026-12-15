---
name: macos-audit
description: Аудит macOS-слоя bred4: граница C↔Swift, сохранение файла и recovery, MRU/реестр открытых, DnD/IME/clipboard, CoreText-рендер, печать, таймеры и завершение. Запускать по запросу «аудит mac», «поиск утечек», «ревью swift/AppKit», после правок save/recovery/drop/print/render или перед релизом.
---

# Аудит macOS-слоя bred4

Read-only проход по `src/platform/mac/**`, `src/platform/mac/bridging/**` и тестам `tests/test_*mac*`. Ищем то, что не видят гейты: утечки и висячие указатели на границе C↔Swift, неатомарное сохранение, потерянные колбэки/окна, гонки состояния между процессами, нарушения контрактов AppKit/CoreText.

Отчёт ценен настолько, насколько ему можно верить: лучше 5 доказанных находок, чем 30 предположений. Вход — запрос пользователя или конец крупного этапа. Выход — `docs/notes/audit_mac_<YYYY-MM-DD>.md` в P1/P2/P3 и запись в `memo/log-macos.md`. Код в этом проходе не меняется.

## Границы

- `src/platform/mac/**` — основной объект: `app/`, `edit/`, `io/`, `render/`, `print/`, `bridging/`.
- Тесты `tests/test_*mac*.swift` и policy-скрипты (`check_fs_policy_mac`, `check_test_hermetic`, `core_layers`) — по необходимости.
- `src/core/**` — только контракты, которые использует mac-слой (gap, undo, snapshot, mru, lex). Полный аудит core — отдельный проход; правка core подчиняется `core_pure`/`core_layers` и обязана собираться на win/tty.
- Win32/tty-линии не входят, кроме дефекта, пришедшего из общего core.

## Реалии проекта (не переоткрывать)

- GUI — **AppKit/NSView без SwiftUI** и без `NSDocument`: своя документная модель (`MacSession` + core), один процесс = одно окно (О6), без tabs.
- Бандл **не подписан/не нотаризован**, sandbox/hardened runtime нет; `Info.plist` свой. Не выдавай отсутствие нотаризации за находку — это известное состояние.
- `fs_policy_mac`: прямые FS-вызовы только у владельцев (`DocLoader`, `FileWriter`, `MacSession`, `MruStore`, `SettingsStore`, `RecoveryStore`, `OpenFileRegistry`, `FileState`, `AppController`-панели). Новый вызов вне owner — находка только с путём, который policy пропускает.
- `test_hermetic`: тесты без окон, фокуса, системного clipboard и `Sleep`; `core_pure`/`core_layers` — направление include'ов и чистоту core.
- Debug собирается clang `-Wall -Wextra -Werror` (C) и Swift без warnings-as-errors; Asan-дерево `build/DebugAsan` без Swift-таргетов.
- Уже есть и проверяется тестами: round-trip/кодировки/EOL/BOM, атомарная запись, recovery (включая краш-контейнеры), same-file disk policy, MRU (lock+merge), print-снимок, IME-композиция, split-pane.
- Известные ограничения, не считать новыми: hardlink-identity в DnD, сетевые/съёмные пути статятся при drop, Cmd+Q/Cmd+Tab действуют на процесс (О6), дубли N=1 в разных окнах возможны, каскад окон детей не делается.

Нарушение в закрытой области — валидная находка только с конкретным путём, который гейт пропускает.

## Приоритет при ограниченном времени

1. Сохранение и целостность данных: `FileWriter`, `MacSession.saveChecked`, recovery, завершение/quit.
2. Граница C↔Swift: время жизни указателей, колбэки `@convention(c)`, `Unmanaged`, потоки.
3. Недоверенный вход: открытие файла, DnD (включая новый multi-drop/реестр), clipboard, IME-диапазоны, argv/env.
4. Ресурсы в горячих путях: `draw(_:)`, CoreText-кэши, таймеры, события мыши.
5. Печать и её снимок (фоновый рендер, владение вьюхой).
6. Жизненный цикл окон/приложения, флаги, accessibility, стиль.

Области, которые не просмотрены, перечисли в отчёте явно.

## Порядок

### 1. Базовая линия

`./build.sh Debug` и `ctest --test-dir build -LE perf` (команды — в AGENTS.md). Зафиксируй точные счётчики и падения. Готово, когда база записана и дерево чистое.

### 2. Карта владения

Выпиши по классам: C-хендлы (`OpaquePointer`/`UnsafeMutablePointer<BrdDoc/BrdEditState>`), C-колбэки в Swift (`onCaret`, `onEditFailure`, `onDocNote`, `onStatusChanged`), CF/CG/CT-объекты, fd, окна/таймеры, state-файлы (`mru.ini`, `open.json`, recovery).

Быстрые сигналы (grep только указывает, куда смотреть):

```
Unmanaged|passUnretained|passRetained|toOpaque|fromOpaque|takeUnretainedValue|takeRetainedValue
withUnsafe|UnsafeMutable|UnsafePointer|assumingMemoryBound|bindMemory|withCString|String\(cString
@convention\(c\)|OpaquePointer|BrdDoc|BrdEditState|brd_.*_free|brd_.*_close
CFRelease|CFRetain|CGContext|CTLine|CTFramesetter|CTFont
open\(|close\(|read\(|write\(|fcntl|flock|rename|mkstemp|F_FULLFSYNC
Timer\.|scheduledTimer|DispatchQueue|Task\s*\{|@MainActor
NSApp\.activate|makeKeyAndOrderFront|orderFront|beginSheet|endSheet
try!|as!|fatalError|precondition|\.first!|\[.*\]\s*!
```

### 3. Граница C↔Swift

- Указатель из `withUnsafe*`/`withCString` не сохраняется в C-структуру/замыкание дольше вызова.
- C-указатель (`brd_doc_line_bytes`, `brd_lex_*`) не живёт через мутацию/realloc: копия сразу.
- Колбэки C→Swift: контекст `Unmanaged.passUnretained(self)` безопасен только при снятии регистрации до `deinit`; `passRetained` — с балансом.
- `@convention(c)` колбэк не бросает, не зовёт `fatalError`, не трогает UI с чужого потока; хоп на main с проверкой поколения/`weak self`.
- Сужающие касты `Int32(Int)`/`UInt32(Int)` на длинах/позициях — trap или тихая усечка; проверь, что значение ограничено инвариантом.
- `brd_*` возвращает `NULL`/`false` на OOM и невалидном вводе — проверь каждую ветку.

### 4. Сохранение, recovery, завершение

- `FileWriter`: temp в той же директории, цикл write, `F_FULLFSYNC`/`fsync`, метаданные/xattr, `close` с проверкой, `rename`, уборка temp на всех ошибках; симлинк/readonly/hardlink — осознанное поведение.
- `MacSession.saveChecked`: конфликт по stat до записи, baseline обновляется только после успеха, dirty снимается только успешным save, Save As меняет path/encoding/BOM атомарно для сессии.
- Recovery: контейнер пишется атомарно, не перетирает диск, удаляется после успешного save/close, восстановление не принимает битый контейнер за целый, quit/power-off flush не теряет правки.
- Завершение: `applicationShouldTerminate` возвращает `.terminateNow/.terminateCancel` на всех ветках; `windowShouldClose` не армят молчаливое закрытие после отмены; sudden/automatic termination не губят несохранённое (проверь Info.plist и `disableSuddenTermination`, если применимо).
- DnD-специфика: `recordRecent:false` не теряет MRU-порядок, но и не оставляет stale view; реестр открытых не мешает открыть файл при сбое лока; child-режим не пишет MRU на старте.

### 5. Недоверенный вход и DnD

- Открытие: размерный лимит, короткое чтение, файл меняется во время чтения, невалидный UTF-8, NUL-байты.
- Pasteboard: `\0`, огромные вставки, смешанные EOL, смена `changeCount`.
- DnD: intake-лимит, папки, дубли, same-file, multi-drop (sheet/spawn/registry), child-env и argv `--open-path`, активация чужих окон.
- IME: `NSRange` в UTF-16, границы суррогатов/кластеров, `markedRange`, replacementRange за пределами текста.

### 6. Рендер, печать, жизненный цикл

- `draw(_:)`: без аллокаций на кадр, только dirtyRect, `CGContext` не сохраняется, save/restore парны, нулевой размер окна.
- CoreText-кэши (`RowCache`, `CTLine`/`CTFont`) инвалидируются по шрифту/ширине/масштабу; fallback-шрифты и метрики.
- Печать: снимок неизменяем и версионирован, фоновый `draw` не трогает UI/документ, отмена и закрытие документа не оставляют висячую вьюху, `NSPrintInfo`-геометрия.
- Окна/таймеры: blink/scan/seal/evict/recovery-таймеры гасятся в `detachSession`/`closeSession`/`deinit`; sheet/alert lifecycle; `makeFirstResponder` после install.
- AppKit-контракты: всё UI на main, `beginSheet`/`endSheet` парны, повторный drop/sheet не реентерит, активация приложения не запускает disk-check поверх модалки.

## Формат отчёта

Для каждой находки:

```
### [P1|P2|P3][CONFIRMED|LIKELY|SUSPECT] Краткое название
- Локация: путь:строка (функция)
- Суть: 2–4 предложения, почему это ошибка в контексте AppKit/CoreText/С↔Swift.
- Сценарий: конкретные действия/вход.
- Исправление: минимальный патч, в стиле проекта.
- Проверка: тест/санитайзер/вход.
```

P1 — потеря/порча данных, use-after-free, висячий указатель, RCE. P2 — утечка в горячем пути, гонка/deadlock, краш на пользовательском вводе, неатомарное сохранение при узком сценарии, потеря несохранённого при завершении. P3 — обработка ошибок, контракты без потери данных, стиль, accessibility.

В конце: **проверено и чисто** (с основанием), **не просмотрено**, сводная таблица severity × confidence, ТОП-3 исправления с оценкой S/M/L.

## Инструменты

- `build/DebugAsan` + `ctest --test-dir build/DebugAsan -LE perf` (Swift-таргетов нет — проверяй C-часть и tty).
- `leaks --atExit -- build/test_session_mac`, `MallocStackLogging=1`.
- `log show --predicate 'subsystem == "com.bred4.app"'` для живых прогонов.
- `xcodebuild analyze`/`scan-build` — по желанию, не обязателен для отчёта.
