
## 2026-11-09 — срез: состояние строки не старше content_version

**Проблема.** `slice_seed` брал `state[row]` только по `row < state_valid_to`, не проверяя `state_version`. Срез не вызывал `ensure_states`, поэтому после правки на строке выше и до первого whole-line запроса мог один кадр использовать межстрочное состояние от прошлой версии (например, продолжение блочного комментария).

**Фикс.** `line_spans_b` теперь зовёт `ensure_states(doc, row)` для любого запроса (до взятия `BrdLineBytes`: заполнение состояний переиспользует scratch документа); версия состояния гарантирована, в `slice_seed` добавлена явная проверка `state_version` перед чтением `state[row]`; `st` окна берётся из `state[row]` и для среза. Комментарий к `brd_lex_line` про «slice starts neutral» обновлён.

**Тест.** `slice_seed_refreshes_row_state`: строка 0 `/*`, строка 1 `abcd`; после правки (удаление `/`) срез строки 1 без whole-line запроса даёт PLAIN, а не COMMENT. `test_brd_lex_a_doc` 32/32, `test.bat fast` 46/46, `gate.bat` 47/47 + perf 3/3; `--slice sample_minified` 32.8 мс Debug (без изменений).
