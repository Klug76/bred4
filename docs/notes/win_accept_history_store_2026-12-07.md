# Приёмка на Windows: cap + chunked store истории — 2026-12-07

Реализация идёт на mac-машине; Windows — только принимает. Проводится
после того, как mac-серия влита в `main`. Документ самодостаточен:
план — `docs/notes/handoff_history_store_2026-12-07.md`, аудит —
`docs/notes/audit_plan_history_store_2026-12-07.md`.

## 0. Подготовка

- `git pull` в корне репозитория, убедиться, что mac-серия на месте
  (`git log --oneline -5`).
- Хроника этой машины — только `memo/log-windows.md`; `memo/log-macos.md`
  не трогать.
- `bred4.exe` без явного разрешения автора не запускать.

## 1. Гейты (обязательные)

Из **корня** рабочей области (иначе cmd не находит `build.bat`):

```
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
MSYS_NO_PATHCONV=1 cmd /c test.bat fast
MSYS_NO_PATHCONV=1 cmd /c gate.bat
```

- `gate.bat` = Debug-сборка + весь блокирующий ctest Debug (`-LE perf`) +
  non-blocking perf. Ожидается 0 падений; `test_hermetic` и политики
  (`check_core_layers`, `check_core_pure`) входят в набор.
- Release — только по явному указанию (`gate.bat release`); он же ловит
  Release-only `/WX`-предупреждения (C4267/C4244) в новом коде
  (`int`/`size_t`/`uint64_t` в `brd_history`/`brd_doc`).
- DebugAsan — отдельным прогоном при желании: `build.bat DebugAsan`,
  затем `test.bat full Asan`; известен флейк
  `sample_minified_h_scroll_frames`.

## 2. Проверки сверх гейта

### 2.1 Тост HISTORY в Win32

- В `test_edit_win32` (`EditOomToast.*`) должен быть кейс нового вида:
  debug-cap истории = 0 → правка отклонена, тост
  «Undo history limit reached; the edit was not applied.», дедуп 7 с по
  виртуальным временем (`win_edit_debug_advance_ms`).
- Нет кейса или другой текст — блокер приёмки, вернуть на mac.

### 2.2 Первый чанк истории (решение по `HIST_CHUNK_OPS`)

- Замерить фактический прирост памяти на документ с одной правкой:
  `GetProcessMemoryInfo` (`WorkingSetSize`, `PrivateUsage`) до/после
  `brd_doc_new` + один `brd_doc_insert_bytes`; либо прямой
  `HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 819200)` в одноразовой
  пробе.
- Вопрос: обнуляет ли куча NT весь чанк сразу (≈800 КиБ на окно с
  историей) или страницы подключаются по записи.
- Решение: при заметном приросте — `HIST_CHUNK_OPS` 1024–2048
  (204.8/409.6 КиБ, всё ещё выше mmap-threshold glibc 128 КиБ); иначе
  оставить 4096. Числа — в отчёт и `memo/facts-windows.md`.

**Итог 08.12:** замер дал +804 КиБ → зафиксировано `HIST_CHUNK_OPS` = 1024
(правка на mac).

### 2.3 Перф «правка на cap»

- `gate.bat` уже гоняет `ctest -L perf` (non-blocking, `until-pass:3`);
  в `test_edit_win32_perf` (фильтр `Edit.Mega*`) должен быть сэмпл
  правки на cap: печатает baseline, под `BRED4_STRICT_TIMING` проверяет
  бюджет.
- В отчёт: числа A (монолит, `memmove` на cap) и B (чанки), если оба
  прогона доступны; ожидание — у B стоимость правки на cap не зависит
  от глубины истории.

### 2.4 Целостность и утечки

- `test_brd_history`/`test_brd_doc` зелёные; в `test_brd_history` нет
  прямых `h->ops`/`h->capacity` (этап B их убрал).
- Если запускался `bred4.exe` (только с разрешения): `flo exit: 0` в
  `bred4_dbg.log` рядом с exe; закрывать по PID
  (`tasklist`, затем `taskkill //PID <pid>` без `/F`).

## 3. Отчёт и пауза

- Записать результат в `memo/log-windows.md`: база коммитов, числа
  (`gate.bat`, perf, память чанка), падения.
- Доложить автору: что прошло, что нет, числа из 2.2 и 2.3.
- **Пауза**: дальше ничего не менять и не запускать до указаний автора;
  тег и Release не трогать.
