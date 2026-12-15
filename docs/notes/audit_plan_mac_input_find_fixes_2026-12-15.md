# Аудит плана фиксов mac «ввод и поиск» (2026-12-15)

**Вход.** `docs/notes/plan_mac_input_find_fixes_2026-12-15.md` (ред. 1) и
`docs/notes/audit_mac_input_find_2026-12-15.md`. HEAD `0732616`.
Независимый проход, код не менялся.

**Вердикт: approve-with-changes.** Пункты 1, 2, 6, 7 — верны; 3, 4, 5, 8
неполны.

## Must-fix и решения

### MF1. Потеря key: уведомить `NSTextInputContext`

Ред. 1 звала только `state.unmarkText()` — тот же десинк, что и в P2-2:
клиент очистил marked range, IME продолжает сессию. `NSTextInputContext`
даёт `discardMarkedText()` (SDK: «Notifies the system to discard the
current conversion session; the client should clear its marked range»).
**Решение:** `EditView.discardComposition()` = `inputContext?
.discardMarkedText()` + `state.unmarkText()` (если ещё жив) +
`afterCommand`; `windowDidResignKey` главного окна и
`workspaceSessionResigned`/`workspaceWillPowerOff` после
`flushRecovery(.sessionEnd)` зовут его. Live-проверка расширена: после
возврата в окно следующая кана не дублирует прежний состав.

### MF2. replacementRange: полная спецификация первого вызова

Ред. 1 не покрывала инварианты. **Решение (в плане ред. 2 §4):**
`text.isEmpty` — по-прежнему первая ветка; `dropBlock` +
`brd_view_clear_selection` (setCaret выделение не снимает); удаление
через `coreEdit` + `noteEdit` (sibling/wrap/scans); `col0` marked
берётся из фактической каретки после снапа к кластеру; пустой диапазон
с валидной позицией стартует состав в p0; replacementRange при живом
составе игнорируется и фиксируется тестом; параметр с дефолтом (16
вызовов не трогаем); EditView-тест обвязки и тест снапа к кластеру.

### MF3. substring: частичные EOL, пустые строки, cap

Ред. 1 ломалась на половине CRLF и на cap-обрыве внутри EOL; кроме того,
текущий цикл обрывается на пустой строке (`ptr == NULL`, len 0), хотя
`actual` обещает полный диапазон. **Решение:** байтовый проход;
`actual` = реально отданные байты (`off - start`); EOL отдаются
исходными байтами с учётом входа в середину CRLF и cap; пустая строка
пропускается по контенту, EOL обрабатывается. Согласованность UTF-8/байт
— для валидного текста без escape'ов; не-ASCII/escape и UTF-16-координаты
протокола остаются документированным приближением (не «полная
согласованность»). Тест `actual == 4` в ред. 1 тавтологичен — заменён
проверками текста/границ.

### MF4. `.editFailed` при замене

Ред. 1 показывала сообщение только для collect-failure (`-3`), а провал
`replaceMatches` возвращает 0, и `replaceAllAction` считает это успехом.
**Решение:** `replaceAll` при провале замены возвращает `-3`, контракт
комментария обновляется; `reportReplaceFailure(.editFailed)` пишет
`"Replace failed"` (beep остаётся, сообщение транзиентное).

## Should-fix и решения

1. **`collectCount`** — добавлен; тест `setOptions` (1 против 2).
2. **Guard `matchRects`** — достаточен; `first` в draw не клампим
   (сдвиг картинки), остальные циклы уже защищены.
3. **Централизация commit** — в `runFind` + двух replace-действиях.
4. **Fast user switching** — `discardComposition` после sessionEnd.
5. **`selectedRange`** — явно backlog (клаузулы не рендерятся).
6. **`insertText` внутри состава игнорирует replacementRange** —
   фиксируется тестом, не меняется.
7. **Факты:** строка `memo/facts-macos.md:294` («replacementRange вне
   состава игнорируется») устарела — обновить; строку 91 (backlog про
   replacementRange в setMarkedText) закрыть с оговоркой про клаузулы.
8. **Транзиентность сообщения** — зафиксирована в плане.

## Фактические правки к плану

- «UTF-8 length matches actualRange» — верно только в байтовом смысле;
  UTF-16/escape остаются приближением.
- `actual.length == 4` до правки тоже проходит — тавтология.
- Пункт 8 не отменяет beep и не был «молчаливым»: сегодня beep +
  `updateFindStatus`.
- Файлов кода четыре, не пять.
- В `replaceAction` вызывается `flushFindRefresh`, в `runFind` —
  `cancelFindRefresh`.
- «Закрывает корень P2-1» без notify context — преувеличение (MF1).

## Сверка

| # | Дефект | Фикс ред. 1 | Итог |
|---|---|---|---|
| 1 | да | верно | commit в runFind/replace |
| 2 | да | верно | только non-periodic commit |
| 3 | да | неполно | + discardMarkedText |
| 4 | да | неполно | полная спецификация + тесты |
| 5 | да | неполно | байтовый проход, частичные EOL, пустые строки |
| 6 | да | верно, тест слабый | + collectCount |
| 7 | да | верно | guard |
| 8 | да | неполно | -3 на провал замены + сообщение |
