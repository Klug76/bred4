# Аудит плана D3 — 2026-12-07

Проверка `docs/notes/plan_soak_2026-12-07.md` против API и тестовой
инфраструктуры до реализации.

## 1. Что подтверждено

- **Владение.** `brd_file_from_mem` забирает malloc-буфер (и освобождает
  его при отказе); `brd_doc_from_file` заимствует файл, поэтому порядок
  закрытия — `brd_doc_close(doc)` → `brd_file_close(file)` → пул.
  `brd_doc_close` освобождает линии/историю/lex/diag/scratch, но не файл.
- **Undo/redo.** `more` означает незавершённую группу; корректный
  round-trip — цикл undo до `more == false`, затем redo до
  `more == false`. Сравнение — по `brd_doc_serialize` до и после.
- **Series.** `brd_doc_replace_matches` принимает отсортированные
  непересекающиеся матчи из `brd_find_collect` и replacement без EOL;
  это ровно то, что даёт план.
- **Indent.** `brd_doc_indent_range(doc, r0, r1, outdent, caret_row,
  caret_col, deltas, &ei)`; `deltas` — массив на `r1-r0+1` строк.
- **Инварианты.** `brd_doc_validate(doc,&audit)` и debug-only
  `brd_doc_verify(doc,"soak")` доступны тесту (FLO_DEBUG_MODE=2).
- **Инфраструктура.** Отдельный бинарник через `VMEM_SRC` +
  `bred4_core_test`, как `test_brd_doc_stress`; label `slow;core`,
  TIMEOUT 300, `bred4_asan_test_env`.

## 2. Уточнения

- **Serialization opts.** Использовать `encoding = BRD_ENC_UTF8`,
  `eol_override = BRD_EOL_NONE`, `bom = false` — иначе round-trip
  сравнивал бы не документ, а политику сохранения. Статистика
  `BrdSaveStats` заполняется и не проверяется.
- **Смешанные EOL.** Корпус должен содержать LF/CRLF вперемешку;
  `brd_doc_from_file` выставляет `paste_eol` и `is_mixed_eol`, при
  сравнении копии проверять и `is_mixed_eol`.
- **Бюджетные отказы.** `false` от doc-функций — не ошибка soak'а:
  пропускать итерацию без проверок после мутации (документ не изменён
  по контракту). Это же касается `replace_matches` при 0 матчей.
- **Ограничение замены.** Token для replace-all должен быть ASCII и
  однословным, чтобы `collect` не дал multi-line матч (замена их не
  принимает); при count > 10 000 — пропуск (защита от гигантской
  серии в soak'е).
- **Детерминизм.** Никаких `rand()`, времени, адресов и перебора
  каталогов; только seed + счётчик итераций.

## 3. Риск

- Soak может вскрыть реальный дефект (как UBSan в D2). Это полезный
  результат, но правка выходит за «тест-only»; тогда — отдельный
  коммит с диагнозом, как принято в журнале.
- На 60 итерациях тест должен идти секунды; если round-trip на каждой
  итерации окажется дорогим, делать его каждые N итераций (но не реже
  одного раза за прогон).
