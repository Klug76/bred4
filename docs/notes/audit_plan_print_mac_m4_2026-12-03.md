# Аудит плана M4 (mac print edges/lifecycle)

Дата: 2026-12-03. Объект: `plan_print_mac_m4_2026-12-03.md`. Проверено
по коду M3, headless-пробе диапазонов (AppKit, 3 страницы) и win-
прецеденту.

## Вердикт

**GO с одной критичной правкой:** `PrintController.abort()` не должен
ставить постоянный флаг, иначе отменённый ⌘Q навсегда блокирует печать.
Остальное — уточнения тестов.

## Критичное

### 1. `aborting` залипает при отменённом завершении

Сейчас `abort()` ставит `aborting = true`, а `printDocument` требует
`!aborting`. Если M4 добавит `abort()` в `applicationShouldTerminate`, а
пользователь нажмёт Cancel в dirty-диалоге (или система отменит logout),
флаг останется true и следующий `Print…` молча не запустится. Правка:
убрать `aborting` совсем; `printDocument` уже требует `active == nil`, а
teardown делает только `printOperationDidRun`. `abort()` = лог + (при
желании) пометка для диагностики, не влияющая на будущие операции.
`abort()` становится идемпотентным и безопасным в любом пути завершения.

### 2. `applicationShouldTerminate` — abort до диалога, но без блокировки

Добавить `printController.abort()` в начало `applicationShouldTerminate`
(до `confirmDestructiveAction`), чтобы ⌘Q при живой панели хотя бы
писал лог. Если quit отменён — ничего не ломается (см. §1). Sheet
обычно блокирует quit; реальная проверка — M6.

## Серьёзные

### 3. Диапазоны: не бороться с AppKit

Проба: `2–99` → draw 2,3; `4–2` → draw 1,2,3 (диапазон игнорируется);
`99–99` → `run() == false`, draw нет, **модальный alert AppKit**;
`0–0` → all. Свой кламп не нужен. Тесты: `2–99` (PDF 2 листа, footer
`2 / 3` и `3 / 3`); `99–99` и `4–2` только документировать/приёмка —
автоматический e2e с 99–99 виснет на alert'е. `run() == false` — не
ERROR (Cancel/пустой диапазон).

### 4. Смена бумаги: проверять через `PrintJob`, не через view

`NSPrintInfo.imageablePageBounds` в headless не гарантирует изменение
при смене `paperSize` (зависит от принтера). Геометрию portrait/
landscape проверять напрямую (`PrintPageGeometry` + `PrintJob.update`),
а view-тест оставить контрактным (frame/rect от fallbackInfo). Это
совпадает с M0: AppKit применяет бумагу к `operation.printInfo`, view
читает его.

### 5. Snapshot после правки и relayout

После правки doc и смены геометрии layout строится из base-клона:
проверить не только pageCount, но и байты строки
(`brd_print_layout_line_bytes(job.layout, 0)`) — старый текст. Версия
layout'а равна `snapshotVersion`.

### 6. Binary/control doc

`brd_doc_has_text` для control-символов true; layout строится; painter
рисует substitution-клетки. Тест: строка `"\u{1}ABC"` → ink на
странице (не 0), `pageCount > 0`. Настоящий binary-поток MacSession
(detect) не имитировать.

### 7. Большой документ

2000 строк (~38 страниц) — layout ms, draw последней страницы,
повторный draw; печать baseline, без strict-бюджета. `PrintJob.onRelayout`
зовётся только на новом ключе (не на cache-hit), ms меряется вокруг
`brd_print_layout_create`.

### 8. `PrintJob.destroy` идемпотентен

Явный `destroy()` + `deinit` не должны double-free: после destroy
`base/extras/current` nil. Тест: два вызова destroy; после destroy
`update` возвращает false (source nil), без крэша.

## Мелкие

- `print: relayout ... ms=...` — INFO, не спамить на cache-hit.
- `run() == false` логируется `print: done success=false` без ERROR.
- `test_print_mac` e2e с 99–99 не включать: AppKit alert блокирует
  headless-прогон; поведение проверено пробой, файл отсутствует.
- EOL-only doc — `pageCount == 0` в mac-тесте (core-тест уже есть).
- `brd_print_resolve_range` не вызывать из mac: выбор диапазона —
  AppKit; core-функция остаётся для CLI.
- Живые ⌘Q/Close/Reload и реальный принтер — M6; M4 закрывает код и
  headless-края.

## Правки плана перед реализацией

1. Убрать `aborting` из `PrintController`; abort — лог/идемпотент.
2. `applicationShouldTerminate`: `abort()` до диалога.
3. Тесты диапазонов: 2–99 и 99–99; 4–2 — только в доке.
4. Бумага — через `PrintJob`-геометрию; view — контракт.
5. Snapshot+relayout — проверить байты строки.
6. Binary — control-символы; big doc — baseline без strict.
7. `destroy` дважды; `onRelayout` только на новом ключе.
