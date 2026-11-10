
## 2026-11-10 — contentName, capture patterns и await-фикстура

**Семантика.** `best_scope_class` теперь берёт только `name`: `contentName` больше не красит begin/end-делимитеры. В генераторе `end_kind` состояния — класс `name` (не `content_class`); в VM end/while-матч при отсутствии `name` падает на внешний фон (`frame_base_kind(depth - 1)`), а не на фон текущего контекста. Capture с `patterns` при успешном substate получает только собственный `name`/`contentName`; `capture_scope_class` (первое вложенное правило) остался fallback'ом, когда substate не создан.

**Golden и таблицы.** PHP 98.51/99.6 (FP 9) → **100.00/99.6 (FP 0)**; markdown class 95.8 → 97.0; остальные без изменений (`batch` 99.72/99.3, 2 FN — scoped injections, следующий этап). Перегенерированы все таблицы; значения изменились у cs/css/html/js/md/php/ts, счётчики states/rules/progs/ins те же. C#-фикстура дополнена await-блоком (`await` после `new`, `target.await`, `target.   await`, `1 + await`, await с начала строки после `target.`); oracle переснят `lex_probe1/r3_oracle`, старые строки oracle побайтно совпали, `cs` — 100.00/100.0.

**Тесты.** Новый doc-тест `DocFixture.php_new_content_delimiters` (пробел после `new` и `)` — не FUNCTION, `\` — PUNCT, `DateTime` — PLAIN). `test_brd_lex_a` 44/44, doc 40/40, tables 15/15, lex 18/18, bracket 19/19; `test.bat fast` 47/47; `gate.bat` 48/48 + perf 3/3; `gen_lex_vm --all --check`, `make_lex_a_golden --check`, `gen_lang_table --check` сходятся. SVN не трогали; план — `docs/notes/plan_php_semantics_2026-11-10.md`.

**Дальше.** Следующий этап — scoped injections (`L:meta.block.repeat.batchfile` → batch 2 FN; заодно PHP blade); в backlog — квадратика 32-КБ строк и `BrdLexA`.

## 2026-11-10 — await-фикстура: валидный C#

**Проверка.** `target.await` и `target.   await` внутри async-метода дают CS4003 (проверено Roslyn); вне async это валидное обращение к полю `await` (`public int await;`). Фикстура разделена: положительные `await` — в `async Run`, отрицательные — в `MembersAccess` (не async); кросс-строчный случай — `var e = target.` + `await;` — синтаксически валидный member access, но line-bounded токенизатор (как vscode-textmate) красит `await` в начале строки как оператор. Oracle переснят, `cs` — 100.00/100.0 (2890 байт); doc-тест `cs_await_context` разделён на async/не-async методы. `gate.bat` 48/48 + perf 3/3, `make_lex_a_golden --check` сходится.
